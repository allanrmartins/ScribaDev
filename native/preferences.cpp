#include "preferences.hpp"
#include "desktop_state.hpp"
#include "preferences_fields.hpp"
#include "preferences_model.hpp"
#include "preferences_preview.hpp"
#include "pure_theme.hpp"
#include "qt_pages.hpp"
#include "qt_dialogs.hpp"
#include "preferences_prompts.hpp"
#include "preferences_ai.hpp"
#include "records.hpp"
#ifdef SCRIBA_DIARIZATION
#include "diarization.hpp"
#endif
#include "vendor/toml.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPromise>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QScreen>
#include <QStandardPaths>
#include <QStandardItemModel>
#include <QStorageInfo>
#include <QThread>
#include <QThreadPool>
#include <QTemporaryDir>
#include <QVariantAnimation>
#include <QUuid>
#include <sstream>
#ifdef _WIN32
#include "capture.hpp"
#include <dxgi.h>
#include <wincrypt.h>
#elif defined(__APPLE__)
#include "mac_capture.hpp"
#include <Security/Security.h>
#include <sys/sysctl.h>
#endif

namespace scriba::pure {
static QString voiceAvailabilityError() {
#ifdef SCRIBA_DIARIZATION
    try { return diarizationError(); }
    catch (const std::exception& error) { return QString::fromUtf8(error.what()); }
#else
    return "Diarização indisponível nesta compilação.";
#endif
}
static const QString voiceEngine="sherpa-onnx 1.13.8 · pyannote 3.0 + WeSpeaker ResNet34 LM · CPU";

Hardware probeHardware(const QString& profile) {
    Hardware result;
    result.cores=QThread::idealThreadCount();
    auto volume=QStorageInfo(profile);
    constexpr double gb=1024.*1024*1024;
    if (volume.isReady() && volume.bytesAvailable()>=0)
        result.freeGB=std::round(volume.bytesAvailable()*10./gb)/10.;
    quint64 memory=0;
#ifdef _WIN32
    MEMORYSTATUSEX info{};
    info.dwLength=sizeof(info);
    if (GlobalMemoryStatusEx(&info)) memory=info.ullTotalPhys;
    // Read the first NVIDIA adapter's dedicated memory directly via DXGI.
    // This also works without nvidia-smi on PATH and never starts a subprocess.
    auto library=LoadLibraryExW(L"dxgi.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (library) {
        auto factoryFn=reinterpret_cast<decltype(&CreateDXGIFactory1)>(
            GetProcAddress(library,"CreateDXGIFactory1"));
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
        if (factoryFn && SUCCEEDED(factoryFn(IID_PPV_ARGS(&factory)))) {
            for (UINT i=0;;++i) {
                Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
                if (FAILED(factory->EnumAdapters1(i,&adapter))) break;
                DXGI_ADAPTER_DESC1 desc{};
                if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
                if (desc.VendorId==0x10de) {
                    result.nvidia=true;
                    result.gpuName=QString::fromWCharArray(desc.Description);
                    result.vramMB=int(desc.DedicatedVideoMemory/(1024*1024));
                    break;
                }
                if (result.gpuName.isEmpty() && desc.DedicatedVideoMemory>=512ULL*1024*1024)
                    result.gpuName=QString::fromWCharArray(desc.Description);
            }
        }
        factory.Reset();
        FreeLibrary(library);
    }
#elif defined(__APPLE__)
    size_t bytes=sizeof(memory);
    if (sysctlbyname("hw.memsize",&memory,&bytes,nullptr,0)!=0) memory=0;
    int arm64=0;
    bytes=sizeof(arm64);
    result.appleSilicon=(sysctlbyname("hw.optional.arm64",&arm64,&bytes,nullptr,0)==0 && arm64)
        || QSysInfo::currentCpuArchitecture()=="arm64";
#endif
    result.ramGB=std::round(memory*10./gb)/10.;
    result.voiceError=voiceAvailabilityError();
    try {result.backends=speechBackends();}
    catch (const std::exception&) {result.backends=QStringList{"cpu"};}
    return result;
}

namespace {
QString credential(const QString& value, const QString& account, bool encrypt) {
    if (value.isEmpty()) return {};
#ifdef _WIN32
    Q_UNUSED(account);
    QByteArray bytes=encrypt ? value.toUtf8() : QByteArray::fromBase64(value.mid(6).toLatin1());
    DATA_BLOB input{DWORD(bytes.size()), reinterpret_cast<BYTE*>(bytes.data())}, output{};
    BOOL ok=encrypt ? CryptProtectData(&input,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&output)
                    : CryptUnprotectData(&input,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&output);
    if (!ok) return {};
    QByteArray result(reinterpret_cast<char*>(output.pbData),output.cbData);
    SecureZeroMemory(output.pbData,output.cbData);
    LocalFree(output.pbData);
    return encrypt ? "dpapi:"+QString::fromLatin1(result.toBase64()) : QString::fromUtf8(result);
#elif defined(__APPLE__)
    auto name=(encrypt ? account : value.mid(9)).toUtf8();
    QByteArray service("ScribaDev");
    UInt32 length=0;
    void* data=nullptr;
    SecKeychainItemRef item=nullptr;
    OSStatus status=SecKeychainFindGenericPassword(nullptr,service.size(),service.constData(),
        name.size(),name.constData(),&length,&data,&item);
    QString result;
    if (encrypt) {
        auto raw=value.toUtf8();
        if (status==errSecSuccess)
            status=SecKeychainItemModifyAttributesAndData(item,nullptr,raw.size(),raw.constData());
        else if (status==errSecItemNotFound)
            status=SecKeychainAddGenericPassword(nullptr,service.size(),service.constData(),name.size(),
                name.constData(),raw.size(),raw.constData(),nullptr);
        if (status==errSecSuccess) result="keychain:"+account;
    } else if (status==errSecSuccess) result=QString::fromUtf8(static_cast<char*>(data),length);
    if (data) SecKeychainItemFreeContent(nullptr,data);
    if (item) CFRelease(item);
    return result;
#else
    return {};
#endif
}
}
QString unprotect(const QString& value) {
#ifdef _WIN32
    if (value.startsWith("dpapi:")) return credential(value,{},false);
#elif defined(__APPLE__)
    if (value.startsWith("keychain:")) return credential(value,{},false);
#endif
    return value.startsWith("dpapi:") || value.startsWith("keychain:") ? QString() : value;
}

namespace {
QByteArray readFile(const QString& path) {
    QFile file(path);
    if (!file.exists()) return {};
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error(file.errorString().toStdString());
    return file.readAll();
}
void writeFile(const QString& path, const QByteArray& data) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data)!=data.size() || !file.commit())
        throw std::runtime_error(file.errorString().toStdString());
}
QJsonObject json(const QString& path) {
    const auto data=readFile(path);
    if (data.trimmed().isEmpty()) return {};
    auto obj=QJsonDocument::fromJson(data);
    if (!obj.isObject()) throw std::runtime_error(("JSON inválido em "+path).toStdString());
    return obj.object();
}
struct Config {
    QString path;
    toml::table data;
    explicit Config(const QString& folder) : path(folder+"/config.toml"),
        data(toml::parse(readFile(path).toStdString())) {}
    QVariant get(const QString& key, const QVariant& def) const {
        auto node=data.at_path(key.toStdString());
        if (auto s=node.value<std::string>()) return QString::fromStdString(*s);
        if (node.is_boolean()) return node.value_or(false);
        if (node.is_integer()) return node.value_or(0);
        if (node.is_floating_point()) return node.value_or(0.);
        return def;
    }
    void put(const QString& key, const QVariant& v, bool secret=false) {
        auto section=key.section('.',0,0).toStdString(), name=key.section('.',1).toStdString();
        if (!data.contains(section)) data.insert(section,toml::table{});
        auto table=data[section].as_table();
        if (!table) throw std::runtime_error("Seção TOML inválida: "+section);
        switch(v.typeId()) {
        case QMetaType::Bool: table->insert_or_assign(name,v.toBool()); break;
        case QMetaType::Int: table->insert_or_assign(name,v.toInt()); break;
        case QMetaType::Double: table->insert_or_assign(name,v.toDouble()); break;
        default:
            QString s=v.toString();
            if (secret && !s.isEmpty()) {
                s=credential(s,key,true);
                if (s.isEmpty()) throw std::runtime_error("Não foi possível proteger a credencial de "+key.toStdString());
            }
            table->insert_or_assign(name,s.toStdString());
        }
    }
    void save() const {
        std::ostringstream out;
        out<<"# Configuração do ScribaDev.\n"<<data<<"\n";
        writeFile(path,QByteArray::fromStdString(out.str()));
    }
};

QLabel* note(const QString& text) {
    auto label=new QLabel(text);
    label->setProperty("role","muted");
    label->setWordWrap(true);
    return label;
}
QHBoxLayout* row(QWidget* parent=nullptr) {
    auto layout=new QHBoxLayout(parent);
    layout->setContentsMargins(0,0,0,0);
    layout->setSpacing(6);
    return layout;
}
template<class F> QPushButton* action(const QString& text, QWidget* owner,F fn) {
    auto button=new QPushButton(text);
    QObject::connect(button,&QPushButton::clicked,owner,fn);
    return button;
}

using ui::AnimatedCheck;

// The downloadable TinyASR pack covers four languages. An empty value is
// the existing "detect automatically" setting and delegates to TinyLID.
static bool tinyLanguage(QString language) {
    const auto code=language.trimmed().toLower().replace('_','-').section('-',0,0);
    return code.isEmpty() || code=="auto" || code=="pt" || code=="en" || code=="es" || code=="it";
}

