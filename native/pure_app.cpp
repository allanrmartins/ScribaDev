#include "pure_theme.hpp"
#include "preferences.hpp"
#include "records.hpp"
#include "speech.hpp"
#include "hardware.hpp"
#include "qt_dialogs.hpp"
#include "qt_tray.hpp"
#include "cli.hpp"
#include "vendor/toml.hpp"
#include "detection.hpp"
#include "moments.hpp"
#include "maintenance.hpp"
#include "desktop_state.hpp"
#include "desktop_log.hpp"
#include "dialog_verification.hpp"
#include "qt_chat.hpp"
#include "preferences_prompts.hpp"
#include <QtGui/QFontDatabase>
#include <QtCore/QtCore>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QMouseEvent>
#include <QtGui/QScreen>
#include <QtWidgets/QApplication>
#include <QtWidgets/QSystemTrayIcon>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QDateEdit>
#include <QtWidgets/QCheckBox>
#include <QtGui/QShortcut>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <cstdio>
#include <cmath>
#include <optional>

namespace scriba::pure {
using namespace ui;
static const QString release=QStringLiteral(SCRIBA_RELEASE);
static const QString repo="https://github.com/allanrmartins/ScribaDev";
static QVersionNumber nativeVersion(QString name) {
    // v1.5 and v1.5.0 denote the same release. Keep the original tag for links.
    static const QRegularExpression pattern(R"(^([0-9]+\.[0-9]+)(\.[0-9]+)?(?:-native\.([0-9]+))?$)");
    const auto match=pattern.match(name);
    if (!match.hasMatch()) return {};
    const QString patch=match.hasCaptured(2) ? match.captured(2) : QStringLiteral(".0");
    const auto suffix=match.hasCaptured(3) ? ".0."+match.captured(3) : QStringLiteral(".1");
    return QVersionNumber::fromString(match.captured(1)+patch+suffix);
}
static QString latestNativeRelease(const QJsonArray& releases, bool previews) {
    QString latest;
    for (const auto& value : releases) {
        const auto item=value.toObject();
        auto tag=item["tag_name"].toString();
        if (item["draft"].toBool() || !tag.startsWith('v')) continue;
        if (!previews && (item["prerelease"].toBool() || tag.contains("-native."))) continue;
        if (!tag.contains("-native.")) {
            bool desktop=false;
            for (const auto& asset : item["assets"].toArray())
                if (asset.toObject()["name"].toString().startsWith("ScribaDev-Nativo-")) desktop=true;
            if (!desktop) continue;
        }
        tag.remove(0,1);
        if (nativeVersion(tag)>nativeVersion(latest)) latest=tag;
    }
    return latest;
}
static const QStringList themes={"","vscode","sublime","claude","light"};
static uintptr_t ptr(QObject* w) { return reinterpret_cast<uintptr_t>(w); }
static QByteArray read(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly)?f.readAll():QByteArray{};
}
static void write(const QString& path,const QByteArray& body) {
    QSaveFile f(path);
    if(!f.open(QIODevice::WriteOnly)||f.write(body)!=body.size()||!f.commit())
        throw std::runtime_error(utf8(path+" — "+f.errorString()));
}
static void openFolder(const QString& path) {
    if (!path.isEmpty() && QDir().mkpath(path)) QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}
static QString elapsed(qint64 n) {
    return (n>=3600?QString::number(n/3600)+":":"")+QString("%1:%2").arg(n/60%60,2,10,QChar('0')).arg(n%60,2,10,QChar('0'));
}
static QString duration(qint64 s) {
    auto m=s/60%60;
    return s<3600?QString::number(m)+"min":QString::number(s/3600)+"h"+(m?QString::number(m).rightJustified(2,'0'):"");
}
struct Profile {
    QString dir, recordings, exports, model, mic, loopback, slug, apps;
    SpeechOptions speech;
    double zoom=1;
    bool live=false,hours=false, overlay=true, summarize=false, automatic=false;
    int interval=2, askTimeout=90, speakers=0;
    bool askSpeakers=false;
    double minCall=30;
    QJsonObject state() const { return QJsonDocument::fromJson(read(dir+"/state.json")).object(); }
    void save(const QString& key,const QJsonValue& val) const {
        auto obj=state();
        if(obj.isEmpty() && !read(dir+"/state.json").trimmed().isEmpty() && !QJsonDocument::fromJson(read(dir+"/state.json")).isObject())
            throw std::runtime_error("state.json inválido");
        obj.insert(key,val);
        write(dir+"/state.json",QJsonDocument(obj).toJson());
    }
    explicit Profile(QString folder):dir(folder) {
        if(dir.isEmpty() || !QDir().mkpath(dir)) throw std::runtime_error("Perfil indisponível");
        auto cfg=toml::parse(read(dir+"/config.toml").toStdString());
        auto str=[&](auto group, auto key,QString fallback=QString{}){
            auto v=text(cfg[group][key].value_or(std::string{})).trimmed();
            if(v.startsWith("~/")) v=QDir::homePath()+v.mid(1);
            return v.isEmpty()?fallback:v;
        };
        recordings=str("output","recordings_dir",recordingsDefault(dir));
        exports=str("output","export_dir",dir+"/Notas");
        mic=str("audio","mic_device");
        loopback=str("audio","loopback_device");
        model=str("whisper","model",defaultModel);
        speech.device=str("whisper","device","auto").toLower();
        speech.engine=str("whisper","engine","local").toLower();
        speech.language=text(cfg["whisper"]["language"].value_or(std::string{"pt"})).trimmed();
        speech.hotwords=str("whisper","hotwords");
        speech.vadFilter=cfg["whisper"]["vad_filter"].value_or(true);
        speech.vadMinSilenceMs=cfg["whisper"]["vad_min_silence_ms"].value_or(0);
        speech.vadThreshold=cfg["whisper"]["vad_threshold"].value_or(0.);
        speech.vocabFix=cfg["whisper"]["vocab_fix"].value_or(true);
        speech.cpuThreads=cfg["whisper"]["cpu_threads"].value_or(0);
        speech.beamSize=cfg["whisper"]["beam_size"].value_or(3);
        if(speech.engine=="cloud"){
            speech.cloudModel=str("whisper","cloud_model","whisper-large-v3-turbo");
            speech.cloudBaseUrl=str("whisper","cloud_base_url","https://api.groq.com/openai/v1");
            speech.cloudApiKey=str("whisper","cloud_api_key");
        }
        live=cfg["whisper"]["live"].value_or(false);
        hours=cfg["timesheet"]["enabled"].value_or(false);
        overlay=cfg["ui"]["overlay"].value_or(true);
        summarize=cfg["summary"]["enabled"].value_or(false);
        automatic=cfg["detection"]["auto_record"].value_or(true);
        apps=text(cfg["detection"]["apps"].value_or(std::string{"teams, zoom"}));
        interval=qBound(1,cfg["detection"]["poll_seconds"].value_or(2),120);
        minCall=qMax(0.,cfg["detection"]["min_call_seconds"].value_or(30.));
        speech.diarization=cfg["diarization"]["enabled"].value_or(false);
        speech.onlyOnAC=cfg["diarization"]["only_on_ac"].value_or(true);
        speech.profile=dir;
        speech.minSpeakers=cfg["diarization"]["min_speakers"].value_or(0);
        speech.maxSpeakers=cfg["diarization"]["max_speakers"].value_or(0);
        speech.chunkSeconds=qBound(0,cfg["diarization"]["chunk_minutes"].value_or(3),1440)*60;
#ifdef SCRIBA_DIARIZATION
        askSpeakers=speech.diarization && cfg["diarization"]["ask_speakers"].value_or(true);
#endif
        askTimeout=qBound(0,cfg["diarization"]["ask_speakers_timeout"].value_or(90),86400);
        auto obj=state();
        slug=obj["ui_theme"].toString();
        zoom=qBound(.5,obj["ui_zoom"].toDouble(
#ifdef Q_OS_MACOS
            96./72
#else
            1.
#endif
        ),3.);
    }
    QString newFolder() const {
        auto path=recordings+"/"+QDateTime::currentDateTime().toString("yyyy-MM-dd_HH-mm-ss");
        QString candidate=path;
        for(int i=2;QFileInfo::exists(candidate);++i) candidate=path+"_"+QString::number(i);
        return candidate;
    }
};
static QString process(const Profile& p,const QString& folder,const QString& model,bool transcribing,bool summary,bool publish) {
    if(!QDir(folder).exists()) throw std::runtime_error("Pasta de reunião inexistente");
    QLockFile lock(folder+"/.lock");
    lock.setStaleLockTime(0);
    if(!lock.tryLock(0))throw std::runtime_error("Reunião em processamento");
    auto note=folder+"/notas.md";
    if(transcribing){
        if(p.speakers>0){
            auto path=folder+"/meta.json";
            auto meta=QJsonDocument::fromJson(read(path));
            if(!meta.isObject())throw std::runtime_error("Metadados inválidos para definir o número de vozes.");
            auto obj=meta.object();
            obj["num_speakers"]=p.speakers;
            write(path,QJsonDocument(obj).toJson());
        }
        auto opts=p.speech;
        if(opts.engine=="cloud")opts.cloudApiKey=unprotect(opts.cloudApiKey);
        const bool tiny=opts.engine!="cloud" && model=="tinyasr";
        const auto file=tiny ? modelPath(p.dir,model,nullptr) : model;
        if (tiny && file.isEmpty()) throw std::runtime_error("Instale o plugin com scribadev components --model tinyasr.");
        note=transcribe(folder,file,opts);
    }
    auto raw=read(note);
    auto original=Moments::interleave(folder,raw);
    if(!summary && transcribing) {
        auto visuals=Moments::attach(folder,{}).toUtf8();
        if(!visuals.isEmpty())original.replace("## Transcrição completa",visuals+"\n\n## Transcrição completa");
    }
    if(original!=raw)write(note,original);
    if(original.isEmpty()) throw std::runtime_error("Nota vazia ou ausente");
    QString summaryError;
    if(summary) try {
        auto prompt=QString::fromUtf8(read(p.dir+"/prompt.md"));
        if(prompt.trimmed().isEmpty()) prompt=detail::defaultSummaryPrompt();
        prompt+="\n"+QString::fromUtf8(read(p.dir+"/context.md"));
        auto sep=original.indexOf("## Transcrição completa");
        auto transcript=sep<0?original:original.mid(sep);
        prompt+=Moments::prompt(folder);
        auto result=askAI(p.dir,prompt,QString::fromUtf8(transcript.isEmpty()?original:transcript));
        if(result.trimmed().isEmpty()) throw std::runtime_error("Resumo vazio");
        result=Moments::attach(folder,result);
        write(folder+"/resumo.md",result.toUtf8());
        auto header=original.indexOf("\n---\n");
        write(note,(header<0?QByteArray{}:original.left(header+5))+"\n"+result.toUtf8()+"\n\n"+transcript);
    } catch(const std::exception& e) {
        if(!transcribing)throw;
        summaryError=QString::fromUtf8(e.what());
    }
    if(publish) {
        QDir().mkpath(p.exports);
        auto dest=p.exports+"/"+QFileInfo(folder).fileName()+".md";
        write(dest,Moments::exportNote(folder,dest,read(note)));
        auto path=folder+"/meta.json";
        auto meta=QJsonDocument::fromJson(read(path));
        if(meta.isObject()){
            auto obj=meta.object();
            obj["export_path"]=dest;
            write(path,QJsonDocument(obj).toJson());
        }
    }
    if(transcribing && publish && summaryError.isEmpty()) {
        try {maintenance::archiveAudio(p.dir,folder);}
        catch(const std::exception& e) {
            maintenance::say("Aviso ao arquivar áudio: "+QString::fromUtf8(e.what()),stderr);
        }
    }
    indexMeeting(p.dir,folder);
    if(!summaryError.isEmpty())throw std::runtime_error(utf8("Transcrição salva. Falha no resumo — "+summaryError));
    return note;
}

