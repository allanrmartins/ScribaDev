#include "pure_theme.hpp"
#include "tiny_plugin.hpp"
#ifdef SCRIBA_DIARIZATION
#include "diarization.hpp"
#endif
#include <QDialog>
#include <QEventLoop>
#include <QGridLayout>
#include <QLabel>
#include <QLockFile>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QTemporaryDir>
#include <iostream>

namespace scriba::pure {
namespace {
using tiny::Asset;
using tiny::assets;

QString mib(qint64 bytes) {
    return QString::number(double(bytes)/(1024*1024),'f',2).replace('.',',')+" MiB";
}
[[noreturn]] void error(const QString& text) { throw std::runtime_error(text.toStdString()); }

struct Download {
    QDialog dialog;
    QLabel *phase=nullptr, *summary=nullptr;
    QPushButton *action=nullptr;
    QProgressBar* bar=nullptr;
    qint64 total=0, received=0;
    bool gui=false, cancelled=false, paused=false;
    QNetworkAccessManager manager;

    explicit Download(QWidget* owner):dialog(owner),gui(owner!=nullptr) {
        for (auto& a : assets) total+=a.downloadSize();
        if (!gui) return;
        dialog.setWindowTitle("ScribaDev · TinyASR");
        dialog.setWindowModality(Qt::ApplicationModal);
        dialog.setMinimumWidth(456);
        auto layout=new QGridLayout(&dialog);
        layout->setContentsMargins(22,20,22,20);
        layout->setVerticalSpacing(12);
        auto heading=new QLabel("<h2>Baixar TinyASR</h2>Transcrição local em CPU · Português, espanhol, italiano e inglês");
        heading->setWordWrap(true);
        layout->addWidget(heading,0,0,1,2);
        const QStringList labels={"Motor TinyASR","Modelo de transcrição","Detecção de fala · Silero VAD","Identificação de idioma · TinyLID"};
        qint64 disk=0;
        for (auto& a : assets) disk+=a.size;
        for (int i=0;i<labels.size();++i) {
            layout->addWidget(new QLabel(labels[i]),i+1,0);
            layout->addWidget(new QLabel(mib(assets[i].downloadSize())),i+1,1,Qt::AlignRight);
        }
        auto hint=new QLabel("Espaço em disco após instalar · "+mib(disk));
        hint->setWordWrap(true);
        layout->addWidget(hint,5,0,1,2);
#ifdef SCRIBA_DIARIZATION
        if (diarizationError().isEmpty())
            layout->addWidget(new QLabel("✓ Diarização disponível separadamente, já instalada."),6,0,1,2);
#endif
        phase=new QLabel("O modelo atual será mantido até a conclusão.");
        phase->setWordWrap(true);
        layout->addWidget(phase,7,0,1,2);
        bar=new QProgressBar;
        bar->setRange(0,1000);
        bar->hide();
        layout->addWidget(bar,8,0,1,2);
        summary=new QLabel;
        layout->addWidget(summary,9,0,1,2);
        auto cancel=new QPushButton("Cancelar");
        action=new QPushButton("Baixar "+mib(total));
        action->setProperty("kind","primary");
        action->setDefault(true);
        layout->addWidget(cancel,10,0,Qt::AlignLeft);
        layout->addWidget(action,10,1,Qt::AlignRight);
        QObject::connect(cancel,&QPushButton::clicked,&dialog,&QDialog::reject);
        QObject::connect(&dialog,&QDialog::rejected,&dialog,[this]{cancelled=true;});
    }

    bool confirm() {
        if (!gui) return true;
        auto confirm=QObject::connect(action,&QPushButton::clicked,&dialog,&QDialog::accept);
        if (dialog.exec()!=QDialog::Accepted) return false;
        QObject::disconnect(confirm);
        action->setText("Pausar");
        QObject::connect(action,&QPushButton::clicked,&dialog,[this]{
            paused=!paused;
            action->setText(paused?"Retomar":"Pausar");
        });
        bar->show();
        dialog.show();
        return true;
    }
    void update(qint64 n) {
        if (!gui) return;
        bar->setValue(int(1000*(received+n)/total));
        summary->setText(mib(received+n)+" de "+mib(total));
    }