class PrintKey final : public QWidget {
    QLineEdit* display=new QLineEdit;
    QPushButton *change=new QPushButton, *reset=new QPushButton("Padrão");
    QLabel* message=note("");
    bool capturing=false;
    void refresh() {
        static const QMap<QString,QString> names={{"printscreen","Print Screen"},{"scrolllock","Scroll Lock"},
            {"pause","Pause"},{"insert","Insert"},{"delete","Delete"},{"home","Home"},{"end","End"},
            {"pageup","Page Up"},{"pagedown","Page Down"},{"space","Espaço"},{"ctrl","Ctrl"},
            {"alt","Alt"},{"shift","Shift"},{"cmd","Cmd"},{"win","Win"}};
        auto keys=spec.split('+',Qt::SkipEmptyParts);
        for (auto& key:keys) key=names.value(key,key.toUpper());
        display->setText(capturing ? "Pressione a tecla…" : keys.isEmpty() ? "Desligada" : keys.join('+'));
        reset->setEnabled(!capturing && spec!="printscreen");
        change->setText(capturing ? "Cancelar" : "Trocar…");
        message->setVisible(capturing);
    }
    void finish() {
        capturing=false;
        releaseKeyboard();
        refresh();
    }
    void capture(QKeyEvent* e) {
        if (e->isAutoRepeat()) return;
        auto k=e->key();
        if (k==Qt::Key_Escape) return finish();
        if (k==Qt::Key_Backspace) {spec.clear();return finish();}
        if (k==Qt::Key_Control || k==Qt::Key_Shift || k==Qt::Key_Alt || k==Qt::Key_Meta || k==Qt::Key_AltGr) return;
        static const QMap<int,QString> keys={{Qt::Key_Print,"printscreen"},{Qt::Key_ScrollLock,"scrolllock"},
            {Qt::Key_Pause,"pause"},{Qt::Key_Insert,"insert"},{Qt::Key_Delete,"delete"},{Qt::Key_Home,"home"},
            {Qt::Key_End,"end"},{Qt::Key_PageUp,"pageup"},{Qt::Key_PageDown,"pagedown"},{Qt::Key_Space,"space"}};
        auto name=keys.value(k);
        if (k>=Qt::Key_F1 && k<=Qt::Key_F24) name="f"+QString::number(k-Qt::Key_F1+1);
        if ((k>=Qt::Key_A && k<=Qt::Key_Z) || (k>=Qt::Key_0 && k<=Qt::Key_9)) name=QString(QChar(k)).toLower();
        auto mods=e->modifiers();
        if (name.isEmpty() || ((name.size()==1 || name=="space") && !(mods&(Qt::ControlModifier|Qt::AltModifier|Qt::MetaModifier)))) {
            message->setText("Essa tecla não serve. Use Print Screen, uma tecla de função (F1 a F24) ou uma combinação com Ctrl/Alt (Cmd no Mac). Esc cancela.");
            return;
        }
        QStringList parts;
#ifdef __APPLE__
        if (mods&Qt::MetaModifier) parts<<"ctrl";
#else
        if (mods&Qt::ControlModifier) parts<<"ctrl";
#endif
        if (mods&Qt::AltModifier) parts<<"alt";
        if (mods&Qt::ShiftModifier) parts<<"shift";
#ifdef __APPLE__
        if (mods&Qt::ControlModifier) parts<<"cmd";
#else
        if (mods&Qt::MetaModifier) parts<<"win";
#endif
        parts<<name;
        spec=parts.join('+');
        finish();
    }
public:
    QString spec;
    explicit PrintKey(const QString& value):spec(value) {
        setFocusPolicy(Qt::StrongFocus);
        auto layout=new QVBoxLayout(this);
        layout->setContentsMargins(0,0,0,0);
        layout->setSpacing(2);
        auto line=row();
        display->setReadOnly(true);
        display->setFocusPolicy(Qt::NoFocus);
        change->setFocusPolicy(Qt::NoFocus);
        line->addWidget(display,1);
        line->addWidget(change);
        line->addWidget(reset);
        layout->addLayout(line);
        layout->addWidget(message);
        connect(reset,&QPushButton::clicked,this,[this]{spec="printscreen";refresh();});
        connect(change,&QPushButton::clicked,this,[this]{
            if (capturing) return finish();
            capturing=true;
            message->setText("Pressione a tecla (pode combinar com Ctrl/Alt/Shift). Esc cancela, Backspace desliga.");
            refresh();
            setFocus();
            grabKeyboard();
        });
        refresh();
    }
    void keyPressEvent(QKeyEvent* e) override {
        if (capturing) capture(e); else QWidget::keyPressEvent(e);
    }
    void keyReleaseEvent(QKeyEvent* e) override {
        if (capturing && e->key()==Qt::Key_Print) capture(e); else QWidget::keyReleaseEvent(e);
    }
    void focusOutEvent(QFocusEvent* e) override {
        if (capturing) finish();
        QWidget::focusOutEvent(e);
    }
};