class Overlay : public QWidget {
    ui::Pill painter{utf8(asset("qt/icons"))};
    QPoint offset;
    std::string hover;
    std::string region(int x) {
        for(auto& item:regions(mode,!status.empty(),camera)) if(x>=item.x && x<item.x+item.width)return item.name;
        return {};
    }
public:
    Tokens theme;
    double zoom=1;
    std::string mode="idle",time;
    int speakers=1;
    std::string status;
    bool camera=false,committed=false,flash=false,preview=false;
    std::function<void(std::string)> action;
    Overlay():QWidget(nullptr,Qt::Tool|Qt::FramelessWindowHint|Qt::WindowStaysOnTopHint) {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setFixedSize(334,44);
        setMouseTracking(true);
        auto area=screen()->availableGeometry();
        move(area.center().x()-167,area.top()+24);
    }
    void paintEvent(QPaintEvent*) override {
        painter.paint(ptr(this),theme,zoom,mode,status,time,hover,speakers,committed,camera,flash,preview||QDateTime::currentSecsSinceEpoch()%2);
    }
    void mousePressEvent(QMouseEvent* e) override {
        if(e->button()!=Qt::LeftButton) return;
        auto key=region(e->position().toPoint().x());
        offset=e->position().toPoint();
        if(!key.empty()) action(key);
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if(e->buttons()&Qt::LeftButton) move(e->globalPosition().toPoint()-offset);
        auto key=region(e->position().toPoint().x());
        if(key!=hover){ hover=key; setCursor(key.empty()?Qt::ArrowCursor:Qt::PointingHandCursor); update(); }
    }
    void leaveEvent(QEvent*) override { hover.clear(); update(); }
};
struct HomeData {
    int total=0,clients=0;
    qint64 seconds=0;
    QList<QVariantMap> recent,items;
    QString error;
};
static HomeData queryHome(const QString& profile) {
    HomeData data;
    try {
        if(!QFile::exists(profile+"/index.db")) return data;
        auto stats=homeStats(profile);
        data.total=stats["total"].toInt(); data.clients=stats["clients"].toInt(); data.seconds=stats["seconds"].toLongLong();
        auto plan=index::select({},"","","","","done",false,false);
        for(auto& row:index::search(utf8(profile+"/index.db"),plan,5)){
            auto get=[&](const char* key){return text(cli::get(row.fields,key));};

            auto client=get("client");
            if(data.recent.size()<5) data.recent.append(QVariantMap{{"title",get("title")},{"client",client},{"started_at",get("started_at")},{"folder",get("folder")},{"duration_s",get("duration_s")},{"people",int(row.people.size())}});
        }
        data.items=pending(profile,1000);
    } catch(const std::exception& e) { data.error=QString::fromUtf8(e.what()); }
    return data;
}

class Application final: public QApplication {
public:
    using QApplication::QApplication;
    std::function<void(QString)> report;
    bool notify(QObject* target,QEvent* event) override {
        try{return QApplication::notify(target,event);}
        catch(const std::exception& error){
            if(QThread::currentThread()!=thread()||!report)throw;
            QMetaObject::invokeMethod(this,[this,detail=QString::fromUtf8(error.what())]{
                if(report)report(detail);
            },Qt::QueuedConnection);
            return false;
        }
    }
};

