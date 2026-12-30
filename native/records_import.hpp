// OOXML import only reads the relevant XML parts in memory. No file extraction,
// external resources, formula evaluation or spreadsheet scripting.
#ifdef SCRIBA_HAS_ZIP_READER
struct Spreadsheet {
    QZipReader zip;
    QStringList strings;
    QMap<QString,QString> sheets;
    QDate epoch{1899,12,30};
    QSet<QString> names;
    static void validate(QXmlStreamReader& reader) {
        if(reader.hasError()) throw std::invalid_argument("XML inválido na planilha");
    }
    explicit Spreadsheet(QString file):zip(file) {
        if(!zip.isReadable()) throw std::invalid_argument("Planilha indisponível.");
        qint64 maxBytes=256*1024*1024;
        for(const auto& info:zip.fileInfoList()) {
            if(info.size<0||info.size>64*1024*1024||(maxBytes-=info.size)<0)
                throw std::invalid_argument("A planilha excede o limite de leitura.");
            names.insert(info.filePath);
        }
        QMap<QString,QString> targets;
        QXmlStreamReader relations(zip.fileData("xl/_rels/workbook.xml.rels"));
        while(!relations.atEnd()) {
            relations.readNext();
            if(!relations.isStartElement()||relations.name()!=u"Relationship") continue;
            auto attrs=relations.attributes();
            auto path=attrs.value("Target").toString();
            if(attrs.value("TargetMode")==u"External") continue;
            path=QDir::cleanPath(path.startsWith('/')?path.mid(1):"xl/"+path);
            if(path.startsWith("xl/worksheets/")) targets[attrs.value("Id").toString()]=path;
        }
        validate(relations);
        QXmlStreamReader book(zip.fileData("xl/workbook.xml"));
        while(!book.atEnd()) {
            book.readNext();
            if(!book.isStartElement()) continue;
            auto attrs=book.attributes();
            if(book.name()==u"workbookPr"&&(attrs.value("date1904")==u"1"||attrs.value("date1904")==u"true"))
                epoch=QDate(1904,1,1);
            if(book.name()!=u"sheet") continue;
            auto fileName=targets.value(attrs.value("r:id").toString());
            if(!fileName.isEmpty()) sheets.insert(attrs.value("name").toString(),fileName);
        }
        validate(book);
        if(sheets.isEmpty()) throw std::invalid_argument("Arquivo sem abas de apontamentos.");
        if(!names.contains("xl/sharedStrings.xml")) return;
        QXmlStreamReader table(zip.fileData("xl/sharedStrings.xml"));
        while(!table.atEnd()) {
            table.readNext();
            if(!table.isStartElement()) continue;
            if(table.name()==u"si") strings<<QString{};
            if(table.name()==u"t"&&!strings.isEmpty()) strings.last()+=table.readElementText();
        }
        validate(table);
    }
    QList<QStringList> rows(const QString& file) {
        QXmlStreamReader sheet(zip.fileData(file));
        QList<QStringList> out;
        QStringList row;
        while(!sheet.atEnd()) {
            sheet.readNext();
            if(sheet.isEndElement()&&sheet.name()==u"row") {
                out.append(row);
                if(out.size()>200000) throw std::invalid_argument("Número de linhas excedido.");
            }
            if(!sheet.isStartElement()) continue;
            if(sheet.name()==u"row") row=QStringList(10,QString());
            if(sheet.name()!=u"c"||row.size()!=10) continue;
            auto ref=sheet.attributes().value("r").toString();
            auto type=sheet.attributes().value("t").toString();
            if(ref.size()<2||!ref[1].isDigit()) continue;
            int column=ref.front().unicode()-'A';
            if(column<0||column>=10) continue;
            QString text;
            while(!sheet.atEnd()) {
                sheet.readNext();
                if(sheet.isEndElement()&&sheet.name()==u"c") break;
                if(sheet.isStartElement()&&(sheet.name()==u"t"||sheet.name()==u"v")) text+=sheet.readElementText();
            }
            if(type=="s") text=strings.value(text.toInt());
            row[column]=text.simplified();
        }
        validate(sheet);
        return out;
    }
    QDate day(QString cell) const {
        bool numeric=false;
        auto serial=cell.toDouble(&numeric);
        if(numeric&&serial>31&&serial<2958466) return epoch.addDays(qint64(serial));
        auto iso=QDate::fromString(cell.left(10),Qt::ISODate);
        if(iso.isValid()) return iso;
        return QDate::fromString(cell,"dd/MM/yyyy");
    }
    QDate month(const QString& title,const QList<QStringList>& rows) const {
        QDate iso=QDate::fromString(title+"-01",Qt::ISODate);
        if(iso.isValid()) return iso;
        int number=0,year=0;
        auto name=fold(title);
        QStringList months{"jan","fev","mar","abr","mai","jun","jul","ago","set","out","nov","dez"};
        for(int i=0;i<months.size();++i) if(name.contains(months[i])) {number=i+1;break;}
        if(!number&&name!="apontamentos") return {};
        auto match=QRegularExpression(R"(\d{4}|\d{2})").match(name);
        if(match.hasMatch()) {
            year=match.captured(0).toInt();
            if(year<100) year+=2000;
        }
        if(!year) {
            QMap<int,int> votes;
            int best=0;
            for(auto& r:rows) {
                auto d=day(r[0]);
                if(d.isValid()&&++votes[d.year()]>best) {
                    year=d.year();
                    best=votes[year];
                    if(!number) number=d.month();
                }
            }
        }
        return QDate(year,number,1);
    }
    static QTime time(QString cell) {
        bool numeric=false;
        double serial=cell.toDouble(&numeric);
        if(numeric&&serial>=0&&serial<2958466)
            return QTime(0,0).addSecs(int(std::round((serial-std::floor(serial))*86400)));
        auto clock=QTime::fromString(cell,"H:mm");
        return clock.isValid()?clock:QTime::fromString(cell,"H:mm:ss");
    }
};
int importWorkbook(Ledger& db,QString file,bool dry) {
    if(file.startsWith("~/")) file.replace(0,1,QDir::homePath());
    if(!QFileInfo(file).isFile()) return printRecord("erro: planilha não encontrada: "+file,2);
    Spreadsheet doc(file);
    int imported=0,duplicates=0,notesCount=0,ignored=0,adjusted=0;
    QSet<QString> known;
    QStringList skipped,report;
    report<<file+(dry?" - DRY-RUN (nada gravado)":" - importado");
    auto identity=[](QString date,QString start,QString end,QString name){return date+start+end+fold(name);};
    db.transaction([&]{
        for(auto r:db.run("SELECT work_date,start_time,end_time,COALESCE(c.name,e.client_text) client "
            "FROM entries e LEFT JOIN clients c ON e.client_id=c.id WHERE status<>'discarded'"))
            known.insert(identity(r["work_date"].toString(),r["start_time"].toString(),r["end_time"].toString(),r["client"].toString()));
        QMap<QString,QVariant> customers;
        for(auto it=doc.sheets.begin();it!=doc.sheets.end();++it) {
            auto rows=doc.rows(it.value());
            auto month=doc.month(it.key(),rows);
            if(!month.isValid()) {skipped<<it.key();continue;}
            QDate date;
            int before=imported;
            for(const auto& r:rows) {
                if(r[0]=="Data"||r[4]=="Cliente") continue;
                if(!r[0].isEmpty()) {
                    auto day=doc.day(r[0]);
                    int d=day.isValid()?day.day():r[0].section(QRegularExpression("[-/]"),0,0).toInt();
                    date=QDate(month.year(),month.month(),d);
                    if(day.isValid()&&date!=day) ++adjusted;
                    if(!date.isValid()) {++ignored;continue;}
                }
                auto start=doc.time(r[1]),end=doc.time(r[2]);
                if(r[4].isEmpty()&&r[6].isEmpty()&&!start.isValid()&&!end.isValid()) continue;
                auto key=date.toString(Qt::ISODate);
                if(date.isValid()&&!r[0].isEmpty()&&!r[4].isEmpty()&&r[1].isEmpty()&&r[2].isEmpty()) {
                    ++notesCount;
                    if(!dry) db.run("INSERT OR REPLACE INTO day_notes(work_date,note) VALUES(?,?)",
                        {key,r[4]+(r[6].isEmpty()?QString():" - "+r[6])});
                    continue;
                }
                auto a=start.toString("HH:mm"),b=end.toString("HH:mm");
                if(!date.isValid()||a.isEmpty()||b.isEmpty()||a>=b) {++ignored;continue;}
                auto customer=fold(r[4]);
                if(!customers.contains(customer)) customers[customer]=db.resolve(r[4]);
                auto client=customers[customer];
                auto name=client.isValid()?db.one("SELECT name FROM clients WHERE id=?",{client})["name"].toString():r[4];
                auto natural=identity(key,a,b,name);
                if(known.contains(natural)) {++duplicates;continue;}
                known.insert(natural);
                ++imported;
                if(dry) continue;
                auto project=db.project(client,r[5]);
                db.run("INSERT INTO entries(work_date,start_time,end_time,minutes,client_id,client_text,project_id,project_text,description,"
                       "overtime,comp_time,location,posted,origin,created_at,updated_at) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,'import',?,?)",
                       {key,a,b,QTime::fromString(a,"HH:mm").secsTo(QTime::fromString(b,"HH:mm"))/60,client,client.isValid()?QString{}:name,
                        project,project.isValid()?QString{}:r[5],r[6],!fold(r[7]).contains("compens")&&fold(r[7]).contains("extra"),
                        fold(r[7]).contains("compens"),r[8],fold(r[9])=="sim",now(),now()});
            }
            report<<QString("  %1  %2 apontamento(s)  (aba '%3')").arg(month.toString("yyyy-MM")).arg(imported-before).arg(it.key());
        }
    });
    report<<QString("total: %1 importado(s), %2 já existia(m), %3 dia(s) especial(is), %4 linha(s) ignorada(s)")
        .arg(imported).arg(duplicates).arg(notesCount).arg(ignored);
    if(adjusted) report<<"datas com mês/ano divergente da aba: "+QString::number(adjusted);
    if(!skipped.isEmpty()) report<<"abas puladas (não são mês): "+skipped.join(", ");
    return printRecord(report.join('\n'));
}
#endif