class Preferences final : public QWidget {
    const Tokens theme;
    const QString profile;
    const QString geometryKey;
    std::function<void()> callback;
    ui::Handles controls;
    QTabWidget* tabs=nullptr;
    QMap<QString,std::function<QVariant()>> inputs;
    QMap<QString,QVariant> initial;
    QMap<QString,QComboBox*> choices;
    QPlainTextEdit *prompt=nullptr, *context=nullptr;
    QString promptBefore, contextBefore;
    QLabel* voiceStatus=nullptr;
    QCheckBox* voiceToggle=nullptr;
    std::function<void(bool)> syncTimesheet;
    bool skipVoiceSetup=false;
    unsigned probeGeneration=0;
    QString suggestedDevice="cpu",previousModel;
    QStringList models=ui::fleursIds();
    std::function<void()> refreshInstalled;
    QString suggestedModel;
#ifdef _WIN32
    std::unique_ptr<capture::Input> mic, output;
#elif defined(__APPLE__)
    std::unique_ptr<mac::SystemTap> tap;
    std::unique_ptr<mac::Queue> mic,output;
#endif
    template<class T> T* control(const std::string& key) const {
        return static_cast<T*>(reinterpret_cast<QObject*>(controls.at(key)));
    }
    template<class F> bool attempt(F fn) {
        try { fn(); return true; }
        catch(const std::exception& e) {
            if (property("verifyPreferences").toBool()) throw;
            QMessageBox::warning(this,"ScribaDev",QString::fromUtf8(e.what()));
            return false;
        }
    }
    QJsonObject state() const { return json(profile+"/state.json"); }
    void persist(const QString& key,QJsonValue value) {
        auto data=state();
        data.insert(key,value);
        writeFile(profile+"/state.json",QJsonDocument(data).toJson());
    }
    void closeEvent(QCloseEvent* e) override {
        attempt([&] {
            auto geoms=state()["_geom_qt"].toObject();
            auto g=geometry();
            geoms[geometryKey]=QJsonArray{g.x(),g.y(),g.width(),g.height()};
            persist("_geom_qt",geoms);
        });
        QWidget::closeEvent(e);
    }
    QFormLayout* form(const std::string& title,QFormLayout* parent=nullptr) {
        QWidget* base=parent ? parent->parentWidget() : tabs;
        auto handle=ui::settingsForm(reinterpret_cast<uintptr_t>(base),title,parent!=nullptr);
        return static_cast<QFormLayout*>(ui::widget(handle)->layout());
    }
    QString expand(QString s) const {
#ifdef __APPLE__
        s.replace("%OS%","macOS");
#else
        s.replace("%OS%","Windows");
#endif
        return s.replace("%PROFILE%",profile).replace("%DOCUMENTS%",QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
    }
    void fill(QComboBox* menu,const QString& type, const QString& key, const QString& current) {
        if (type=="device_choice") {
            menu->addItem(expand("(padrão do %OS%)"),"");
            bool loopback=key.endsWith("loopback_device");
            try {
#ifdef _WIN32
                for (auto& d:capture::endpoints(loopback)) {
                    QString label=ui::text(d.name);
                    menu->addItem(label,label);
                    if (d.preferred) menu->setItemData(0,ui::text(d.id),Qt::UserRole+1);
                    menu->setItemData(menu->count()-1,ui::text(d.id),Qt::UserRole+1);
                }
#elif defined(__APPLE__)
                auto addr=mac::property(kAudioDevicePropertyStreams,loopback ? kAudioObjectPropertyScopeOutput : kAudioObjectPropertyScopeInput);
                for (auto id:mac::objects(kAudioHardwarePropertyDevices)) {
                    UInt32 size=0;
                    if (AudioObjectGetPropertyDataSize(id,&addr,0,nullptr,&size) || !size) continue;
                    auto name=ui::text(mac::stringProperty(id,kAudioObjectPropertyName));
                    menu->addItem(name,name);
                }
#endif
            } catch(const std::exception& e) { menu->setToolTip(QString::fromUtf8(e.what())); }
        } else if (type=="list_choice") {
            for (const auto& item:ui::fleursCatalog()) menu->addItem(item.name,item.id);
        } else if (type=="_STT_ENGINES") {
            menu->addItem("Local (Whisper ou TinyASR)","local");
#ifdef __APPLE__
            menu->addItem("Apple (macOS 26+, no Mac)","apple");
#endif
            menu->addItem("Nuvem (Groq / OpenAI-compat)","cloud");
        } else if (type=="_ARCHIVE") {
            menu->addItem("Opus (~20 MB/h)","opus");
            menu->addItem("FLAC (~110 MB/h)","flac");
            menu->addItem("WAV (cru)","wav");
        } else if (type=="_WHISPER_DEVICES") {
            menu->addItem("Automático","auto");
#ifdef __APPLE__
            menu->addItem("GPU (Metal)","metal");
#else
            menu->addItem("GPU (CUDA)","cuda");
#endif
            menu->addItem("CPU","cpu");
        } else if (type=="_WHISPER_LANGS") {
            menu->addItem("Detectar automaticamente","");
            menu->addItem("Português","pt");
            menu->addItem("Inglês","en");
            menu->addItem("Espanhol","es");
            menu->addItem("Francês","fr");
            menu->addItem("Alemão","de");
            menu->addItem("Italiano","it");
        } else if (type=="_PROVIDERS") {
            menu->addItem("Claude (CLI)","claude");
            menu->addItem("Ollama (local)","ollama");
            menu->addItem("OpenAI-compatível","openai");
        } else if (type=="_SUMMARY_MODELS") {
            menu->addItem("Haiku 4.5","claude-haiku-4-5");
            menu->addItem("Sonnet 4.6","claude-sonnet-4-6");
            menu->addItem("Opus 4.8","claude-opus-4-8");
        } else if (type=="_CHAT_MODELS") {
            menu->addItem("Mesmo do resumo","");
            menu->addItem("Haiku 4.5","claude-haiku-4-5");
            menu->addItem("Sonnet 4.6","claude-sonnet-4-6");
            menu->addItem("Opus 4.8","claude-opus-4-8");
        }
        if (menu->findData(current)<0) menu->addItem(current,current);
        menu->setCurrentIndex(menu->findData(current));
    }
    bool eventFilter(QObject* watched,QEvent* event) override {
        if (event->type()==QEvent::Wheel) {
            auto control=qobject_cast<QWidget*>(watched);
            if (control && !control->hasFocus()) {
                event->ignore();
                return true;
            }
        }
        return QWidget::eventFilter(watched,event);
    }
    void wheelFocus(QWidget* control) {
        control->setFocusPolicy(Qt::StrongFocus);
        control->installEventFilter(this);
    }
    template<class Callback>
    void probe(Callback ready) {
        const auto generation=++probeGeneration;
        auto watcher=new QFutureWatcher<Hardware>(this);
        auto task=std::make_shared<QPromise<Hardware>>();
        task->start();
        connect(watcher,&QFutureWatcher<Hardware>::finished,this,[this,watcher,generation,ready]{
            watcher->deleteLater();
            if (generation==probeGeneration && !watcher->isCanceled()) ready(watcher->result());
        });
        watcher->setFuture(task->future());
        QThreadPool::globalInstance()->start([task,dir=profile]{
            Hardware machine;
            try {machine=probeHardware(dir);} catch (const std::exception&) {}
            task->addResult(machine);
            task->finish();
        });
    }
    void populate(QFormLayout* target,const Config& cfg,const QString& group,const QString& prefix={}) {
        for (auto& field:detail::fields) {
            QString key=field.key, type=field.type;
            if (field.group!=group || !key.startsWith(prefix)) continue;
            auto value=cfg.get(key,field.fallback);
            QWidget *editor=nullptr,*holder=nullptr;
            if (type=="int") {
                auto spin=new QSpinBox;
                spin->setRange(int(field.low),int(field.high));
                spin->setValue(value.toInt());
                inputs[key]=[spin]{return spin->value();};
                editor=spin;
            } else if (type=="float") {
                auto spin=new QDoubleSpinBox;
                spin->setRange(field.low,field.high);
                spin->setSingleStep(field.step);
                spin->setValue(value.toDouble());
                inputs[key]=[spin]{return spin->value();};
                editor=spin;
            } else if (type=="check") {
                auto box=new AnimatedCheck(theme,value.toBool());
                inputs[key]=[box]{return box->isChecked();};
                editor=box;
            } else if (key=="ui.print_key") {
                auto shortcut=new PrintKey(value.toString());
                inputs[key]=[shortcut]{return shortcut->spec;};
                editor=shortcut;
            } else if (type=="text" || type=="secret" || type=="dir_row") {
                auto edit=new QLineEdit;
                edit->setText(type=="secret" ? unprotect(value.toString()) : value.toString());
                auto placeholder=expand(field.placeholder);
                if (key=="output.recordings_dir")
                    placeholder=recordingsDefault(profile)+" (padrão)";
                if (type=="dir_row" || key=="timesheet.backup_dir" || key=="timesheet.export_dir")
                    placeholder=QDir::toNativeSeparators(placeholder);
                edit->setPlaceholderText(placeholder);
                inputs[key]=[edit]{return edit->text().trimmed();};
                editor=edit;
                if (type!="text") {
                    holder=new QWidget;
                    auto line=row(holder);
                    line->addWidget(edit,1);
                    if (type=="dir_row") {
                        line->addWidget(action("…",this,[this,edit]{
                            auto path=QFileDialog::getExistingDirectory(this,"Escolha a pasta",edit->text());
                            if (!path.isEmpty()) edit->setText(QDir::toNativeSeparators(path));
                        }));
                    } else {
                        auto button=new QToolButton;
                        button->setIconSize({18,18});
                        button->setCursor(Qt::PointingHandCursor);
                        edit->setEchoMode(QLineEdit::Password);
                        auto reveal=[edit,button](bool show){
                            edit->setEchoMode(show ? QLineEdit::Normal : QLineEdit::Password);
                            button->setIcon(icon(show ? "eye-off" : "eye"));
                            button->setToolTip(show ? "Ocultar o valor" : "Mostrar o valor");
                        };
                        button->setCheckable(true);
                        connect(button,&QToolButton::toggled,this,reveal);
                        reveal(false);
                        line->addWidget(button);
                    }
                }
            } else {
                auto combo=new QComboBox;
                choices[key]=combo;
                fill(combo,type,key,value.toString());
                inputs[key]=[combo]{return combo->currentData();};
                editor=combo;
            }
            initial[key]=inputs[key]();
            if (qobject_cast<QAbstractSpinBox*>(editor)) {
#if QT_VERSION < QT_VERSION_CHECK(6,11,0)
                // The embedded line edit already supplies the native text margin.
                editor->setStyleSheet("QSpinBox, QDoubleSpinBox {padding-left:0px;}");
                if (auto input=editor->findChild<QLineEdit*>()) {
                    auto margins=input->textMargins();
                    margins.setLeft(margins.left()-1);
                    input->setTextMargins(margins);
                }
#endif
                wheelFocus(editor);
            } else if (qobject_cast<QComboBox*>(editor))
                wheelFocus(editor);
            editor->setObjectName(key);
            if (*field.tooltip) editor->setToolTip(expand(field.tooltip));
            if (!holder) holder=editor;
            if (*field.hint) {
                auto wrapper=new QWidget;
                auto v=new QVBoxLayout(wrapper);
                v->setContentsMargins(0,0,0,0);
                v->setSpacing(1);
                v->addWidget(holder);
                auto hint=note(field.hint);
                hint->setStyleSheet("font-size:"+ui::value(theme,"font_size_small")+"pt;");
                v->addWidget(hint);
                holder=wrapper;
            }
            target->addRow(field.caption,holder);
        }
    }
    void testAudio(QFormLayout* group) {
        auto timer=new QTimer(this);
        auto line=row();
        auto status=note("");
        auto button=new QPushButton("Testar microfone");
        line->addWidget(button);
        line->addWidget(status,1);
        group->addRow(line);
        auto meter=[group](const QString& label){
            auto bar=new QProgressBar;
            bar->setRange(0,100);
            bar->setValue(0);
            bar->setTextVisible(false);
            group->addRow(label,bar);
            return bar;
        };
        auto in=meter("Eu (microfone)"),out=meter("Participantes (saída)");
        connect(timer,&QTimer::timeout,this,[this,in,out]{
#if defined(_WIN32) || defined(__APPLE__)
            if (mic) in->setValue(qBound(0,int(std::sqrt(mic->level())*100),100));
            if (output) out->setValue(qBound(0,int(std::sqrt(output->level())*100),100));
#endif
        });
        connect(button,&QPushButton::clicked,this,[this,timer,button,status,in,out]{
            if (timer->isActive()) {
                timer->stop();
#if defined(_WIN32) || defined(__APPLE__)
                output.reset();
                mic.reset();
#endif
#ifdef __APPLE__
                tap.reset();
#endif
                in->setValue(0); out->setValue(0);
                status->clear();
                button->setText("Testar microfone");
                return;
            }
            try {
#ifdef _WIN32
                auto start=[this](const QString& key,bool loopback) {
                    auto id=choices[key]->currentData(Qt::UserRole+1).toString().toStdString();
                    auto fmt=capture::format(id);
                    return std::make_unique<capture::Input>(id,loopback,fmt.rate,fmt.channels,nullptr);
                };
                auto input=start("audio.mic_device",false);
                output=start("audio.loopback_device",true);
                mic=std::move(input);
#elif defined(__APPLE__)
                auto input=std::make_unique<mac::Queue>(nullptr);
                auto source=inputs["audio.mic_device"]().toString().toStdString();
                if (source.empty()) {
                    AudioDeviceID id=0;
                    mac::check(mac::read(kAudioObjectSystemObject,kAudioHardwarePropertyDefaultInputDevice,id),"Entrada padrão indisponível");
                    source=mac::stringProperty(id,kAudioObjectPropertyName);
                }
                input->open(source,48000,1);
                auto bridge=std::make_unique<mac::SystemTap>();
                auto monitor=std::make_unique<mac::Queue>(nullptr);
                auto uid=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
                auto name="ScribaDev "+uid;
                bridge->open(name,uid,mac::findDevice(inputs["audio.loopback_device"]().toString().toStdString(),true));
                monitor->open(name,48000,2);
                mic=std::move(input);
                tap=std::move(bridge);
                output=std::move(monitor);
#endif
                timer->start(70);
                button->setText("Parar teste");
                status->setText("Fale no microfone e observe as barras.");
            } catch (const std::exception& e) { status->setText(QString::fromUtf8(e.what())); }
        });
    }
    void compareModels(QComboBox* model) {
        QDialog dialog(this);
        dialog.setWindowTitle("ScribaDev — Modelo de transcrição");
        dialog.resize(740,540);
        auto layout=new QVBoxLayout(&dialog);
        layout->setContentsMargins(20,16,20,16);
        auto ids=ui::fleursIds();
        const auto current=model->currentData().toString();
        if (!ids.contains(current)) ids<<current;
        auto table=new ui::FleursTable(theme,ids);
        table->button(ids.indexOf(current))->setChecked(true);
        table->recommend(suggestedModel);
        layout->addWidget(table,1);
        auto buttons=row();
        buttons->addWidget(action("Cancelar",&dialog,[&]{dialog.reject();}));
        buttons->addStretch();
        auto use=action("Escolher modelo",&dialog,[&]{dialog.accept();});
        use->setProperty("kind","primary");
        buttons->addWidget(use);
        layout->addLayout(buttons);
        if (dialog.exec()==QDialog::Accepted)
            model->setCurrentIndex(model->findData(table->selection()));
    }
    void transcription(const Config& cfg) {
        auto root=form("Transcrição");
        populate(root,cfg,"f","whisper.");
        QFormLayout* apple=nullptr;
#ifdef __APPLE__
        apple=form("Apple",root);
        populate(apple,cfg,"ap");
#endif
        auto cloud=form("Nuvem",root);
        populate(cloud,cfg,"cl");
        auto local=form("Whisper",root);
        auto reserve=note("Se a transcrição da Apple falhar, o modelo local será usado.");
        local->addRow(reserve);
        populate(local,cfg,"wh");
        auto model=choices["whisper.model"];
        auto device=choices["whisper.device"];
        auto language=choices["whisper.language"];
        auto scores=note("");
        scores->setTextFormat(Qt::PlainText);
        auto comparison=row();
        comparison->addWidget(scores,1);
        comparison->addWidget(action("Comparar modelos…",this,[this,model]{compareModels(model);}));
        local->insertRow(2,comparison);
        auto tinyInfo=note("");
        local->addRow(tinyInfo);
        auto advanced=new QWidget;
        auto extra=new QFormLayout(advanced);
        extra->setContentsMargins(0,0,0,0);
        populate(extra,cfg,"av");
        auto wrapper=new QWidget;
        auto collapse=new QVBoxLayout(wrapper);
        collapse->setContentsMargins(0,0,0,6);
        collapse->setSpacing(2);
        auto toggle=new QToolButton;
        toggle->setText("  Avançado");
        toggle->setProperty("expander",true);
        toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        toggle->setCursor(Qt::PointingHandCursor);
        toggle->setIconSize({14,14});
        auto render=[this,toggle](bool open){
            toggle->setIcon(icon(open?"chevron-down":"chevron-right",ui::value(theme,"accent_hover")));
        };
        render(false);
        connect(toggle,&QToolButton::toggled,this,render);
        toggle->setCheckable(true);
        connect(toggle,&QPushButton::toggled,advanced,&QWidget::setVisible);
        advanced->hide();
        collapse->addWidget(toggle,0,Qt::AlignLeft);
        collapse->addWidget(advanced);
        local->addRow(wrapper);
        root->addRow(note("Os termos que guiam a transcrição ficam na aba Vocabulário."));
        auto engine=choices["whisper.engine"];
        auto sync=[=] {
            auto motor=engine->currentData().toString();
            const auto entry=ui::fleursModel(model->currentData().toString());
            const bool compact=entry.id=="tinyasr";
            scores->setText("FLEURS em português (WER / CER) · "+entry.metrics());
            local->setRowVisible(device,!compact);
            local->setRowVisible(tinyInfo,compact);
            local->setRowVisible(wrapper,!compact);
            if (compact)
                tinyInfo->setText(tinyLanguage(language->currentData().toString())
                    ? "CPU · O plugin opcional inclui TinyLID para detecção automática de idioma. "
                      "Se necessário, o download será solicitado ao salvar."
                    : "Idioma incompatível. Escolha português, inglês, espanhol, italiano ou detecção automática.");
            if (apple) root->setRowVisible(apple->parentWidget(),motor=="apple");
            root->setRowVisible(cloud->parentWidget(),motor=="cloud");
            root->setRowVisible(local->parentWidget(),motor!="cloud");
            local->setRowVisible(reserve,motor=="apple");
            QString title=compact?"TinyASR":"Whisper";
            if (motor=="apple") title+=" (reserva)";
            static_cast<QGroupBox*>(local->parentWidget())->setTitle(title);
        };
        for (auto combo:{engine,model,language})
            connect(combo,&QComboBox::currentIndexChanged,this,sync);
        sync();
    }
    void learned(QFormLayout* root) {
        QString path=profile+"/vocab_learned.json";
        auto terms=json(path)["terms"].toObject();
        auto host=new QWidget;
        auto body=new QVBoxLayout(host);
        body->setContentsMargins(0,0,0,0);
        root->addRow(host);
        auto change=[this,path,root,host](const QStringList& keys,const QString& code) {
            attempt([&]{
                auto obj=json(path), items=obj["terms"].toObject();
                for (const auto& key:keys) {
                    auto item=items.value(key).toObject();
                    if (item.isEmpty()) continue;
                    item["status"]=code;
                    items[key]=item;
                }
                obj["terms"]=items;
                writeFile(path,QJsonDocument(obj).toJson());
                auto removed=root->takeRow(host);
                delete removed.labelItem;
                delete removed.fieldItem;
                host->deleteLater();
                learned(root);
            });
        };
        for (auto status:QStringList{"pendente","aceito","recusado"}) {
            QStringList keys;
            for (auto it=terms.begin();it!=terms.end();++it)
                if (it.value().toObject()["status"]==status && (status!="pendente" || it.value().toObject()["meetings"].toArray().size()>=2))
                    keys.append(it.key());
            if (keys.isEmpty() && status!="aceito") continue;
            std::sort(keys.begin(),keys.end(),[&](const QString& a,const QString& b){
                auto x=terms[a].toObject(),y=terms[b].toObject();
                if (status=="pendente" && x["meetings"].toArray().size()!=y["meetings"].toArray().size())
                    return x["meetings"].toArray().size()>y["meetings"].toArray().size();
                return x["term"].toString().compare(y["term"].toString(),Qt::CaseInsensitive)<0;
            });
            QString caption=status=="pendente" ? "Sugestões das reuniões" : status=="aceito" ?
                "Aprendidos com as reuniões" : "Ignorados";
            if (!keys.isEmpty()) caption+=QString(" (%1)").arg(keys.size());
            auto box=new QGroupBox(caption);
            body->addWidget(box);
            auto layout=new QVBoxLayout(box);
            if (keys.isEmpty()) {
                layout->addSpacing(layout->spacing());
                layout->addWidget(note("Os termos técnicos das suas reuniões aparecem aqui quando se repetem em 2 ou mais reuniões; você decide quais entram no vocabulário."));
                continue;
            }
            auto filter=new QLineEdit;
            filter->setPlaceholderText("Filtrar termos…");
            filter->setClearButtonEnabled(true);
            layout->addWidget(filter);
            filter->setVisible(status=="aceito" && keys.size()>12);
            auto grid=new QGridLayout;
            layout->addLayout(grid);
            int i=0;
            for (auto key:keys) {
                auto item=terms[key].toObject();
                QString term=item["term"].toString();
                if (status=="pendente") {
                    auto line=row();
                    line->addWidget(new QLabel("<b>"+term.toHtmlEscaped()+"</b> · em "+QString::number(item["meetings"].toArray().size())+" reuniões"),1);
                    line->addWidget(action("Adicionar",this,[change,key]{change({key},"aceito");}));
                    line->addWidget(action("Ignorar",this,[change,key]{change({key},"recusado");}));
                    layout->addLayout(line);
                } else {
                    auto chip=action(term+(status=="aceito" ? "  ×" : "  +"),this,
                        [change,key,status]{change({key},status=="aceito" ? "recusado" : "aceito");});
                    chip->setToolTip(status=="aceito" ? "Tirar do vocabulário" : "Devolver ao vocabulário");
                    connect(filter,&QLineEdit::textChanged,chip,[term,chip](const QString& text){
                        chip->setVisible(term.contains(text.trimmed(),Qt::CaseInsensitive));
                    });
                    grid->addWidget(chip,i/4,i%4);
                    ++i;
                }
            }
            if (status=="pendente" && keys.size()>1) {
                auto line=row();
                line->addStretch(1);
                line->addWidget(action(QString("Adicionar as %1").arg(keys.size()),this,
                    [change,keys]{change(keys,"aceito");}));
                layout->addLayout(line);
            }
        }
    }
    void vocabulary(const Config& cfg) {
        auto root=form("Vocabulário");
        root->addRow(note("Termos, siglas e nomes próprios das suas reuniões. Guiam a transcrição, corrigem a grafia no texto e entram no resumo."));
        auto own=form("Seus termos",root);
        auto words=new QPlainTextEdit;
        words->setObjectName("whisper.hotwords");
        words->setToolTip("Quanto mais específico do seu dia a dia, melhor a transcrição acerta os termos difíceis.");
        words->setPlaceholderText("Ex.: SAP ABAP BAPI CDS Fiori OData, nomes de clientes, produtos e projetos, jargão da sua área. Separe por espaço, vírgula ou linha.");
        words->setMinimumHeight(words->fontMetrics().lineSpacing()*6+16);
        own->addRow(words);
        auto count=note("nenhum termo");
        count->setObjectName("hotwordCount");
        count->setWordWrap(false);
        count->setStyleSheet("font-size:"+ui::value(theme,"font_size_small")+"pt;");
        own->addRow(count);
        connect(words,&QPlainTextEdit::textChanged,count,[words,count]{
            static const QRegularExpression phrases("[,;\n]+"),spaces("\\s+"),other("[^a-z0-9]");
            auto text=words->toPlainText().trimmed();
            QSet<QString> unique;
            for (const auto& part:text.split(text.contains(phrases) ? phrases : spaces,Qt::SkipEmptyParts)) {
                auto normalized=part.normalized(QString::NormalizationForm_KD).toLower().remove(other);
                if (normalized.size()>=2) unique.insert(normalized);
            }
            auto n=unique.size();
            count->setText(n ? QString("%1 termo%2").arg(n).arg(n==1 ? "" : "s") : "nenhum termo");
        });
        words->setPlainText(cfg.get("whisper.hotwords","").toString());
        inputs["whisper.hotwords"]=[words]{return words->toPlainText().trimmed();};
        initial["whisper.hotwords"]=inputs["whisper.hotwords"]();
        populate(own,cfg,"meus");
        learned(root);
    }

public:
    QWidget* profileAssistant();
private:
    void intelligence(const Config& cfg) {
        auto root=form("IA");
        populate(root,cfg,"f","summary.");
        populate(form("Ollama",root),cfg,"ol");
        populate(form("OpenAI-compatível",root),cfg,"op");
        auto pr=form("Prompt do resumo (prompt.md)",root);
        auto smallLabel=[this](const QString& text){
            auto label=note(text);
            label->setWordWrap(false);
            label->setStyleSheet("font-size:"+ui::value(theme,"font_size_small")+"pt;");
            return label;
        };
        auto toolbar=new QWidget;
        auto actions=row(toolbar);
        actions->addWidget(smallLabel("Instruções que moldam o resumo das suas reuniões."));
        actions->addStretch(1);
        actions->addWidget(action("Assistente de perfil…",this,[this]{profileAssistant();}));
        actions->addWidget(action("Restaurar padrão",this,[this]{prompt->setPlainText(detail::defaultSummaryPrompt());}));
        pr->addRow(toolbar);
        prompt=new QPlainTextEdit;
        prompt->setMinimumHeight(180);
        promptBefore=QString::fromUtf8(readFile(profile+"/prompt.md"));
        if (promptBefore.trimmed().isEmpty()) promptBefore=detail::defaultSummaryPrompt();
        prompt->setPlainText(promptBefore);
        promptBefore=prompt->toPlainText();
        pr->addRow(prompt);
        auto cx=form("Contexto para IA da nota (context.md)",root);
        auto cxToolbar=new QWidget;
        auto header=row(cxToolbar);
        header->addWidget(smallLabel("Opcional: abre a nota e orienta a IA que for ler a ata. Vazio, a nota sai sem cabeçalho."));
        header->addStretch(1);
        header->addWidget(action("Usar o texto sugerido",this,[this]{
            attempt([this]{context->setPlainText(state()["profile"].toObject()["base"]=="abap" ? detail::contextSuggestion : detail::GENERIC_CONTEXT_NOTE);});
        }));
        cx->addRow(cxToolbar);
        context=new QPlainTextEdit;
        context->setMinimumHeight(90);
        context->setPlaceholderText("Sem cabeçalho. O botão acima preenche com um texto pronto, que dá para editar.");
        context->setPlainText(QString::fromUtf8(readFile(profile+"/context.md")));
        contextBefore=context->toPlainText();
        cx->addRow(context);
        for (auto editor:{prompt,context})
            editor->setStyleSheet("font-family:'"+ui::value(theme,"font_mono")+"','Consolas',monospace; font-size:9pt;");
    }
    void appearance() {
        auto root=form("Aparência");
        root->addRow(note("Clique para aplicar na hora. Cada bloco é uma prévia da capa com as cores daquele tema."));
        auto selected=state();
        auto wrapper=new QWidget;
        auto line=row(wrapper);
        auto host=new QWidget;
        host->setMaximumWidth(760);
        auto grid=new QGridLayout(host);
        grid->setContentsMargins(0,8,0,0);
        grid->setHorizontalSpacing(14);
        grid->setVerticalSpacing(14);
        grid->setColumnStretch(0,1);
        grid->setColumnStretch(1,1);
        line->addWidget(host);
        line->addStretch(1);
        root->addRow(wrapper);
        auto pick=[this,grid](const QString& slug) {
            attempt([&]{
                persist("ui_theme",slug.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(slug));
                auto name=slug;
                if (name.isEmpty()) name=qApp->styleHints()->colorScheme()==Qt::ColorScheme::Dark ? "vscode" : "light";
                const auto& colors=themePalette(name);
                for (int i=0;i<grid->count();++i)
                    static_cast<detail::ThemeCard*>(grid->itemAt(i)->widget())->refresh(colors,slug);
                if (callback) callback();
            });
        };
        int pos=-1;
        for (const auto& slug:QStringList{"","vscode","sublime","claude","light"}) {
            auto card=new detail::ThemeCard(slug,ui::value(theme,"font_size").toDouble()/9.,pick);
            card->refresh(theme,selected["ui_theme"].toString());
            if (pos<0) grid->addWidget(card,0,0,1,2);
            else grid->addWidget(card,1+pos/2,pos%2);
            ++pos;
        }
        auto zoomRow=new QWidget;
        auto zoomLine=row(zoomRow);
        zoomLine->setContentsMargins(0,12,0,0);
        zoomLine->setSpacing(8);
        zoomLine->addWidget(new QLabel("Tamanho da interface:"));
        auto zoom=new QComboBox;
        wheelFocus(zoom);
#ifdef __APPLE__
        zoom->addItem("Automático (133% — padrão do macOS)");
#else
        zoom->addItem("Automático (100% — padrão do Windows)");
#endif
        for (double factor:{1.,1.10,1.25,1.333,1.50,1.75,2.}) {
            zoom->addItem(QString::number(qRound(factor*100))+"%",factor);
            if (qAbs(selected["ui_zoom"].toDouble()-factor)<0.005) zoom->setCurrentIndex(zoom->count()-1);
        }
        connect(zoom,&QComboBox::currentIndexChanged,this,[this,zoom](int index){
            attempt([&]{
                persist("ui_zoom",index ? QJsonValue(zoom->currentData().toDouble()) : QJsonValue(QJsonValue::Undefined));
                if (callback) callback();
            });
        });
        zoom->setToolTip("Escala todo o texto da interface. Aplica na hora; janelas já abertas podem precisar ser reabertas para ajustar tudo.");
        zoomLine->addWidget(zoom);
        auto hint=note("Aplica na hora; janelas já abertas podem precisar ser reabertas.");
        hint->setWordWrap(false);
        zoomLine->addWidget(hint);
        zoomLine->addStretch(1);
        root->addRow(zoomRow);
    }
    void timesheet(const Config& cfg) {
        auto root=form("Apontamento");
        root->setContentsMargins(14,14,14,14);
        auto off=new QFrame;
        off->setObjectName("tsActivateCard");
        auto c=[&](const char* key){return ui::value(theme,key);};
        auto warn=c("warn");
        QString contrast=QColor(warn).lightnessF()>0.5 ? "#1b1b1b" : "#f5f5f5";
        auto scale=c("font_size").toDouble()/9.;
        auto pt=[&](int points){return QString::number(qRound(points*scale))+"pt;";};
        off->setStyleSheet("QFrame#tsActivateCard {background:"+c("surface")+";border:2px solid "+warn+
            ";border-radius:"+c("radius")+"px;} QFrame#tsActivateCard QLabel {border:none;background:transparent;}"
            "QPushButton#tsActivateBtn {background:"+warn+";color:"+contrast+";font-weight:bold;font-size:"+pt(11)+
            "padding:9px 20px;border:none;border-radius:"+c("radius")+"px;}"
            "QPushButton#tsActivateBtn:hover {background:"+c("accent")+";color:"+c("on_accent")+";}");
        auto dormant=new QVBoxLayout(off);
        dormant->setContentsMargins(16,12,16,14);
        dormant->setSpacing(6);
        auto title=new QLabel("Apontamento de horas — NOVO");
        title->setStyleSheet("font-size:"+pt(12)+"font-weight:bold;color:"+warn+";");
        dormant->addWidget(title);
        auto desc=note("Suas reuniões processadas viram sugestões de apontamento (cliente, horários e descrição), com entrada manual para o resto do dia, fila do que falta lançar no seu sistema de horas e exportação Excel no layout da sua planilha.\nNada roda nem é criado até você ativar — a ativação cria o banco local (timesheet.db) e já varre as reuniões recentes.");
        desc->setStyleSheet("color:"+c("muted")+";");
        dormant->addWidget(desc);
        root->addRow(off);
        auto on=new QFrame;
        auto enabled=new QVBoxLayout(on);
        enabled->setContentsMargins(2,2,2,2);
        enabled->setSpacing(6);
        auto ok=new QLabel("Apontamento de horas está ativado ✓");
        ok->setProperty("role","ok");
        enabled->addWidget(ok);
        enabled->addWidget(note("Banco local em "+QDir::toNativeSeparators(profile+"/timesheet.db")+" (backup diário automático). Desativar NÃO apaga seus dados."));
        auto adjustments=new QGroupBox("Ajustes");
        auto opts=new QFormLayout(adjustments);
        opts->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        populate(opts,cfg,"gl");
        enabled->addWidget(adjustments);
        root->addRow(on);
        int index=tabs->count()-1;
        auto sync=[this,index,root,off,on](bool active) {
            root->setRowVisible(off,!active);
            root->setRowVisible(on,active);
            tabs->setTabText(index,active ? "Apontamento" : "Apontamento ✨");
        };
        syncTimesheet=sync;
        auto change=[this,sync](bool active){
            if (!active && QMessageBox::question(this,"Desativar apontamento de horas",
                 "Desativar o apontamento? Os dados existentes serão mantidos.")!=QMessageBox::Yes) return;
            attempt([&]{
                Config data(profile);
                data.put("timesheet.enabled",active);
                data.save();
                sync(active);
                if (callback) callback();
            });
        };
        auto activate=action("✨  Ativar apontamento de horas",this,[change]{change(true);});
        activate->setObjectName("tsActivateBtn");
        activate->setCursor(Qt::PointingHandCursor);
        auto buttons=row();
        buttons->addWidget(activate);
        buttons->addStretch(1);
        dormant->addLayout(buttons);
        auto line=row();
        auto open=action("Abrir apontamentos",this,[this]{
            attempt([&]{scriba::pure::timesheet(this,theme,profile)->show();});
        });
        open->setProperty("kind","primary");
        line->addWidget(open);
        line->addWidget(action("Desativar…",this,[change]{change(false);}));
        line->addStretch(1);
        enabled->addLayout(line);
        sync(cfg.get("timesheet.enabled",false).toBool());
    }
    void about() {
        auto root=form("Sobre");
        root->setContentsMargins(14,14,14,14);
        auto title=new QLabel("ScribaDev");
        title->setStyleSheet(QString("font-size:%1pt; font-weight:bold;").arg(2*ui::value(theme,"font_size").toInt()));
        root->addRow(title);
        auto version=qApp->applicationVersion();
        root->addRow(note(version.startsWith("v") ? version : "v"+version));
        auto description=note("");
        auto engine=choices["whisper.engine"];
        auto describe=[description,engine]{
            description->setText(engine->currentData().toString()=="cloud"
                ? "Gravação local de reuniões (Teams, Zoom, Meet) e transcrição pelo provedor de nuvem configurado."
                : "Gravação e transcrição automática de reuniões (Teams, Zoom, Meet) — 100% local e privado.");
        };
        connect(engine,&QComboBox::currentIndexChanged,this,describe);
        describe();
        root->addRow(description);
        auto link=new QLabel("Repositório: <a href=\"https://github.com/allanrmartins/ScribaDev\">github.com/allanrmartins/ScribaDev</a>");
        link->setOpenExternalLinks(true);
        root->addRow(link);
        root->addRow(note("Licença: MIT © Allan Martins e contribuidores"));
        auto actions=row();
        actions->addWidget(action("O que há de novo",this,[]{QDesktopServices::openUrl(QUrl("https://github.com/allanrmartins/ScribaDev/releases"));}));
        actions->addWidget(action("Verificar atualizações",this,[]{QDesktopServices::openUrl(QUrl("https://github.com/allanrmartins/ScribaDev/releases"));}));
        actions->addStretch();
        root->addRow(actions);
        auto status=note("");
        root->addRow(status);
        auto head=new QLabel("Componentes e versões");
        head->setStyleSheet("font-weight:bold; margin-top:8px;");
        root->addRow(head);
        auto component=[&](const QString& label,const QString& value,const char* color="muted"){
            auto line=note("<b>"+label.toHtmlEscaped()+":</b> "+value.toHtmlEscaped());
            line->setStyleSheet("color:"+ui::value(theme,color)+";font-size:"+ui::value(theme,"font_size")+"pt;");
            root->addRow(line);
            return line;
        };
        component("Interface","Qt "+QString(qVersion())+" · C++20");
        auto stt=component("Transcrição","whisper.cpp 1.8.2");
        auto voices=component("Diarização","Verificando os modelos locais…");
        component("Sistema",QSysInfo::prettyProductName()+" · "+QSysInfo::currentCpuArchitecture());
        auto gpu=component("GPU","Analisando sua máquina…");
        auto device=choices["whisper.device"];
        auto model=choices["whisper.model"];
        probe([this,stt,gpu,device,engine,voices,model](const Hardware& machine){
            suggestedModel=recommendSpeech(machine).model;
            const bool ready=machine.voiceError.isEmpty();
            voices->setText("<b>Diarização:</b> "+(ready ? voiceEngine : machine.voiceError).toHtmlEscaped());
            voiceStatus->setText(ready ? "pyannote 3.0 + WeSpeaker ResNet34 LM · CPU" : machine.voiceError);
            voiceToggle->setEnabled(ready || voiceToggle->isChecked());
            if (!ready) {
                voices->setStyleSheet("color:"+ui::value(theme,"accent")+";font-size:"+ui::value(theme,"font_size")+"pt;");
                connect(voiceToggle,&QCheckBox::toggled,voiceToggle,&QWidget::setEnabled);
            }
            auto available=machine.backends;
            auto name=machine.gpuDescription();
            if (machine.nvidia && !machine.gpuName.isEmpty())
                name=machine.gpuName+" · "+QString::number(machine.vramMB)+" MB de VRAM";
            if (available.contains("cuda")) name+=" (CUDA disponível para transcrição)";
            else if (available.contains("metal")) name+=" (Metal disponível para transcrição)";
            else if (machine.nvidia) name+=" (CUDA indisponível)";
            gpu->setText("<b>GPU:</b> "+name.toHtmlEscaped());
            auto devices=qobject_cast<QStandardItemModel*>(device->model());
            for (int i=0;devices && i<device->count();++i) {
                auto value=device->itemData(i).toString();
                if ((value=="cuda" || value=="metal") && !available.contains(value)) {
                    devices->item(i)->setEnabled(false);
                    devices->item(i)->setToolTip("Indisponível neste computador ou nesta compilação.");
                }
            }
            auto label=[stt,device,engine,available,model]{
                auto selected=device->currentData().toString();
                auto actual=preferredDevice(selected,available);
                stt->setText(engine->currentData().toString()=="cloud"
                    ? "<b>Transcrição:</b> nuvem (Groq / OpenAI-compat)"
                    : model->currentData().toString()=="tinyasr" ? "<b>Transcrição:</b> TinyASR + TinyLID · CPU"
                    : "<b>Transcrição:</b> whisper.cpp 1.8.2 · "+actual);
                device->setToolTip((selected=="cuda" || selected=="metal") && actual=="CPU"
                    ? "A GPU escolhida está indisponível. A transcrição usará a CPU."
                    : "Dispositivo disponível para a transcrição: "+actual);
            };
            connect(model,&QComboBox::currentIndexChanged,this,label);
            connect(device,&QComboBox::currentIndexChanged,this,label);
            connect(engine,&QComboBox::currentIndexChanged,this,label);
            label();
        });
#ifdef __APPLE__
        component("Áudio (CoreAudio)","AudioToolbox · captura do microfone e do sistema");
#else
        component("Áudio (WASAPI)","captura do microfone e do sistema");
#endif
#ifdef SCRIBA_ARCHIVE_AUDIO
        component("Compressão de áudio","gravação em WAV · leitura de arquivos FLAC e Opus");
#else
        component("Compressão de áudio","gravação em WAV sem compressão");
#endif
        auto installed=component("Modelo local","");
        auto refresh=[this,model,installed]{
            auto name=model->currentData().toString();
            auto path=modelPath(profile,name,nullptr);
            installed->setText("<b>Modelo local:</b> "+name.toHtmlEscaped()+" — "+(path.isEmpty() ? "não baixado" : "instalado"));
            installed->setToolTip(QDir::toNativeSeparators(path));
        };
        refreshInstalled=refresh;
        connect(model,&QComboBox::currentIndexChanged,this,refresh);
        refresh();
        auto download=row();
        download->addWidget(action("Baixar componentes",this,[this,status,refresh]{
            attempt([&]{
                auto path=modelPath(profile,inputs["whisper.model"]().toString(),this);
                status->setText(path.isEmpty() ? "Download não concluído." : path);
                refresh();
            });
        }));
        download->addStretch();
        root->addRow(download);
    }
    void save() {saveSettings(false);}
    bool saveSettings(bool activateTimesheet) {
        if (inputs["whisper.engine"]().toString()!="cloud" && inputs["whisper.model"]().toString()=="tinyasr") {
            if (!tinyLanguage(inputs["whisper.language"]().toString())) {
                tabs->setCurrentIndex(1);
                choices["whisper.language"]->setFocus();
                control<QLabel>("_saved")->setText("Escolha um idioma compatível com o TinyASR antes de salvar.");
                return false;
            }
            bool ready=false;
            if (!attempt([&]{ready=!modelPath(profile,"tinyasr",this).isEmpty();})) return false;
            refreshInstalled();
            if (!ready) {
                control<QLabel>("_saved")->setText("Download não concluído. Configurações preservadas.");
                return false;
            }
        }
        return attempt([&]{
            Config latest(profile);
            for(auto& field:detail::fields) {
                QString key=field.key;
                if (!inputs.contains(key)) continue;
                auto value=inputs[key]();
                bool secret=QString(field.type)=="secret";
                if (value!=initial[key] || (!secret && !latest.get(key,{}).isValid()))
                    latest.put(key,value,secret);
            }
            if (latest.get("whisper.model","").toString()=="tinyasr" &&
                latest.get("whisper.engine","local").toString()!="cloud")
                latest.put("whisper.device","auto");
            latest.put("whisper.hotwords",inputs["whisper.hotwords"]());
            if (activateTimesheet) latest.put("timesheet.enabled",true);
            latest.save();
            if (activateTimesheet) syncTimesheet(true);
            if (promptBefore!=prompt->toPlainText()) {
                writeFile(profile+"/prompt.md",prompt->toPlainText().toUtf8());
                promptBefore=prompt->toPlainText();
            }
            if (contextBefore!=context->toPlainText()) {
                writeFile(profile+"/context.md",context->toPlainText().toUtf8());
                contextBefore=context->toPlainText();
            }
            for (auto it=inputs.begin();it!=inputs.end();++it) initial[it.key()]=it.value()();
            auto info=control<QLabel>("_saved");
            info->setText("✓ Salvo — as próximas reuniões usam estas configurações.");
            if (callback) callback();
        });
    }
    void settingsPage() {
        Config cfg(profile);
        controls=ui::preferences(reinterpret_cast<uintptr_t>(this),theme,false,{});
        tabs=control<QTabWidget>("_tabs");
        setWindowTitle("ScribaDev — Configurações");
        setWindowOpacity(0.98);
        setMinimumSize(760,480);
        auto record=form("Gravação");
        auto audio=form("Áudio",record);
        populate(audio,cfg,"au");
        testAudio(audio);
        auto dz=form("Diarização (separar vozes)",record);
        populate(dz,cfg,"dz");
        voiceStatus=note("Verificando os modelos locais…");
        voiceStatus->setTextFormat(Qt::PlainText);
        voiceStatus->setMinimumHeight(34);
        dz->insertRow(1,"Modelos locais",voiceStatus);
        voiceToggle=findChild<QCheckBox*>("diarization.enabled");
        voiceToggle->setEnabled(false);
        populate(form("Interface e atalhos",record),cfg,"ui");
        transcription(cfg);
        vocabulary(cfg);
        intelligence(cfg);
        populate(form("Detecção"),cfg,"f","detection.");
        populate(form("Pastas"),cfg,"f","output.");
        appearance();
        timesheet(cfg);
        about();
        setMinimumWidth(qMax(760,tabs->tabBar()->sizeHint().width()+36));
        connect(control<QPushButton>("_close_settings"),&QPushButton::clicked,this,&QWidget::close);
        connect(control<QPushButton>("_save_settings"),&QPushButton::clicked,this,&Preferences::save);
    }

    void download(bool voices) {
        auto stack=control<QStackedWidget>("_stack");
        const auto voiceError=voiceAvailabilityError();
        if (voices && !voiceError.isEmpty()) {
            control<QLabel>("_voices_hint")->setText(voiceError);
            control<QPushButton>("_voices_next")->setEnabled(false);
            return;
        }
        const auto model=control<ui::FleursTable>("_comparison")->selection();
        if (model.isEmpty()) return;
        stack->setCurrentIndex(4);
        const auto title=ui::fleursModel(model).name;
        control<QLabel>("_dl_summary")->setTextFormat(Qt::PlainText);
        control<QLabel>("_dl_summary")->setText(modelPath(profile,model,nullptr).isEmpty()
            ? "Verificando o modelo "+title+"." : title+" já instalado.");
        control<QProgressBar>("_bar")->setRange(0,0);
        QTimer::singleShot(0,this,[this,voices,voiceError,model,stack]{
            bool ok=false;
            bool enabled=false;
            QString effective=model;
            if (!attempt([&]{
                auto current=Config(profile);
                auto engine=current.get("whisper.engine","local").toString();
                const bool compact=model=="tinyasr";
                const bool advanced=control<QRadioButton>("_rb_custom")->isChecked();
                ok=(engine=="cloud" && !advanced) || !modelPath(profile,model,this).isEmpty();
                // A cancelled optional plugin must never become the configured model.
                if (!ok && compact) return;
                Config latest(profile);
                auto previous=latest.get("whisper.model","").toString().trimmed();
                if (ok) latest.put("whisper.model",model);
                else effective=previous.isEmpty()?QString(defaultModel):previous;
                if (compact && (advanced || engine!="cloud")) {
                    latest.put("whisper.device","auto");
                    if (advanced) {
                        latest.put("whisper.language",control<QComboBox>("_tiny_language")->currentData());
                        latest.put("whisper.engine","local");
                    }
                } else if (!latest.get("whisper.device",{}).isValid())
                    latest.put("whisper.device",suggestedDevice);
                if (voices) latest.put("diarization.enabled",true);
                enabled=latest.get("diarization.enabled",false).toBool();
                latest.save();
            })) {
                if (model=="tinyasr") control<QRadioButton>("_rb_custom")->setChecked(true);
                stack->setCurrentIndex(model=="tinyasr"?2:3);
                return;
            }
            if (!ok && model=="tinyasr") {
                control<QRadioButton>("_rb_custom")->setChecked(true);
                stack->setCurrentIndex(2);
                return;
            }
            control<QProgressBar>("_bar")->setRange(0,1000);
            control<QProgressBar>("_bar")->setValue(ok ? 1000 : 0);
            control<QPushButton>("_report_btn")->setVisible(!ok);
            QString extra=ok ? "" : "<br><br><b>Alguns itens não baixaram</b> - sem problema: o app funciona e você tenta de novo em Configurações → Sobre → Baixar componentes.";
            QString description=!voiceError.isEmpty() ? "indisponível" : enabled ? "ativada (CPU)" : "pulada";
            control<QLabel>("_ready_box")->setText("Transcrição: <b>"+effective.toHtmlEscaped()+"</b> · Separação de vozes: <b>"+description+"</b>."+extra);
            stack->setCurrentIndex(5);
        });
    }
    void setupPage() {
        setWindowTitle("ScribaDev - Primeiros passos");
        setMinimumSize(620,520);
        const Config config(profile);
        previousModel=config.get("whisper.model","").toString().trimmed();
        if (!previousModel.isEmpty() && !models.contains(previousModel)) models.append(previousModel);
        std::vector<std::string> ids;
        for (const auto& id:models) ids.push_back(id.toStdString());
        controls=ui::preferences(reinterpret_cast<uintptr_t>(this),theme,true,ids);
        auto language=control<QComboBox>("_tiny_language");
        language->addItem("TinyASR · CPU · Detectar idioma com TinyLID","");
        language->addItem("TinyASR · CPU · Português","pt");
        language->addItem("TinyASR · CPU · Inglês","en");
        language->addItem("TinyASR · CPU · Espanhol","es");
        language->addItem("TinyASR · CPU · Italiano","it");
        const auto code=config.get("whisper.language","pt").toString().trimmed().toLower().replace('_','-').section('-',0,0);
        language->setCurrentIndex(qMax(0,language->findData(code)));
        auto tiny=control<ui::FleursTable>("_comparison")->button(models.indexOf("tinyasr"));
        connect(tiny,&QRadioButton::toggled,language,&QComboBox::setVisible);
        auto stack=control<QStackedWidget>("_stack");
        auto bind=[this](const char* name,auto fn){
            connect(control<QPushButton>(name),&QPushButton::clicked,this,fn);
        };
        bind("_deal_next",[stack]{stack->setCurrentIndex(1);});
        bind("_machine_next",[this,stack]{
            if (!control<QRadioButton>("_rb_express")->isChecked()) {
                stack->setCurrentIndex(2);
                return;
            }
            // Going back from Advanced and choosing Express must undo a pending selection.
            auto active=previousModel.isEmpty()?suggestedModel:previousModel;
            control<ui::FleursTable>("_comparison")->button(models.indexOf(active))->setChecked(true);
            if (skipVoiceSetup) download(false);
            else stack->setCurrentIndex(3);
        });
        bind("_model_back",[stack]{stack->setCurrentIndex(1);});
        bind("_model_next",[stack]{stack->setCurrentIndex(3);});
        bind("_voices_previous",[this,stack]{stack->setCurrentIndex(control<QRadioButton>("_rb_express")->isChecked() ? 1 : 2);});
        bind("_voices_skip",[this]{download(false);});
        control<QPushButton>("_voices_next")->setEnabled(false);
        bind("_voices_next",[this]{download(true);});
        bind("_report_btn",[]{QDesktopServices::openUrl(QUrl("https://github.com/allanrmartins/ScribaDev/issues/new"));});
        bind("_ready_next",[this]{
            if (attempt([&]{persist("setup_wizard_done",true);})) {
                if (callback) callback();
                close();
            }
        });
        control<QPushButton>("_machine_next")->setEnabled(false);
        probe([this](const Hardware& machine){recommend(machine);});
    }
public:
    void recommend(const Hardware& machine) {
        if (!controls.count("_machine_box")) return;
        ++probeGeneration;
        auto suggestion=recommendSpeech(machine);
        if (!modelPath(profile,suggestion.model,nullptr).isEmpty())
            suggestion=recommendSpeech(machine,true);
        suggestedDevice=suggestion.device;
        skipVoiceSetup=suggestion.avoidDiarization;
        const auto selected=previousModel.isEmpty() ? suggestion.model : previousModel;
        if (selected!=suggestion.model)
            suggestion.reasons<<"O modelo já configurado ("+selected+") será mantido. Use a instalação avançada para trocar.";
        suggestedModel=suggestion.model;
        auto comparison=control<ui::FleursTable>("_comparison");
        comparison->recommend(suggestedModel);
        comparison->button(models.indexOf(selected))->setChecked(true);
        const bool ready=machine.voiceError.isEmpty();
        if (!ready) suggestion.reasons<<machine.voiceError;
        else if (skipVoiceSetup)
            suggestion.reasons<<"Para economizar memória, a instalação expressa pula a separação de vozes. A avançada permite ativá-la.";
        else suggestion.reasons<<"A separação de vozes é opcional e usa a CPU local.";
        QString reasons;
        for (const auto& line:suggestion.reasons) reasons+="<li>"+line.toHtmlEscaped()+"</li>";
        control<QLabel>("_machine_box")->setText(QString("<b>Sua máquina:</b> %1 núcleos · %2 GB RAM · %3 · %4 GB livres"
            "<ul style='color:%5'>%6</ul>")
            .arg(machine.cores>0 ? QString::number(machine.cores) : "?",
                 machine.ramGB>0 ? QString::number(machine.ramGB) : "?",
                 machine.gpuDescription().toHtmlEscaped(),
                 machine.freeGB>=0 ? QString::number(machine.freeGB) : "?",
                 ui::value(theme,"muted"),reasons));
        control<QLabel>("_voices_hint")->setText(ready
            ? "Modelos instalados e verificados. Não é preciso criar uma conta nem usar um token."
            : machine.voiceError);
        control<QPushButton>("_voices_next")->setEnabled(ready);
        control<QPushButton>("_machine_next")->setEnabled(true);
    }
    Preferences(QWidget* owner,const Tokens& tokens,QString folder,std::function<void()> done,bool wizard)
        : QWidget(owner,Qt::Window), theme(tokens), profile(folder),
          geometryKey(wizard ? "qt_setup_wizard" : "qt_settings"), callback(std::move(done)) {
        setAttribute(Qt::WA_DeleteOnClose);
        QDir().mkpath(profile);
        auto geometry=state()["_geom_qt"][geometryKey].toArray();
        QRect target=wizard ? QRect(220,140,680,560) : QRect(180,120,880,680);
        if (geometry.size()==4) {
            QRect saved(geometry[0].toInt(),geometry[1].toInt(),geometry[2].toInt(),geometry[3].toInt());
            if (saved.isValid() && QGuiApplication::screenAt(saved.center())) target=saved;
        }
        setGeometry(visibleRect(target));
        if (wizard) setupPage(); else settingsPage();
    }
};

QWidget* Preferences::profileAssistant() {
    auto dialog=new QWidget(this,Qt::Window);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    bool offerTimesheet=false;
    attempt([&]{offerTimesheet=!Config(profile).get("timesheet.enabled",false).toBool();});
    QJsonObject previous;
    attempt([&]{previous=state();});
    auto zoom=previous["ui_zoom"].toDouble(ui::value(theme,"font_size").toDouble()/9.);
    auto h=ui::Dialog(reinterpret_cast<uintptr_t>(dialog),theme,zoom).profile(offerTimesheet);
    auto w=[&](const char* key){return ui::widget(h.at(key));};
    auto timesheetOpt=offerTimesheet ? static_cast<QCheckBox*>(w("_timesheet_opt")) : nullptr;
    auto base=static_cast<QComboBox*>(w("_base"));
    auto role=static_cast<QLineEdit*>(w("_role"));
    auto area=static_cast<QLineEdit*>(w("_area"));
    auto stack=static_cast<QLineEdit*>(w("_stack"));
    auto jargon=static_cast<QPlainTextEdit*>(w("_jargon"));
    auto mandatory=static_cast<QPlainTextEdit*>(w("_musthave"));
    auto preview=static_cast<QPlainTextEdit*>(w("_preview"));
    auto hot=static_cast<QLabel*>(w("_hot"));
    auto status=static_cast<QLabel*>(w("_status"));
    auto bases=QStringList{"abap","dev","functional","pm","generic"};
    attempt([&]{
        auto current=previous["profile"].toObject();
        base->setCurrentIndex(bases.indexOf(current["base"].toString())<0 ? 4 : int(bases.indexOf(current["base"].toString())));
        role->setText(current["role"].toString());
        area->setText(current["area"].toString());
        stack->setText(current["stack"].toString());
        jargon->setPlainText(current["jargon"].toString());
        mandatory->setPlainText(current["must_have"].toString());
    });
    auto generate=[=]{
        int index=base->currentIndex();
        auto fields=QStringList{role->text().trimmed(),area->text().trimmed()};
        fields.removeAll("");
        auto terms=QStringList{stack->text().trimmed(),jargon->toPlainText().trimmed()};
        terms.removeAll("");
        auto text=QString::fromUtf8(detail::profilePrompts[index]);
        text.replace("{context_line}",fields.isEmpty() ? "" : " de "+fields.join(" — "));
        text.replace("{jargon_hint}",terms.isEmpty() ? "" : ", em especial o jargão da área ("+terms.join(", ")+")");
        if (index && !mandatory->toPlainText().trimmed().isEmpty())
            text+="\nPrioridade do dono das notas — garanta cobertura especial a: "+mandatory->toPlainText().trimmed()+".\n";
        auto words=terms.join(" ").split(QRegularExpression("[,;/\\s]+"),Qt::SkipEmptyParts);
        words.removeDuplicates();
        ui::profileResult(h,text,index ? words.mid(0,40).join(" ") : detail::ABAP_HOTWORDS,"modelo pronto");
    };
    connect(static_cast<QPushButton*>(w("_tpl_btn")),&QPushButton::clicked,dialog,generate);
    auto ai=static_cast<QPushButton*>(w("_ai_btn"));
    auto suggest=static_cast<QPushButton*>(w("_jargon_link"));
    auto start=[=](bool termsOnly) {
        QString request=termsOnly ? detail::JARGON_PROMPT : detail::META_PROMPT;
        if (termsOnly && (base->currentIndex()==0 || area->text().contains("SAP",Qt::CaseInsensitive)))
            request+=detail::JARGON_SAP_EXTRA;
        request.replace("{example}",detail::profilePrompts[0]);
        request.replace("{role}",role->text().isEmpty()?base->currentText():role->text());
        request.replace("{area}",area->text()).replace("{stack}",stack->text())
               .replace("{jargon}",jargon->toPlainText()).replace("{must_have}",mandatory->toPlainText());
        status->setText("Gerando com IA…");
        ai->setEnabled(false);
        suggest->setEnabled(false);
        struct Result {QString text,words,error;};
        auto result=std::make_shared<Result>();
        auto worker=QThread::create([folder=profile,request,termsOnly,result]() mutable {
            try {
                for (int retry=0;retry<2;++retry) {
                    auto text=askAI(folder,"Escreva em português do Brasil. Responda exclusivamente no formato pedido, sem comentários e sem cercas de código.",request).trimmed();
                    if (termsOnly) {result->text=text; return;}
                    auto first=text.section('\n',0,0);
                    if (first.startsWith("HOTWORDS:",Qt::CaseInsensitive)) {
                        result->words=first.mid(9).trimmed();
                        text=text.mid(first.size()).trimmed();
                    }
                    if (text.size()>=800 && text.count(QRegularExpression("(?m)^## "))>=4 &&
                        text.contains(QRegularExpression("\\|-{3,}\\|")) && text.contains("Quando") &&
                        text.contains("[HH:MM:SS]") && text.contains("- [ ]") && text.contains("Nada identificado.") &&
                        text.contains("markdown",Qt::CaseInsensitive) && !text.contains("```")) {
                        result->text=text;
                        return;
                    }
                    request+="\n\nCorrija o formato. Respeite as regras de títulos, tabela, checklist, seções vazias e timestamps.";
                }
                result->error="A resposta da IA não passou na validação.";
            } catch(const std::exception& e) {result->error=QString::fromUtf8(e.what());}
        });
        connect(worker,&QThread::finished,worker,&QObject::deleteLater);
        connect(worker,&QThread::finished,dialog,[=]{
            ai->setEnabled(true);
            suggest->setEnabled(true);
            status->setText(result->error);
            if (result->text.isEmpty()) return;
            if (termsOnly) jargon->setPlainText(result->text);
            else ui::profileResult(h,result->text,result->words,"gerado por IA e validado");
        });
        worker->start();
    };
    connect(ai,&QPushButton::clicked,dialog,[start]{start(false);});
    connect(suggest,&QPushButton::clicked,dialog,[start]{start(true);});
    connect(static_cast<QPushButton*>(w("_apply_btn")),&QPushButton::clicked,dialog,[=]{
        if (preview->toPlainText().isEmpty()) {status->setText("Gere a prévia antes de aplicar."); return;}
        attempt([&]{
            persist("profile",QJsonObject{{"base",bases[base->currentIndex()]},{"role",role->text()},{"area",area->text()},
                {"stack",stack->text()},{"jargon",jargon->toPlainText()},{"must_have",mandatory->toPlainText()}});
            prompt->setPlainText(preview->toPlainText());
            const auto terms=hot->property("hotwords").toString();
            if (!terms.isEmpty()) findChild<QPlainTextEdit*>("whisper.hotwords")->setPlainText(terms);
            if (!saveSettings(timesheetOpt && timesheetOpt->isChecked())) return;
            persist("wizard_done",true);
            dialog->close();
        });
    });
    dialog->show();
    return dialog;
}
QWidget* create(QWidget* owner,const Tokens& theme,const QString& folder,std::function<void()> done,bool wizard) {
    try { return new Preferences(owner,theme,folder,std::move(done),wizard); }
    catch(const std::exception& e) {
        auto error=new QMessageBox(QMessageBox::Warning,"ScribaDev",QString::fromUtf8(e.what()),QMessageBox::Close,owner);
        error->setAttribute(Qt::WA_DeleteOnClose);
        return error;
    }
}
}
QWidget* settings(QWidget* owner,const Tokens& theme,const QString& profile,std::function<void()> saved) {
    return create(owner,theme,profile,std::move(saved),false);
}
QWidget* setup(QWidget* owner,const Tokens& theme,const QString& profile,std::function<void()> finished) {
    return create(owner,theme,profile,std::move(finished),true);
}

