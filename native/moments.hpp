#pragma once

#include "vendor/toml.hpp"
#include <QtCore/QAbstractNativeEventFilter>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtCore/QTemporaryDir>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QPixmap>
#include <QtGui/QScreen>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <ApplicationServices/ApplicationServices.h>
#include <Carbon/Carbon.h>
#endif

namespace scriba::pure {

// Owned by the recorder's GUI thread. Only an explicit camera action or the
// configured OS hotkey takes a screenshot. No periodic capture or clipboard use.
class Moments final : private QAbstractNativeEventFilter {
    struct Pending {
        QJsonObject item;
        std::future<bool> done;
    };
    struct Shot {
        QString file;
        double offset;
        QString stamp() const {
            auto seconds=qint64(offset);
            return QString("%1:%2:%3").arg(seconds/3600,2,10,QChar('0'))
                .arg(seconds/60%60,2,10,QChar('0')).arg(seconds%60,2,10,QChar('0'));
        }
        QString heading() const {return "- ["+stamp()+"] "+file;}
        QString marker() const {return "**["+stamp()+"] 📸 Print (momento-chave):** "+file;}
    };
    QString folder;
    QElapsedTimer timer;
    std::vector<Pending> pending;
    QJsonArray saved;
    int hotkey=0;
    static QJsonDocument document(const QString& path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return {};
        return QJsonDocument::fromJson(file.readAll());
    }
    static bool validDir(const QString& path) {
        QFileInfo info(path);
        return info.isDir() && !info.isSymLink() && !info.isJunction();
    }
    static std::vector<Shot> shots(const QString& dir) {
        std::vector<Shot> result;
        if (!validDir(dir+"/prints")) return result;
        // Only files actually produced by the recorder may be embedded/copied.
        static const QRegularExpression filename(
            "^prints/(print-[0-9]{2}h[0-9]{2}m[0-9]{2}s(?:_[0-9]+)?\\.(?:png|jpe?g|heic|tiff?|gif|bmp))$",
            QRegularExpression::CaseInsensitiveOption);
        auto list=document(dir+"/meta.json").object()["screenshots"].toArray();
        for (const auto& entry:list) {
            auto item=entry.toObject();
            double off=item["offset_seconds"].toDouble(-1);
            if (!std::isfinite(off) || off<0 || off>1.e10) continue;
            auto file=item["file"].toString();
            auto match=filename.match(file);
            if (!match.hasMatch()) continue;
            QFileInfo info(dir+"/"+file);
            if (info.isSymLink() || !info.isFile()) continue;
            result.push_back({match.captured(1),off});
        }
        std::stable_sort(result.begin(),result.end(),[](const auto& a,const auto& b){return a.offset<b.offset;});
        return result;
    }
    void message(const QString& text) const {
        if (notify) notify(text);
        else qWarning("%s",qPrintable(text));
    }
    static QScreen* activeScreen(bool skipOwn) {
#ifdef _WIN32
        auto window=GetForegroundWindow();
        DWORD pid=0;
        if (window) GetWindowThreadProcessId(window,&pid);
        if (skipOwn && pid==GetCurrentProcessId()) {
            for (auto h=GetTopWindow(nullptr);h;h=GetWindow(h,GW_HWNDNEXT)) {
                RECT rect{};
                if (!IsWindowVisible(h) || IsIconic(h) || !GetWindowRect(h,&rect) ||
                    rect.right-rect.left<100 || rect.bottom-rect.top<100) continue;
                GetWindowThreadProcessId(h,&pid);
                if (pid!=GetCurrentProcessId()) {window=h;break;}
            }
        }
        MONITORINFOEXW info{};
        info.cbSize=sizeof(info);
        auto monitor=MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
        if (monitor && GetMonitorInfoW(monitor,reinterpret_cast<MONITORINFO*>(&info))) {
            auto name=QString::fromWCharArray(info.szDevice);
            for (auto screen:QGuiApplication::screens())
                if (screen->name().compare(name,Qt::CaseInsensitive)==0) return screen;
        }
#elif defined(__APPLE__)
        auto windows=CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly |
            kCGWindowListExcludeDesktopElements,kCGNullWindowID);
        if (windows) {
            QScreen* result=nullptr;
            for (CFIndex i=0;i<CFArrayGetCount(windows) && !result;++i) {
                auto window=static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(windows,i));
                auto number=[&](CFStringRef key) {
                    int value=0;
                    auto raw=static_cast<CFNumberRef>(CFDictionaryGetValue(window,key));
                    if (raw) CFNumberGetValue(raw,kCFNumberIntType,&value);
                    return value;
                };
                if (number(kCGWindowLayer)!=0 ||
                    (skipOwn && number(kCGWindowOwnerPID)==QCoreApplication::applicationPid())) continue;
                CGRect bounds{};
                auto raw=static_cast<CFDictionaryRef>(CFDictionaryGetValue(window,kCGWindowBounds));
                if (!raw || !CGRectMakeWithDictionaryRepresentation(raw,&bounds) ||
                    bounds.size.width<100 || bounds.size.height<100) continue;
                QRect rect(int(bounds.origin.x),int(bounds.origin.y),int(bounds.size.width),int(bounds.size.height));
                qint64 best=0;
                for (auto screen:QGuiApplication::screens()) {
                    auto part=screen->geometry().intersected(rect);
                    auto area=qint64(part.width())*part.height();
                    if (area>best) {result=screen;best=area;}
                }
            }
            CFRelease(windows);
            if (result) return result;
        }
#endif
        return QGuiApplication::primaryScreen();
    }
    void collect(bool wait) {
        using namespace std::chrono_literals;
        for (auto it=pending.begin();it!=pending.end();) {
            if (!wait && it->done.wait_for(0s)!=std::future_status::ready) {++it;continue;}
            bool ok=false;
            try {ok=it->done.get();} catch (...) {}
            if (ok) saved.append(it->item);
            else message("Print não salvo. Falha ao gravar o arquivo na pasta da reunião.");
            it=pending.erase(it);
        }
    }
    void take(bool keyboard) {
        if (!enabled()) return;
#ifdef __APPLE__
        // Never request permissions implicitly. Respect existing TCC consent.
        if (!CGPreflightScreenCaptureAccess()) {
            message("Print não salvo. Verifique a permissão de Gravação de Tela e Áudio do Sistema.");
            return;
        }
#endif
        collect(false);
        if (pending.size()>=3) {
            message("Print não salvo. Aguarde a gravação dos prints anteriores.");
            return;
        }
        auto now=QDateTime::currentDateTime();
        auto offset=std::round(timer.elapsed()/100.)/10.;
        auto screen=activeScreen(!keyboard);
        if (!screen || !enabled()) return;
        QImage image=screen->grabWindow(0).toImage();
        if (image.isNull()) {message("Print não salvo. Não consegui capturar a tela.");return;}
        auto dir=folder+"/prints";
        if (!QDir(folder).mkpath("prints") || !validDir(dir)) {
            message("Print não salvo. A pasta de prints está indisponível.");
            return;
        }
        auto stem="prints/print-"+now.toString("HH'h'mm'm'ss's'");
        auto name=stem+".png";
        auto busy=[&](const QString& file){
            QFileInfo target(folder+"/"+file);
            return target.exists() || target.isSymLink() ||
                std::any_of(pending.begin(),pending.end(),[&](const Pending& job){return job.item["file"]==file;});
        };
        for (int i=2;busy(name);++i) name=stem+"_"+QString::number(i)+".png";
        QJsonObject item{{"at",now.toString("yyyy-MM-dd'T'HH:mm:ss")},{"file",name},
            {"offset_seconds",offset},{"source",keyboard?"tecla":"pilula"}};
        try {
            pending.push_back({item,std::async(std::launch::async,[path=folder+"/"+name,image=std::move(image)]{
                QSaveFile output(path);
                return output.open(QIODevice::WriteOnly) && image.save(&output,"PNG") && output.commit();
            })});
        } catch (const std::exception&) {message("Não foi possível iniciar a gravação do print.");}
    }

