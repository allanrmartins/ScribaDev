// Included by records.cpp in the records implementation namespace.
QString meetingStage(const QString& status) {
    static const QMap<QString,QString> labels{
        {"recording","Gravando…"},{"recorded","Na fila…"},{"transcribing","Transcrevendo…"},
        {"diarizing","Separando vozes…"},{"transcribed","Transcrição pronta"},{"summarizing","Gerando resumo…"},
        {"failed","Falhou"},{"no_audio","Sem áudio gravado"}
    };
    return labels.value(status);
}
bool isFailure(const QString& status) {return status=="failed"||status=="no_audio";}
class Notes final : public Window {
    DB db;
    QString folder;
    Note note;
    QLineEdit *participant=new QLineEdit,*customer=new QLineEdit;
    QDateEdit *since=new QDateEdit(QDate::currentDate()),*until=new QDateEdit(QDate::currentDate());
    QCheckBox* transcript=new QCheckBox("Incluir transcrição");
    QWidget* presence=new QWidget;
    QLabel* people=new QLabel;
    QToolButton *peopleButton=nullptr,*filtersButton=nullptr;
    bool expanded=false;
    QString savedTitle,savedClient;
    QPushButton* hint=new QPushButton("Participantes ainda não rotulados - clique aqui para identificar quem falou");
    QTimer timer,findTimer,poll;
    QFileSystemWatcher sources;
    bool directoryChanged=true;
    QString root;
    QSet<QString> processing;
    QMap<QString,QString> stages;
    qlonglong version=0;
    QPointer<QDialog> conversation;
    QString chatFolder;
    int hit=0,count=0;
    QTextBrowser* viewer() { return get<QTextBrowser>("_view"); }
    QString text(const char* key) { return line(key)->text().trimmed(); }
    QToolButton* expander(QWidget* parent,QString title,QWidget* content) {
        auto layout=new QVBoxLayout(parent);
        layout->setContentsMargins(0,0,0,6);
        layout->setSpacing(2);
        auto toggle=new QToolButton;
        toggle->setProperty("expander",true);
        toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        toggle->setCursor(Qt::PointingHandCursor);
        toggle->setIconSize({14,14});
        toggle->setText("  "+title);
        auto color=recordToken(theme,"accent_hover");
        toggle->setIcon(icon("chevron-right",color));
        layout->addWidget(toggle,0,Qt::AlignLeft);
        layout->addWidget(content);
        content->hide();
        connect(toggle,&QToolButton::clicked,this,[content,toggle,color]{
            bool show=content->isHidden();
            toggle->setIcon(icon(show?"chevron-down":"chevron-right",color));
            content->setVisible(show);
        });
        return toggle;
    }
    int filterCount() const {
        return int(!participant->text().trimmed().isEmpty())+int(!customer->text().trimmed().isEmpty())+
               int(since->isEnabled())+int(until->isEnabled());
    }
    void filterChanged() {
        auto n=filterCount();
        filtersButton->setText(n?QString("  Filtros (%1)").arg(n):"  Filtros");
        timer.start();
    }
    void render() {
        auto md=note.body.trimmed();
        if(!note.transcript.isEmpty()) {
            md+="\n\n---\n\n";
            md+=expanded?"[Ocultar transcrição completa](scriba:transcript)\n\n## Transcrição completa\n\n"+note.transcript:
                         QString("[Mostrar transcrição completa](scriba:transcript)");
        }
        viewer()->setMarkdown(md);
    }
    void find(int step=0) {
        if(findTimer.isActive()) {findTimer.stop();step=0;}
        if(text("_find").isEmpty()) {
            hit=count=0;
            viewer()->setExtraSelections({});
            get<QLabel>("_find_count")->clear();
            return;
        }
        if(!step) {
            hit=0;
            count=ui::highlight(controls.at("_view"),text("_find").toStdString(),theme);
        } else if(count) hit=(hit+step+count)%count;
        get<QLabel>("_find_count")->setText(QString("%1/%2").arg(count?hit+1:0).arg(count));
        if(count) ui::gotoHit(controls.at("_view"),hit);
    }
    void display(Row row) {
        folder=row["folder"].toString();
        auto status=row["status"].toString();
        if(processing.contains(folder)) status="transcribing";
        bool progress=!meetingStage(status).isEmpty();
        viewer()->setVisible(!progress);
        get<QWidget>("_progress")->setVisible(progress);
        line("_title")->setText(row["title"].toString());
        line("_client")->setText(row["client"].toString());
        savedTitle=text("_title");
        savedClient=text("_client");
        button("_save_btn")->setEnabled(false);
        auto path=folder+"/notas.md";
        if(!QFile::exists(path)) path=row["export_path"].toString();
        bool valid=!progress&&!folder.isEmpty()&&!path.isEmpty()&&QFile::exists(path);
        for(auto k:{"_chat_btn","_prompt_btn","_tr_btn","_voice_btn","_delete_btn","_title","_client"})
            get<QWidget>(k)->setEnabled(valid);
        note=Note();
        hint->hide();
        presence->hide();
        get<QWidget>("_find_bar")->setVisible(valid);
        line("_find")->clear();
        find();
        viewer()->clear();
        if(progress) {
            line("_title")->clear();
            line("_client")->clear();
            auto stage=get<QLabel>("_prog_stage");
            stage->setObjectName("noteStage");
            stage->setText(meetingStage(status));
            get<QProgressBar>("_prog_bar")->setRange(0,isFailure(status)?1:0);
            QString message="A reunião está sendo processada localmente. O conteúdo aparece aqui assim que estiver pronto.";
            if(status=="no_audio") message="Os arquivos de áudio desta gravação estão vazios.";
            else if(status=="failed") {
                message="O processamento desta reunião falhou.";
                auto reason=jsonFile(folder+"/meta.json")["error"].toString();
                if(!reason.isEmpty()) message+="\n\nÚltimo erro:\n"+reason;
                message+="\n\nPara tentar de novo: clique com o botão direito na reunião, na lista à esquerda, e escolha Reprocessar.";
            }
            auto detail=get<QLabel>("_prog_hint");
            detail->setTextFormat(Qt::PlainText);
            detail->setText(message);
            return;
        }
        if(!valid) {
            viewer()->setPlainText(!folder.isEmpty()?"Nota indisponível.":filterCount()||!text("_search").isEmpty()?
                "Nenhuma reunião encontrada para a busca/filtros.":"Nenhuma nota ainda — elas aparecem aqui depois da primeira reunião.");
            return;
        }
        note=Note(QString::fromUtf8(readFile(path)));
        QStringList descriptions;
        for(const auto& r:db.run("SELECT name,role FROM participants WHERE meeting_id=? AND kind='present'",{row["id"]}))
            descriptions<<"<b>• "+r["name"].toString().toHtmlEscaped()+"</b><br><span style='color:"+
                recordToken(theme,"muted","#a39d91")+"'>"+r["role"].toString().toHtmlEscaped()+"</span>";
        presence->setVisible(!descriptions.isEmpty());
        peopleButton->setText(QString("  Presentes (%1) — quem é cada voz, segundo a IA").arg(descriptions.size()));
        people->setText(descriptions.join("<br>"));
        QJsonObject labels;
        try {labels=jsonFile(folder+"/voices.json");} catch(const std::exception&) {}
        bool unresolved=false,labeled=false;
        for(auto it=labels.begin();it!=labels.end();++it) {
            auto info=it.value().toObject();
            if(info["labeled"].toBool()) labeled=true;
            if(!info["auto"].toBool()&&it.key().startsWith("Participante ")) unresolved=true;
        }
        bool pending=unresolved&&!labeled;
        button("_voice_btn")->setEnabled(!labels.isEmpty());
        button("_voice_btn")->setIcon(icon("people",!pending&&!labels.isEmpty()?recordToken(theme,"ok"):QString()));
        button("_voice_btn")->setToolTip(labels.isEmpty()?"Esta gravação não tem vozes rotuláveis":
            pending?"Rotular participantes":"Participantes rotulados — clique para revisar");
        hint->setVisible(pending);
        viewer()->document()->setBaseUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()+"/"));
        expanded=false;
        render();
    }
    void reload() {
        index::Strings words;
        for(auto s:text("_search").simplified().split(' ',Qt::SkipEmptyParts)) words.push_back(s.toStdString());
        auto iso=[](QDateEdit* field){
            return field->isEnabled()?field->date().toString(Qt::ISODate).toStdString():std::string{};
        };
        auto query=index::select(words,participant->text().trimmed().toStdString(),customer->text().trimmed().toStdString(),
            iso(since),iso(until),words.empty()&&!filterCount()?"":"done",transcript->isChecked(),true);
        QVariantList args;
        for(const auto& v:query.args) args<<QString::fromStdString(v);
        args<<-1;
        auto rows=db.run(QString::fromStdString(query.sql),args);
        version=db.one("PRAGMA data_version")["data_version"].toLongLong();
        stages.clear();
        QSignalBlocker block(tree());
        tree()->clear();
        QTreeWidgetItem *group=nullptr,*selected=nullptr;
        QString day;
        for(const auto& r:rows) {
            auto status=r["status"].toString();
            auto path=r["folder"].toString();
            if(status!="done"&&meetingStage(status).isEmpty()) continue;
            if(status!="done"&&!isFailure(status)) stages.insert(path,status);
            if(processing.contains(path)) status="transcribing";
            auto stamp=r["started_at"].toString();
            if(!group||day!=stamp.left(10)) {
                day=stamp.left(10);
                auto d=QDate::fromString(day,Qt::ISODate);
                auto diff=d.daysTo(QDate::currentDate());
                auto title=QString(diff==0?"Hoje — ":diff==1?"Ontem — ":"")+d.toString("dd/MM/yyyy");
                group=new QTreeWidgetItem(tree(),QStringList{title});
                group->setFlags(Qt::ItemIsEnabled);
                group->setExpanded(true);
            }
            auto name=r["title"].toString();
            auto label=stamp.mid(11,5)+"  "+(name.size()>36?name.left(35)+"…":name);
            if(name.isEmpty()) {
                label=stamp.mid(11,8);
                if(r["duration_s"].toInt()) label+=QString("   ·  %1 min").arg(r["duration_s"].toInt()/60);
            }
            if(status!="done") label=stamp.mid(11,5)+"  "+meetingStage(status);
            auto item=new QTreeWidgetItem(group,QStringList{label});
            if(status!="done") item->setIcon(0,icon(isFailure(status)?"warning":"hourglass",
                recordToken(theme,isFailure(status)?"warn":"muted")));
            item->setToolTip(0,r["client"].toString()+"\n"+r["snippet"].toString());
            item->setData(0,Qt::UserRole,r);
            if(!selected||r["folder"].toString()==folder) selected=item;
        }
        if(selected) tree()->setCurrentItem(selected);
        display(selected?selected->data(0,Qt::UserRole).toMap():Row{});
    }
    void pollChanges() {
        // A database version read is constant-cost, independent of transcript size.
        // Only pending folders need repeated inspection. New folders trigger one scan.
        if(!isVisible()||button("_save_btn")->isEnabled()||!button("_refresh_btn")->isEnabled()) return;
        bool changed=version!=db.one("PRAGMA data_version")["data_version"].toLongLong();
        if(directoryChanged&&QDir(root).exists()) {
            directoryChanged=false;
            if(sources.directories().isEmpty()) sources.addPath(root);
            QSet<QString> indexed;
            for(auto r:db.run("SELECT folder FROM meetings")) indexed.insert(r["folder"].toString());
            for(auto f:QDir(root).entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks)) {
                auto path=cleanFolder(f.absoluteFilePath());
                if(indexed.contains(path)||!QFile::exists(path+"/meta.json")) continue;
                if(!updateIndex(db,path).isEmpty()) changed=true;
            }
        }
        for(auto it=stages.cbegin();it!=stages.cend();++it) {
            auto path=it.key();
            auto meta=jsonFile(path+"/meta.json");
            if(meta.isEmpty()||meta["status"]==it.value()) continue;
            if(!updateIndex(db,path).isEmpty()) changed=true;
        }
        if(changed) reload();
    }
    void reprocess(QString path,QString verb) {
        if(processing.contains(path)) return;
        processing.insert(path);
        auto job=new QProcess(qApp);
        job->setProcessChannelMode(QProcess::MergedChannels);
        auto finish=[guard=QPointer<Notes>(this),job,path](bool ok) {
            auto message=QString::fromUtf8(job->readAllStandardOutput()).trimmed();
            if(message.isEmpty()) message=job->errorString();
            job->deleteLater();
            if(!guard) return;
            guard->processing.remove(path);
            guard->safe([&]{guard->reload();});
            if(!ok) QMessageBox::warning(guard,"Reprocessar",message.left(1000));
        };
        connect(job,&QProcess::finished,job,[finish](int code,QProcess::ExitStatus status){finish(code==0&&status==QProcess::NormalExit);});
        connect(job,&QProcess::errorOccurred,job,[finish](QProcess::ProcessError e){if(e==QProcess::FailedToStart) finish(false);});
        job->start(QCoreApplication::applicationFilePath(),{verb,path});
        reload();
    }
    void menuAt(const QPoint& pos) {
        auto item=tree()->itemAt(pos);
        if(!item||!item->parent()) return;
        auto row=item->data(0,Qt::UserRole).toMap();
        auto path=row["folder"].toString(),status=row["status"].toString();
        if(status!="done"&&!isFailure(status)) return;
        if(!item->isSelected()) tree()->setCurrentItem(item);
        QMenu menu(this);
        menu.addAction(icon("folder"),"Abrir pasta da gravação",this,[path]{
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        });
        if(QFile::exists(path+"/meta.json")) {
            auto sub=menu.addMenu(icon("refresh"),"Reprocessar");
            sub->setToolTipsVisible(true);
            auto summary=sub->addAction(icon("sparkle"),"Refazer o resumo",this,[this,path]{safe([&]{reprocess(path,"summarize");});});
            auto all=sub->addAction(icon("refresh"),"Refazer tudo",this,[this,path]{safe([&]{reprocess(path,"process");});});
            bool busy=processing.contains(path)||QFile::exists(path+"/.lock");
            summary->setEnabled(!busy&&QFile::exists(path+"/notas.md")&&QFile::exists(path+"/transcript.json"));
            const auto files=QDir(path).entryInfoList({"mic.wav","loopback.wav","mic.opus","loopback.opus",
                "mic.flac","loopback.flac"},QDir::Files|QDir::NoSymLinks);
            all->setEnabled(!busy&&std::any_of(files.cbegin(),files.cend(),[](const QFileInfo& file){return file.size()>44;}));
            summary->setToolTip(busy?"Esta reunião está sendo processada agora.":summary->isEnabled()?
                "Rápido: reusa a transcrição já feita e regenera a nota.":"Transcrição indisponível.");
            all->setToolTip(busy?"Esta reunião está sendo processada agora.":all->isEnabled()?
                "Refaz a transcrição e a nota a partir do áudio.":"Áudio indisponível.");
        }
        if(status=="done"&&!processing.contains(path)) {
            if(button("_voice_btn")->isEnabled()) menu.addAction(icon("people"),"Rotular vozes…",button("_voice_btn"),&QAbstractButton::click);
            menu.addSeparator();
            menu.addAction(icon("delete",recordToken(theme,"rec")),"Excluir nota…",button("_delete_btn"),&QAbstractButton::click);
        }
        menu.exec(tree()->viewport()->mapToGlobal(pos));
    }
    void scan() {
        button("_refresh_btn")->setEnabled(false);
        QThreadPool::globalInstance()->start([p=profile,guard=QPointer<Notes>(this)] {
            QString error;
            try {
                DB db(p+"/index.db",true);
                auto dir=QDir(recordings(p));
                for(const auto& f:dir.entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks)) {
                    if(!guard) return;
                    if(!QFile::exists(f.filePath()+"/meta.json")) continue;
                    try { updateIndex(db,f.filePath()); }
                    catch(const std::exception& e) { error=QString::fromUtf8(e.what()); }
                }
            } catch(const std::exception& e) { error=QString::fromUtf8(e.what()); }
            QMetaObject::invokeMethod(qApp,[guard,error]{
                if(!guard) return;
                guard->button("_refresh_btn")->setEnabled(true);
                guard->safe([&]{guard->reload();});
                if(!error.isEmpty()) QMessageBox::warning(guard,"Atualizar notas",error);
            },Qt::QueuedConnection);
        });
    }
    QStringList files(const QJsonObject& meta) {
        QStringList list;
        for(auto path:{folder+"/notas.md",meta["export_path"].toString()}) {
            QFileInfo f(path);
            if(f.isFile()&&!f.isSymLink()&&f.suffix().toLower()=="md"&&!list.contains(f.canonicalFilePath()))
                list<<f.canonicalFilePath();
        }
        return list;
    }
    void save() {
        auto title=text("_title"),client=text("_client");
        if(title.isEmpty()) throw std::runtime_error("Informe o título.");
        auto meta=jsonFile(folder+"/meta.json");
        if(meta.isEmpty()) throw std::runtime_error("Metadados da reunião ausentes.");
        meta["title"]=title;
        meta["client"]=client;
        for(auto file:files(meta)) {
            auto lines=QString::fromUtf8(readFile(file)).replace("\r\n","\n").split('\n');
            if(lines.first()=="---") {
                int end=lines.indexOf("---",1);
                if(end<0) throw std::runtime_error("Cabeçalho da nota incompleto.");
                for(auto key:{QString("titulo: "),QString("cliente: ")}) {
                    int i=1;
                    while(i<end&&!lines[i].startsWith(key.trimmed())) ++i;
                    if(i==end) lines.insert(end++,QString());
                    lines[i]=key+(key.startsWith('t')?title:client);
                }
            }
            for(int i=0;i<lines.size();++i) if(lines[i].startsWith("# ")) {
                lines[i]="# "+title;
                while(++i<lines.size()&&lines[i].isEmpty()) {}
                if(i<lines.size()&&lines[i].startsWith('*')&&lines[i].endsWith('*'))
                    lines[i]=lines[i].chopped(1).section(" · Cliente: ",0,0)+(client.isEmpty()?QString():" · Cliente: "+client)+"*";
                break;
            }
            writeFile(file,lines.join('\n').toUtf8());
        }
        writeFile(folder+"/meta.json",QJsonDocument(meta).toJson());
        updateIndex(db,folder);
        reload();
    }
    void voices() {
        const auto path=folder;
        auto roster=db.run("SELECT name,role FROM participants JOIN meetings ON meetings.id=meeting_id WHERE folder=? AND kind='present'",{path});
        auto data=jsonFile(path+"/voices.json");
        VoiceEditor editor(this,theme,data,roster);
        if(editor.exec()!=QDialog::Accepted) return;
        if(path!=folder) throw std::runtime_error("A reunião selecionada mudou. Reabra o editor de vozes.");
        applyVoiceLabels(profile,path,files(jsonFile(path+"/meta.json")),data,editor.renames(),editor.removals());
        updateIndex(db,path);
        reload();
    }
    void removeSelected() {
        Rows selected;
        for(auto item:tree()->selectedItems()) {
            auto r=item->data(0,Qt::UserRole).toMap();
            if(r["status"]=="done"&&!processing.contains(r["folder"].toString())) selected<<r;
        }
        if(selected.isEmpty()) return;
        QMessageBox box(QMessageBox::Warning,selected.size()==1?"Excluir nota":"Excluir notas",selected.size()==1?
            "Excluir a nota \""+selected.first()["title"].toString().left(60)+"\"?":QString("Excluir %1 notas?").arg(selected.size()),
            QMessageBox::Cancel|QMessageBox::Yes,this);
        box.setTextFormat(Qt::PlainText);
        box.setInformativeText("A nota sai da lista e do índice de busca.\nPrints da call ficam guardados (têm limpeza própria nas Configurações).");
        auto audio=new QCheckBox("Excluir também o áudio da gravação");
        box.setCheckBox(audio);
        box.setDefaultButton(QMessageBox::Cancel);
        if(box.exec()!=QMessageBox::Yes) return;
        for(const auto& row:selected) {
            auto path=row["folder"].toString();
            if(path.isEmpty()||!QFile::exists(path+"/meta.json")||QFile::exists(path+"/.lock")) continue;
            auto exported=row["export_path"].toString();
            if(QFileInfo(exported).suffix().toLower()=="md"&&QFile::exists(exported)&&
               QFileInfo(exported)!=QFileInfo(path+"/notas.md")&&!QFile::moveToTrash(exported))
                throw std::runtime_error("Não foi possível enviar a nota exportada para a lixeira.");
            writeFile(path+"/.deleted",{});
            db.transaction([&]{eraseIndex(db,path);});
            if(audio->isChecked()) {
                for(auto file:QDir(path).entryInfoList({"*.wav","*.flac","*.m4a","*.mp3","*.ogg","*.opus"},QDir::Files|QDir::NoSymLinks))
                    if(!QFile::moveToTrash(file.absoluteFilePath())) throw std::runtime_error("Não foi possível enviar o áudio para a lixeira.");
            }
        }
        reload();
    }
    void prompt() {
        QString head="# Contexto de reunião — \""+text("_title")+"\"";
        QStringList tags;
        if(!text("_client").isEmpty()) tags<<"Cliente: "+text("_client");
        auto stamp=db.one("SELECT started_at FROM meetings WHERE folder=?",{folder})["started_at"].toString();
        if(!stamp.isEmpty()) tags<<"Data: "+stamp.left(16).replace('T',' ');
        if(!tags.isEmpty()) head+="\n"+tags.join(" · ");
        auto pos=note.body.indexOf(QRegularExpression("(?m)^## "));
        auto body=pos<0?QString("(esta reunião ainda não tem resumo estruturado.)"):note.body.mid(pos).trimmed();
        QString instructions=
    "O texto abaixo é o registro de uma reunião de trabalho (transcrita "
    "automaticamente e resumida). Trate-o como CONTEXTO de apoio para a atividade "
    "que você está tratando agora:\n\n"
    "- NÃO é um documento canônico — é uma mistura da especificação documentada "
    "com o que foi falado na call (transcrição automática, pode conter imprecisões "
    "e ruído).\n"
    "- ABSORVA daqui os requisitos, regras de negócio e decisões relevantes ao gap "
    "em tratamento e siga com o trabalho; não responda sobre a reunião nem a resuma "
    "de volta.\n"
    "- Onde houver lacunas ou ambiguidades (ver \"Pendências e Ações\"), sinalize "
    "em vez de presumir.";
        QApplication::clipboard()->setText(head+"\n\n"+instructions+"\n\n---\n\n"+body+"\n");
    }
    void openChat() {
        if(conversation) {
            if(chatFolder==folder) {conversation->showNormal();conversation->raise();conversation->activateWindow();return;}
            if(!confirm("Fechar a conversa atual?")) return;
            conversation->close();
        }
        conversation=new QDialog(this,Qt::Window);
        chatFolder=folder;
        conversation->setAttribute(Qt::WA_DeleteOnClose);
        conversation->setWindowTitle("Perguntar à reunião — "+text("_title"));
        new RememberGeometry(conversation,profile,"qt_chat",{240,150,640,620});
        auto toggle=note.transcript.isEmpty()?nullptr:new ToggleSwitch(theme);
        auto panel=new ui::ChatPanel(conversation,toggle,theme);
        auto engine=std::make_shared<MeetingSearch>(note.transcript);
        auto submit=[panel,toggle,engine,summary=note.body,p=profile] {
            auto question=panel->ask();
            if(question.empty()) return;
            auto history=panel->history();
            bool search=toggle&&toggle->isChecked();
            QThreadPool::globalInstance()->start([=,guard=QPointer<ui::ChatPanel>(panel)]{
                std::string reply;
                auto complete=[&](const QString& system,const std::string& prompt) {
                    if(!guard) return QString{};
                    return askAI(p,system,QString::fromStdString(prompt),true);
                };
                auto notify=[guard](std::string phase) {
                    QMetaObject::invokeMethod(qApp,[guard,phase]{if(guard) guard->setPhase(phase);},Qt::QueuedConnection);
                };
                try {
                    reply=answerMeeting(summary.toStdString(),question,history,search?engine.get():nullptr,complete,notify);
                } catch(const std::exception& e) { qWarning("%s",e.what()); }
                QMetaObject::invokeMethod(qApp,[guard,question,reply]{if(guard) guard->answer(question,reply);},Qt::QueuedConnection);
            });
        };
        connect(conversation->findChild<QLineEdit*>("chatEntry"),&QLineEdit::returnPressed,panel,submit);
        connect(conversation->findChild<QPushButton*>("chatSend"),&QPushButton::clicked,panel,submit);
        conversation->show();
    }