void previewSetup(QWidget* wizard,int cores,int ramGB,int diskGB) {
    Hardware machine;
    machine.cores=cores;
    machine.ramGB=ramGB;
    machine.freeGB=diskGB;
    machine.voiceError=voiceAvailabilityError();
    if (auto page=dynamic_cast<Preferences*>(wizard)) page->recommend(machine);
}

void verifyPreferences(const QString& profile,const Tokens& theme,const QString& screenshots) {
    auto require=[](bool ok,const char* message){
        if (!ok) throw std::runtime_error(message);
    };
    Hardware machine;
    machine.cores=8;
    machine.ramGB=7.9;
    require(recommendSpeech(machine).model=="tiny","Modelo em CPU com memória limitada");
    machine.ramGB=8;
    require(recommendSpeech(machine).model=="small" && recommendSpeech(machine).avoidDiarization,
            "Modelo em CPU de 8 GB e economia de memória na instalação expressa");
    machine.ramGB=16;
    machine.freeGB=1;
    const auto limited=recommendSpeech(machine);
    require(limited.model=="medium" && limited.reasons.size()>recommendSpeech(machine,true).reasons.size(),
            "Disco livre deve gerar aviso sem trocar o modelo");
    machine.cores=7;
    require(recommendSpeech(machine).model=="small","Limite de núcleos para o modelo medium");
    machine.nvidia=true;
    machine.vramMB=8192;
    require(recommendSpeech(machine).device=="cpu","Driver sem motor CUDA");
    machine.backends<<"cuda";
    machine.vramMB=2999;
    require(recommendSpeech(machine).device=="cpu","GPU sem VRAM suficiente");
    machine.vramMB=3000;
    const auto cuda=recommendSpeech(machine);
    require(cuda.model==defaultModel && cuda.device=="auto" && !cuda.avoidDiarization,
            "Recomendação CUDA no limite de 3000 MB");
    machine.vramMB=8192;
    machine.ramGB=8;
    require(recommendSpeech(machine).avoidDiarization,"A separação de vozes usa a RAM, mesmo com CUDA");
    machine.ramGB=16;
    machine.nvidia=false;
    machine.appleSilicon=true;
    machine.backends=QStringList{"cpu","metal"};
    require(recommendSpeech(machine).model==defaultModel && preferredDevice("auto",machine.backends)=="Metal" &&
            preferredDevice("cuda",machine.backends)=="CPU" && preferredDevice("cpu",machine.backends)=="CPU",
            "Seleção do motor de transcrição no Apple Silicon");
    detail::ModelIntegrity invalid(defaultModel);
    invalid.append("lmgg");
    invalid.append("incompleto");
    require(!invalid.valid(),"Rejeição do modelo incompleto");
    require(QDir().mkpath(profile),"Pasta de teste indisponível");
    QTemporaryDir temp(QDir(profile).filePath("preferences-XXXXXX"));
    require(temp.isValid(),"Erro ao preparar teste das configurações");
    auto folder=temp.path();
    writeFile(folder+"/config.toml","[future]\nnumber = 3821\n[audio]\nmic_device = 'Mic indisponível'\n"
              "[diarization]\nhf_token = 'legacy-placeholder'\n");
    writeFile(folder+"/state.json","{\"test\":true}");
    writeFile(folder+"/vocab_learned.json",R"({"terms":{
        "sap":{"term":"SAP","meetings":["A","B"],"status":"pendente"},
        "abap":{"term":"ABAP","meetings":["A","B"],"status":"pendente"},
        "sql":{"term":"SQL","meetings":["B"],"status":"pendente"}}})");
    int changes=0;
    Preferences page(nullptr,theme,folder,[&]{++changes;},false);
    page.setProperty("verifyPreferences",true);
    auto tabs=page.findChild<QTabWidget*>();
    require(tabs && tabs->count()==9,"Número de abas de configurações");
    for (auto& field:detail::fields) {
#ifndef __APPLE__
        if (QString(field.group)=="ap") continue;
#endif
        require(page.findChild<QWidget*>(field.key)!=nullptr,field.key);
    }
    auto button=[](QWidget& window,const QString& text) {
        for (auto item:window.findChildren<QPushButton*>())
            if (item->text()==text) {item->click();return;}
        throw std::runtime_error(("Botão ausente: "+text).toStdString());
    };
    auto engine=page.findChild<QComboBox*>("whisper.engine");
    auto model=page.findChild<QComboBox*>("whisper.model");
    require(model->currentData().toString()==defaultModel,"Modelo padrão das configurações");
    require(model->findData("tinyasr")>=0 && model->findData("tiny")>=0,
            "TinyASR opcional e Whisper Tiny são modelos diferentes");
    require(tinyLanguage("pt-BR") && tinyLanguage("auto") && tinyLanguage("") &&
            tinyLanguage("en") && tinyLanguage("es") && tinyLanguage("it") && !tinyLanguage("fr"),
            "Idiomas disponíveis no plugin e identificação por TinyLID");
    auto language=page.findChild<QComboBox*>("whisper.language");
    auto device=page.findChild<QComboBox*>("whisper.device");
    model->setCurrentIndex(model->findData("tinyasr"));
    language->setCurrentIndex(language->findData("fr"));
    button(page,"Salvar");
    require(changes==0 && !Config(folder).get("whisper.model",{}).isValid() && device->isHidden(),
            "Idioma incompatível deve preservar perfil e impedir o download");
    language->setCurrentIndex(language->findData("pt"));
    bool confirmedPrompt=false;
    QTimer::singleShot(0,&page,[&] {
        if (auto dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            confirmedPrompt=dialog->windowTitle().contains("TinyASR") &&
                (screenshots.isEmpty() || dialog->grab().save(screenshots+"/tinyasr-download.png"));
            dialog->reject();
        }
    });
    button(page,"Salvar");
    require(confirmedPrompt && changes==0 && !Config(folder).get("whisper.model",{}).isValid()
            && !QFileInfo::exists(folder+"/plugins/tinyasr"),
            "Cancelar o download do TinyASR deve preservar a configuração e o perfil");
    model->setCurrentIndex(model->findData(defaultModel));
    require(!device->isHidden(),"Restaurar opções de dispositivo ao voltar para Whisper");
    engine->setCurrentIndex(engine->findData("cloud"));
    auto words=page.findChild<QPlainTextEdit*>("whisper.hotwords");
    require(words,"Campo Vocabulário");
    auto count=page.findChild<QLabel*>("hotwordCount");
    require(count && count->text()=="nenhum termo","Vocabulário vazio");
    words->setPlainText("tabela Z; usuário, USUARIO\nZ");
    require(count->text()=="2 termos","Frases e termos duplicados");
    words->setPlainText("SAP sap S-A-P Z");
    require(count->text()=="1 termo","Termos normalizados");
    button(page,"Adicionar as 2");
    auto terms=json(folder+"/vocab_learned.json")["terms"].toObject();
    require(terms["sap"].toObject()["status"]=="aceito" &&
            terms["abap"].toObject()["status"]=="aceito" &&
            terms["sql"].toObject()["status"]=="pendente","Sugestões em lote");
    auto recordings=page.findChild<QLineEdit*>("output.recordings_dir");
    require(recordings && recordings->placeholderText().startsWith(QDir::toNativeSeparators(recordingsDefault(folder))),
            "Pasta padrão de gravações");
    words->setPlainText("ação, reunião\nÍndice");
    page.findChild<QSpinBox*>("audio.retention_days")->setValue(84);
    page.findChild<QCheckBox*>("detection.auto_record")->setChecked(false);
    page.findChild<QDoubleSpinBox*>("whisper.vad_threshold")->setValue(0.45);
    button(page,"Salvar");
    Config saved(folder);
    require(changes==1 && saved.get("future.number",0).toInt()==3821,"Preservar TOML desconhecido");
    require(!page.findChild<QLineEdit*>("diarization.hf_token") &&
            saved.get("diarization.hf_token","").toString()=="legacy-placeholder",
            "Preservar a configuração antiga sem expor a credencial");
    require(saved.get("audio.mic_device","").toString()=="Mic indisponível","Dispositivo salvo");
    require(saved.get("audio.retention_days",0).toInt()==84,"Retenção de áudio");
    require(!saved.get("detection.auto_record",true).toBool(),"Detecção automática");
    require(saved.get("whisper.engine","").toString()=="cloud","Motor de transcrição");
    require(saved.get("whisper.hotwords","").toString()==words->toPlainText(),"Vocabulário UTF-8");
    require(qFuzzyCompare(saved.get("whisper.vad_threshold",0.).toDouble(),0.45),"Limiar VAD");
