struct HourCommand {
    QStringList args;
    QString command;
    QString option(QString name,QString fallback={}) const {
        for(int i=2;i<args.size();++i) {
            if(args[i].startsWith(name+"=")) return args[i].mid(name.size()+1);
            if(args[i]!=name) continue;
            if(i+1>=args.size()||args[i+1].startsWith("--")) throw std::invalid_argument(("valor ausente para "+name).toStdString());
            return args[i+1].trimmed();
        }
        return fallback;
    }
    int save(Ledger& db) {
        bool automatic=command=="suggest";
        const bool extra=args.contains("--extra"),comp=args.contains("--compensar");
        if(extra&&comp) throw std::invalid_argument("Use --extra ou --compensar, apenas um.");
        if(automatic&&(extra||comp)) throw std::invalid_argument("Use as opções de horas com timesheet add.");
        auto date=option("--date",QDate::currentDate().toString(Qt::ISODate));
        auto start=option("--start"),end=option("--end");
        auto key=option("--key"),origin=option("--origin",automatic?"claude":"manual");
        auto name=option("--client").simplified(),code=normalizedProject(option("--project")),desc=option("--desc");
        if(automatic&&(key.isEmpty()||origin.isEmpty())) throw std::invalid_argument("sugestão sem chave ou origem");
        if(name.isEmpty()) throw std::invalid_argument("informe --client");
        if(!QDate::fromString(date,Qt::ISODate).isValid()||date.size()!=10) throw std::invalid_argument("data inválida (use AAAA-MM-DD)");
        auto a=QTime::fromString(start,"HH:mm"),b=QTime::fromString(end,"HH:mm");
        if(!a.isValid()||!b.isValid()||b<=a) throw std::invalid_argument("horário inválido (use HH:MM, fim após início)");
        auto minutes=a.secsTo(b)/60;
        auto client=db.resolve(name),project=db.project(client,code);
        if(client.isValid()) name=db.one("SELECT name FROM clients WHERE id=?",{client})["name"].toString();
        QVariant id;
        QString result;
        db.transaction([&]{
            auto existing=automatic?db.one("SELECT id,status FROM entries WHERE source_key=?",{key}):Row{};
            QVariantList values{date,start,end,minutes,client,client.isValid()?QString{}:name,project,project.isValid()?QString{}:code,desc};
            if(existing.isEmpty()) {
                db.run("INSERT INTO entries(work_date,start_time,end_time,minutes,client_id,client_text,project_id,project_text,description,"
                    "status,origin,source_key,overtime,comp_time,created_at,updated_at) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
                    values<<QString(automatic?"suggested":"confirmed")<<origin<<(automatic?QVariant(key):QVariant{})<<extra<<comp<<now()<<now());
                id=qlonglong(sqlite3_last_insert_rowid(db.handle.get()));
                result="created";
            } else {
                id=existing["id"];
                if(existing["status"]!="suggested") {result="skipped";return;}
                db.run("UPDATE entries SET work_date=?,start_time=?,end_time=?,minutes=?,client_id=?,client_text=?,project_id=?,project_text=?,"
                    "description=?,updated_at=? WHERE id=?",values<<now()<<id);
                result="updated";
            }
        });
        if(automatic||args.contains("--json")) {
            QJsonObject out{{"result",result},{"id",id.toLongLong()},{"client",name}};
            if(code.isEmpty()) out["last_project"]=db.one(
                "SELECT COALESCE(p.code,e.project_text) project FROM entries e LEFT JOIN projects p ON p.id=e.project_id "
                "WHERE e.status='confirmed' AND (e.client_id=? OR (e.client_id IS NULL AND e.client_text=? COLLATE NOCASE)) "
                "AND COALESCE(p.code,e.project_text)<>'' ORDER BY work_date DESC,start_time DESC LIMIT 1",{client,name})["project"].toString();
            return printJson(out);
        }
        if(!client.isValid()) printRecord("aviso: cliente '"+name+"' não cadastrado — gravado como texto cru (cadastre pela UI ou adicione um alias)");
        return printRecord("registrado #"+id.toString()+": "+date+" "+start+"-"+end+" ("+hhmm(minutes)+") "+name);
    }
    int list(Ledger& db,const toml::table& cfg) {
        auto month=option("--month",QDate::currentDate().toString("yyyy-MM"));
        if(month.size()!=7||!QDate::fromString(month+"-01",Qt::ISODate).isValid()) throw std::invalid_argument("mês inválido (use AAAA-MM)");
        bool suggested=args.contains("--suggested"),unposted=args.contains("--unposted"),exporting=command=="export";
        if(suggested&&unposted) throw std::invalid_argument("--suggested e --unposted não podem ser combinados");
        auto all=db.run("SELECT e.*,COALESCE(c.name,e.client_text) client,COALESCE(p.code,e.project_text) project "
            "FROM entries e LEFT JOIN clients c ON c.id=e.client_id LEFT JOIN projects p ON p.id=e.project_id "
            "WHERE work_date LIKE ? AND status<>'discarded' ORDER BY work_date,start_time,e.id",{month+"-%"});
        int total=0,posted=0,proposed=0;
        QMap<QString,int> byDay;
        Rows rows;
        for(auto r:all) {
            bool pending=r["status"]=="suggested";
            auto minutes=r["minutes"].toInt();
            if(pending) proposed+=minutes;
            else {
                total+=minutes;
                if(r["posted"].toBool()) posted+=minutes;
                byDay[r["work_date"].toString()]+=minutes;
            }
            if((pending&&(unposted||exporting))||(!pending&&suggested)||(unposted&&r["posted"].toBool())) continue;
            rows<<r;
        }
        if(exporting) {
            QMap<QString,QString> marks;
            for(auto r:db.run("SELECT * FROM day_notes WHERE work_date LIKE ?",{month+"-%"})) marks[r["work_date"].toString()]=r["note"].toString();
            if(rows.isEmpty()&&marks.isEmpty()) return printRecord("erro: nenhum apontamento em "+month+".",1);
            auto out=option("--out",setting(cfg,"timesheet","export_dir",QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)+"/ScribaDev/Apontamentos"));
            QDir().mkpath(out);
            auto stem=out+"/Apontamento_"+month,file=stem+".xlsx";
            for(int i=2;QFile::exists(file);++i) file=stem+"_"+QString::number(i)+".xlsx";
            writeFile(file,workbook(rows,marks));
            return printRecord("exportado: "+QDir::toNativeSeparators(file));
        }
        if(args.contains("--json")) {
            QJsonArray data;
            for(auto r:rows) data.append(QJsonObject::fromVariantMap(r));
            return printRecord(QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)));
        }
        if(rows.isEmpty()) return printRecord("nenhum apontamento em "+month+".");
        QString day;
        for(auto r:rows) {
            auto key=r["work_date"].toString();
            if(day!=key) {day=key;printRecord(day+(byDay.value(day)?"  ("+hhmm(byDay.value(day))+")":QString{}));}
            QStringList detail{r["client"].toString(),r["project"].toString(),r["description"].toString()};
            if(detail.first().isEmpty()) detail.first()="-";
            detail.removeAll("");
            printRecord("  "+r["start_time"].toString()+"-"+r["end_time"].toString()+"  "+hhmm(r["minutes"].toInt()).rightJustified(5)+
                "  "+detail.join("  ")+(r["overtime"].toBool()?" (extra)":r["comp_time"].toBool()?" (a compensar)":"")+(r["status"]=="suggested"?" [?]":r["posted"].toBool()?" [L]":""));
        }
        return printRecord(month+": total "+hhmm(total)+" | lançado "+hhmm(posted)+" | a lançar "+hhmm(total-posted)+" | sugestões "+hhmm(proposed));
    }
};
