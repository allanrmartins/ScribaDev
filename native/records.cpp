#include "records.hpp"
#include "desktop_state.hpp"
#include "pure_theme.hpp"
#include "preferences.hpp"
#include "qt_http.hpp"
#include <QtCore/QProcess>
#include <QtCore/QFileSystemWatcher>
#include <QtGui/QClipboard>
#include "vendor/toml.hpp"
#include "meeting_db.hpp"
#include "qt_chat.hpp"
#include "qt_records.hpp"
#include "qt_dialogs.hpp"
#include "voices.hpp"
#include "sql_search.hpp"
#include <QtCore/QCryptographicHash>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonArray>
#include <QtCore/QSaveFile>
#include <QtCore/QThreadPool>
#include <QtCore/QSet>
#include <QtCore/QDirIterator>
#include <QtCore/QXmlStreamReader>
#include <cstdio>
#include <future>
#if __has_include(<QtCore/private/qzipreader_p.h>)
#include <QtCore/private/qzipreader_p.h>
#define SCRIBA_HAS_ZIP_READER
#endif
#include <QtCore/QDir>
#include <QtCore/QStandardPaths>
#include <QtCore/QDateTime>
#include <QtGui/QDesktopServices>
#include <QtGui/QShortcut>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QApplication>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QCompleter>
#include <QtCore/QStringListModel>
#include <QtCore/QRegularExpression>
#include <QtWidgets/QDateEdit>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMessageBox>

namespace scriba::pure {
namespace {
using Row=QVariantMap;
using Rows=QList<Row>;
QString now() { return QDateTime::currentDateTime().toString(Qt::ISODate); }
QString fold(QString text) {
    static const QRegularExpression marks(R"(\p{M})");
    return text.simplified().normalized(QString::NormalizationForm_D).remove(marks).toCaseFolded();
}
QByteArray readFile(const QString& file) {
    QFile f(file);
    if(!f.open(QIODevice::ReadOnly)) throw std::runtime_error(f.errorString().toStdString());
    auto data=f.readAll();
    if(f.error()!=QFile::NoError) throw std::runtime_error(f.errorString().toStdString());
    return data;
}
void writeFile(const QString& file,const QByteArray& data) {
    QSaveFile f(file);
    if(!f.open(QIODevice::WriteOnly)||f.write(data)!=data.size()||!f.commit())
        throw std::runtime_error(f.errorString().toStdString());
}
QJsonObject jsonFile(const QString& file) {
    if(!QFile::exists(file)) return {};
    auto doc=QJsonDocument::fromJson(readFile(file));
    if(!doc.isObject()) throw std::runtime_error(("JSON inválido em "+file).toStdString());
    return doc.object();
}
toml::table config(const QString& profile) {
    auto path=profile+"/config.toml";
    return QFile::exists(path)?toml::parse(readFile(path).toStdString()):toml::table{};
}
QString setting(const toml::table& cfg,const char* section,const char* field,const QString& fallback={}) {
    auto text=QString::fromStdString(cfg[section][field].value_or(std::string{})).trimmed();
    if(text.startsWith("~/")) text.replace(0,1,QDir::homePath());
    return text.isEmpty()?fallback:text;
}
QString recordings(const QString& profile) {
    auto fallback=recordingsDefault(profile);
    return setting(config(profile),"output","recordings_dir",fallback);
}

struct DB {
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> handle{nullptr,sqlite3_close};
    void check(int rc) {
        if(rc!=SQLITE_OK) throw std::runtime_error(handle?sqlite3_errmsg(handle.get()):"Erro ao abrir banco de dados");
    }
    explicit DB(const QString& file,bool meetings=false) {
        QDir().mkpath(QFileInfo(file).absolutePath());
        if(meetings) { index::Database init(file.toStdString()); }
        sqlite3* raw=nullptr;
        auto rc=sqlite3_open_v2(file.toUtf8().constData(),&raw,SQLITE_OPEN_CREATE|SQLITE_OPEN_READWRITE,nullptr);
        handle.reset(raw);
        check(rc);
        check(sqlite3_busy_timeout(raw,5000));
        run("PRAGMA foreign_keys=ON");
    }
    Rows run(const QString& sql,const QVariantList& args={}) {
        sqlite3_stmt* stmt=nullptr;
        auto rc=sqlite3_prepare_v2(handle.get(),sql.toUtf8().constData(),-1,&stmt,nullptr);
        std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)> guard(stmt,sqlite3_finalize);
        check(rc);
        if(args.size()!=sqlite3_bind_parameter_count(stmt)) throw std::logic_error("Número de parâmetros inválido");
        int i=0;
        for(const auto& val:args) {
            ++i;
            if(!val.isValid()) check(sqlite3_bind_null(stmt,i));
            else if(val.typeId()==QMetaType::QString) {
                auto bytes=val.toString().toUtf8();
                check(sqlite3_bind_text(stmt,i,bytes.constData(),int(bytes.size()),SQLITE_TRANSIENT));
            } else check(sqlite3_bind_int64(stmt,i,val.toLongLong()));
        }
        Rows rows;
        while((rc=sqlite3_step(stmt))==SQLITE_ROW) {
            Row row;
            for(int j=0;j<sqlite3_column_count(stmt);++j) {
                auto key=QString::fromUtf8(sqlite3_column_name(stmt,j));
                switch(sqlite3_column_type(stmt,j)) {
                case SQLITE_INTEGER: row[key]=qlonglong(sqlite3_column_int64(stmt,j)); break;
                case SQLITE_NULL: row[key]=QVariant{}; break;
                default: row[key]=QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(stmt,j))); break;
                }
            }
            rows.append(row);
        }
        if(rc!=SQLITE_DONE) check(rc);
        return rows;
    }
    Row one(const QString& sql,const QVariantList& args={}) { return run(sql,args).value(0); }
    template<class Fn> void transaction(Fn fn) {
        if(!sqlite3_get_autocommit(handle.get())) { fn(); return; }
        run("BEGIN IMMEDIATE");
        try { fn(); run("COMMIT"); }
        catch(...) { sqlite3_exec(handle.get(),"ROLLBACK",nullptr,nullptr,nullptr); throw; }
    }
};