class Desktop final:public QObject {
    Profile profile;
    Tokens t;
    QMainWindow window;
    Overlay overlay;
    QMenu menu;
    TrayMenu trayMenu;
    QSystemTrayIcon tray;
    Handles h;
    QTimer tick,poll,retention,power;
    bool wasOnBattery=true;
    Recorder recorder;
    Moments moments;
    QElapsedTimer clock;
    QString current,call;
    bool recordingStarted=false,isTestRecording=false,autostart=false,autoSession=false, scanning=false, testing=false;
    QString latest;
    bool checkingUpdates=false;
    bool followLive=true,liveScrolling=false;
    int livePosition=0;
    QThreadPool jobs;
    QSet<QString> queued;
    int revision=0;
    QString c(const char* token) const { return value(t,token); }
    template<class T=QWidget> T* w(const std::string& key) {return static_cast<T*>(widget(h.at(key)));}
    QLabel* label(const std::string& key) {return w<QLabel>(key);}
    QPushButton* button(const std::string& key) {return w<QPushButton>(key);}
    void log(const QString& msg) {
        QFile f(profile.dir+"/scribadev.log");
        if(f.open(QIODevice::WriteOnly|QIODevice::Append))
            f.write((QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss")+" "+msg+"\n").toUtf8());
    }
    void fail(const QString& msg) {
        log("ERROR "+msg);
        if(!testing) QMessageBox::warning(&window,"ScribaDev",msg);
    }
    template<class F> void guard(F fn) {
        try {fn();} catch(const std::exception& e) {fail(QString::fromUtf8(e.what()));}
    }
    void show(QWidget* child) {
        child->setAttribute(Qt::WA_DeleteOnClose);
        connect(child,&QObject::destroyed,this,[this]{ if(!testing) QTimer::singleShot(0,this,[this]{refresh();}); });
        child->show(); child->raise(); child->activateWindow();
    }
    void mainWindow() {window.showNormal(); window.raise();window.activateWindow();refresh();}
    void openNotes(QString path={}) {guard([&]{show(notes(&window,t,profile.dir,path));});}
    void openHours() {guard([&]{show(timesheet(&window,t,profile.dir));});}
    void openActions() {guard([&]{show(actions(&window,t,profile.dir));});}
    void reload() {
        guard([&]{
            auto cache=profile.speech.cache;
            profile=Profile(profile.dir);
            if (profile.model=="tinyasr" && profile.speech.engine!="cloud")
                profile.speech.cache=cache ? cache : createSpeechCache();
            poll.setInterval(profile.interval*1000);
            layout(); refresh();
        });
    }
    void preferences(bool wizard=false) {
        guard([&]{show((wizard?setup:settings)(&window,t,profile.dir,[this]{QTimer::singleShot(0,this,[this]{reload();});}));});
    }
    void renderUpdate(){
        if(latest.isEmpty())return;
        label("_update_lbl")->setText("Nova versão v"+latest+" disponível");
        label("_update_lbl")->setStyleSheet("color:"+c("ok")+";font-weight:bold;");
        button("_update_btn")->setText("Baixar");
        w("_update_bar")->show();
    }
    void checkUpdates(bool announce){
        if(testing||checkingUpdates)return;
        checkingUpdates=true;
        auto manager=new QNetworkAccessManager(this);
        QNetworkRequest request(QUrl("https://api.github.com/repos/allanrmartins/ScribaDev/releases?per_page=30"));
        request.setRawHeader("User-Agent","ScribaDev/"+release.toLatin1());
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::SameOriginRedirectPolicy);
        request.setTransferTimeout(15000);
        auto reply=manager->get(request);
        connect(reply,&QNetworkReply::finished,this,[this,reply,manager,announce]{
            checkingUpdates=false;
            manager->deleteLater();
            const auto tag=latestNativeRelease(QJsonDocument::fromJson(reply->readAll()).array(),release.contains("-native."));
            if(reply->error()||tag.isEmpty()){
                if(announce)tray.showMessage("ScribaDev","Não foi possível verificar as atualizações.");
                return;
            }
            guard([&]{profile.save("last_update_check",QDate::currentDate().toString(Qt::ISODate));});
            if(nativeVersion(tag)>nativeVersion(release)){
                latest=tag;renderUpdate();
                if(announce)mainWindow();
            }else if(announce)tray.showMessage("ScribaDev","Você já está na versão mais recente.");
        });
    }
    void news() {
        auto d=new QWidget(&window,Qt::Window);
        auto handles=Dialog(ptr(d),t,profile.zoom).news("ScribaDev v"+utf8(release),utf8(repo+"/releases"),
            {{"Transcrição local","Processamento de áudio com whisper.cpp.","",false},
             {"Histórico pesquisável","Consulte suas reuniões e pendências nas Notas.","",false}},
            {"Interface Qt e gravação nativas em C++."},{});
        static_cast<QLabel*>(widget(handles.at("_sparkle")))->setPixmap(icon("sparkle",c("accent")).pixmap(28,28));
        connect(static_cast<QPushButton*>(widget(handles.at("_dismiss"))),&QPushButton::clicked,d,&QWidget::close);
        show(d);
    }
    void logs() { show(desktopLog(&window,t,profile.zoom,profile.dir,profile.recordings)); }
    QPointer<QWidget> failure;
    QWidget* crashDialog(const QString& detail){
        auto panel=new QWidget(&window,Qt::Window);
        auto controls=Dialog(ptr(panel),t,profile.zoom).crash(utf8(detail));
        auto bind=[&](const char* id,auto action){
            connect(static_cast<QPushButton*>(widget(controls.at(id))),&QPushButton::clicked,panel,action);
        };
        bind("_close_btn",[panel]{panel->close();});
        bind("_copy_btn",[detail]{qApp->clipboard()->setText(detail);});
        bind("_open_btn",[this]{logs();});
        auto exportZip=[this](bool issue){
            guard([&]{
                auto file=exportDiagnosticZip(profile.dir,profile.recordings);
                openFolder(QFileInfo(file).absolutePath());
                if(issue)QDesktopServices::openUrl(QUrl(repo+"/issues/new"));
            });
        };
        bind("_export_btn",[exportZip]{exportZip(false);});
        bind("_report_btn",[exportZip]{exportZip(true);});
        return panel;
    }
    void refresh() {
        if(testing)return;
        int rev=++revision;
        QThreadPool::globalInstance()->start([this,dir=profile.dir,rev]{
            auto data=queryHome(dir);
            QMetaObject::invokeMethod(this,[this,data,rev]{if(rev==revision)render(data);});
        });
    }
    void render(const HomeData& data) {
        label("_stat_meetings_val")->setText(QString("<b>%1</b> reuniões").arg(data.total));
        label("_stat_hours_val")->setText("<b>"+duration(data.seconds)+"</b> gravadas");
        label("_stat_clients_val")->setText(QString("<b>%1</b> clientes").arg(data.clients));
        auto recent=w("_recent_box")->layout(),items=w("_pending_box")->layout();
        for(auto box:{recent,items}) while(auto item=box->takeAt(0)){delete item->widget();delete item;}
        auto muted=[&](QLabel* l){
            l->setProperty("role","muted");
            l->setStyleSheet("color:"+c("muted")+";font-size:"+c("font_size_small")+"pt;");
        };
        if(data.recent.isEmpty()){
            auto empty=new QWidget;
            auto body=new QVBoxLayout(empty);body->setContentsMargins(6,14,6,14);body->setSpacing(6);
            auto sparkle=new QLabel;
            sparkle->setPixmap(icon("sparkle",c("accent_hover")).pixmap(26,26));
            auto head=new QLabel(data.total?"Sem reuniões concluídas":"Nenhuma reunião ainda");
            head->setStyleSheet("font-weight:bold;");
            auto sub=new QLabel("Grave sua primeira reunião com o botão acima —\nela vira uma nota pesquisável aqui.");
            muted(sub);
            for(auto l:{sparkle,head,sub}){l->setAlignment(Qt::AlignHCenter);body->addWidget(l);}
            recent->addWidget(empty);
        }
        for(const auto& row:data.recent) {
            auto frame=new QFrame; frame->setObjectName("rowItem");
            auto bar=new QHBoxLayout(frame);bar->setContentsMargins(8,6,8,6);bar->setSpacing(9);
            auto ico=new QLabel;ico->setPixmap(icon("folder",c("muted")).pixmap(15,15));bar->addWidget(ico,0,Qt::AlignTop);
            auto texts=new QVBoxLayout;texts->setSpacing(1);
            auto title=row["title"].toString();
            auto name=new QLabel(title.isEmpty()?"(sem título)":title.size()>38?title.left(37)+"…":title);
            name->setTextFormat(Qt::PlainText);name->setStyleSheet("font-weight:bold;");name->setToolTip(title);
            auto stamp=QDateTime::fromString(row["started_at"].toString(),Qt::ISODate).toString("dd/MM/yyyy - HH:mm");
            QStringList info{stamp};
            auto client=row["client"].toString();
            info.append(duration(row["duration_s"].toLongLong()));
            if(row["people"].toInt())info.append(row["people"].toString()+" part.");
            auto sub=new QLabel(info.join("  ·  "));
            for(auto l:{name,sub})l->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);sub->setTextFormat(Qt::PlainText);muted(sub);
            texts->addWidget(name);texts->addWidget(sub);bar->addLayout(texts,1);
            if(!client.isEmpty()){
                auto chip=new QLabel(client.left(18));
                chip->setTextFormat(Qt::PlainText);
                chip->setStyleSheet("background:"+c("field")+";color:"+c("muted")+";border-radius:9px;padding:1px 8px;font-size:"+c("font_size_small")+"pt;");
                bar->addWidget(chip,0,Qt::AlignVCenter);
            }
            auto hit=new QToolButton(frame);hit->setStyleSheet("background:transparent;border:none;");
            hit->setCursor(Qt::PointingHandCursor);hit->setAccessibleName(title);
            frame->setProperty("hit",QVariant::fromValue<QObject*>(hit));frame->installEventFilter(this);
            connect(hit,&QToolButton::clicked,this,[this,row]{openNotes(row["folder"].toString());});
            hit->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(hit,&QToolButton::customContextMenuRequested,this,[this,row,hit](QPoint pt){
                QMenu actions;
                actions.addAction(icon("folder"),"Abrir nota",[this,row]{openNotes(row["folder"].toString());});
                actions.addAction(icon("folder"),"Abrir pasta da gravação",[row]{openFolder(row["folder"].toString());});
                actions.exec(hit->mapToGlobal(pt));
            });
            recent->addWidget(frame);
        }
        label("_pending_badge")->setNum(int(data.items.size()));
        label("_pending_badge")->setVisible(!data.items.isEmpty());label("_pending_open")->setVisible(!data.items.isEmpty());
        if(data.items.isEmpty()){
            auto none=new QLabel(data.error.isEmpty()?"Nada pendente por aqui. ✓":data.error);
            muted(none);items->addWidget(none);
        }
        for(const auto& item:data.items.mid(0,5)){
            auto b=new QToolButton;b->setText(item["text"].toString().left(70));b->setToolTip(item["title"].toString());
            b->setCursor(Qt::PointingHandCursor);connect(b,&QToolButton::clicked,this,[this]{openActions();});items->addWidget(b);
        }
    }
    bool eventFilter(QObject* object,QEvent* event) override {
        if(event->type()==QEvent::Resize)
            if(auto hit=qobject_cast<QWidget*>(object->property("hit").value<QObject*>()))hit->setGeometry(static_cast<QWidget*>(object)->rect());
        return false;
    }

