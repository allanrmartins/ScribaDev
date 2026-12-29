// Included from records.cpp under scriba::pure.
namespace {
int printRecord(const QString& message,int code=0) {
    auto bytes=(message+'\n').toUtf8();
    std::fwrite(bytes.constData(),1,size_t(bytes.size()),stdout);
    return code;
}
int printJson(const QJsonObject& data,int code=0) {
    return printRecord(QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)),code);
}
int showRecord(const QString& profile,const QStringList& args) {
    auto target=args.mid(1);
    bool transcript=target.removeAll("--transcript")>0,json=target.removeAll("--json")>0;
    if(target.size()!=1||target.first().isEmpty()) return printRecord("uso: scribadev show PASTA_OU_ID [--transcript] [--json]",2);
    auto folder=target.first();
    if(!QFileInfo(folder).isDir()&&folder.toLongLong()>0) {
        DB db(profile+"/index.db",true);
        folder=db.one("SELECT folder FROM meetings WHERE id=?",{folder.toLongLong()})["folder"].toString();
    }
    if(folder.isEmpty()||!QFileInfo(folder).isDir()) return printRecord("erro: pasta ou id de reunião não encontrado: "+target.first(),2);
    folder=cleanFolder(folder);
    if(!QFile::exists(folder+"/notas.md")) return printRecord("erro: a nota ainda não foi gerada (veja scribadev summarize)",1);
    auto md=QString::fromUtf8(readFile(folder+"/notas.md")).replace("\r\n","\n");
    auto summary=md.section("## Transcrição completa",0,0).trimmed();
    Note note(md);
    if(!json) {
        if(transcript) return printRecord(note.transcript.isEmpty()?"(a nota não tem a seção de transcrição completa)":note.transcript);
        return printRecord(summary.isEmpty()?md.trimmed():summary);
    }
    auto safeJson=[](const QString& file) {
        try {return jsonFile(file);} catch(const std::exception&) {return QJsonObject{};}
    };
    auto meta=safeJson(folder+"/meta.json");
    auto section=details(note,safeJson(folder+"/.actions.json"));
    QJsonObject result{{"folder",folder},{"summary",summary},{"action_items",section.items},
        {"participants",QJsonObject{{"present",section.present},{"mentioned",section.mentioned}}}};
    for(auto key:{"title","client","meeting_title","started_at","ended_at","status","export_path"}) result[key]=meta[key].toString().trimmed();
    auto duration=meta["duration_seconds"].toVariant().toDouble();
    result["duration_s"]=duration?QJsonValue(int(duration)):QJsonValue(QJsonValue::Null);
    if(transcript) result["transcript"]=note.transcript;
    return printJson(result);
}
QStringList meetingFolders(const QString& profile) {
    auto root=recordings(profile);
    if(!QFileInfo(root).isDir()||!QFileInfo(root).isReadable()) throw std::runtime_error("Pasta de gravações indisponível");
    QDirIterator iter(root,{"meta.json"},QDir::Files|QDir::NoSymLinks,QDirIterator::Subdirectories);
    QStringList folders;
    while(iter.hasNext()) folders<<QFileInfo(iter.next()).absolutePath();
    folders.sort();
    return folders;
}
int rebuild(const QString& profile) {
    auto folders=meetingFolders(profile);
    DB db(profile+"/index.db",true);
    int n=0;
    db.transaction([&]{
        db.run("DELETE FROM meetings_fts");
        db.run("DELETE FROM meetings");
        for(auto path:folders) if(!updateIndex(db,path).isEmpty()) ++n;
    });
    return printRecord(QString("índice reconstruído: %1 reunião(ões) indexada(s)").arg(n));
}
int snapshot(Ledger& db,const QString& profile,const toml::table& cfg) {
    auto directory=setting(cfg,"timesheet","backup_dir",profile+"/backups");
    auto file=directory+"/timesheet-"+QDate::currentDate().toString(Qt::ISODate)+".db";
    if(QFileInfo(file)==QFileInfo(setting(cfg,"timesheet","db_path",profile+"/timesheet.db")))
        throw std::runtime_error("O destino do backup é o banco original.");
    DB copy(file);
    auto backup=sqlite3_backup_init(copy.handle.get(),"main",db.handle.get(),"main");
    if(!backup) throw std::runtime_error("Falha ao iniciar backup.");
    int rc=sqlite3_backup_step(backup,-1);
    if(sqlite3_backup_finish(backup)!=SQLITE_OK||rc!=SQLITE_DONE) throw std::runtime_error("Falha ao salvar backup.");
    QDir dir(directory);
    auto old=dir.entryList({"timesheet-????-??-??.db"},QDir::Files|QDir::NoSymLinks,QDir::Name|QDir::Reversed);
    for(auto name:old.mid(10)) if(QDate::fromString(name.mid(10,10),Qt::ISODate).isValid()) dir.remove(name);
    return printRecord("backup gravado em "+QDir::toNativeSeparators(file));
}
#include "records_times_cli.hpp"
#include "records_import.hpp"
}
std::optional<int> recordsCli(const QString& profile,const QStringList& args) {
    auto verb=args.value(0),command=args.value(1);
    if(verb!="reindex"&&verb!="show"&&(verb!="timesheet"||command.isEmpty())) return {};
    try {
        if(verb=="show") return showRecord(profile,args);
        if(verb=="reindex") return rebuild(profile);
        if(command=="--help"||command=="-h") return printRecord("uso: scribadev timesheet {list,add,suggest,sync,backup,export,import}");
        auto cfg=config(profile);
        if(!cfg["timesheet"]["enabled"].value_or(false)) return printRecord("apontamento de horas não ativado — ligue com [timesheet] enabled = true no config.toml",2);
        if(command=="backup"&&!QFile::exists(setting(cfg,"timesheet","db_path",profile+"/timesheet.db")))
            return printRecord("nada para fazer backup — o banco ainda não existe.",1);
        Ledger db(profile,cfg);
        HourCommand handler{args,command};
        if(command=="list"||command=="export") return handler.list(db,cfg);
        if(command=="add"||command=="suggest") return handler.save(db);
        if(command=="backup") return snapshot(db,profile,cfg);
        if(command=="import") {
#ifdef SCRIBA_HAS_ZIP_READER
            auto files=args.mid(2);
            bool dry=files.removeAll("--dry-run")>0;
            if(files.size()!=1) return printRecord("uso: scribadev timesheet import PLANILHA.xlsx [--dry-run]",2);
            return importWorkbook(db,files.first(),dry);
#else
            return printRecord("Importação indisponível. Esta compilação do Qt não inclui o leitor ZIP.",1);
#endif
        }
        if(command=="sync") {
            auto before=db.one("SELECT count(*) n FROM entries")["n"].toInt();
            for(auto folder:meetingFolders(profile)) {
                if(QFile::exists(folder+"/.deleted")) continue;
                auto meta=jsonFile(folder+"/meta.json");
                if(!meta["test"].toBool()&&meta["status"]=="done") db.propose(meta,folder,cfg);
            }
            auto after=db.one("SELECT count(*) n FROM entries")["n"].toInt();
            return printRecord(QString("%1 sugestão(ões) nova(s) de apontamento").arg(after-before));
        }
        return printRecord("uso: scribadev timesheet {list,add,suggest,sync,backup,export,import}",2);
    } catch(const std::exception& e) {
        auto error=QString::fromUtf8(e.what());
        if(args.contains("--json")||command=="suggest") return printJson({{"error",error}},2);
        return printRecord("erro: "+error,2);
    }
}
