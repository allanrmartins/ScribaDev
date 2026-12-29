// Included by records.cpp in the records implementation namespace.
QString recordToken(const Tokens& theme,const char* key,const char* fallback="") {
    auto it=theme.find(key);
    return it==theme.end()?QString::fromUtf8(fallback):QString::fromStdString(it->second);
}
QString cleanFolder(const QString& folder) {
    return QDir::toNativeSeparators(QDir(folder).absolutePath());
}
struct Note {
    QString body, transcript;
    explicit Note(QString md={}) {
        static const QRegularExpression yaml(R"(\A---\n.*?\n---\n)",QRegularExpression::DotMatchesEverythingOption);
        static const QRegularExpression divider(R"((?im)^##\s+Transcrição completa[^\n]*\n?)");
        md.replace("\r\n","\n").remove(yaml);
        auto match=divider.match(md);
        body=md.left(match.hasMatch()?match.capturedStart():md.size()).trimmed();
        if(body.endsWith("\n---")) body.chop(4);
        if(match.hasMatch()) transcript=md.mid(match.capturedEnd()).trimmed();
    }
};

void eraseIndex(DB& db,const QString& folder) {
    db.run("DELETE FROM meetings_fts WHERE rowid=(SELECT id FROM meetings WHERE folder=?)",{folder});
    db.run("DELETE FROM meetings WHERE folder=?",{folder});
}

struct Details {
    QJsonArray present,mentioned,items;
};
Details details(const Note& note,const QJsonObject& state) {
    Details data;
    static const QRegularExpression actionHeader(R"(^pendencias?\s+e\s+acoes$)");
    static const QRegularExpression participant(R"(^[-*]\s+\*\*(.+?)\*\*\s*[—:–-]?\s*(.*)$)");
    static const QRegularExpression embedded(R"(^(Participante \d+)\s+\((.+)\)$)");
    static const QRegularExpression label(R"(^\*\*\[([^\]]+)\]\*{0,2}\s*(.*)$)");
    static const QRegularExpression quotes(R"(^["'“”‘’]+|["'“”‘’]+$)");
    static const QRegularExpression junk(R"(\[\d{1,2}:\d{2}(?::\d{2})?\]|[*\x60\[\]])");
    bool people=false,actionsSection=false,mentioned=false;
    for(auto s:note.body.split('\n')) {
        s=s.trimmed();
        if(s.startsWith("## ")) {
            auto name=fold(s.mid(3));
            people=name.startsWith("participantes");
            mentioned=false;
            actionsSection=actionHeader.match(name).hasMatch();
        } else if(people) {
            if(s.startsWith("###")||s.startsWith("**")) {
                mentioned=fold(s).contains("mencionad");
                continue;
            }
            auto m=participant.match(s);
            if(!m.hasMatch()) continue;
            auto name=m.captured(1).trimmed(),role=m.captured(2).trimmed();
            auto named=embedded.match(name);
            if(named.hasMatch()) {
                name=named.captured(1);
                role=named.captured(2)+" ("+(role.isEmpty()?QString("presente"):role)+")";
            }
            if(mentioned) data.mentioned.append(name);
            else data.present.append(QJsonObject{{"name",name},{"role",role}});
        } else if(actionsSection&&(s.startsWith("- ")||s.startsWith("* "))) {
            auto raw=s.mid(2).trimmed();
            if(raw.isEmpty()||raw.startsWith("nada identificad",Qt::CaseInsensitive)) continue;
            auto normalized=QString(raw).remove(junk).toLower().simplified();
            auto key=QString::fromLatin1(QCryptographicHash::hash(normalized.toUtf8(),QCryptographicHash::Sha1).toHex().left(12));
            auto tag=label.match(raw);
            auto text=(tag.hasMatch()?tag.captured(2):raw).remove("**").trimmed();
            QString status=state[key].toBool()?QString("done"):state[key].toString();
            if(status!="done"&&status!="dismissed"&&status!="archived") status="open";
            data.items.append(QJsonObject{{"key",key},{"raw",raw},{"label",tag.captured(1).trimmed().remove(quotes)},
                                          {"text",text},{"state",status}});
        }
    }
    return data;
}