#ifdef _WIN32
    const auto sample=credential("teste local","test",true);
    require(sample.startsWith("dpapi:") && unprotect(sample)=="teste local","Proteção de credenciais DPAPI");
#endif
    Preferences wizard(nullptr,theme,folder,[]{},true);
    previewSetup(&wizard,8,16,100);
    auto selected=wizard.findChild<QRadioButton*>("fleurs."+QString(defaultModel));
    require(selected && selected->isChecked(),"O assistente deve respeitar o modelo salvo em uma configuração existente");
    auto compact=wizard.findChild<QRadioButton*>("fleurs.tinyasr");
    auto sort=wizard.findChild<QToolButton*>("sortWer");
    auto tinyScores=wizard.findChild<QLabel*>("metrics.tinyasr");
    auto mediumScores=wizard.findChild<QLabel*>("metrics.medium");
    require(compact && sort && tinyScores && tinyScores->text().simplified()=="6,53% / 2,23%" &&
            mediumScores && mediumScores->text()=="Sem dados comparáveis",
            "FLEURS em português deve usar uma única avaliação");
    compact->click();
    for (int i=0;i<2;++i) {
        sort->click();
        auto row=mediumScores->parentWidget();
        auto layout=wizard.findChild<QVBoxLayout*>("fleursRows");
        require(layout && layout->indexOf(row)==layout->count()-1 && compact->isChecked(),
                "Ordenar sem alterar a seleção nem classificar um modelo sem dados");
    }
    wizard.setProperty("verifyPreferences",true);
    auto pages=wizard.findChild<QStackedWidget*>();
    require(pages && pages->count()==6 && pages->currentIndex()==0,"Etapas da primeira execução");
    button(*pages->currentWidget(),"Entendi, combinado");
    require(pages->currentIndex()==1,"Recomendações da máquina");
    button(*pages->currentWidget(),"Continuar");
    require(pages->currentIndex()==3 && selected->isChecked(),"Instalação expressa preserva a seleção salva");
    auto voices=pages->currentWidget();
    require(voices->findChildren<QLineEdit*>().isEmpty(),"A diarização local não exige credenciais");
    QPushButton* activate=nullptr;
    for (auto item:voices->findChildren<QPushButton*>())
        if (item->text()=="Ativar e continuar") activate=item;
    require(activate && activate->isEnabled()==voiceAvailabilityError().isEmpty(),
            "Ativação exige um motor de diarização e modelos locais válidos");
    require(pages->currentIndex()==3 && !json(folder+"/state.json").contains("setup_wizard_done"),
            "A primeira execução não pode terminar sem confirmação");
}
}

#include "preferences_cli.hpp"