#ifdef __APPLE__
    EventHotKeyRef binding=nullptr;
    EventHandlerRef handler=nullptr;
    static constexpr UInt32 signature=0x53435242; // SCRB
    static OSStatus onKey(EventHandlerCallRef,EventRef event,void* context) {
        EventHotKeyID key{};
        auto self=static_cast<Moments*>(context);
        if (GetEventParameter(event,kEventParamDirectObject,typeEventHotKeyID,nullptr,
                              sizeof(key),nullptr,&key)!=noErr || key.signature!=signature ||
            key.id!=UInt32(self->hotkey) || !self->hotkey) return eventNotHandledErr;
        self->take(true);
        return noErr;
    }
#endif
    bool nativeEventFilter(const QByteArray&,void* data,qintptr* result) override {
#ifdef _WIN32
        auto event=static_cast<MSG*>(data);
        if (hotkey && event && event->message==WM_HOTKEY && event->wParam==WPARAM(hotkey)) {
            take(true);
            if (result) *result=0;
            return true;
        }
#endif
        return false;
    }
    bool registerShortcut(QString spec) {
        auto parts=spec.toLower().remove(' ').split('+',Qt::SkipEmptyParts);
        if (parts.isEmpty()) return false;
        auto key=parts.takeLast();
        if ((key.size()==1 || key=="space") && !parts.contains("ctrl") && !parts.contains("alt") &&
            !parts.contains("win") && !parts.contains("cmd")) return false;
        static int counter=0;
        const int id=0x5870+(++counter%4096);
        static const QRegularExpression function("^f([1-9]|1[0-9]|2[0-4])$");
        auto f=function.match(key).captured(1).toInt();
#ifdef _WIN32
        static const QMap<QString,UINT> keys={{"printscreen",VK_SNAPSHOT},{"scrolllock",VK_SCROLL},
            {"pause",VK_PAUSE},{"insert",VK_INSERT},{"delete",VK_DELETE},{"home",VK_HOME},{"end",VK_END},
            {"pageup",VK_PRIOR},{"pagedown",VK_NEXT},{"space",VK_SPACE}};
        UINT code=keys.value(key),mods=MOD_NOREPEAT;
        if (f) code=VK_F1+f-1;
        if (key.size()==1 && key[0].isLetterOrNumber() && key[0].unicode()<128)
            code=key.at(0).toUpper().unicode();
        if (!code) return false;
        for (const auto& part:parts) {
            if (part=="ctrl") mods|=MOD_CONTROL;
            else if (part=="alt") mods|=MOD_ALT;
            else if (part=="shift") mods|=MOD_SHIFT;
            else if (part=="win" || part=="meta") mods|=MOD_WIN;
            else return false;
        }
        if (!RegisterHotKey(nullptr,id,mods,code)) return false;
        QCoreApplication::instance()->installNativeEventFilter(this);
#elif defined(__APPLE__)
        static const QMap<QString,int> keys={{"printscreen",0x69},{"scrolllock",0x6b},{"pause",0x71},
            {"insert",0x72},{"delete",0x75},{"home",0x73},{"end",0x77},{"pageup",0x74},{"pagedown",0x79},{"space",0x31}};
        static constexpr int fn[]={0x7a,0x78,0x63,0x76,0x60,0x61,0x62,0x64,0x65,0x6d,
            0x67,0x6f,0x69,0x6b,0x71,0x6a,0x40,0x4f,0x50};
        static constexpr int alnum[]={0,11,8,2,14,3,5,4,34,38,40,37,46,45,31,35,12,15,1,17,32,
            9,13,7,16,6,29,18,19,20,21,23,22,26,28,25};
        auto code=keys.value(key,-1);
        if (f && f<=19) code=fn[f-1];
        int index=int(QStringLiteral("abcdefghijklmnopqrstuvwxyz0123456789").indexOf(key));
        if (key.size()==1 && index>=0) code=alnum[index];
        if (code<0) return false;
        UInt32 mods=0;
        for (const auto& part:parts) {
            if (part=="ctrl") mods|=controlKey;
            else if (part=="alt") mods|=optionKey;
            else if (part=="shift") mods|=shiftKey;
            else if (part=="cmd") mods|=cmdKey;
            else return false;
        }
        EventTypeSpec event{kEventClassKeyboard,kEventHotKeyPressed};
        if (InstallApplicationEventHandler(&onKey,1,&event,this,&handler)!=noErr) return false;
        if (RegisterEventHotKey(UInt32(code),mods,{signature,UInt32(id)},
                               GetApplicationEventTarget(),0,&binding)!=noErr) {
            RemoveEventHandler(handler);
            handler=nullptr;
            return false;
        }
#else
        return false;
#endif
        hotkey=id;
        return true;
    }