QJsonObject updateIndex(DB& db,const QString& path) {
    auto folder=cleanFolder(path);
    auto meta=jsonFile(folder+"/meta.json");
    if(meta.isEmpty()||meta["test"].toBool()||QFile::exists(folder+"/.deleted")) return {};
    QString md=folder+"/notas.md";
    Note note(QFile::exists(md)?QString::fromUtf8(readFile(md)):QString{});
    auto state=jsonFile(folder+"/.actions.json");
    auto value=[&](const char* key){return meta[key].toString().trimmed();};
    auto info=details(note,state);
    db.transaction([&]{
        eraseIndex(db,folder);
        auto duration=meta["duration_seconds"].toVariant();
        db.run("INSERT INTO meetings(folder,started_at,ended_at,duration_s,status,title,client,meeting_title,export_path,indexed_at)"
               " VALUES(?,?,?,?,?,?,?,?,?,?)",{folder,value("started_at"),value("ended_at"),
               duration.isValid()?QVariant(int(duration.toDouble())):QVariant{},value("status"),value("title"),value("client"),
               value("meeting_title"),value("export_path"),now()});
        QVariant id=qlonglong(sqlite3_last_insert_rowid(db.handle.get()));
        QStringList names;
        for(auto participant:info.present) {
            auto rec=participant.toObject();
            names<<rec["name"].toString();
            db.run("INSERT INTO participants(meeting_id,name,role,kind) VALUES(?,?,?,'present')",
                   {id,names.last(),rec["role"].toString()});
        }
        for(auto name:info.mentioned) {
            names<<name.toString();
            db.run("INSERT INTO participants(meeting_id,name,role,kind) VALUES(?,?,'','mentioned')",{id,names.last()});
        }
        int position=0;
        for(auto item:info.items) {
            auto rec=item.toObject().toVariantMap();
            db.run("INSERT INTO action_items(meeting_id,key,label,text,state,position) VALUES(?,?,?,?,?,?)",
                   {id,rec["key"],rec["label"],rec["text"],rec["state"],position++});
        }
        db.run("INSERT INTO meetings_fts(rowid,title,client,participants,body,transcript) VALUES(?,?,?,?,?,?)",
            {id,value("title"),value("client"),names.join(' '),note.body,note.transcript});
    });
    return meta;
}

int labelRank(const QString& label) {
    auto upper=label.toUpper();
    if(upper.contains("BLOQUEANTE")||upper.contains("BLOCK")) return 0;
    if(upper.contains("ABERTO")||upper.contains("OPEN")) return 1;
    return label.trimmed().isEmpty()?3:2;
}

int pendingWindow(const QString& profile) {
    return std::clamp(config(profile)["ui"]["pending_window_days"].value_or(30),0,365000);
}

// One sidecar write per meeting, including bulk archive. A stale row cannot
// resurrect a removed note or replace a newer state from another open window.
int setActionState(DB& db,const QString& folder,const Rows& rows,const QString& target) {
    int updated=0;
    db.transaction([&]{
        auto file=folder+"/.actions.json";
        auto saved=jsonFile(file);
        for(const auto& r:rows) {
            auto key=r["key"].toString();
            auto current=saved[key].toBool()?QString("done"):saved[key].toString("open");
            if(current!="done"&&current!="dismissed"&&current!="archived") current="open";
            if(r["state"].toString()!=current||current==target) continue;
            db.run("UPDATE action_items SET state=? WHERE key=? AND state=? AND meeting_id=(SELECT id FROM meetings WHERE folder=?)",
                   {target,key,current,folder});
            if(sqlite3_changes(db.handle.get())==0) continue;
            if(target=="open") saved.remove(key); else saved[key]=target;
            ++updated;
        }
        if(updated) writeFile(file,QJsonDocument(saved).toJson());
    });
    return updated;
}

