// Editing and grouping both use the same draft. No database changes before Save.
struct TimeBlock {
    QString start,end;
    int minutes() const {
        auto from=QTime::fromString(start,"HH:mm"),to=QTime::fromString(end,"HH:mm");
        return from.isValid()&&to.isValid()&&start.size()==5&&end.size()==5?from.secsTo(to)/60:0;
    }
    QString label() const {return start+"-"+end;}
};
struct EntryDraft {
    QString date,client,project,description,location;
    bool overtime=false,compTime=false;
    QList<TimeBlock> blocks;
    void validate() const {
        if(overtime&&compTime) throw std::invalid_argument("Escolha hora extra ou horas a compensar.");
        if(!QDate::fromString(date,Qt::ISODate).isValid()) throw std::invalid_argument("Data inválida.");
        if(blocks.isEmpty()) throw std::invalid_argument("Informe o horário.");
        auto sorted=blocks;
        std::sort(sorted.begin(),sorted.end(),[](const TimeBlock& a,const TimeBlock& b){return a.start<b.start;});
        QString previous;
        for(const auto& b:sorted) {
            if(b.minutes()<=0) throw std::invalid_argument("Informe horários completos em HH:MM. O fim deve ser depois do início.");
            if(b.start<previous) throw std::invalid_argument("Os blocos de horário se sobrepõem.");
            previous=b.end;
        }
        if(client.trimmed().isEmpty()) throw std::invalid_argument("Informe o cliente.");
    }
    QStringList conflictsWith(Ledger& db,const Rows& exclude) const {
        QSet<qlonglong> ids;
        for(const auto& r:exclude) ids.insert(r["id"].toLongLong());
        QStringList conflicts;
        for(auto r:db.run("SELECT e.*,COALESCE(c.name,e.client_text) client FROM entries e LEFT JOIN clients c ON c.id=e.client_id "
                          "WHERE e.work_date=? AND e.status='confirmed' ORDER BY e.start_time",{date})) {
            if(ids.contains(r["id"].toLongLong())) continue;
            auto start=r["start_time"].toString(),end=r["end_time"].toString();
            for(auto b:blocks) if(b.start<end&&b.end>start) {
                conflicts<<start+"-"+end+"  "+r["client"].toString()+"  "+r["description"].toString().left(50);
                break;
            }
        }
        return conflicts;
    }
    void save(Ledger& db,const Row& primary,const Rows& grouped={}) const {
        validate();
        db.transaction([&]{
            auto cid=db.resolve(client,true);
            auto pid=db.project(cid,project,true);
            auto updated=now();
            for(int i=0;i<blocks.size();++i) {
                auto block=blocks.at(i);
                QVariantList args{date,block.start,block.end,block.minutes(),cid,QString{},pid,
                    pid.isValid()?QString{}:normalizedProject(project),description.simplified(),overtime,compTime,location,updated};
                if(i==0&&primary["id"].isValid()) {
                    db.run("UPDATE entries SET work_date=?,start_time=?,end_time=?,minutes=?,client_id=?,client_text=?,project_id=?,"
                           "project_text=?,description=?,overtime=?,comp_time=?,location=?,updated_at=?,status='confirmed' "
                           "WHERE id=? AND updated_at=? AND status<>'discarded'",args<<primary["id"]<<primary["updated_at"]);
                    if(sqlite3_changes(db.handle.get())!=1) throw std::runtime_error("Apontamento alterado. Atualize a grade e tente novamente.");
                } else {
                    db.run("INSERT INTO entries(work_date,start_time,end_time,minutes,client_id,client_text,project_id,project_text,"
                           "description,overtime,comp_time,location,updated_at,created_at) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)",args<<updated);
                }
            }
            for(const auto& r:grouped) if(r["id"]!=primary["id"]) {
                if(r["meeting_started_at"].isValid()||r["source_key"].isValid())
                    db.run("UPDATE entries SET status='discarded',updated_at=? WHERE id=? AND updated_at=? AND status<>'discarded'",
                           {updated,r["id"],r["updated_at"]});
                else db.run("DELETE FROM entries WHERE id=? AND updated_at=? AND status<>'discarded'",{r["id"],r["updated_at"]});
                if(sqlite3_changes(db.handle.get())!=1) throw std::runtime_error("Grupo alterado. Atualize a grade e tente novamente.");
            }
        });
    }
};