public:
    Notes(QWidget* owner,const Tokens& t,const QString& p,const QString& target)
        :Window(owner,t,p,"Notas"),db(p+"/index.db",true) {
        setMinimumSize(880,560);
        new RememberGeometry(this,profile,"qt_notes",{140,110,1040,680});
        auto filter=new QWidget;
        auto fields=new QWidget;
        auto group=new QVBoxLayout(fields);
        group->setContentsMargins(0,4,0,2);
        group->setSpacing(6);
        filtersButton=expander(filter,"Filtros",fields);
        participant->setPlaceholderText("participante");
        customer->setPlaceholderText("cliente");
        for(auto field:{participant,customer}) {
            group->addWidget(field);
            connect(field,&QLineEdit::textChanged,this,[this]{filterChanged();});
        }
        for(auto field:{since,until}) {
            auto row=new QHBoxLayout;
            auto check=new QCheckBox(field==since?"de":"até");
            row->addWidget(check);
            field->setCalendarPopup(true);
            field->setDisplayFormat("dd/MM/yyyy");
            field->setEnabled(false);
            row->addWidget(field,1);
            group->addLayout(row);
            connect(check,&QCheckBox::toggled,this,[this,field](bool checked){
                field->setEnabled(checked);
                filterChanged();
            });
            connect(field,&QDateEdit::dateChanged,this,[this]{filterChanged();});
        }
        group->addWidget(transcript);
        transcript->setChecked(false);
        people->setWordWrap(true);
        people->setTextFormat(Qt::RichText);
        people->setContentsMargins(12,4,0,0);
        peopleButton=expander(presence,"Presentes",people);
        controls=ui::records(uintptr_t(this),theme,1.,uintptr_t(filter),uintptr_t(presence),uintptr_t(hint));
        rememberSplit("_split","qt_notes_splitter",{240,770});
        get<QWidget>("_find_bar")->hide();
        viewer()->setStyleSheet(QString("QTextBrowser { background:%1; border:1px solid %2; border-radius:%3px; padding:8px; }")
            .arg(recordToken(theme,"field","#34322c"),recordToken(theme,"border","#444444"))
            .arg(recordToken(theme,"radius","10").toInt()+2));
        auto warn=QColor(recordToken(theme,"warn","#d9a441"));
        hint->setStyleSheet(QString("color:%1;font-weight:bold;font-size:%2pt;background:rgba(%3,%4,%5,0.14);"
            "border:1px solid %1;border-radius:%6px;padding:4px 10px;").arg(warn.name(),recordToken(theme,"font_size_small","9"))
            .arg(warn.red()).arg(warn.green()).arg(warn.blue()).arg(recordToken(theme,"radius_sm","6")));
        timer.setInterval(350);
        timer.setSingleShot(true);
        findTimer.setInterval(200);
        findTimer.setSingleShot(true);
        connect(&findTimer,&QTimer::timeout,this,[this]{find();});
        connect(line("_search"),&QLineEdit::textChanged,this,[this]{timer.start();});
        connect(transcript,&QCheckBox::toggled,this,[this]{timer.start();});
        connect(&timer,&QTimer::timeout,this,[this]{safe([&]{reload();});});
        connect(tree(),&QTreeWidget::currentItemChanged,this,[this](QTreeWidgetItem* item){
            if(item&&item->parent()) safe([&]{display(item->data(0,Qt::UserRole).toMap());});
        });
        for(auto field:{line("_title"),line("_client")}) {
            connect(field,&QLineEdit::textEdited,this,[this]{
                button("_save_btn")->setEnabled(!text("_title").isEmpty()&&(savedTitle!=text("_title")||savedClient!=text("_client")));
            });
            connect(field,&QLineEdit::returnPressed,button("_save_btn"),&QAbstractButton::click);
        }
        bind("_save_btn",[this]{save();});
        bind("_refresh_btn",[this]{scan();},"refresh");
        bind("_folder_btn",[this]{
            auto output=setting(config(profile),"output","export_dir",profile+"/Notas");
            QDir().mkpath(output);
            QDesktopServices::openUrl(QUrl::fromLocalFile(output));
        },"folder");
        bind("_pending_btn",[this]{pure::actions(this,theme,profile)->show();},"task-list");
        bind("_prompt_btn",[this]{prompt();},"sparkle");
        bind("_tr_btn",[this]{QApplication::clipboard()->setText(note.transcript);},"copy");
        bind("_voice_btn",[this]{voices();},"people");
        connect(hint,&QPushButton::clicked,button("_voice_btn"),&QAbstractButton::click);
        bind("_delete_btn",[this]{removeSelected();},"delete");
        bind("_chat_btn",[this]{openChat();},"chat");
        button("_delete_btn")->setIcon(icon("delete",recordToken(theme,"rec")));
        button("_chat_btn")->setIcon(icon("chat",recordToken(theme,"on_accent")));
        bind("_find_prev",[this]{find(-1);},"chevron-up");
        bind("_find_next",[this]{find(1);},"chevron-down");
        connect(line("_find"),&QLineEdit::textChanged,this,[this]{findTimer.start();});
        connect(line("_find"),&QLineEdit::returnPressed,this,[this]{find(1);});
        connect(viewer(),&QTextBrowser::anchorClicked,this,[this](QUrl url){
            if(url.scheme()=="scriba") {
                auto bar=viewer()->verticalScrollBar();
                auto offset=bar->value();
                expanded=!expanded;
                render();
                find();
                bar->setValue(offset);
            }
            else if(url.scheme()=="https"||url.scheme()=="http") QDesktopServices::openUrl(url);
        });
        new QShortcut(QKeySequence::Find,this,[this]{line("_find")->setFocus();line("_find")->selectAll();});
        new QShortcut(QKeySequence(Qt::Key_F3),this,[this]{find(1);});
        new QShortcut(QKeySequence(Qt::Key_F5),this,[this]{scan();});
        new QShortcut(QKeySequence(Qt::Key_Delete),tree(),[this]{button("_delete_btn")->click();},Qt::WidgetShortcut);
        connect(tree(),&QTreeWidget::customContextMenuRequested,this,[this](QPoint pos){safe([&]{menuAt(pos);});});
        root=recordings(profile);
        connect(&sources,&QFileSystemWatcher::directoryChanged,this,[this]{directoryChanged=true;});
        connect(&poll,&QTimer::timeout,this,[this]{
            try {pollChanges();} catch(const std::exception& e) {qWarning("%s",e.what());}
        });
        poll.start(1500);
        if(!target.isEmpty()) { folder=cleanFolder(target);updateIndex(db,folder); }
        reload();
        if(!tree()->topLevelItemCount()) scan();
    }
    void reject() override {
        if(line("_find")->hasFocus()) {line("_find")->clear();find();viewer()->setFocus();}
        else QDialog::reject();
    }
};