    void layout() {
        t=applyTheme(profile.slug,profile.zoom);
        overlay.theme=t;overlay.zoom=profile.zoom;
        auto root=new QWidget;
        auto services=new QWidget;auto serviceBox=new QVBoxLayout(services);
        serviceBox->setContentsMargins(0,0,0,6);serviceBox->setSpacing(2);
        auto header=new QToolButton;header->setText("  Serviços");header->setProperty("expander",true);
        header->setIconSize({14,14});header->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        header->setCursor(Qt::PointingHandCursor);
        header->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        header->setIcon(icon("chevron-right",c("accent_hover")));serviceBox->addWidget(header);
        auto detail=new QLabel;detail->hide();detail->setTextFormat(Qt::PlainText);serviceBox->addWidget(detail);
        connect(header,&QToolButton::clicked,this,[=]{
            auto open=detail->isHidden();
            if(open)detail->setText("Microfone    "+(profile.mic.isEmpty()?QString("Padrão"):profile.mic)+
                "\nWhisper    "+(profile.speech.engine=="cloud" ? profile.speech.cloudModel+" · Nuvem" :
                    profile.model+" · "+(profile.model=="tinyasr" ? QString("CPU") : preferredDevice(profile.speech.device))+(modelPath(profile.dir,profile.model,nullptr).isEmpty()?" · modelo indisponível":"")));
            header->setIcon(icon(open?"chevron-down":"chevron-right",c("accent_hover")));detail->setVisible(open);
        });
        h=dashboard(ptr(root),t,profile.zoom,ptr(new QLabel("v"+release)),ptr(new QLabel("Claude CLI deslogado")),ptr(services));
        window.setCentralWidget(root);
        root->setStyleSheet(QString("QFrame#callCard,QFrame#updateBar,QFrame#statsBar{background:%1;border-radius:%2px;}"
            "QFrame#noteCard{background:%1;border:1px solid %3;border-radius:%2px;}"
            "QFrame#rowItem{border-radius:%4px;}QFrame#rowItem:hover{background:%5;}"
            "QLabel#badge{background:%6;color:%7;border-radius:9px;padding:0 7px;font-weight:bold;}")
            .arg(c("surface"),QString::number(c("radius").toInt()+2),c("accent"),c("radius_sm"),c("field"),c("warn"),c("bg")));
        for(auto [key,id]:std::map<std::string,QString>{{"meetings","folder"},{"hours","hourglass"},{"clients","people"}})
            label("_stat_"+key+"_icon")->setPixmap(icon(id,c("muted")).pixmap(14,14));
        button("_open_btn")->setIcon(icon("chevron-right"));
        button("_notes_btn")->setIcon(icon("folder",c("on_accent")));
        button("_timesheet_btn")->setIcon(icon("clock",c("on_accent")));
        button("_timesheet_btn")->setVisible(profile.hours);
        auto options=w<QToolButton>("_settings_btn");options->setIcon(icon("settings"));
        connect(options,&QToolButton::clicked,this,[this]{preferences();});
        for(auto id:{"_open_btn","_notes_btn"})connect(button(id),&QPushButton::clicked,this,[this]{openNotes();});
        connect(button("_timesheet_btn"),&QPushButton::clicked,this,[this]{openHours();});
        connect(button("_log_btn"),&QPushButton::clicked,this,[this]{logs();});
        connect(button("_rec_btn"),&QPushButton::clicked,this,[this]{if(recorder.active())stop();else start();});
        connect(label("_pending_open"),&QLabel::linkActivated,this,[this]{openActions();});
        button("_update_btn")->setIcon(icon("arrow-upload",c("on_accent")));
        connect(button("_update_btn"),&QPushButton::clicked,this,[this]{
            if(recorder.active()){label("_update_lbl")->setText("Pare a gravação antes de atualizar.");return;}
            QDesktopServices::openUrl(QUrl(repo+"/releases/tag/v"+latest));
        });
        renderUpdate();
        sync();
    }
    void sync(bool simulate=false) {
        bool active=recorder.active()||simulate;
        auto status=active?"Gravando ("+(call.isEmpty()?QString("manual"):call)+")":call.isEmpty()?QString("Nenhuma ligação em andamento"):"Em call ("+call+") — sem gravar";
        auto ink=c(active?"rec":call.isEmpty()?"muted":"warn");
        label("_call_state")->setText(status);
        label("_call_timer")->setVisible(active);
        label("_call_dot")->setStyleSheet("background:"+ink+";border-radius:5px;");
        w("_card")->setStyleSheet(!active&&call.isEmpty()?QString():QString("QFrame#callCard{background:%1;border-radius:%2px;border:1px solid %3;}")
            .arg(c("surface"),QString::number(c("radius").toInt()+2),active||!call.isEmpty()?ink:"transparent"));
        auto rec=button("_rec_btn");
        rec->setText(active?"Parar e processar":"Gravar agora");
        rec->setIcon(icon(active?"stop":"record",c("on_accent")));
        trayMenu.sync(utf8(status),active,profile.hours,overlay.speakers,autostart,int(themes.indexOf(profile.slug)));
        tray.setToolTip("ScribaDev — "+status);
        w("_lt_panel")->setVisible(active&&profile.live);
        overlay.camera=simulate||moments.enabled();
        overlay.mode=active?"recording":queued.isEmpty()?"idle":"processing";
        overlay.status=overlay.mode=="processing"?"Transcrevendo…":"";
        overlay.setVisible(!testing && profile.overlay && (active||!call.isEmpty()||!queued.isEmpty()));
        updateClock(simulate);
        if(!active)tray.setIcon(trayIconFor(false,false));
        auto live=w("_live_box");live->setVisible(!queued.isEmpty());
        if(live->layout()->count()==0)live->layout()->addWidget(new QLabel("Processando…"));
        static_cast<QLabel*>(live->layout()->itemAt(0)->widget())->setText(QString("Processando %1 reunião(ões)…").arg(queued.size()));
    }
    QIcon trayIconFor(bool active,bool dim) {
        QIcon image;
        trayIcon(reinterpret_cast<uintptr_t>(&image),utf8(asset(active?"assets/scriba_rec.png":"assets/scriba.png")),
#ifdef Q_OS_MACOS
            utf8(asset("assets/scriba_template.png")),
#else
            {},
#endif
            active,dim);
        return image;
    }
    void updateClock(bool simulate=false){
        if(!recorder.active()&&!simulate){
            if(recordingStarted){
                recordingStarted=false;
                autoSession=false;
                guard([&]{recorder.stop();});
                moments.stop();
                sync();
            }
            return;
        }
        auto seconds=simulate?72:clock.elapsed()/1000;
        label("_call_timer")->setText(elapsed(seconds));
        overlay.time=utf8(elapsed(seconds));overlay.update();
        if(profile.live && !simulate){
            QString html;
            for(const auto& line:recorder.liveLines()){
                bool mic=line.stream=="mic";
                html+=QString("<span style='color:%1'>%2 · <b>%3</b></span> %4<br>")
                    .arg(c(mic?"accent_hover":"ok"),elapsed(qint64(line.start)),mic?"Eu":"Participantes",line.text.toHtmlEscaped());
            }
            auto view=w<QTextBrowser>("_lt_view");
            if(html.isEmpty())html=recorder.liveError().toHtmlEscaped();
            if(view->property("previous").toString()!=html){
                auto bar=view->verticalScrollBar();
                // Layout can finish after setHtml(), even while the window is hidden.
                auto apply=[this,bar]{
                    QScopedValueRollback<bool> guard(liveScrolling,true);
                    bar->setValue(followLive?bar->maximum():qMin(livePosition,bar->maximum()));
                };
                if(!view->property("previous").isValid()){
                    connect(bar,&QScrollBar::rangeChanged,view,apply);
                    connect(bar,&QScrollBar::valueChanged,view,[this,bar](int value){
                        if(liveScrolling)return;
                        followLive=value>=bar->maximum()-4;
                        livePosition=value;
                    });
                }
                QScopedValueRollback<bool> guard(liveScrolling,true);
                view->setProperty("previous",html);
                view->setHtml(html);
                apply();
                QTimer::singleShot(0,view,apply);
            }
        }
        tray.setIcon(trayIconFor(true,seconds%2));
    }
    void enqueue(const QString& folder){
        if(queued.contains(folder))return;
        queued.insert(folder);sync();
        // A resident TinyASR model is checked by the worker. Only prompt on the UI
        // thread when the plugin is absent, never hash all assets on every enqueue.
        const bool localTiny=profile.speech.engine!="cloud" && profile.model=="tinyasr";
        auto model=profile.speech.engine=="cloud"?profile.speech.cloudModel:
            modelPath(profile.dir,profile.model,localTiny?nullptr:&window);
        if (localTiny && model.isEmpty()) model=modelPath(profile.dir,profile.model,&window);
        if(model.isEmpty()){
            queued.remove(folder);sync();fail("Modelo "+profile.model+" indisponível. O áudio continua em "+folder);return;
        }
        jobs.start([this,folder,p=profile,model]{
            QString error;
            try{process(p,folder,model,true,p.summarize,true);}
            catch(const std::exception& e){error=QString::fromUtf8(e.what());}
            QMetaObject::invokeMethod(this,[this,folder,error]{
                queued.remove(folder);sync();refresh();
                if(error.isEmpty()){log("Nota gerada em "+folder);tray.showMessage("ScribaDev","Nota disponível em "+folder);}
                else fail(error);
            });
        });
    }
    void start(bool automatic=false,bool isTest=false) {
        if(recorder.active())return;
        guard([&]{
            current=profile.newFolder();
            recorder.start(current,profile.mic,profile.loopback);
            followLive=true;livePosition=0;
            recordingStarted=true;isTestRecording=isTest;
            overlay.speakers=qBound(1,profile.state()["last_num_speakers"].toInt(1),999);overlay.committed=false;
            clock.restart();autoSession=automatic;
            moments.start(profile.dir,current);
            if(profile.live) {
                const auto model=profile.model=="tinyasr" ? modelPath(profile.dir,profile.model,nullptr) : profile.model;
                if(!model.isEmpty()) recorder.startLive(model,profile.speech);
                else log("Prévia indisponível. Instale o plugin TinyASR para usar este modelo.");
            }
            // Live preview already warms this same cache on its own worker.
            if (!profile.live && profile.model=="tinyasr" && profile.speech.engine!="cloud") {
                jobs.start([opts=profile.speech] {
                    try {
                        prepareTinySpeech(modelPath(opts.profile,"tinyasr",nullptr),opts);
                    } catch (const std::exception& e) {
                        // Recording is independent. Final processing retries with full checks.
                        qWarning("TinyASR: %s",e.what());
                    }
                });
            }
            log("Gravação iniciada");sync();
        });
    }
    void askAndQueue(const QString& folder){
        auto dialog=new QDialog(&window);
        auto last=profile.state()["last_num_speakers"].toInt();
        auto controls=Dialog(ptr(dialog),t,profile.zoom).ask(last>0?std::to_string(last):std::string{});
        auto entry=static_cast<QLineEdit*>(widget(controls.at("_entry")));
        auto hint=static_cast<QLabel*>(widget(controls.at("_hint")));
        auto confirm=[=]{
            if(!ui::validSpeakerCount(controls))return;
            dialog->accept();
        };
        connect(entry,&QLineEdit::returnPressed,dialog,confirm);
        connect(static_cast<QPushButton*>(widget(controls.at("_confirm_btn"))),&QPushButton::clicked,dialog,confirm);
        connect(static_cast<QPushButton*>(widget(controls.at("_automatic"))),&QPushButton::clicked,dialog,&QDialog::reject);
        if(profile.askTimeout){
            auto timer=new QTimer(dialog);
            auto countdown=[dialog,hint,left=profile.askTimeout]()mutable{
                if(!left){dialog->reject();return;}
                hint->setText(QString("Sem resposta em %1s → modo automático.").arg(left--));
            };
            countdown();
            connect(timer,&QTimer::timeout,dialog,countdown);
            timer->start(1000);
        }
        connect(dialog,&QDialog::finished,this,[this,entry,folder](int result){
            auto n=entry->text().toInt();
            if(result==QDialog::Accepted&&n>0)guard([&]{
                auto path=folder+"/meta.json";
                auto data=QJsonDocument::fromJson(read(path));
                if(!data.isObject())throw std::runtime_error("Metadados inválidos");
                auto obj=data.object();obj["num_speakers"]=n;
                write(path,QJsonDocument(obj).toJson());profile.save("last_num_speakers",n);
            });
            guard([&]{enqueue(folder);});
        });
        show(dialog);entry->selectAll();entry->setFocus();
    }
    void stop(bool discard=false,bool split=false,bool closing=false) {
        if(!recorder.active())return;
        if(discard && QMessageBox::question(&window,"Descartar gravação","Mover esta gravação para a lixeira?")!=QMessageBox::Yes)return;
        guard([&]{
            auto folder=current;auto restart=autoSession;
            const bool tooShort=autoSession && !split && clock.elapsed()<profile.minCall*1000.;
            recordingStarted=false;
            recorder.stop();moments.stop();autoSession=false;sync();
            if(discard){
                if(!QFile::moveToTrash(folder))fail("Não foi possível mover a gravação para a lixeira.");
                return;
            }
            auto path=folder+"/meta.json";auto meta=QJsonDocument::fromJson(read(path));
            if(meta.isObject()){
                auto obj=meta.object();
                if(tooShort)obj["status"]="too_short";
                if(overlay.committed)obj["num_speakers"]=overlay.speakers;
                if(isTestRecording)obj["test"]=true;
                write(path,QJsonDocument(obj).toJson());
            }
            if(tooShort){log("Gravação automática abaixo do mínimo configurado. Áudio preservado em "+folder);return;}
            const bool ask=profile.askSpeakers&&!overlay.committed&&!closing;
            if(overlay.committed)guard([&]{profile.save("last_num_speakers",overlay.speakers);});
            if(split)start(restart);
            if(ask)askAndQueue(folder);else enqueue(folder);
        });
        sync();
    }
    void scan(){
        for(const auto& dir:QDir(profile.recordings).entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot)){
            auto path=dir.absoluteFilePath();
            if((recorder.active()&&path==current)||QFile::exists(path+"/notas.md")||dir.isSymLink())continue;
            auto status=QJsonDocument::fromJson(read(path+"/meta.json")).object()["status"].toString();
            if(status=="too_short"||status=="recording")continue;
            if(!QDir(path).entryList({"mic.wav","loopback.wav","mic.flac","loopback.flac","mic.opus","loopback.opus"},QDir::Files|QDir::NoSymLinks).isEmpty())enqueue(path);
        }
    }
    void detect(){
        if(scanning)return;
        scanning=true;
        QThreadPool::globalInstance()->start([this,p=profile]{
            QString found;
            try {found=detector.active(p.dir);}
            catch(...){QMetaObject::invokeMethod(this,[this]{scanning=false;});return;}
            QMetaObject::invokeMethod(this,[this,found]{
                scanning=false;
                if(found==call)return;
                call=found;
                if(call.isEmpty() && autoSession)stop();
                else if(!call.isEmpty() && !recorder.active() && profile.automatic)start(true);
                sync();
            });
        });
    }
    void bindTray(){
        auto bind=[this](const std::string& id,auto fn){
            auto item=reinterpret_cast<QAction*>(trayMenu.bindings().at("_act_"+id));
            connect(item,&QAction::triggered,this,[this,fn]{guard(fn);});
        };
        bind("main",[this]{mainWindow();});bind("notes",[this]{openNotes();});bind("pending",[this]{openActions();});
        bind("timesheet",[this]{openHours();});bind("log",[this]{logs();});bind("news",[this]{news();});
        bind("settings",[this]{preferences();});bind("record",[this]{start();});bind("stop",[this]{stop();});
        bind("record_test",[this]{start(false,true);QTimer::singleShot(15000,this,[this,id=current]{if(current==id)stop();});});
        bind("discard",[this]{stop(true);});bind("split",[this]{stop(false,true);});
        bind("recordings_dir",[this]{openFolder(profile.recordings);});bind("notes_dir",[this]{openFolder(profile.exports);});
        bind("scan",[this]{scan();});bind("updates",[this]{checkUpdates(true);});
        bind("autostart",[this]{autostart=startup(!autostart);sync();});
        bind("quit",[this]{if(recorder.active())stop(false,false,true);qApp->quit();});
        auto group=[&](auto id){return reinterpret_cast<QActionGroup*>(trayMenu.bindings().at(id));};
        auto theme=group("_theme_group"),speakers=group("_spk_group");
        connect(theme,&QActionGroup::triggered,this,[=](QAction* item){
            auto index=theme->actions().indexOf(item);
            guard([&]{profile.save("ui_theme",index?QJsonValue(themes.value(index)):QJsonValue(QJsonValue::Undefined));reload();});
        });
        connect(speakers,&QActionGroup::triggered,this,[=](QAction* item){overlay.speakers=item->text().toInt();overlay.committed=true;sync();});
        overlay.action=[this](const std::string& key){
            if(key=="print"){moments.capture();overlay.flash=true;overlay.update();QTimer::singleShot(700,this,[this]{overlay.flash=false;overlay.update();});}
            else if(key=="rec")start();
            else if(key=="stop")stop();
            else if(key=="discard")stop(true);
            else if(key=="split")stop(false,true);
            else if(key=="spk_count") reinterpret_cast<QMenu*>(trayMenu.bindings().at("_spk_menu"))->popup(QCursor::pos());
            else {overlay.committed=true;overlay.speakers=qBound(1,overlay.speakers+(key=="spk_plus"?1:-1),20);sync();}
        };
        tray.setContextMenu(&menu);
        connect(&tray,&QSystemTrayIcon::activated,this,[this](auto reason){if(reason==QSystemTrayIcon::Trigger)mainWindow();});
    }
    Detector detector;
    void resumeDeferred(){
        if(testing||!profile.speech.diarization||recorder.active())return;
        if(onBattery()){wasOnBattery=true;return;}
        if(!std::exchange(wasOnBattery,false))return;
        auto root=profile.recordings;
        jobs.start([this,root]{
            QStringList deferred;
            for(const auto& item:QDir(root).entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks)){
                auto folder=item.absoluteFilePath();
                auto meta=QJsonDocument::fromJson(read(folder+"/meta.json")).object();
                if(meta["diarization_deferred"]=="battery"&&meta["status"]=="done")deferred<<folder;
            }
            QMetaObject::invokeMethod(this,[this,root,deferred]{
                if(root!=profile.recordings||!profile.speech.diarization||onBattery())return;
                for(const auto& folder:deferred)guard([&]{enqueue(folder);});
            },Qt::QueuedConnection);
        });
    }
    void cleanExpired(){
        if(testing || recorder.active() || !queued.isEmpty())return;
        jobs.start([this,dir=profile.dir]{
            runRetention(dir);
            QMetaObject::invokeMethod(this,[this]{refresh();},Qt::QueuedConnection);
        });
    }