Row mergeEntries(Rows rows) {
    if(rows.size()<2) throw std::invalid_argument("Selecione dois ou mais apontamentos para agrupar.");
    std::stable_sort(rows.begin(),rows.end(),[](const Row& a,const Row& b){
        auto start=a["start_time"].toString(),other=b["start_time"].toString();
        return start==other?a["end_time"].toString()<b["end_time"].toString():start<other;
    });
    auto result=rows.first();
    QStringList descriptions;
    for(const auto& row:rows) {
        if(row["work_date"]!=result["work_date"]) throw std::invalid_argument("Selecione apontamentos do mesmo dia para agrupar.");
        auto name=row["client"].toString(),code=normalizedProject(row["project"].toString());
        if(result["client"].toString().isEmpty()) result["client"]=name;
        if(result["project"].toString().isEmpty()) result["project"]=code;
        if(!name.isEmpty()&&fold(name)!=fold(result["client"].toString())) throw std::invalid_argument("Agrupe só apontamentos do mesmo cliente.");
        if(!code.isEmpty()&&code!=normalizedProject(result["project"].toString())) throw std::invalid_argument("Agrupe só apontamentos da mesma OS.");
        if(row["end_time"].toString()>result["end_time"].toString()) result["end_time"]=row["end_time"];
        if(result["location"].toString().isEmpty()) result["location"]=row["location"];
        if(row["overtime"].toBool()) result["overtime"]=true;
        if(row["comp_time"].toBool()) result["comp_time"]=true;
        auto desc=row["description"].toString().trimmed();
        if(!desc.isEmpty()&&!descriptions.contains(desc,Qt::CaseInsensitive)) descriptions<<desc;
    }
    if(result["overtime"].toBool()) result["comp_time"]=false;
    result["description"]=descriptions.join("; ");
    return result;
}

