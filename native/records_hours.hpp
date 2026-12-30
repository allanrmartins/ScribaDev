// Included by records.cpp in the records implementation namespace.
QString hhmm(int minutes) { return QString("%1:%2").arg(minutes/60).arg(minutes%60,2,10,QChar('0')); }
QString normalizedProject(QString code) {
    static const QRegularExpression prefix(R"(^(?:OC|OS|GAP)\s*[-:#.nº°]*\s*(\d+)$)",QRegularExpression::CaseInsensitiveOption);
    return code.trimmed().replace(prefix,"\\1");
}

struct Ledger : DB {
    explicit Ledger(const QString& profile,const toml::table& cfg)
        :DB(setting(cfg,"timesheet","db_path",profile+"/timesheet.db")) {
        auto version=one("PRAGMA user_version")["user_version"].toInt();
        if(version>4) throw std::runtime_error("O banco de apontamentos é de uma versão futura.");
        run("PRAGMA journal_mode=WAL");
        if(version<4) transaction([&]{
            int current=one("PRAGMA user_version")["user_version"].toInt();
            if(!current) {
                run(R"sql(CREATE TABLE clients (
        id         INTEGER PRIMARY KEY,
        name       TEXT NOT NULL UNIQUE COLLATE NOCASE,
        active     INTEGER NOT NULL DEFAULT 1,
        created_at TEXT NOT NULL
    ))sql");
                run(R"sql(CREATE TABLE client_aliases (
        id        INTEGER PRIMARY KEY,
        client_id INTEGER NOT NULL REFERENCES clients(id) ON DELETE CASCADE,
        alias     TEXT NOT NULL UNIQUE COLLATE NOCASE
    ))sql");
                run(R"sql(CREATE INDEX ix_alias_client ON client_aliases(client_id))sql");
                run(R"sql(CREATE TABLE projects (
        id        INTEGER PRIMARY KEY,
        client_id INTEGER NOT NULL REFERENCES clients(id) ON DELETE CASCADE,
        code      TEXT NOT NULL,
        label     TEXT NOT NULL DEFAULT '',
        active    INTEGER NOT NULL DEFAULT 1,
        UNIQUE (client_id, code)
    ))sql");
                run(R"sql(CREATE TABLE entries (
        id                 INTEGER PRIMARY KEY,
        work_date          TEXT NOT NULL,
        start_time         TEXT NOT NULL,
        end_time           TEXT NOT NULL,
        minutes            INTEGER NOT NULL,
        client_id          INTEGER REFERENCES clients(id) ON DELETE SET NULL,
        client_text        TEXT NOT NULL DEFAULT '',
        project_id         INTEGER REFERENCES projects(id) ON DELETE SET NULL,
        project_text       TEXT NOT NULL DEFAULT '',
        description        TEXT NOT NULL DEFAULT '',
        overtime           INTEGER NOT NULL DEFAULT 0,
        location           TEXT NOT NULL DEFAULT '',
        posted             INTEGER NOT NULL DEFAULT 0,
        posted_at          TEXT,
        status             TEXT NOT NULL DEFAULT 'confirmed',
        origin             TEXT NOT NULL DEFAULT 'manual',
        meeting_folder     TEXT,
        meeting_started_at TEXT,
        created_at         TEXT NOT NULL,
        updated_at         TEXT NOT NULL
    ))sql");
                run(R"sql(CREATE INDEX ix_entries_date   ON entries(work_date))sql");
                run(R"sql(CREATE INDEX ix_entries_status ON entries(status))sql");
                run(R"sql(CREATE INDEX ix_entries_posted ON entries(posted))sql");
                run(R"sql(CREATE UNIQUE INDEX ux_entries_meeting ON entries(meeting_started_at)
        WHERE meeting_started_at IS NOT NULL)sql");
                run(R"sql(CREATE TABLE day_notes (
        work_date TEXT PRIMARY KEY,
        note      TEXT NOT NULL
    ))sql");
            }
            if(current<2) {
                run("ALTER TABLE client_aliases ADD COLUMN alias_norm TEXT NOT NULL DEFAULT ''");
                for(auto r:run("SELECT id,alias FROM client_aliases"))
                    run("UPDATE client_aliases SET alias_norm=? WHERE id=?",{fold(r["alias"].toString()),r["id"]});
                run("CREATE INDEX ix_alias_norm ON client_aliases(alias_norm)");
            }
            if(current<3) {
                run("ALTER TABLE entries ADD COLUMN source_key TEXT");
                run("CREATE UNIQUE INDEX ux_entries_source ON entries(source_key) WHERE source_key IS NOT NULL");
            }
            if(current<4) {
                run("ALTER TABLE entries ADD COLUMN comp_time INTEGER NOT NULL DEFAULT 0");
                run("PRAGMA user_version=4");
            }
        });
    }
    QVariant resolve(QString name,bool create=false) {
        auto key=fold(name);
        if(key.isEmpty()) return {};
        for(auto r:run("SELECT * FROM clients ORDER BY active DESC,id"))
            if(fold(r["name"].toString())==key&&(create||r["active"].toBool())) return r["id"];
        auto alias=one("SELECT c.id FROM clients c JOIN client_aliases a ON a.client_id=c.id WHERE c.active=1 AND a.alias_norm=? ORDER BY a.id LIMIT 1",{key});
        if(!alias.isEmpty()) return alias["id"];
        if(!create) return {};
        run("INSERT INTO clients(name,created_at) VALUES(?,?)",{name.simplified(),now()});
        return qlonglong(sqlite3_last_insert_rowid(handle.get()));
    }
    QVariant project(QVariant client,QString code,bool create=false,QString label={}) {
        auto normalized=normalizedProject(code);
        if(!client.isValid()||normalized.isEmpty()) return {};
        for(auto r:run("SELECT * FROM projects WHERE client_id=?",{client}))
            if(normalizedProject(r["code"].toString())==normalized) return r["id"];
        if(!create) return {};
        run("INSERT INTO projects(client_id,code,label) VALUES(?,?,?)",{client,normalized,label});
        return qlonglong(sqlite3_last_insert_rowid(handle.get()));
    }
    // Sync only missing meetings when enabling the module on an existing profile.
    // Never rewrite suggested entries imported from another source.
    void sync(const QString& profile,const toml::table& cfg) {
        if(!cfg["timesheet"]["enabled"].value_or(false)||!cfg["timesheet"]["suggest"].value_or(true)
           ||!QFile::exists(profile+"/index.db")) return;
        DB history(profile+"/index.db",true);
        QSet<QString> seen;
        for(auto r:run("SELECT meeting_started_at FROM entries WHERE meeting_started_at IS NOT NULL"))
            seen.insert(r["meeting_started_at"].toString());
        auto data=history.run("SELECT started_at,ended_at,duration_s AS duration_seconds,client,title,meeting_title,folder "
                              "FROM meetings WHERE status='done' AND started_at<>'' ORDER BY started_at DESC");
        transaction([&]{
            for(auto r:data) {
                auto stamp=r["started_at"].toString();
                if(seen.contains(stamp)) continue;
                propose(QJsonObject::fromVariantMap(r),r["folder"].toString(),cfg);
                seen.insert(stamp);
            }
        });
    }
    void propose(const QJsonObject& meta,const QString& folder,const toml::table& cfg) {
        auto stamp=meta["started_at"].toString();
        auto start=QDateTime::fromString(stamp,Qt::ISODate),end=QDateTime::fromString(meta["ended_at"].toString(),Qt::ISODate);
        if(!start.isValid()||!end.isValid()) return;
        bool crossed=end.date()!=start.date();
        auto [a,b]=scriba::suggest(start.time().msecsSinceStartOfDay()/60000,end.time().msecsSinceStartOfDay()/60000,
           crossed,start.secsTo(end),meta["duration_seconds"].toDouble(),cfg["timesheet"]["min_meeting_minutes"].value_or(10),
           cfg["timesheet"]["round_minutes"].value_or(15));
        if(a<0||b<=a) return;
        auto title=meta["title"].toString().trimmed();
        if(title.isEmpty()) title=meta["meeting_title"].toString();
        if(crossed) title+=" [call cruzou a meia-noite - revisar fim]";
        auto name=meta["client"].toString().trimmed();
        run("INSERT INTO entries(work_date,start_time,end_time,minutes,client_id,client_text,description,status,origin,meeting_folder,"
            "meeting_started_at,created_at,updated_at) VALUES(?,?,?,?,?,?,?,'suggested','scriba',?,?,?,?) "
            "ON CONFLICT(meeting_started_at) WHERE meeting_started_at IS NOT NULL DO UPDATE SET "
            "work_date=excluded.work_date,start_time=excluded.start_time,end_time=excluded.end_time,minutes=excluded.minutes,"
            "client_id=excluded.client_id,client_text=excluded.client_text,description=excluded.description,"
            "meeting_folder=excluded.meeting_folder,updated_at=excluded.updated_at WHERE status='suggested'",
            {start.date().toString(Qt::ISODate),QTime(0,0).addSecs(a*60).toString("HH:mm"),QTime(0,0).addSecs(b*60).toString("HH:mm"),
            b-a,resolve(name),name,title,cleanFolder(folder),stamp,now(),now()});
    }
};
void suggest(const QString& profile,const QString& folder,const QJsonObject& meta) {
    auto cfg=config(profile);
    if(cfg["timesheet"]["enabled"].value_or(false)&&cfg["timesheet"]["suggest"].value_or(true)) {
        Ledger db(profile,cfg);
        db.propose(meta,folder,cfg);
    }
}
#include "records_xlsx.hpp"
#include "records_editor.hpp"
#include "records_grid.hpp"