public:
    Desktop(Profile p,bool test):profile(std::move(p)),trayMenu(ptr(&menu),"Iniciar com o sistema",
        {"Automático","Escuro (VS Code)","Escuro (Sublime)","Escuro (Claude)","Claro"}),testing(test) {
        jobs.setMaxThreadCount(1);
        profile.speech.cache=createSpeechCache();
        moments.recording=[this]{return recorder.active();};
        moments.notify=[this](const QString& msg){log(msg);tray.showMessage("ScribaDev",msg);};
        window.setWindowTitle("ScribaDev v"+release);
        window.setMinimumSize(520,560);new RememberGeometry(&window,profile.dir,"qt_main",{200,120,580,680});
        if(!test){
            autostart=startup();
        }
        bindTray();layout();
        if(!test)static_cast<Application*>(qApp)->report=[this](const QString& detail){
            log("ERROR "+detail);
            if(!failure){failure=crashDialog(detail);show(failure);}
        };
        connect(&tick,&QTimer::timeout,this,[this]{updateClock();});
        connect(&poll,&QTimer::timeout,this,[this]{detect();});
        connect(&retention,&QTimer::timeout,this,&Desktop::cleanExpired);
        connect(&power,&QTimer::timeout,this,&Desktop::resumeDeferred);
        if(!test){
            tick.start(1000);
            if(QSystemTrayIcon::isSystemTrayAvailable()){
                tray.show();qApp->setQuitOnLastWindowClosed(false);
            }
        }
    }
    ~Desktop() override {
        static_cast<Application*>(qApp)->report={};
        poll.stop();tick.stop();retention.stop();power.stop();
        try{if(recorder.active())recorder.stop();moments.stop();}catch(...){}
        jobs.waitForDone();QThreadPool::globalInstance()->waitForDone();
        for(auto child:window.findChildren<QWidget*>())QObject::disconnect(child,nullptr,this,nullptr);
    }
    int run(const QStringList& args){
        if((!args.contains("--tray")&&!args.contains("--minimized"))||!tray.isVisible())mainWindow();
        auto begin=[this]{
            if(testing)return;
            poll.start(profile.interval*1000);
            if(!retention.isActive()){
                power.start(60000);
                QTimer::singleShot(5000,this,&Desktop::resumeDeferred);
                QTimer::singleShot(9000,this,[this]{checkUpdates(false);});
                retention.start(std::chrono::hours(6));
                QTimer::singleShot(15000,this,&Desktop::cleanExpired);
            }
        };
        if(args.contains("setup")||(!profile.state()["setup_wizard_done"].toBool()&&!QFile::exists(profile.dir+"/config.toml"))){
            show(setup(&window,t,profile.dir,[this,begin]{reload();begin();}));
        }else begin();
        if(args.contains("notes"))openNotes();
        if(args.contains("settings"))preferences();
        if(args.contains("timesheet"))openHours();
        return qApp->exec();
    }
    int verify(const QString& output,bool full,bool legacyProfile=false) {
        HomeData data;
        data.total=data.clients=1;data.seconds=2520;
        data.recent.append(QVariantMap{{"title","Planejamento da entrega"},{"client","Aurora"},{"started_at","2026-07-02T15:30:00"},{"duration_s",2520},{"people",2}});
        if(!QFontMetrics(qApp->font()).inFont(QChar('A')))throw std::runtime_error("Fonte ausente no teste da interface");
        render(data);window.show();
        auto grab=[&](QWidget* child,const QString& name){
            if(!child)throw std::runtime_error("Janela ausente");
            child->show();child->clearFocus();qApp->processEvents();
            auto image=child->grab().toImage();
            if(image.isNull()||(!output.isEmpty()&&!image.save(output+"/"+name+".png")))throw std::runtime_error("Erro ao renderizar "+utf8(name));
        };
        if(!output.isEmpty())QDir().mkpath(output);
        grab(&window,"home");
        if(!full)return 0;
        verifyLog(t,profile.zoom,grab);
        verifyDialogs(t,profile.zoom,grab);
        {
            QScopedPointer<QWidget> crash(crashDialog("Falha simulada\n  Detalhe técnico"));
            crash->show();qApp->processEvents();
            if(auto focus=qApp->focusWidget())focus->clearFocus();
            grab(crash.data(),"crash");
        }
        const auto feed=QJsonDocument::fromJson(R"([
            {"tag_name":"v9.0.0"},{"tag_name":"v1.4.28-native.10","prerelease":true},
            {"tag_name":"v1.4.28-native.2"},{"tag_name":"v2.0.0-native.1","draft":true}
        ])").array();
        const auto stableFeed=QJsonDocument::fromJson(R"([
            {"tag_name":"v1.5","assets":[{"name":"ScribaDev-Nativo-1.5.0-arm64.dmg"}]},
            {"tag_name":"tinyasr-api10-r1"},{"tag_name":"v9.0.0","assets":[{"name":"other.exe"}]},
            {"tag_name":"v1.6-native.1","prerelease":true},
            {"tag_name":"v1.6","draft":true,"assets":[{"name":"ScribaDev-Nativo-1.6.0-setup.exe"}]}
        ])").array();
        if (nativeVersion(release).isNull() || latestNativeRelease(feed,true)!="1.4.28-native.10" ||
            latestNativeRelease(stableFeed,false)!="1.5" || nativeVersion("1.5")!=nativeVersion("1.5.0") ||
            nativeVersion("1.5.0-native.10")>=nativeVersion("1.5") || nativeVersion("1.5.1")<=nativeVersion("1.5"))
            throw std::runtime_error("Canal de atualizações nativas inválido");
        verifyPreferences(profile.dir,t,output);Moments::verify(profile.dir);
        call="Teams";sync(true);grab(&window,"recording");call.clear();sync();
        overlay.preview=true;overlay.camera=true;overlay.time="01:15";
        grab(&overlay,"pill-idle");overlay.mode="recording";grab(&overlay,"pill-recording");
        overlay.mode="processing";overlay.status="Transcrevendo…";grab(&overlay,"pill-processing");
        overlay.mode="recording";overlay.status="Finalizando…";grab(&overlay,"pill-status");
        overlay.status.clear();overlay.flash=true;overlay.committed=true;overlay.speakers=4;grab(&overlay,"pill-print");
        overlay.hide();
        auto pages=[&](QWidget* dialog,auto tabs,QString name){
            if(!tabs)throw std::runtime_error("Abas indisponíveis");
            for(int i=0;i<tabs->count();++i) {
                tabs->setCurrentIndex(i);
                grab(dialog,name+"-"+QString::number(i));
                dialog->hide();
            }
        };
        // Compare the previous release's saved model independently of the new
        // first-run default. Both cases use the real, unmodified preferences UI.
        {
            // Use a fresh directory for settings. A named TEMP fixture allows
            // the caller to reproduce the original profile-path placeholder.
            const auto name=output.isEmpty() ? QString{} : qEnvironmentVariable("SCRIBA_VERIFY_PROFILE_NAME");
            auto root=profile.dir;
            if (!name.isEmpty()) {
                if (!QRegularExpression(R"(\Atmp[a-zA-Z0-9_]{8}\z)").match(name).hasMatch() ||
                    !QDir(QDir::tempPath()).mkdir(name))
                    throw std::runtime_error("Nome de perfil de teste inválido ou pasta temporária já existente");
                root=QDir(QDir::tempPath()).filePath(name);
            }
            auto cleanupRoot=qScopeGuard([&]{if (!name.isEmpty()) QDir().rmdir(root);});
            const auto folder=QDir(root).filePath("ScribaDev");
            if (!QDir(root).mkdir("ScribaDev")) throw std::runtime_error("Pasta temporária indisponível");
            auto cleanupFolder=qScopeGuard([&]{QDir().rmdir(folder);});
            QFile config(folder+"/config.toml");
            bool seeded=false;
            auto cleanupConfig=qScopeGuard([&]{if(seeded) config.remove();});
            if (legacyProfile) {
                if (!config.open(QIODevice::NewOnly|QIODevice::WriteOnly))
                    throw std::runtime_error("Não foi possível criar o perfil de teste");
                seeded=true;
                const QByteArray data="[whisper]\nmodel='large-v3-turbo'\n";
                if (config.write(data)!=data.size() || !config.flush())
                    throw std::runtime_error("Não foi possível salvar o perfil de teste");
                config.close();
            }
            QScopedPointer<QWidget> prefs(settings(&window,t,folder,[]{}));
            pages(prefs.data(),prefs->findChild<QTabWidget*>(),"settings");
        }
        QScopedPointer<QWidget> wizard(setup(&window,t,profile.dir,[]{}));
        previewSetup(wizard.data(),8,16,100);
        pages(wizard.data(),wizard->findChild<QStackedWidget*>(),"setup");
        auto sample=profile.dir+"/gravacoes/2026-07-02_15-30_Boleto";
        QDir().mkpath(sample);
        write(profile.dir+"/config.toml","[output]\nrecordings_dir='"+(profile.dir+"/gravacoes").toUtf8()+"'\n");
        write(sample+"/meta.json",R"({"status":"done","title":"Boleto não gera","client":"ACME","duration_seconds":2520,"started_at":"2026-07-02T15:30:00"})");
        write(sample+"/notas.md","---\ntitulo: Boleto não gera\ndata: 2026-07-02T15:30:00\ncliente: ACME\nduracao_minutos: 42\n---\n\n"
            "## Objetivo\nInvestigar o boleto em produção.\n\n## Participantes\n- **Participante 1**: fala do financeiro\n\n"
            "## Transcrição completa\nfala um sobre boleto\nfala dois\n");
        QScopedPointer<QWidget> list(notes(&window,t,profile.dir,sample));grab(list.data(),"notes");
        QScopedPointer<QWidget> todo(actions(&window,t,profile.dir));grab(todo.data(),"pending");
        QScopedPointer<QWidget> hours(verifyLedger(&window,t,profile.dir));pages(hours.data(),hours->findChild<QTabWidget*>(),"hours");
        QDialog chat(&window,Qt::Window);
        auto toggle=new ToggleSwitch(t);
        auto panel=new ui::ChatPanel(&chat,toggle,t);
        new RememberGeometry(&chat,profile.dir,"qt_chat",{240,150,640,620});
        panel->append("user","Qual é o prazo?");
        panel->append("assistant","A entrega está prevista para **março**.");
        grab(&chat,"chat");chat.hide();
        toggle->setChecked(true);toggle->settle();
        panel->append("assistant","### Próximas ações\n\n- Revisar a proposta\n- Confirmar o orçamento");
        grab(&chat,"chat-search");chat.hide();
        panel->reset();qApp->sendPostedEvents();grab(&chat,"chat-clear");chat.hide();
        QDialog summary(&window,Qt::Window);
        new ui::ChatPanel(&summary,nullptr,t);
        new RememberGeometry(&summary,profile.dir,"qt_chat",{240,150,640,620});
        grab(&summary,"chat-summary");
        news();logs();qApp->processEvents();
        return 0;
    }
};