class EntryEditor final:public QDialog {
    struct Interval {QWidget* row;QLineEdit* start;QLineEdit* end;};
    QList<Interval> intervals;
    QVBoxLayout* times=new QVBoxLayout;
    QDateEdit* date=new QDateEdit;
    QComboBox *company=new QComboBox,*project=new QComboBox,*location=new QComboBox;
    QPlainTextEdit* description=new QPlainTextEdit;
    QCheckBox* extra=new QCheckBox("hora extra");
    QCheckBox* comp=new QCheckBox("horas a compensar");
    QStringListModel* suggestions=new QStringListModel(this);
    QMap<QString,QString> names;
    QMap<QString,QStringList> active,inactive,history,descriptions;
    QMap<QString,QSet<QString>> owners;
    QString autoProject;
    Ledger& db;
    Rows excluded;
    void addBlock(QString from={},QString to={}) {
        auto row=new QWidget;
        auto layout=new QHBoxLayout(row);
        layout->setContentsMargins(0,0,0,0);
        layout->setSpacing(6);
        auto field=[](QString text,QString tip){
            auto edit=new QLineEdit;
            edit->setInputMask("99:99;_");
            edit->setFixedWidth(72);
            edit->setText(text);
            edit->setToolTip(tip);
            return edit;
        };
        auto start=field(from,"hora de início"),end=field(to,"hora de fim");
        layout->addWidget(start);
        layout->addWidget(new QLabel("até"));
        layout->addWidget(end);
        auto control=new QToolButton;
        bool first=intervals.isEmpty();
        control->setIcon(icon(first?"add":"subtract"));
        control->setCursor(Qt::PointingHandCursor);
        control->setObjectName(first?"addTimeBlock":"removeTimeBlock");
        control->setToolTip(first?"Adicionar outro bloco de horário (lançamento fracionado - ex.: 08:00-13:00 e 14:00-17:00, com o almoço no meio)":"Remover este bloco de horário");
        connect(control,&QToolButton::clicked,this,[this,first,row]{
            if(first) {addBlock();intervals.last().start->setFocus();return;}
            for(int i=0;i<intervals.size();++i) if(intervals[i].row==row) {intervals.removeAt(i);break;}
            times->removeWidget(row);
            row->hide();
            row->deleteLater();
        });
        layout->addWidget(control);
        layout->addStretch();
        times->addWidget(row);
        intervals.append(Interval{row,start,end});
    }
    QString canonical(QString text) const {return names.value(fold(text),text.simplified());}
    void loadHistory() {
        for(auto r:db.run("SELECT a.alias,c.name FROM client_aliases a JOIN clients c ON c.id=a.client_id WHERE c.active=1"))
            names[fold(r["alias"].toString())]=r["name"].toString();
        for(auto r:db.run("SELECT name FROM clients WHERE active=1 ORDER BY name COLLATE NOCASE")) {
            auto name=r["name"].toString();
            names[fold(name)]=name;
            company->addItem(name);
        }
        for(auto r:db.run("SELECT c.name,p.code,p.active FROM projects p JOIN clients c ON c.id=p.client_id WHERE c.active=1 ORDER BY p.code")) {
            auto key=fold(r["name"].toString()),code=normalizedProject(r["code"].toString());
            (r["active"].toBool()?active:inactive)[key]<<code;
            owners[code.toCaseFolded()].insert(key);
        }
        QSet<QString> known;
        for(auto r:db.run("SELECT COALESCE(c.name,e.client_text) client,COALESCE(p.code,e.project_text) project,e.description "
             "FROM entries e LEFT JOIN clients c ON c.id=e.client_id LEFT JOIN projects p ON p.id=e.project_id "
             "WHERE e.status='confirmed' ORDER BY work_date DESC,start_time DESC,e.id DESC")) {
            auto name=canonical(r["client"].toString());
            auto key=fold(name),code=normalizedProject(r["project"].toString()),desc=r["description"].toString().simplified();
            if(key.isEmpty()) continue;
            if(!known.contains(key)) {
                known.insert(key);
                if(!names.contains(key)) company->addItem(name);
                if(lastClient.isEmpty()) lastClient=name;
            }
            if(!code.isEmpty()) {
                owners[code.toCaseFolded()].insert(key);
                if(!history[key].contains(code,Qt::CaseInsensitive)&&!inactive[key].contains(code,Qt::CaseInsensitive))
                    history[key]<<code;
            }
            if(!desc.isEmpty()&&descriptions[key].size()<100&&!descriptions[key].contains(desc,Qt::CaseInsensitive))
                descriptions[key]<<desc;
        }
    }
    QString lastClient;
    void changeClient() {
        auto key=fold(canonical(company->currentText()));
        suggestions->setStringList(descriptions.value(key));
        if(!names.contains(key)&&!history.contains(key)&&!descriptions.contains(key)) return;
        auto current=project->currentText().trimmed();
        auto known=owners.value(normalizedProject(current).toCaseFolded());
        bool keep=!current.isEmpty()&&current!=autoProject&&(known.isEmpty()||known.contains(key));
        auto pool=names.contains(key)?active.value(key):history.value(key);
        auto options=pool;
        for(const auto& code:history.value(key)) if(!options.contains(code,Qt::CaseInsensitive)) options<<code;
        project->clear();
        project->addItems(options);
        autoProject=pool.size()==1?pool.first():QString();
        project->setCurrentText(keep?current:autoProject);
    }
    bool ask(const QString& message) {
        return QMessageBox::question(this,windowTitle(),message,QMessageBox::Yes|QMessageBox::No,QMessageBox::No)==QMessageBox::Yes;
    }
    void validateAndAccept() {
        try {
            auto result=fields();
            result.validate();
            if(!names.contains(fold(result.client))&&!ask("“"+result.client+"” não está no cadastro de clientes.\n\nCadastrar como cliente novo? "
                "(Se for outra grafia de um cliente existente, escolha Não e corrija o nome.)")) return;
            auto known=owners.value(normalizedProject(result.project).toCaseFolded());
            if(!known.isEmpty()&&!known.contains(fold(canonical(result.client)))) {
                QStringList other;
                for(auto key:known) other<<canonical(key);
                other.sort(Qt::CaseInsensitive);
                if(!ask("A OS "+result.project+" está associada a "+other.join(", ")+".\n\nSalvar mesmo assim?")) return;
            }
            auto conflicts=result.conflictsWith(db,excluded);
            if(!conflicts.isEmpty()&&!ask("Este horário se sobrepõe aos apontamentos abaixo.\n"+conflicts.join('\n')+
                    "\n\nAs horas vão contar em dobro. Salvar mesmo assim?")) return;
            accept();
        } catch(const std::exception& e) {QMessageBox::warning(this,windowTitle(),QString::fromUtf8(e.what()));}
    }
public:
    EntryEditor(QWidget* parent,Ledger& ledger,const toml::table& cfg,Row row,Rows grouped)
        :QDialog(parent),db(ledger),excluded(grouped) {
        bool adding=!row["id"].isValid();
        if(!adding&&excluded.isEmpty()) excluded<<row;
        setWindowTitle(adding?"Novo apontamento":"Editar apontamento");
        setMinimumWidth(560);
        auto layout=new QVBoxLayout(this);
        layout->setContentsMargins(16,14,16,12);
        layout->setSpacing(10);
        auto form=new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setHorizontalSpacing(12);
        form->setVerticalSpacing(8);
        date->setCalendarPopup(true);
        date->setDisplayFormat("dd/MM/yyyy");
        date->setDate(adding?QDate::currentDate():QDate::fromString(row["work_date"].toString(),Qt::ISODate));
        auto from=row["start_time"].toString(),to=row["end_time"].toString();
        if(adding) {
            from=db.one("SELECT MAX(end_time) last FROM entries WHERE work_date=? AND status<>'discarded'",{date->date().toString(Qt::ISODate)})["last"].toString();
            auto current=round_minutes(QTime::currentTime().msecsSinceStartOfDay()/60000,cfg["timesheet"]["round_minutes"].value_or(15),0);
            auto rounded=QTime(0,0).addSecs(60*current).toString("HH:mm");
            if(!from.isEmpty()&&rounded>from) to=rounded;
        }
        times->setSpacing(4);
        addBlock(from,to);
        company->setEditable(true);
        project->setEditable(true);
        loadHistory();
        company->setCurrentText(adding?setting(cfg,"timesheet","default_client",lastClient):row["client"].toString());
        changeClient();
        if(!row["project"].toString().isEmpty()) project->setCurrentText(row["project"].toString());
        connect(company,&QComboBox::currentTextChanged,this,[this]{changeClient();});
        description->setPlainText(row["description"].toString());
        description->setTabChangesFocus(true);
        description->setFixedHeight(description->fontMetrics().lineSpacing()*4+16);
        auto complete=new QCompleter(suggestions,this);
        complete->setCaseSensitivity(Qt::CaseInsensitive);
        complete->setFilterMode(Qt::MatchContains);
        complete->setWidget(description);
        connect(complete,qOverload<const QString&>(&QCompleter::activated),this,[this](QString selected) {
            QSignalBlocker block(description);
            description->setPlainText(selected);
            description->moveCursor(QTextCursor::End);
        });
        connect(description,&QPlainTextEdit::textChanged,this,[this,complete]{
            auto text=description->toPlainText().simplified();
            if(text.size()<2||!description->hasFocus()) {complete->popup()->hide();return;}
            complete->setCompletionPrefix(text);
            auto rect=description->cursorRect();
            rect.setWidth(description->viewport()->width());
            complete->complete(rect);
        });
        extra->setChecked(row["overtime"].toBool());
        location->addItems({"","Base","In Loco","Remoto"});
        location->setCurrentText(row["location"].toString());
        form->addRow("Data:",date);
        form->addRow("Horário:",times);
        form->addRow("Cliente:",company);
        form->addRow("Projeto:",project);
        form->addRow("Descrição:",description);
        form->addRow("Local:",location);
        comp->setChecked(!extra->isChecked()&&row["comp_time"].toBool());
        connect(extra,&QCheckBox::toggled,this,[this](bool on){if(on)comp->setChecked(false);});
        connect(comp,&QCheckBox::toggled,this,[this](bool on){if(on)extra->setChecked(false);});
        auto kinds=new QHBoxLayout;
        kinds->setSpacing(18);
        kinds->addWidget(extra);
        kinds->addWidget(comp);
        kinds->addStretch();
        form->addRow("",kinds);
        layout->addLayout(form);
        auto buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Save)->setText("Salvar");
        buttons->button(QDialogButtonBox::Cancel)->setText("Cancelar");
        connect(buttons,&QDialogButtonBox::accepted,this,[this]{validateAndAccept();});
        connect(buttons,&QDialogButtonBox::rejected,this,&QDialog::reject);
        layout->addWidget(buttons);
    }
    EntryDraft fields() const {
        EntryDraft result;
        result.date=date->date().toString(Qt::ISODate);
        result.client=company->currentText().simplified();
        result.project=project->currentText().trimmed();
        result.description=description->toPlainText().simplified();
        result.overtime=extra->isChecked();
        result.compTime=comp->isChecked();
        result.location=location->currentText();
        for(auto& interval:intervals) result.blocks.append(TimeBlock{interval.start->text(),interval.end->text()});
        return result;
    }
};