    // Abort the active request on pause. Retain at most one asset in RAM,
    // and resume with a range request or restart that file on HTTP 200.
    QByteArray fetch(const Asset& a) {
        QByteArray data;
        const auto name=a.remote();
        if (gui) phase->setText("Baixando "+name);
        else std::cout<<"Baixando "<<name.toStdString()<<std::endl;
        do {
            if (paused) {
                QEventLoop wait;
                QObject::connect(action,&QPushButton::clicked,&wait,&QEventLoop::quit);
                QObject::connect(&dialog,&QDialog::rejected,&wait,&QEventLoop::quit);
                wait.exec();
            }
            if (cancelled) return {};
            const qint64 offset=data.size();
            QNetworkRequest req(QUrl(QString::fromLatin1(tiny::baseUrl)+name));
            req.setTransferTimeout(90000);
            req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
            req.setRawHeader("Accept-Encoding","identity");
            if (offset) req.setRawHeader("Range","bytes="+QByteArray::number(offset)+"-");
            QEventLoop loop;
            auto reply=manager.get(req);
            reply->setReadBufferSize(512*1024);
            bool started=false, oversized=false, interrupted=false;
            auto read=[&]{
                if (!started && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==200)
                    data.clear();
                started=true;
                data+=reply->readAll();
                if (data.size()>a.downloadSize()) {oversized=true;reply->abort();return;}
                update(data.size());
            };
            QObject::connect(reply,&QNetworkReply::readyRead,&loop,read);
            QObject::connect(reply,&QNetworkReply::finished,&loop,&QEventLoop::quit);
            if (gui) {
                QObject::connect(&dialog,&QDialog::rejected,&loop,[&]{reply->abort();});
                QObject::connect(action,&QPushButton::clicked,&loop,[&]{
                    if (paused) {interrupted=true;reply->abort();}
                });
            }
            if (!reply->isFinished()) loop.exec();
            if (!reply->error() && reply->bytesAvailable()) read();
            const auto reason=reply->errorString();
            const auto failed=reply->error()!=QNetworkReply::NoError;
            reply->deleteLater();
            if (cancelled) return {};
            if (oversized) error("Tamanho inesperado em "+name);
            if (interrupted) continue;
            if (failed) error("Falha ao baixar "+name+". "+reason);
            break;
        } while (data.size()<a.downloadSize());
        return data;
    }
};

void storeFile(const Asset& a, QByteArray bytes,const QString& stage) {
    if (bytes.size()!=a.downloadSize() || tiny::sha256(bytes)!=(a.packed?a.packedSha:a.sha))
        error("Tamanho ou SHA-256 inválido em "+a.remote());
    if (a.packed) {
        bytes=qUncompress(bytes);
        if (bytes.size()!=a.size || tiny::sha256(bytes)!=a.sha)
            error("Arquivo descompactado inválido: "+a.remote());
    }
    QSaveFile dest(QDir(stage).filePath(a.name));
    if (!dest.open(QIODevice::WriteOnly) || dest.write(bytes)!=bytes.size() || !dest.commit())
        error("Erro ao instalar "+a.remote()+". "+dest.errorString());
}

QString install(const QString& profile, QWidget* owner, const QString& local) {
    if (auto current=tiny::installed(profile,true); !current.isEmpty()) return current;
    Download transfer(owner);
    if (!transfer.confirm()) return {};
    const auto target=tiny::folder(profile);
    const auto root=QFileInfo(target).absolutePath();
    if (!QDir().mkpath(root)) error("Não foi possível criar a pasta do TinyASR.");
    QLockFile lock(root+"/install.lock");
    lock.setStaleLockTime(0);
    if (!lock.tryLock()) error("O TinyASR já está sendo instalado por outro processo.");
    if (auto current=tiny::installed(profile,true); !current.isEmpty()) return current;
    QTemporaryDir stage(root+"/install-XXXXXX");
    if (!stage.isValid()) error(stage.errorString());
    for (const auto& a : assets) {
        QByteArray bytes;
        if (!local.isEmpty()) {
            QFile input(QDir(local).filePath(a.remote()));
            if (!input.open(QIODevice::ReadOnly)) error("Não foi possível abrir "+input.fileName());
            bytes=input.read(a.downloadSize()+1);
        } else bytes=transfer.fetch(a);
        if (transfer.cancelled) return {};
        storeFile(a,std::move(bytes),stage.path());
        transfer.received+=a.downloadSize();
    }
    // Keep broken installations recoverable and never overwrite an active file.
    tiny::verifyPackage(tiny::modelFile(stage.path()),false);
    QDir dir;
    const auto old=stage.path()+"-previous";
    const bool replacing=QFileInfo::exists(target);
    if (replacing && (QFileInfo(target).isSymLink() || !dir.rename(target,old)))
        error("Não foi possível substituir o plugin. Feche outras instâncias e tente novamente.");
    if (!dir.rename(stage.path(),target)) {
        if (replacing) dir.rename(old,target);
        error("Falha ao ativar o TinyASR.");
    }
    stage.setAutoRemove(false);
    return tiny::modelFile(target);
}
} // namespace

QString installTinyPlugin(const QString& profile,QWidget* owner,const QString& offlinePackage) {
    for (;;) {
        try { return install(profile,owner,offlinePackage); }
        catch (const std::exception& e) {
            if (!owner) throw;
            if (QMessageBox::warning(owner,"TinyASR",QString::fromUtf8(e.what()),
                     QMessageBox::Retry|QMessageBox::Cancel)!=QMessageBox::Retry) return {};
        }
    }
}
} // namespace scriba::pure