class Window : public QDialog {
protected:
    QString profile;
    Tokens theme;
    ui::Handles controls;
    Window(QWidget* owner,const Tokens& t,const QString& p,const QString& title)
        : QDialog(owner,Qt::Window),profile(p),theme(t) {
        setWindowTitle("ScribaDev — "+title);
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowOpacity(.98);
    }
    template<class T> T* get(const char* key) {
        return static_cast<T*>(reinterpret_cast<QObject*>(controls.at(key)));
    }
    QLineEdit* line(const char* key) { return get<QLineEdit>(key); }
    QTreeWidget* tree(const char* key="_tree") { return get<QTreeWidget>(key); }
    QAbstractButton* button(const char* key) { return get<QAbstractButton>(key); }
    void rememberSplit(const char* key,const QString& stateKey,const QList<int>& defaults) {
        auto split=get<QSplitter>(key);
        auto file=profile+"/state.json";
        QByteArray saved;
        try {saved=QByteArray::fromBase64(jsonFile(file)["_geom_qt"].toObject()[stateKey].toString().toLatin1());}
        catch(const std::exception&) {}
        if(saved.isEmpty()||!split->restoreState(saved)) split->setSizes(defaults);
        auto timer=new QTimer(split);
        timer->setSingleShot(true);
        connect(split,&QSplitter::splitterMoved,split,[timer]{timer->start(500);});
        connect(timer,&QTimer::timeout,split,[split,file,stateKey]{
            try {
                auto state=jsonFile(file);
                auto map=state["_geom_qt"].toObject();
                map[stateKey]=QString::fromLatin1(split->saveState().toBase64());
                state["_geom_qt"]=map;
                writeFile(file,QJsonDocument(state).toJson());
            } catch(const std::exception& ex) {qWarning("%s",ex.what());}
        });
    }
    template<class Fn> void safe(Fn fn) {
        try { fn(); }
        catch(const std::exception& e) { QMessageBox::warning(this,windowTitle(),QString::fromUtf8(e.what())); }
    }
    template<class Fn> void bind(const char* key,Fn fn,QString image={}) {
        auto b=button(key);
        if(!image.isEmpty()) b->setIcon(icon(image));
        connect(b,&QAbstractButton::clicked,this,[this,fn]{safe(fn);});
    }
    bool confirm(const QString& msg) {
        return QMessageBox::question(this,windowTitle(),msg,QMessageBox::Yes|QMessageBox::No,QMessageBox::No)==QMessageBox::Yes;
    }
};
void suggest(const QString& profile,const QString& folder,const QJsonObject& meta);
#include "records_index.hpp"
#include "records_chat.hpp"
#include "records_voices.hpp"
#include "records_notes.hpp"
#include "records_hours.hpp"
}
#include "records_cli.hpp"
QVariantMap homeStats(const QString& profile) {
    DB db(profile+"/index.db",true);
    return db.one("SELECT COUNT(*) total,COUNT(DISTINCT NULLIF(client,'')) clients,COALESCE(SUM(duration_s),0) seconds FROM meetings WHERE status='done'");
}
QList<QVariantMap> pending(const QString& profile,int limit) {
    DB db(profile+"/index.db",true);
    auto days=pendingWindow(profile);
    QString query="SELECT a.*,m.title,m.client,m.folder,m.started_at FROM action_items a "
                  "JOIN meetings m ON a.meeting_id=m.id WHERE a.state='open'";
    QVariantList args;
    if(days) {
        query+=" AND m.started_at>=?";
        args<<QDateTime::currentDateTime().addDays(-days).toString(Qt::ISODate);
    }
    return db.run(query+" ORDER BY m.started_at DESC,a.position LIMIT ?",args<<limit);
}
QString askAI(const QString& profile,const QString& system,const QString& user,bool chat) {
    auto cfg=config(profile);
    auto provider=setting(cfg,"summary","provider","claude");
    auto model=chat?setting(cfg,"summary","chat_model"):QString();
    if(provider=="claude") {
        if(model.isEmpty()) model=setting(cfg,"summary","model","claude-sonnet-4-6");
        QProcess cli;
        auto env=QProcessEnvironment::systemEnvironment();
        env.insert("MAX_THINKING_TOKENS","0");
        cli.setProcessEnvironment(env);
        cli.start("claude",{"-p","--system-prompt",system.simplified(),"--tools","","--no-session-persistence","--model",model,"--output-format","text"});
        if(!cli.waitForStarted(5000)) throw std::runtime_error("CLI claude indisponível");
        cli.write(user.toUtf8());
        cli.closeWriteChannel();
        if(!cli.waitForFinished(300000)||cli.exitCode()!=0||cli.exitStatus()!=QProcess::NormalExit)
            throw std::runtime_error("Falha no Claude. Confira o login na CLI.");
        return QString::fromUtf8(cli.readAllStandardOutput()).trimmed();
    }
    bool openai=provider=="openai";
    if(!openai&&provider!="ollama") throw std::runtime_error("Provedor de IA indisponível");
    if(model.isEmpty()) model=setting(cfg,"summary",openai?"openai_model":"ollama_model",openai?"gpt-4o-mini":"llama3.1");
    auto base=setting(cfg,"summary",openai?"openai_base_url":"ollama_base_url",
                      setting(cfg,"summary","base_url",openai?"":"http://localhost:11434"));
    if(base.isEmpty()) throw std::runtime_error("Informe o endpoint OpenAI nas Configurações.");
    while(base.endsWith('/')) base.chop(1);
    auto key=openai?unprotect(setting(cfg,"summary","openai_api_key")):QString{};
    auto payload=http::payload(model.toStdString(),system.toStdString(),user.toStdString());
    auto sendRequest=[&]{
        return http::post((base+(openai?"/chat/completions":"/api/chat")).toStdString(),payload,key.toStdString(),300000);
    };
    // The CLI runs synchronously on the application thread. Qt's provider
    // transport requires a worker, as used by desktop actions.
    auto response=QThread::currentThread()==QCoreApplication::instance()->thread()
        ? std::async(std::launch::async,sendRequest).get() : sendRequest();
    if(!response.handled||response.status<200||response.status>=300||!response.error.empty())
        throw std::runtime_error("Falha na chamada de IA. "+response.error);
    return QString::fromStdString(http::answer(response.body,openai));
}
QWidget* notes(QWidget* owner,const Tokens& t,const QString& profile,const QString& folder) {
    return new Notes(owner,t,profile,folder);
}
QWidget* actions(QWidget* owner,const Tokens& t,const QString& profile) {
    return new Actions(owner,t,profile);
}
QWidget* timesheet(QWidget* owner,const Tokens& t,const QString& profile) {
    return new Hours(owner,t,profile);
}
void removeMeetingIndex(const QString& profile,const QString& folder) {
    DB db(profile+"/index.db",true);
    db.transaction([&]{eraseIndex(db,cleanFolder(folder));});
}
QWidget* verifyLedger(QWidget* owner,const Tokens& t,const QString& p) {
    Ledger db(p,config(p));
    auto cid=db.resolve("Vetra",true);
    db.project(cid,"123456",true);
    db.run("INSERT INTO entries(work_date,start_time,end_time,minutes,client_id,description,created_at,updated_at)"
           " VALUES('2026-07-13','08:00','13:00',300,?,'manha',?,?)",{cid,now(),now()});
    db.run("INSERT INTO entries(work_date,start_time,end_time,minutes,client_text,description,status,origin,meeting_started_at,created_at,updated_at)"
           " VALUES('2026-07-13','14:00','15:00',60,'Cliente Novo','call sugerida','suggested','scriba','2026-07-13T14:00:00',?,?)",{now(),now()});
    db.run("INSERT INTO entries(work_date,start_time,end_time,minutes,client_text,project_text,description,created_at,updated_at)"
           " VALUES('2026-07-14','09:00','10:00',60,'Delta Peças','MM03','dia seguinte',?,?)",{now(),now()});
    // Freeze the clock at the date of the reference captures in this fixture.
    // TimesheetWindowTests._data_window opens on that month, then refreshes
    // July rows without navigating. Interactive navigation updates both.
    auto panel=new Hours(owner,t,p,QDate(2026,12,29));
    panel->refreshRows(QDate(2026,7,1));
    return panel;
}
void indexMeeting(const QString& profile,const QString& folder) {
    DB db(profile+"/index.db",true);
    auto meta=updateIndex(db,folder);
    if(meta["status"]=="done") suggest(profile,folder,meta);
}
}
