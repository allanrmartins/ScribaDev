#pragma once
#include "preferences_model.hpp"
// Implementation included only from preferences.cpp.
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <iostream>
#include "tiny_plugin.hpp"
#ifdef _WIN32
#include <shlobj.h>
#include <shobjidl.h>
#endif

namespace scriba::pure {
namespace {
#ifdef _WIN32
QString linkLocation(REFKNOWNFOLDERID folder) {
    PWSTR path=nullptr;
    if (FAILED(SHGetKnownFolderPath(folder,KF_FLAG_CREATE,nullptr,&path)))
        throw std::runtime_error("Pasta de atalhos indisponível.");
    auto result=QString::fromWCharArray(path)+"/ScribaDev Nativo.lnk";
    CoTaskMemFree(path);
    return result;
}
void createLink(const QString& path,bool startHidden) {
    auto target=QCoreApplication::applicationDirPath()+"/ScribaDevApp.exe";
    if (!QFileInfo(target).isFile()) throw std::runtime_error("ScribaDevApp.exe não encontrado.");
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> persist;
    auto check=[](HRESULT result){
        if (FAILED(result)) throw std::runtime_error("Não foi possível gravar o atalho.");
    };
    check(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link)));
    check(link->SetPath(QDir::toNativeSeparators(target).toStdWString().c_str()));
    check(link->SetWorkingDirectory(QFileInfo(target).absolutePath().toStdWString().c_str()));
    check(link->SetArguments(startHidden ? L"--minimized" : L""));
    Microsoft::WRL::ComPtr<IPropertyStore> properties;
    if (SUCCEEDED(link.As(&properties))) {
        constexpr PROPERTYKEY appid={{0x9f4c2855,0x9f79,0x4b39,{0xa8,0xd0,0xe1,0xd4,0x2d,0xe1,0xd5,0xf3}},5};
        PROPVARIANT value{};
        wchar_t name[]=L"ScribaDev.Native";
        value.vt=VT_LPWSTR;
        value.pwszVal=name;
        check(properties->SetValue(appid,value));
        check(properties->Commit());
    }
    check(link.As(&persist));
    check(persist->Save(QDir::toNativeSeparators(path).toStdWString().c_str(),TRUE));
    std::cout<<path.toStdString()<<"\n";
}
#endif
int configureStartup(bool enable) {
#ifdef _WIN32
    auto path=linkLocation(FOLDERID_Startup);
    if (enable) createLink(path,true);
#elif defined(__APPLE__)
    QDir dir(QDir::homePath()+"/Library/LaunchAgents");
    QString path=dir.filePath("dev.scribadev.native.plist");
    if (enable) {
        if (!dir.mkpath(".")) return 1;
        auto bundle=QDir(QCoreApplication::applicationDirPath()+"/../..").canonicalPath();
        if (!bundle.endsWith(".app")) throw std::runtime_error("Pacote .app não encontrado.");
        QString plist="<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<plist version=\"1.0\"><dict><key>Label</key><string>dev.scribadev.native</string>"
            "<key>ProgramArguments</key><array><string>/usr/bin/open</string><string>-a</string><string>"+
            bundle.toHtmlEscaped()+"</string><string>--args</string><string>--minimized</string></array>"
            "<key>RunAtLoad</key><true/></dict></plist>\n";
        writeFile(path,plist.toUtf8());
    }
#else
    QString path;
    return 1;
#endif
    if (!enable && QFileInfo::exists(path) && !QFile::remove(path)) return 1;
    std::cout<<(enable ? "autostart ligado" : "autostart desligado")<<"\n";
    return 0;
}
int componentModel(const QString& profile, const QString& model) {
    if (!QRegularExpression("^[A-Za-z0-9_.-]+$").match(model).hasMatch()) return 2;
    auto current=modelPath(profile,model,nullptr);
    if (!current.isEmpty()) {std::cout<<current.toStdString()<<"\n";return 0;}
    if (!QDir(profile).mkpath("models")) return 1;
    QString name="ggml-"+model+".bin";
    QSaveFile output(profile+"/models/"+name);
    if (!output.open(QIODevice::WriteOnly)) throw std::runtime_error(output.errorString().toStdString());
    QNetworkAccessManager net;
    QNetworkRequest request(QUrl("https://huggingface.co/ggerganov/whisper.cpp/resolve/main/"+name));
    request.setTransferTimeout(90000);
    auto reply=net.get(request);
    reply->setReadBufferSize(4*1024*1024);
    QEventLoop loop;
    int last=-1;
    bool header=false;
    detail::ModelIntegrity integrity(model);
    QObject::connect(reply,&QNetworkReply::downloadProgress,&loop,[&](qint64 n,qint64 total){
        if (total<=0) return;
        int percent=int(n*10/total)*10;
        if (percent>last) {last=percent;std::cout<<"  "<<percent<<"%"<<std::endl;}
    });
    QObject::connect(reply,&QNetworkReply::readyRead,&loop,[&]{
        if (!header && reply->bytesAvailable()<4) return;
        if (!header && reply->peek(4)!="lmgg") {reply->abort();return;}
        header=true;
        auto bytes=reply->readAll();
        integrity.append(bytes);
        if (output.write(bytes)!=bytes.size()) reply->abort();
    });
    QObject::connect(reply,&QNetworkReply::finished,&loop,&QEventLoop::quit);
    loop.exec();
    if (!header || reply->error()) {
        std::cerr<<"falhou: "<<reply->errorString().toStdString()<<"\n";
        return 1;
    }
    if (!integrity.valid()) {
        std::cerr<<"Falha na validação SHA-256 do modelo Whisper. Download descartado.\n";
        return 1;
    }
    if (!output.commit()) throw std::runtime_error(output.errorString().toStdString());
    return 0;
}
}
bool startup(std::optional<bool> change) {
    try {
        if (change) configureStartup(*change);
#ifdef _WIN32
        return QFileInfo::exists(linkLocation(FOLDERID_Startup));
#elif defined(__APPLE__)
        return QFileInfo::exists(QDir::homePath()+"/Library/LaunchAgents/dev.scribadev.native.plist");
#else
        return false;
#endif
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<"\n";
        return false;
    }
}
std::optional<int> preferencesCli(const QString& profile,const QStringList& args) {
    try {
        if (args.value(0)=="wizard") {
            if (args.size()!=1) return 2;
            auto state=json(profile+"/state.json");
#ifdef __APPLE__
            constexpr double scale=96./72.;
#else
            constexpr double scale=1.;
#endif
            auto tokens=applyTheme(state["ui_theme"].toString(),state["ui_zoom"].toDouble(scale));
            Preferences preferences(nullptr,tokens,profile,{},false);
            auto dialog=preferences.profileAssistant();
            QEventLoop loop;
            QObject::connect(dialog,&QObject::destroyed,&loop,&QEventLoop::quit);
            loop.exec();
            std::cout<<"assistente encerrado — o prompt aplicado (se houver) vale na próxima ata.\n";
            return 0;
        }
        if (args.value(0)=="autostart") {
            if (args.size()!=2 || (args[1]!="on" && args[1]!="off")) return 2;
            return configureStartup(args[1]=="on");
        }
        if (args.value(0)=="shortcut") {
#ifdef _WIN32
            if (args.size()>2 || (args.size()==2 && args[1]!="--desktop-only" && args[1]!="--start-menu-only")) return 2;
            if (!args.contains("--start-menu-only")) createLink(linkLocation(FOLDERID_Desktop),false);
            if (!args.contains("--desktop-only")) createLink(linkLocation(FOLDERID_Programs),false);
            return 0;
#else
            std::cerr<<"Atalhos .lnk são específicos do Windows.\n";
            return 1;
#endif
        }
        if (args.value(0)=="components") {
            QString model, offlinePackage;
            bool voices=false,cuda=false;
            for (int i=1;i<args.size();++i) {
                if (args[i]=="--model" && i+1<args.size()) model=args[++i];
                else if (args[i].startsWith("--model=")) model=args[i].mid(8);
                else if (args[i]=="--from" && i+1<args.size()) {
                    offlinePackage=args[++i];
                    if (offlinePackage.isEmpty() || !QDir(offlinePackage).exists()) return 2;
                }
                else if (args[i]=="--cuda") cuda=true;
                else if (args[i]=="--voices") voices=true;
                else if (args[i]!="--check") return 2;
            }
            if (!offlinePackage.isEmpty() && (model!="tinyasr" || args.contains("--check"))) return 2;
            if (args.contains("--check") && model!="tinyasr") voices=true;
            bool cudaAvailable=cuda && speechBackends().contains("cuda");
            if (cudaAvailable) std::cout<<"CUDA disponível no motor de transcrição.\n";
            else if (cuda) std::cerr<<"CUDA indisponível neste computador ou nesta compilação.\n";
            const auto voiceError=voices ? voiceAvailabilityError() : QString{};
            if (voices) {
                if (voiceError.isEmpty())
                    std::cout<<"Separação de vozes: OK · "<<voiceEngine.toStdString()<<" (modelos locais)\n";
                else std::cerr<<"Separação de vozes: "<<voiceError.toStdString()<<"\n";
            }
            if (!model.isEmpty()) {
                if (args.contains("--check")) {
                    auto path=model=="tinyasr" ? tiny::installed(profile,true) : modelPath(profile,model,nullptr);
                    if (path.isEmpty()) {std::cerr<<"Modelo ausente: "<<model.toStdString()<<"\n";return 1;}
                    std::cout<<path.toStdString()<<"\n";
                } else if (model=="tinyasr") {
                    auto path=installTinyPlugin(profile,nullptr,offlinePackage);
                    if (path.isEmpty()) return 1;
                    std::cout<<path.toStdString()<<std::endl;
                } else if (int result=componentModel(profile,model)) return result;
            }
            if (!voiceError.isEmpty() || (cuda && !cudaAvailable)) return 1;
            if (voices || !model.isEmpty() || cudaAvailable) return 0;
            std::cerr<<"nada a fazer - passe --model NOME, --voices, --cuda ou --check\n";
            return 2;
        }
    } catch(const std::exception& error) {
        std::cerr<<error.what()<<"\n";
        return 1;
    }
    return {};
}
}