public:
    Moments()=default;
    Moments(const Moments&)=delete;
    Moments& operator=(const Moments&)=delete;
    ~Moments() override {notify={};stop();}
    std::function<bool()> recording;
    std::function<void(const QString&)> notify;

    bool enabled() const {
        if (folder.isEmpty() || !timer.isValid()) return false;
        if (recording) return recording();
        return document(folder+"/meta.json").object()["status"]=="recording";
    }
    void capture() {take(false);}
    void start(const QString& profile,const QString& dir) {
        stop();
        if (dir.isEmpty() || !validDir(dir)) return;
        if (document(dir+"/meta.json").object()["status"]!="recording") return;
        folder=dir;
        timer.start();
        QString spec="printscreen";
        QFile file(profile+"/config.toml");
        if (file.exists()) {
            if (!file.open(QIODevice::ReadOnly)) return;
            try {
                auto cfg=toml::parse(file.readAll().toStdString());
                auto value=cfg["ui"]["print_key"];
                if (value) spec=QString::fromStdString(value.value_or(std::string{})).trimmed();
            } catch (const std::exception&) {return;}
        }
        if (!spec.isEmpty() && !registerShortcut(spec))
            message("A tecla de print não está disponível. Use a câmera da pílula ou escolha outra tecla em Configurações.");
    }
    void stop() {
        timer.invalidate();
#ifdef _WIN32
        if (hotkey) {
            UnregisterHotKey(nullptr,hotkey);
            if (QCoreApplication::instance()) QCoreApplication::instance()->removeNativeEventFilter(this);
        }
#elif defined(__APPLE__)
        if (binding) UnregisterEventHotKey(binding);
        if (handler) RemoveEventHandler(handler);
        binding=nullptr;
        handler=nullptr;
#endif
        hotkey=0;
        collect(true);
        if (!saved.isEmpty() && !folder.isEmpty()) {
            auto path=folder+"/meta.json";
            auto data=document(path);
            auto meta=data.object();
            auto shots=meta["screenshots"].toArray();
            for (const auto& item:saved) shots.append(item);
            meta["screenshots"]=shots;
            auto bytes=QJsonDocument(meta).toJson();
            QSaveFile file(path);
            if (!data.isObject() || !file.open(QIODevice::WriteOnly) ||
                file.write(bytes)!=bytes.size() || !file.commit())
                message("Os prints foram salvos, mas não foi possível atualizar o meta.json da reunião.");
        }
        saved={};
        folder.clear();
    }

    // Markers are only part of the rendered note. The speech index and
    // transcript.json stay unmodified. Reprocessing must not double markers.
    static QByteArray interleave(const QString& dir,const QByteArray& raw) {
        auto list=shots(dir);
        if (list.empty() || raw.isEmpty()) return raw;
        const QString title="## Transcrição completa";
        auto text=QString::fromUtf8(raw);
        auto start=text.lastIndexOf(title);
        if (start<0) return raw;
        start+=title.size();
        auto lines=text.mid(start).trimmed().split("\n\n",Qt::SkipEmptyParts);
        QSet<QString> markers;
        for (auto& shot:list) markers.insert(shot.marker());
        lines.removeIf([&](const QString& item){return markers.contains(item.trimmed());});
        auto turns=document(dir+"/transcript.json").array();
        auto next=list.begin();
        QStringList merged;
        static const QRegularExpression turn("^\\*\\*\\[(\\d+):(\\d{2}):(\\d{2})\\]");
        for (int i=0;i<lines.size();++i) {
            auto match=turn.match(lines[i]);
            if (match.hasMatch()) {
                double seconds=match.captured(1).toDouble()*3600+match.captured(2).toInt()*60+match.captured(3).toInt();
                if (turns.size()==lines.size()) seconds=turns.at(i).toObject()["start"].toDouble(seconds);
                while (next!=list.end() && next->offset<seconds) merged.append((next++)->marker());
            }
            merged.append(lines[i]);
        }
        while (next!=list.end()) merged.append((next++)->marker());
        return (text.left(start)+"\n\n"+merged.join("\n\n")+"\n").toUtf8();
    }

    static QString prompt(const QString& dir) {
        auto list=shots(dir);
        if (list.empty()) return {};
        QString result="\n\n=== PRINTS DA TELA (MOMENTOS-CHAVE MARCADOS PELO USUÁRIO) ===\n"
            "Cada 📸 Print (momento-chave) na transcrição marca um ponto importante escolhido pelo usuário. "
            "Além das seções pedidas acima, inclua a seção `## Momentos-chave` logo depois da PRIMEIRA seção, "
            "com um item por print, na ordem, exatamente neste formato:\n"
            "`- [HH:MM:SS] nome-do-arquivo.png - <o que estava sendo discutido ou mostrado naquele momento e por que importa>`\n"
            "Use a conversa em volta do horário do print para dizer o assunto. Não invente o conteúdo da imagem: você não a vê. "
            "Dê destaque a esses assuntos nas demais seções, citando o horário do print quando o ponto vier dele.\n"
            "Prints desta reunião:";
        for (auto& shot:list) result+="\n"+shot.heading();
        return result;
    }

    static QString attach(const QString& dir,const QString& summary) {
        auto list=shots(dir);
        if (list.empty()) return summary;
        auto lines=summary.trimmed().split('\n');
        const QString title="## Momentos-chave";
        static const QRegularExpression heading("^#{1,2}\\s+\\S");
        static const QRegularExpression name("^##\\s+Momentos-chave$",QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression bullet("^[-*]\\s");
        int first=-1,begin=-1,end=int(lines.size());
        for (int i=0;i<lines.size();++i) {
            auto line=lines[i].trimmed();
            if (line.startsWith("## ") && first<0) first=i;
            if (name.match(line).hasMatch()) {begin=i;break;}
        }
        if (begin<0) {
            begin=end;
            if (first>=0)
                for (int i=first+1;i<lines.size();++i)
                    if (heading.match(lines[i]).hasMatch()) {begin=end=i;break;}
        } else {
            for (int i=begin+1;i<lines.size();++i)
                if (heading.match(lines[i]).hasMatch()) {end=i;break;}
        }
        QStringList blocks;
        for (int i=begin+1;i<end;++i) {
            auto line=lines[i].trimmed();
            if (line.isEmpty() || line.startsWith("[![Print") || line.startsWith("![Print")) continue;
            if (blocks.isEmpty() || bullet.match(line).hasMatch()) blocks.append(line);
            else blocks.last()+="\n  "+line;
        }
        QStringList entries;
        for (auto& shot:list) {
            auto it=std::find_if(blocks.begin(),blocks.end(),[&](const QString& block){return block.contains(shot.file);});
            if (it!=blocks.end()) {
                entries.append(*it);
                blocks.erase(it);
            } else entries.append(shot.heading()+" - momento marcado pelo usuário (a IA não descreveu este print)");
            auto path="prints/"+shot.file;
            entries.append("  [![Print "+shot.stamp()+"]("+path+")]("+path+")");
        }
        QStringList sections;
        if (begin>0) sections.append(lines.mid(0,begin).join('\n').trimmed());
        sections.append(title);
        if (!blocks.isEmpty()) sections.append(blocks.join('\n'));
        sections.append(entries.join('\n'));
        if (end<lines.size()) sections.append(lines.mid(end).join('\n').trimmed());
        return sections.join("\n\n")+"\n";
    }

    static QByteArray exportNote(const QString& dir,const QString& destination,const QByteArray& note) {
        auto list=shots(dir);
        if (list.empty()) return note;
        QFileInfo path(destination);
        auto stem=path.completeBaseName();
        if (stem.endsWith("_reuniao")) stem.chop(8);
        auto prefix=stem+"_prints";
        auto output=path.dir().filePath(prefix);
        if (!path.dir().mkpath(prefix) || !validDir(output))
            throw std::runtime_error("Não foi possível preparar a pasta dos prints da nota.");
        auto result=note;
        for (auto& shot:list) {
            QFile source(dir+"/prints/"+shot.file);
            QSaveFile target(output+"/"+shot.file);
            if (QFileInfo(target.fileName()).isSymLink() || !source.open(QIODevice::ReadOnly) ||
                !target.open(QIODevice::WriteOnly))
                throw std::runtime_error("Não foi possível abrir o print para exportação.");
            while (!source.atEnd()) {
                auto chunk=source.read(1024*1024);
                if (chunk.isEmpty() || target.write(chunk)!=chunk.size())
                    throw std::runtime_error("Falha ao copiar o print da reunião.");
            }
            target.setFileTime(source.fileTime(QFileDevice::FileModificationTime),QFileDevice::FileModificationTime);
            if (!target.commit()) throw std::runtime_error("Falha ao exportar o print da reunião.");
            result.replace("](prints/"+shot.file.toUtf8()+")","]("+prefix.toUtf8()+"/"+shot.file.toUtf8()+")");
        }
        return result;
    }

    // File/markdown tests only. This does not register a key or query a screen.
    static void verify(const QString& profile) {
        QTemporaryDir temp(QDir(profile).filePath("moments-XXXXXX"));
        if (!temp.isValid() || !QDir(temp.path()).mkpath("prints"))
            throw std::runtime_error("Falha ao preparar teste dos momentos-chave.");
        auto put=[&](const QString& name,const QByteArray& data) {
            QFile file(temp.filePath(name));
            if (!file.open(QIODevice::WriteOnly) || file.write(data)!=data.size())
                throw std::runtime_error("Falha ao preparar arquivos de teste dos momentos-chave.");
        };
        put("meta.json",R"({"screenshots":[
            {"file":"prints/print-13h00m02s_2.png","offset_seconds":2.5},
            {"file":"prints/../secreto.png","offset_seconds":0.1},
            {"file":"prints/print-13h00m02s.png","offset_seconds":2.1}]})");
        put("transcript.json",R"([{"start":1.8},{"start":2.3}])");
        put("prints/print-13h00m02s.png","a");
        put("prints/print-13h00m02s_2.png","b");
        put("secreto.png","não exportar");
        auto note=interleave(temp.path(),"## Transcrição completa\n\n**[00:00:01] Eu:** A\n\n**[00:00:02] Eu:** B\n");
        auto first=note.indexOf("print-13h00m02s.png"),next=note.indexOf("print-13h00m02s_2.png");
        auto middle=note.indexOf("Eu:** B");
        if (first<0 || first>=middle || next<=middle || note.contains("secreto") ||
            interleave(temp.path(),note)!=note || prompt(temp.path()).contains("secreto"))
            throw std::runtime_error("Falha ao ordenar e intercalar os momentos-chave.");
        auto summary=attach(temp.path(),"## Objetivo\n\nAlinhar\n\n## Ações\n\nRevisar");
        if (summary.count("[![Print ")!=2 || attach(temp.path(),summary)!=summary)
            throw std::runtime_error("Falha ao montar a seção de momentos-chave.");
        auto copy=exportNote(temp.path(),temp.filePath("Teste_reuniao.md"),summary.toUtf8());
        if (!copy.contains("](Teste_prints/print-13h00m02s.png)") ||
            !QFileInfo::exists(temp.filePath("Teste_prints/print-13h00m02s_2.png")) ||
            QFileInfo::exists(temp.filePath("Teste_prints/secreto.png")))
            throw std::runtime_error("Falha ao exportar os momentos-chave.");
    }
};
}