class Actions final : public Window {
    DB db;
    QComboBox *customer=new QComboBox,*sort=new QComboBox;
    QButtonGroup* filters=new QButtonGroup(this);
    QScrollArea* scroll=new QScrollArea;
    QLineEdit* search=new QLineEdit;
    QLabel* count=new QLabel;
    QStringList keys={"open","open","done","dismissed","archived"};
    QStringList empty={"Nenhuma pendência ativa. ✓","Nenhuma pendência bloqueante.",
                       "Nada resolvido ainda.","Nada dispensado.","Nada arquivado."};
    void reveal(const QString& folder) {
        auto win=notes(this,theme,profile,folder);
        win->show();
        if(auto view=win->findChild<QTextBrowser*>()) {
            auto cursor=view->document()->find(QRegularExpression("(?i)pend[êe]ncias? e a[çc][õo]es"));
            if(!cursor.isNull()) {
                view->setTextCursor(cursor);
                view->ensureCursorVisible();
            }
        }
    }
    QLabel* link(const QString& title,const QString& folder,QString color) {
        auto label=new QLabel;
        label->setTextFormat(Qt::RichText);
        label->setTextInteractionFlags(Qt::LinksAccessibleByMouse|Qt::LinksAccessibleByKeyboard);
        label->setWordWrap(true);
        label->setCursor(Qt::PointingHandCursor);
        label->setText("<a href='open' style='color:"+color+"; text-decoration:none;'>"+title.toHtmlEscaped()+"</a>");
        connect(label,&QLabel::linkActivated,this,[this,folder]{safe([&]{reveal(folder);});});
        return label;
    }
    void change(const Row& row,const QString& status) {
        safe([&]{setActionState(db,row["folder"].toString(),{row},status);});
        safe([&]{refresh();});
    }
    void addTask(QVBoxLayout* layout,const Row& row) {
        auto state=row["state"].toString();
        auto label=row["label"].toString();
        auto item=new QWidget;
        auto line=new QHBoxLayout(item);
        line->setContentsMargins(14,1,4,1);
        line->setSpacing(8);
        auto checked=new QCheckBox;
        checked->setObjectName("actionDone");
        checked->setAccessibleName("Resolver "+row["text"].toString());
        checked->setChecked(state=="done");
        checked->setCursor(Qt::PointingHandCursor);
        checked->setFixedWidth(24);
        connect(checked,&QCheckBox::clicked,this,[this,row](bool on){change(row,on?"done":"open");});
        line->addWidget(checked,0,Qt::AlignTop);
        auto muted=recordToken(theme,"muted","#a39d91");
        if(!label.isEmpty()) {
            auto rank=labelRank(label);
            auto bg=rank==0?recordToken(theme,"rec","#e5484d"):rank==1?recordToken(theme,"warn","#d9a441"):recordToken(theme,"field","#34322c");
            auto fg=rank==0?recordToken(theme,"on_accent","#fff"):rank==1?recordToken(theme,"on_highlight","#222"):muted;
            auto chip=new QLabel;
            chip->setTextFormat(Qt::PlainText);
            chip->setText(label.section(' ',0,0).toUpper());
            chip->setToolTip(label.toHtmlEscaped());
            chip->setObjectName("hubLabelChip");
            chip->setStyleSheet(QString("QLabel#hubLabelChip { background:%1; color:%2; border-radius:9px; padding:1px 8px; font-size:%3pt; }")
                .arg(bg,fg,recordToken(theme,"font_size_small","9")));
            line->addWidget(chip,0,Qt::AlignTop);
        }
        auto text=link(row["text"].toString(),row["folder"].toString(),state=="open"?recordToken(theme,"text","#ece9e3"):muted);
        text->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        auto font=text->font();
        font.setStrikeOut(state=="done");
        text->setFont(font);
        text->setToolTip(row["text"].toString().toHtmlEscaped());
        line->addWidget(text,1);
        auto action=new QToolButton;
        bool reopen=state=="dismissed"||state=="archived";
        action->setObjectName(reopen?"actionReopen":"actionDismiss");
        action->setIcon(icon(reopen?"refresh":"dismiss"));
        action->setIconSize({15,15});
        action->setToolTip(reopen?"Reabrir (voltar para ativa)":"Dispensar (falso-positivo)");
        action->setCursor(Qt::PointingHandCursor);
        connect(action,&QToolButton::clicked,this,[this,row,reopen]{change(row,reopen?"open":"dismissed");});
        line->addWidget(action,0,Qt::AlignTop);
        layout->addWidget(item);
    }
    void refresh() {
        int filter=filters->checkedId();
        auto needle=fold(search->text());
        auto rows=db.run("SELECT a.*,m.title,m.client,m.folder,m.started_at FROM action_items a "
            "JOIN meetings m ON a.meeting_id=m.id WHERE a.state=? ORDER BY m.started_at DESC,m.id,a.position",{keys.at(filter)});
        QList<Rows> groups;
        int shown=0;
        for(const auto& row:rows) {
            if(customer->currentIndex()>0&&row["client"].toString()!=customer->currentText()) continue;
            auto label=row["label"].toString();
            if(filter==1&&labelRank(label)!=0) continue;
            if(!needle.isEmpty()&&!fold(row["text"].toString()+" "+label).contains(needle)) continue;
            if(groups.isEmpty()||groups.last().first()["folder"]!=row["folder"]) groups.append(Rows{});
            groups.last().append(row);
            ++shown;
        }
        if(sort->currentIndex()==1) {
            auto less=[](const Row& a,const Row& b){return labelRank(a["label"].toString())<labelRank(b["label"].toString());};
            for(auto& group:groups) std::stable_sort(group.begin(),group.end(),less);
            std::stable_sort(groups.begin(),groups.end(),[&](const Rows& a,const Rows& b){return less(a.first(),b.first());});
        }
        auto body=new QWidget;
        auto layout=new QVBoxLayout(body);
        for(const auto& group:groups) {
            const auto& row=group.first();
            auto date=QDateTime::fromString(row["started_at"].toString(),Qt::ISODate);
            QStringList bits{row["title"].toString(),date.toString("dd/MM HH:mm")};
            if(!row["client"].toString().trimmed().isEmpty()) bits<<row["client"].toString();
            auto heading=link(bits.join("  ·  "),row["folder"].toString(),recordToken(theme,"accent_hover","#d27245"));
            heading->setStyleSheet(QString("font-weight:bold; font-size:%1pt;").arg(recordToken(theme,"font_size_small","9").toInt()+1));
            layout->addWidget(heading);
            for(const auto& task:group) addTask(layout,task);
        }
        if(!shown) {
            auto message=new QLabel(empty.at(filter));
            message->setProperty("role","muted");
            layout->addWidget(message);
        }
        layout->addStretch();
        count->setText(QString("%1 item(ns)").arg(shown));
        // Keep a clicked checkbox alive until its signal returns.
        if(auto old=scroll->takeWidget()) {old->hide();old->deleteLater();}
        scroll->setWidget(body);
    }
    void archive() {
        auto days=pendingWindow(profile);
        if(!days) {
            QMessageBox::information(this,"Arquivar antigas","O recorte está desligado (0 dias). Ajuste em Configurações.");
            return;
        }
        auto cutoff=QDateTime::currentDateTime().addDays(-days);
        QMap<QString,Rows> groups;
        int n=0;
        for(auto row:db.run("SELECT a.*,m.folder,m.started_at FROM action_items a JOIN meetings m ON m.id=a.meeting_id WHERE a.state='open'")) {
            auto date=QDateTime::fromString(row["started_at"].toString(),Qt::ISODate);
            if(!date.isValid()||date>=cutoff) continue;
            groups[row["folder"].toString()].append(row);
            ++n;
        }
        if(!n) {
            QMessageBox::information(this,"Arquivar antigas",QString("Nenhuma pendência ativa em reuniões com mais de %1 dias.").arg(days));
            return;
        }
        if(!confirm(QString("Arquivar %1 pendência(s) de reuniões com mais de %2 dias?\nFicam recuperáveis no filtro Arquivadas.").arg(n).arg(days))) return;
        for(auto it=groups.cbegin();it!=groups.cend();++it) setActionState(db,it.key(),it.value(),"archived");
        refresh();
    }
public:
    Actions(QWidget* owner,const Tokens& t,const QString& p):Window(owner,t,p,"Pendências"),db(p+"/index.db",true) {
        setMinimumSize(600,460);
        new RememberGeometry(this,profile,"action_hub",{160,120,660,560});
        auto layout=new QVBoxLayout(this);
        auto head=new QHBoxLayout;
        auto title=new QLabel("Pendências");
        title->setStyleSheet("font-size:15pt;font-weight:bold;");
        count->setProperty("role","muted");
        head->addWidget(title);
        head->addWidget(count);
        head->addStretch();
        auto old=new QPushButton("Arquivar antigas");
        old->setCursor(Qt::PointingHandCursor);
        connect(old,&QPushButton::clicked,this,[this]{safe([&]{archive();});});
        head->addWidget(old);
        layout->addLayout(head);
        auto chips=new QHBoxLayout;
        chips->setSpacing(6);
        int index=0;
        for(auto label:{"Ativas","Bloqueantes","Resolvidas","Dispensadas","Arquivadas"}) {
            auto chip=new QPushButton(label);
            chip->setObjectName("hubChip");
            chip->setCursor(Qt::PointingHandCursor);
            chip->setCheckable(true);
            chip->setStyleSheet(QString("QPushButton#hubChip {padding:3px 12px;border-radius:%1px;border:1px solid %2;background:%3;color:%4;}"
                "QPushButton#hubChip:checked {background:%5;color:%6;border-color:%5;}")
                .arg(recordToken(theme,"radius","9"),recordToken(theme,"border","#454545"),recordToken(theme,"field","#34322c"),
                     recordToken(theme,"muted","#a39d91"),recordToken(theme,"accent","#c0593c"),recordToken(theme,"on_accent","#fff")));
            filters->addButton(chip,index++);
            chips->addWidget(chip);
        }
        filters->button(0)->setChecked(true);
        chips->addStretch();
        layout->addLayout(chips);
        auto tools=new QHBoxLayout;
        tools->setSpacing(8);
        customer->setObjectName("actionClient");
        customer->addItem("Todos os clientes");
        for(auto row:db.run("SELECT DISTINCT client FROM meetings JOIN action_items ON meetings.id=meeting_id WHERE client<>'' ORDER BY client COLLATE NOCASE"))
            customer->addItem(row["client"].toString());
        tools->addWidget(new QLabel("Cliente:"));
        tools->addWidget(customer);
        sort->addItems({"Data (recente)","Rótulo"});
        tools->addWidget(new QLabel("Ordenar:"));
        tools->addWidget(sort);
        search->setClearButtonEnabled(true);
        search->setPlaceholderText("Buscar nos itens…");
        tools->addWidget(search,1);
        layout->addLayout(tools);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        layout->addWidget(scroll,1);
        auto changed=[this]{safe([&]{refresh();});};
        connect(filters,&QButtonGroup::idClicked,this,changed);
        connect(customer,&QComboBox::currentIndexChanged,this,changed);
        connect(sort,&QComboBox::currentIndexChanged,this,changed);
        connect(search,&QLineEdit::textChanged,this,changed);
        refresh();
    }
};