static int out(const QString& message,int code=0) {
    auto bytes=(message+"\n").toUtf8();
    std::fwrite(bytes.data(),1,bytes.size(),code?stderr:stdout);
    return code;
}
#include "live_cli.hpp"
static int dispatch(QStringList args) {
    auto cmd=args.value(0);
    bool test=cmd=="--verify-ui"||cmd=="--smoke-test"||cmd=="--check-runtime"||(cmd=="doctor"&&args.contains("--ui"));
    std::optional<QTemporaryDir> temporary;
    if(test && !temporary.emplace().isValid())return 1;
    Profile p(test?temporary->path():text(cli::pathUtf8(cli::profile())));
    if(test) {
#ifdef Q_OS_WIN
        if(qApp->platformName()=="offscreen"){
            auto dir=qEnvironmentVariable("WINDIR")+"/Fonts/";
            for(auto name:{"segoeui.ttf","segoeuib.ttf","segoeuii.ttf","CascadiaCode.ttf"})QFontDatabase::addApplicationFont(dir+name);
        }
#endif
        qApp->setCursorFlashTime(0);
        if(!args.value(2).isEmpty())p.slug=args[2];
        Desktop app(p,true);
        if(app.verify(cmd=="--verify-ui"?args.value(1):QString(),cmd=="--verify-ui"||cmd=="--check-runtime",
                      cmd=="--verify-ui" && args.contains("--legacy-profile")))return 1;
        if(cmd=="--check-runtime"){
            QTimer::singleShot(120,qApp,&QCoreApplication::quit);
            if(app.run({}))return 1;
        }
        return out("ScribaDev v"+release+" · C++20 · Qt "+qVersion()+" · UI OK");
    }
    if(cmd=="live")return liveCommand(p,args);
    if(cmd=="--help"||cmd=="-h")return out("scribadev [run | setup | wizard | split PASTA TEMPO | purge [--dry-run] | settings | notes | timesheet | devices | detect | doctor [--ui] | record SEGUNDOS | live [--desde 10m] [--pasta PASTA] [--json] | transcribe PASTA | summarize PASTA | process PASTA | search | show PASTA | reindex | autostart | shortcut | components [--model tinyasr [--check | --from PASTA]] | --version]");
    if(cmd=="doctor"){
        if(args.contains("--export"))return out(exportDiagnosticZip(p.dir,p.recordings,args.value(args.indexOf("--export")+1)));
        const bool cloud=p.speech.engine=="cloud";
        const bool tiny=!cloud && p.model=="tinyasr";
        auto path=cloud?QString{}:modelPath(p.dir,p.model,nullptr);
        return out(QString("ScribaDev v%1 · Qt %2 · %3\nPerfil: %4\nModelo: %5\nArquivo: %6\nDispositivo: %7\nDisponíveis: %8")
            .arg(release,qVersion(),QSysInfo::prettyProductName(),p.dir,cloud?p.speech.cloudModel:p.model,
                 cloud?"nuvem":(path.isEmpty()?"indisponível":path),
                 cloud?"nuvem":tiny?"CPU":preferredDevice(p.speech.device),
                 tiny?QString("cpu"):speechBackends().join(", ")));
    }
    if(cmd=="detect"){
        Detector detector;
        QString last;
        do{
            auto active=detector.active(p.dir);
            if(active!=last||args.contains("--once")){
                out(active.isEmpty()?"Nenhuma ligação em andamento":active);
                std::fflush(stdout);
                last=active;
            }
            if(args.contains("--once"))return 0;
            QThread::sleep(p.interval);
        }while(true);
    }
    if(cmd=="devices")return out(devices().join("\n"));
    if(cmd=="record"){
        auto seconds=args.value(1).toInt();
        if(seconds<1||seconds>86400)return out("Informe a duração em segundos.",2);
        auto folder=p.newFolder();Recorder rec;
        rec.start(folder,p.mic,p.loopback);QThread::sleep(seconds);rec.stop();
        return out(folder);
    }
    if(auto result=maintenanceCli(p.dir,args,[&](const QString& f){process(p,f,p.model,false,p.summarize,true);}))return *result;
    if(auto result=recordsCli(p.dir,args))return *result;
    if(cmd=="transcribe"||cmd=="summarize"||cmd=="process"){
        auto arg=args.value(1);
        if(arg.isEmpty() || !QDir(arg).exists())return out("Informe uma pasta de reunião válida.",2);
        auto folder=QDir::fromNativeSeparators(QDir(arg).absolutePath());
        for(;;){
            auto meta=QJsonDocument::fromJson(read(folder+"/meta.json")).object();
            if(meta["status"]!="recording")break;
            if(!args.contains("--when-ready"))return out("A gravação ainda está em andamento.",2);
            QThread::sleep(1);
        }
        if(args.contains("--cpu"))p.speech.device="cpu";
        if(args.contains("--speakers")){
            bool valid=false;
            p.speakers=args.value(args.indexOf("--speakers")+1).toInt(&valid);
            if(!valid||p.speakers<1||p.speakers>999)return out("Informe de 1 a 999 vozes remotas.",2);
        }
        auto model=args.contains("--model")?args.value(args.indexOf("--model")+1):p.model;
        if(model.isEmpty()||model.startsWith("--"))return out("Informe o modelo após --model.",2);
        return out(process(p,folder,model,cmd!="summarize",cmd=="summarize"||(cmd=="process"&&p.summarize),cmd!="transcribe"));
    }
    if(auto result=preferencesCli(p.dir,args))return *result;
    if(!QStringList{"","run","setup","--tray","--minimized","settings","notes","timesheet"}.contains(cmd))
        return out("Comando ou argumentos inválidos. Consulte scribadev --help.",2);
    QLockFile lock(p.dir+"/desktop.lock");
    if(!lock.tryLock())return out("O ScribaDev já está aberto.",1);
    Desktop app(p,false);return app.run(args);
}
}
#ifdef _WIN32
extern "C" __declspec(dllexport) int scriba_start(const wchar_t*,int argc,wchar_t** argv) {
    QStringList command;
    for(int i=1;i<argc;++i) command.append(QString::fromWCharArray(argv[i]));
    auto exe=QString::fromWCharArray(argv[0]).toLocal8Bit();
    char* args[]={exe.data(),nullptr};
#else
extern "C" int scriba_start(const char*,int argc,char** args) {
    QStringList command;
    for(int i=1;i<argc;++i) command.append(QString::fromUtf8(args[i]));
#endif
    try {
        int qtArgc=1;
        if(command.value(0).startsWith("--verify-ui") || command.value(0)=="--check-runtime" ||
            command.value(0)=="--smoke-test" || (command.value(0)=="doctor" && command.contains("--ui")))
            qputenv("QT_QPA_PLATFORM","offscreen");
        scriba::pure::Application application(qtArgc,args);
        QCoreApplication::setApplicationName("ScribaDev");
        QCoreApplication::setApplicationVersion(scriba::pure::release);
        return scriba::pure::dispatch(command);
    } catch(const std::exception& e){return scriba::pure::out(QString::fromUtf8(e.what()),1);}
}
