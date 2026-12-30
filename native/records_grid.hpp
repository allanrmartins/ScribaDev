// Included by records.cpp in the records implementation namespace.
class Hours final : public Window {
    Ledger db;
    QDate month;
    Rows entries;
    QMap<QString,QString> marks;
    QListWidget* clients() { return get<QListWidget>("_reg_list"); }
    Row client() {
        auto item=clients()->currentItem();
        return item?item->data(Qt::UserRole).toMap():Row{};
    }
    Rows selection(const char* grid="_sug_tree") {
        Rows selected;
        for(auto item:tree(grid)->selectedItems()) {
            auto r=item->data(0,Qt::UserRole).toMap();
            if(!r.isEmpty()) selected<<r;
        }
        return selected;
    }
    Row current(const char* grid="_sug_tree") { return selection(grid).value(0); }
    void details() {
        auto r=client();
        auto id=r["id"];
        button("_deactivate_client")->setText(r["active"].toBool()?"Desativar":"Ativar");
        for(auto key:{"_deactivate_client","_merge_client","_rename_client","_project_btn","_alias_btn"})
            button(key)->setEnabled(id.isValid());
        auto aliases=get<QListWidget>("_alias_list"),projects=get<QListWidget>("_proj_list");
        aliases->clear();
        projects->clear();
        for(auto a:db.run("SELECT alias FROM client_aliases WHERE client_id=? ORDER BY alias",{id}))
            aliases->addItem(a["alias"].toString());
        for(auto p:db.run("SELECT * FROM projects WHERE client_id=? ORDER BY code",{id})) {
            auto text=p["code"].toString();
            if(!p["label"].toString().isEmpty()) text+="  -  "+p["label"].toString();
            if(!p["active"].toBool()) text+="  (inativa)";
            auto item=new QListWidgetItem(text,projects);
            item->setData(Qt::UserRole,p["id"]);
            if(!p["active"].toBool()) item->setForeground(QColor(recordToken(theme,"muted","#a39d91")));
        }
    }
    void registry(QVariant selected={}) {
        QSignalBlocker block(clients());
        if(!selected.isValid()) selected=client()["id"];
        clients()->clear();
        for(auto c:db.run("SELECT * FROM clients ORDER BY active DESC,name COLLATE NOCASE")) {
            auto item=new QListWidgetItem(c["name"].toString()+(c["active"].toBool()?"":"  (inativo)"),clients());
            item->setData(Qt::UserRole,c);
            if(c["id"]==selected) clients()->setCurrentItem(item);
        }
        if(!clients()->currentItem()) clients()->setCurrentRow(0);
        details();
    }
    void addClient(QString initial={},QVariant id={},QVariant entry={}) {
        bool ok=false;
        auto name=QInputDialog::getText(this,id.isValid()?"Renomear cliente":"Cadastrar cliente","Cliente",QLineEdit::Normal,initial,&ok).simplified();
        if(!ok||name.isEmpty()) return;
        db.transaction([&]{
            if(id.isValid()) db.run("UPDATE clients SET name=? WHERE id=?",{name,id});
            else id=db.resolve(name,true);
            if(!initial.isEmpty()&&fold(initial)!=fold(name))
                db.run("INSERT OR IGNORE INTO client_aliases(client_id,alias,alias_norm) VALUES(?,?,?)",{id,initial,fold(initial)});
            if(entry.isValid()) db.run("UPDATE entries SET client_id=?,updated_at=? WHERE id=?",{id,now(),entry});
        });
        registry(id);
        reload();
    }
    void seed() {
        auto rows=db.run("SELECT * FROM entries WHERE status='confirmed' AND (client_id IS NULL OR project_id IS NULL)");
        QStringList names;
        for(auto r:rows) if(!r["client_text"].toString().isEmpty()) names<<r["client_text"].toString();
        names.removeDuplicates();
        if(!confirm("Cadastrar clientes e projetos de "+QString::number(rows.size())+" apontamentos?\n"+names.mid(0,14).join(", "))) return;
        db.transaction([&]{
            for(auto r:rows) {
                auto c=r["client_id"],p=r["project_id"];
                if(!c.isValid()) c=db.resolve(r["client_text"].toString(),true);
                if(!p.isValid()) p=db.project(c,r["project_text"].toString(),true);
                db.run("UPDATE entries SET client_id=?,project_id=? WHERE id=?",{c,p,r["id"]});
            }
        });
        registry();
        reload();
    }
    void merge() {
        auto src=client();
        QStringList names;
        for(auto r:db.run("SELECT name FROM clients WHERE id<>? ORDER BY name",{src["id"]})) names<<r["name"].toString();
        if(names.isEmpty()) return;
        auto target=QInputDialog::getItem(this,"Mesclar cliente","Mesclar "+src["name"].toString()+" em",names,0,false);
        if(target.isEmpty()||!confirm("Transferir apontamentos, projetos e aliases para "+target+"?")) return;
        auto id=src["id"],dst=db.one("SELECT id FROM clients WHERE name=?",{target})["id"];
        db.transaction([&]{
            db.run("UPDATE entries SET client_id=? WHERE client_id=?",{dst,id});
            db.run("UPDATE client_aliases SET client_id=? WHERE client_id=?",{dst,id});
            for(auto r:db.run("SELECT * FROM projects WHERE client_id=?",{id})) {
                auto twin=db.project(dst,r["code"].toString());
                if(twin.isValid()) db.run("UPDATE entries SET project_id=? WHERE project_id=?",{twin,r["id"]});
                else db.run("UPDATE projects SET client_id=? WHERE id=?",{dst,r["id"]});
            }
            db.run("INSERT OR IGNORE INTO client_aliases(client_id,alias,alias_norm) VALUES(?,?,?)",{dst,src["name"],fold(src["name"].toString())});
            db.run("DELETE FROM clients WHERE id=?",{id});
        });
        registry(dst);
        reload();
    }
    void edit(Row row={},Rows grouped={}) {
        EntryEditor dialog(this,db,config(profile),row,grouped);
        if(dialog.exec()!=QDialog::Accepted) return;
        auto draft=dialog.fields();
        draft.save(db,row,grouped);
        auto date=QDate::fromString(draft.date,Qt::ISODate);
        month=date.addDays(1-date.day());
        registry();
        reload();
    }
    void group(const char* grid="_sug_tree") {
        auto selected=selection(grid);
        edit(mergeEntries(selected),selected);
    }
    void changeState(Rows rows,QString state) {
        if(rows.isEmpty()) return;
        if(state=="discarded"&&!confirm(QString("Excluir ou descartar %1 apontamento(s)?").arg(rows.size()))) return;
        if(state=="posted"||state=="confirmed") for(auto r:rows) {
            if(r["status"]=="suggested"&&r["client"].toString().trimmed().isEmpty()) {
                reload();
                throw std::invalid_argument("Informe o cliente da sugestão antes de confirmar.");
            }
        }
        db.transaction([&]{
            for(auto r:rows) {
                auto id=r["id"];
                if(state=="posted"||state=="unposted") {
                    bool posted=state=="posted";
                    if(!posted&&r["status"]=="suggested") continue;
                    db.run("UPDATE entries SET posted=?,posted_at=?,updated_at=?,status='confirmed' WHERE id=? AND status<>'discarded'",
                        {posted,posted?QVariant(now()):QVariant{},now(),id});
                } else if(state=="discarded"&&!r["meeting_started_at"].isValid()&&!r["source_key"].isValid())
                    db.run("DELETE FROM entries WHERE id=?",{id});
                else db.run("UPDATE entries SET status=?,updated_at=? WHERE id=?",{state,now(),id});
            }
        });
        reload();
    }
    void dayNote() {
        QDialog dlg(this);
        dlg.setWindowTitle("Marcar dia");
        auto form=new QFormLayout(&dlg);
        auto date=new QDateEdit(month);
        date->setCalendarPopup(true);
        date->setDisplayFormat("dd/MM/yyyy");
        auto field=new QLineEdit;
        field->setPlaceholderText("Feriado, férias…");
        auto key=[&]{return date->date().toString(Qt::ISODate);};
        field->setText(marks.value(key()));
        connect(date,&QDateEdit::dateChanged,&dlg,[&]{field->setText(marks.value(key()));});
        form->addRow("Data",date);
        form->addRow("Nota",field);
        auto box=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        form->addRow(box);
        connect(box,&QDialogButtonBox::accepted,&dlg,&QDialog::accept);
        connect(box,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
        if(dlg.exec()!=QDialog::Accepted) return;
        auto text=field->text().trimmed();
        if(text.isEmpty()) db.run("DELETE FROM day_notes WHERE work_date=?",{key()});
        else db.run("INSERT OR REPLACE INTO day_notes(work_date,note) VALUES(?,?)",{key(),text});
        month=date->date().addDays(1-date->date().day());
        reload();
    }
    void exportMonth() {
        auto folder=setting(config(profile),"timesheet","export_dir",QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)+"/ScribaDev/Apontamentos");
        QDir().mkpath(folder);
        auto name=QFileDialog::getSaveFileName(this,"Exportar Excel do mês",folder+"/Apontamentos "+month.toString("yyyy-MM")+".xlsx","Excel (*.xlsx)");
        if(!name.isEmpty()) writeFile(name,workbook(entries,marks));
    }
    QString dayLabel(const QString& date) {
        static const QStringList days{"seg","ter","qua","qui","sex","sáb","dom"};
        auto d=QDate::fromString(date,Qt::ISODate);
        return days.value(d.dayOfWeek()-1)+" "+d.toString("dd/MM");
    }
    QStringList cells(const Row& row) {
        auto client=row["client"].toString();
        return {row["start_time"].toString()+"-"+row["end_time"].toString(),hhmm(row["minutes"].toInt()),
            client.isEmpty()?"-":client,row["project"].toString(),row["description"].toString().trimmed(),
            row["overtime"].toBool()?"extra":row["comp_time"].toBool()?"compensar":""};
    }
    void postChecked() {
        Rows selected;
        auto queue=tree("_queue_tree");
        for(int i=0;i<queue->topLevelItemCount();++i) {
            auto group=queue->topLevelItem(i);
            for(int j=0;j<group->childCount();++j) {
                auto entry=group->child(j);
                if(entry->checkState(0)==Qt::Checked) selected<<entry->data(0,Qt::UserRole).toMap();
            }
        }
        if(!selected.isEmpty()) changeState(selected,"posted");
    }
    bool eventFilter(QObject* watched,QEvent* event) override {
        if(event->type()==QEvent::Wheel && watched==get<QComboBox>("_month_combo") &&
           !static_cast<QWidget*>(watched)->hasFocus()) {
            event->ignore();
            return true;
        }
        return Window::eventFilter(watched,event);
    }
    void reload(QDate today=QDate::currentDate()) {
        auto combo=get<QComboBox>("_month_combo");
        QSignalBlocker block(combo);
        combo->clear();
        for(int i=0;i<24;++i) {
            auto d=today.addMonths(-i);
            d=d.addDays(1-d.day());
            combo->addItem(d.toString("yyyy-MM"),d);
        }
        auto monthKey=month.toString("yyyy-MM");
        if(combo->findText(monthKey)<0) combo->addItem(monthKey,month);
        combo->setCurrentText(monthKey);
        refreshRows(month);
    }
public:
    void refreshRows(QDate period) {
        QSignalBlocker blockGrid(tree());
        auto monthKey=period.toString("yyyy-MM");
        QString query="SELECT e.*,COALESCE(c.name,e.client_text) client,COALESCE(p.code,e.project_text) project FROM entries e "
                      "LEFT JOIN clients c ON c.id=e.client_id LEFT JOIN projects p ON p.id=e.project_id ";
        auto pattern=monthKey+"-%";
        entries.clear();
        marks.clear();
        QMap<QString,Rows> days;
        for(auto r:db.run("SELECT * FROM day_notes WHERE work_date LIKE ?",{pattern})) {
            auto d=r["work_date"].toString();
            marks[d]=r["note"].toString();
            days.insert(d,{});
        }
        for(auto r:db.run(query+"WHERE status<>'discarded' AND work_date LIKE ? ORDER BY work_date,start_time,e.id",{pattern})) {
            days[r["work_date"].toString()]<<r;
            if(r["status"]=="confirmed") entries<<r;
        }
        tree()->clear();
        tree("_queue_tree")->clear();
        tree("_sug_tree")->clear();
        auto bold=font();
        bold.setBold(true);
        auto warn=QColor(recordToken(theme,"warn","#d9a441"));
        auto markExtra=[&](QTreeWidgetItem* item,const Row& r){
            if(!r["overtime"].toBool()&&!r["comp_time"].toBool()) return;
            item->setForeground(5,QColor(recordToken(theme,"info","#6a9ec9")));
            item->setFont(5,bold);
        };
        int total=0,pending=0,suggested=0;
        for(auto day=days.cend();day!=days.cbegin();) {
            --day;
            int sum=0,postedCount=0;
            auto header=new QTreeWidgetItem(tree(),QStringList{dayLabel(day.key()),"","","",marks.value(day.key()),"",""});
            header->setFont(0,bold);
            header->setFont(1,bold);
            std::vector<Entry> ranges;
            for(const auto& r:day.value()) {
                auto minutes=r["minutes"].toInt();
                bool posted=r["posted"].toBool(),proposed=r["status"]=="suggested";
                if(proposed) suggested+=minutes;
                else { sum+=minutes; if(!posted) pending+=minutes; }
                if(posted) ++postedCount;
                auto item=new QTreeWidgetItem(header,cells(r)<<QString());
                item->setData(0,Qt::UserRole,r);
                item->setToolTip(4,item->text(4));
                item->setCheckState(6,posted?Qt::Checked:Qt::Unchecked);
                if(proposed) for(int col=0;col<7;++col) item->setForeground(col,warn);
                markExtra(item,r);
                if(posted) for(int col=0;col<7;++col) item->setForeground(col,QColor(recordToken(theme,"muted","#a39d91")));
                ranges.push_back({{},r["start_time"].toString().toStdString(),r["end_time"].toString().toStdString()});
            }
            for(auto pair:conflicts(ranges)) {
                for(auto i:{pair.first,pair.second}) {
                    auto item=header->child(i),other=header->child(i==pair.first?pair.second:pair.first);
                    item->setFont(0,bold);
                    item->setForeground(0,QColor(recordToken(theme,"rec","#e5484d")));
                    item->setToolTip(0,(item->toolTip(0).isEmpty()?QString("Sobrepõe "):item->toolTip(0)+", ")+
                                         other->text(0)+" ("+other->text(2)+")");
                }
            }
            if(sum) header->setText(1,hhmm(sum));
            if(header->childCount()) header->setCheckState(6,postedCount==header->childCount()?Qt::Checked:postedCount?Qt::PartiallyChecked:Qt::Unchecked);
            total+=sum;
            header->setExpanded(true);
        }
        get<QLabel>("_footer")->setText(QString("%1: total %2  ·  lançado %3  ·  a lançar %4  ·  sugestões %5")
            .arg(monthKey,hhmm(total),hhmm(total-pending),hhmm(pending),hhmm(suggested)));
        auto proposals=db.run(query+"WHERE status='suggested' ORDER BY work_date DESC,start_time DESC,e.id");
        for(const auto& r:proposals) {
            auto origin=r["origin"].toString();
            auto fields=cells(r);
            auto client=r["client"].toString();
            if(!r["client_id"].isValid()) client=client.isEmpty()?"? sem cliente":"? "+client;
            auto item=new QTreeWidgetItem(tree("_sug_tree"),QStringList{
                r["work_date"].toString(),fields[0],fields[1],
                origin=="scriba"?"Call":origin=="claude"?"Claude":origin=="manual"?"Manual":origin=="import"?"Planilha":origin,
                client,fields[3].isEmpty()?"? sem OS":fields[3],fields[4]});
            item->setData(0,Qt::UserRole,r);
            if(!r["client_id"].isValid()) item->setForeground(4,warn);
            if(fields[3].isEmpty()) item->setForeground(5,warn);
        }
        auto outstanding=db.run(query+"WHERE status='confirmed' AND posted=0 ORDER BY work_date DESC,start_time,e.id");
        QTreeWidgetItem* queue=nullptr;
        QString date;
        for(const auto& r:outstanding) {
            if(!queue||date!=r["work_date"].toString()) {
                date=r["work_date"].toString();
                queue=new QTreeWidgetItem(tree("_queue_tree"),QStringList{dayLabel(date)});
                queue->setFont(0,bold);
            }
            auto item=new QTreeWidgetItem(queue,cells(r));
            item->setData(0,Qt::UserRole,r);
            item->setCheckState(0,Qt::Unchecked);
            markExtra(item,r);
            queue->setExpanded(true);
        }
        auto tabs=get<QTabWidget>("_tabs");
        tabs->setTabText(1,proposals.isEmpty()?"Sugestões":QString("Sugestões (%1)").arg(proposals.size()));
        tabs->setTabText(2,outstanding.isEmpty()?"A lançar":QString("A lançar (%1)").arg(outstanding.size()));
    }
    Hours(QWidget* owner,const Tokens& t,const QString& p,QDate today=QDate::currentDate()):
        Window(owner,t,p,"Apontamentos"),db(p,config(p)),month(today.addDays(1-today.day())) {
        setMinimumSize(820,560);
        new RememberGeometry(this,profile,"qt_timesheet",{150,110,1020,680});
        db.sync(p,config(p));
        controls=ui::records(uintptr_t(this),theme,1.,0,0,0);
        bind("_month_previous",[this]{month=month.addMonths(-1);reload();},"chevron-down");
        bind("_month_next",[this]{month=month.addMonths(1);reload();},"chevron-up");
        auto combo=get<QComboBox>("_month_combo");
        combo->setFocusPolicy(Qt::StrongFocus);
        combo->installEventFilter(this);
        connect(combo,&QComboBox::activated,this,[this,combo](int index){safe([&]{month=combo->itemData(index).toDate();reload();});});
        bind("_manual",[this]{edit();});
        button("_manual")->setIcon(icon("edit",recordToken(theme,"on_accent","#ffffff")));
        bind("_day",[this]{dayNote();});
        bind("_post",[this]{postChecked();});
        bind("_export",[this]{exportMonth();});
        bind("_b_accept",[this]{changeState(selection(),"confirmed");});
        bind("_b_edit",[this]{if(auto r=current();!r.isEmpty()) edit(r);});
        bind("_b_group",[this]{group();});
        bind("_b_discard",[this]{changeState(selection(),"discarded");});
        bind("_b_client",[this]{auto r=current();if(!r.isEmpty()) addClient(r["client"].toString(),{},r["id"]);});
        bind("_b_open",[this]{auto f=current()["meeting_folder"].toString();if(!f.isEmpty()) notes(this,theme,profile,f)->show();});
        bind("_new_client",[this]{addClient();});
        bind("_rename_client",[this]{auto r=client();addClient(r["name"].toString(),r["id"]);});
        bind("_deactivate_client",[this]{db.run("UPDATE clients SET active=1-active WHERE id=?",{client()["id"]});registry();});
        bind("_merge_client",[this]{merge();});
        bind("_seed",[this]{seed();});
        bind("_alias_btn",[this]{
            auto name=line("_alias_entry")->text().simplified();
            if(name.isEmpty()) return;
            auto id=client()["id"],other=db.resolve(name);
            if(other.isValid()&&other!=id) throw std::runtime_error("Esse alias pertence a outro cliente.");
            db.run("INSERT OR IGNORE INTO client_aliases(client_id,alias,alias_norm) VALUES(?,?,?)",{id,name,fold(name)});
            line("_alias_entry")->clear();
            details();
        });
        bind("_project_btn",[this]{
            db.project(client()["id"],line("_proj_code")->text(),true,line("_proj_label")->text().trimmed());
            line("_proj_code")->clear();
            line("_proj_label")->clear();
            details();
        });
        connect(clients(),&QListWidget::currentItemChanged,this,[this]{safe([&]{details();});});
        connect(line("_alias_entry"),&QLineEdit::returnPressed,button("_alias_btn"),&QAbstractButton::click);
        connect(line("_proj_code"),&QLineEdit::returnPressed,button("_project_btn"),&QAbstractButton::click);
        connect(line("_proj_label"),&QLineEdit::returnPressed,button("_project_btn"),&QAbstractButton::click);
        connect(tree("_sug_tree"),&QTreeWidget::itemSelectionChanged,this,[this]{
            auto r=current();
            button("_b_open")->setEnabled(r.isEmpty()||!r["meeting_started_at"].toString().isEmpty());
        });
        for(auto key:{Qt::Key_Delete,Qt::Key_Backspace}) new QShortcut(QKeySequence(key),tree(),[this]{
            safe([&]{changeState(selection("_tree"),"discarded");});
        },Qt::WidgetShortcut);
        connect(get<QListWidget>("_proj_list"),&QListWidget::itemDoubleClicked,this,[this](QListWidgetItem* item){
            safe([&]{db.run("UPDATE projects SET active=1-active WHERE id=?",{item->data(Qt::UserRole)});details();});
        });
        for(auto grid:{"_tree","_sug_tree","_queue_tree"})
            connect(tree(grid),&QTreeWidget::itemDoubleClicked,this,[this](QTreeWidgetItem* item,int col){
                auto r=item->data(0,Qt::UserRole).toMap();
                if(!r.isEmpty()&&(col!=6||item->treeWidget()!=tree())) safe([&]{edit(r);});
            });
        connect(tree(),&QTreeWidget::itemChanged,this,[this](QTreeWidgetItem* item,int col){
            if(col!=6) return;
            bool posted=item->checkState(col)==Qt::Checked;
            Rows rows;
            if(item->parent()) rows<<item->data(0,Qt::UserRole).toMap();
            else for(int i=0;i<item->childCount();++i) rows<<item->child(i)->data(0,Qt::UserRole).toMap();
            QTimer::singleShot(0,this,[this,rows,posted]{safe([&]{changeState(rows,posted?"posted":"unposted");});});
        });
        connect(tree(),&QTreeWidget::customContextMenuRequested,this,[this](QPoint point){
            auto rows=selection("_tree");
            if(rows.isEmpty()) return;
            QMenu menu(this);
            auto editAction=menu.addAction("Editar…");
            auto mergeAction=menu.addAction("Agrupar e aceitar…");
            mergeAction->setEnabled(rows.size()>=2);
            auto post=menu.addAction("Marcar como lançado"),unpost=menu.addAction("Marcar como não lançado");
            auto remove=menu.addAction("Excluir…");
            auto selected=menu.exec(tree()->viewport()->mapToGlobal(point));
            safe([&]{
                if(selected==editAction) edit(rows.first());
                else if(selected==mergeAction) edit(mergeEntries(rows),rows);
                else if(selected==post||selected==unpost) changeState(rows,selected==post?"posted":"unposted");
                else if(selected==remove) changeState(rows,"discarded");
            });
        });
        rememberSplit("_registry_split","qt_timesheet_split",{377,405});
        registry();
        reload(today);
        new QShortcut(QKeySequence(Qt::Key_F5),this,[this]{safe([&]{db.sync(profile,config(profile));registry();reload();});});
    }
};
