// Small, uncompressed ZIP archive for OOXML. No private Qt headers or external tooling.
QByteArray archive(const QMap<QByteArray,QByteArray>& files) {
    QByteArray out,central;
    auto le=[](quint32 v,int count=4){
        QByteArray bytes;
        while(count--) { bytes.append(char(v&255));v>>=8; }
        return bytes;
    };
    for(auto i=files.begin();i!=files.end();++i) {
        auto& data=i.value();
        quint32 crc=0xffffffff;
        for(unsigned char c:data) {
            crc^=c;
            for(int bit=0;bit<8;++bit) crc=(crc>>1)^((crc&1)?0xedb88320U:0U);
        }
        auto header=le(20,2)+le(0)+le(0x00210000)+le(~crc)+le(quint32(data.size()))+le(quint32(data.size()))+le(quint32(i.key().size()),2)+le(0,2);
        central+=le(0x02014b50)+le(20,2)+header+QByteArray(10,'\0')+le(quint32(out.size()))+i.key();
        out+=le(0x04034b50)+header+i.key()+data;
    }
    return out+central+le(0x06054b50)+le(0)+le(files.size(),2)+le(files.size(),2)+le(central.size())+le(out.size())+le(0,2);
}
QByteArray workbook(const Rows& entries,const QMap<QString,QString>& notes) {
    if(entries.isEmpty()&&notes.isEmpty()) throw std::invalid_argument("Nenhum apontamento confirmado neste mês.");
    QMap<QByteArray,QByteArray> files;
    files["[Content_Types].xml"]=R"xml(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
<Default Extension="xml" ContentType="application/xml"/>
<Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>
<Override PartName="/xl/worksheets/sheet1.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>
<Override PartName="/xl/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml"/>
</Types>)xml";
    QByteArray relStart=R"xml(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">)xml";
    auto rel=[](int id,QByteArray type,QByteArray target){
        return "<Relationship Id=\"rId"+QByteArray::number(id)+"\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/"+
            type+"\" Target=\""+target+"\"/>";
    };
    files["_rels/.rels"]=relStart+rel(1,"officeDocument","xl/workbook.xml")+"</Relationships>";
    files["xl/_rels/workbook.xml.rels"]=relStart+rel(1,"worksheet","worksheets/sheet1.xml")+rel(2,"styles","styles.xml")+"</Relationships>";
    files["xl/workbook.xml"]=R"xml(<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"><sheets><sheet name="Apontamentos" sheetId="1" r:id="rId1"/></sheets></workbook>)xml";
    auto month=entries.isEmpty()?notes.firstKey().left(7):entries.first().value("work_date").toString().left(7);
    if(QDate::fromString(month+"-01",Qt::ISODate).isValid()) files["xl/workbook.xml"].replace("Apontamentos",month.toUtf8());
    files["xl/styles.xml"]=R"xml(<styleSheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">
<fonts count="1"><font><sz val="11"/><name val="Calibri"/></font></fonts>
<fills count="2"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill></fills>
<borders count="1"><border/></borders><cellStyleXfs count="1"><xf numFmtId="0"/></cellStyleXfs>
<cellXfs count="4"><xf numFmtId="0"/><xf numFmtId="15" applyNumberFormat="1"/><xf numFmtId="20" applyNumberFormat="1"/><xf numFmtId="46" applyNumberFormat="1"/></cellXfs>
<cellStyles count="1"><cellStyle name="Normal" xfId="0" builtinId="0"/></cellStyles></styleSheet>)xml";
    QString xml=R"xml(<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">
<sheetViews><sheetView workbookViewId="0"><pane ySplit="1" topLeftCell="A2" state="frozen"/></sheetView></sheetViews>
<cols><col min="1" max="6" width="16" customWidth="1"/><col min="7" max="7" width="55" customWidth="1"/><col min="8" max="13" width="15" customWidth="1"/></cols>
<sheetData><row r="1">)xml";
    int row=1;
    auto cell=[&](QChar c,QString value,int style=0,bool formula=false){
        xml+="<c r=\""+QString(c)+QString::number(row)+"\"";
        if(style) xml+=" s=\""+QString::number(style)+"\">"+(formula?"<f>"+value+"</f>":"<v>"+value+"</v>");
        else xml+=" t=\"inlineStr\"><is><t>"+value.remove(QRegularExpression("[\\x00-\\x08\\x0b\\x0c\\x0e-\\x1f]")).toHtmlEscaped()+"</t></is>";
        xml+="</c>";
    };
    int column='A';
    for(auto s:{"Data","Início","Fim","Total","Cliente","Projeto","Descrição","Responsavel","Local","","Total dia","Ñ Apontado ","Apontados"})
        cell(QChar(column++),s);
    xml+="</row>";
    QMap<QString,Rows> days;
    for(auto d:notes.keys()) days.insert(d,{});
    for(auto r:entries) days[r["work_date"].toString()].append(r);
    for(auto d=days.begin();d!=days.end();++d) {
        int first=row+1;
        for(int i=0;i<d.value().size()+int(notes.contains(d.key()));++i) {
            QString n=QString::number(++row);
            xml+="<row r=\""+n+"\">";
            cell('A',QString::number(QDate(1899,12,30).daysTo(QDate::fromString(d.key(),Qt::ISODate))),1);
            if(i==d.value().size()) cell('E',notes[d.key()]);
            else {
                auto r=d.value()[i];
                auto time=[&](QString k){ return QString::number(QTime::fromString(r[k].toString(),"HH:mm").msecsSinceStartOfDay()/86400000.,'g',15); };
                cell('B',time("start_time"),2);
                cell('C',time("end_time"),2);
                cell('D',"C"+n+"-B"+n,2,true);
                cell('E',r["client"].toString());
                cell('F',r["project"].toString());
                cell('G',r["description"].toString());
                if(r["overtime"].toBool()) cell('H',"hora extra");
                else if(r["comp_time"].toBool()) cell('H',"horas a compensar");
                cell('I',r["location"].toString());
                cell('J',r["posted"].toBool()?"SIM":"NÃO");
                if(i+1==d.value().size()) cell('K',"SUM(D"+QString::number(first)+":D"+n+")",3,true);
            }
            if(row==2) {
                cell('L',"SUMIF(J:J,\"NÃO\",D:D)",3,true);
                cell('M',"SUMIF(J:J,\"SIM\",D:D)",3,true);
            }
            xml+="</row>";
        }
    }
    xml+="</sheetData><dataValidations count=\"2\">";
    for(QString c:{"I","J"}) xml+="<dataValidation type=\"list\" allowBlank=\"1\" sqref=\""+c+"2:"+c+QString::number(std::max(row,2))+
        "\"><formula1>\""+(c=="I"?"Base,In Loco,Remoto":"SIM,NÃO")+"\"</formula1></dataValidation>";
    files["xl/worksheets/sheet1.xml"]=(xml+"</dataValidations></worksheet>").toUtf8();
    return archive(files);
}
