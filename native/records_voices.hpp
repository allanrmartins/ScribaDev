// Manual labels use the original voice store. A removed participant disappears
// from the roster only: never remove a spoken turn from the transcript.
using VoiceNames=QMap<QString,QString>;

QString renameInMarkdown(QString md,const VoiceNames& names,const QSet<QString>& removed) {
    if(!removed.isEmpty()) {
        QStringList kept;
        bool participants=false,present=true;
        static const QRegularExpression bullet(R"(^[-*]\s+\*\*(.+?)\*\*)");
        static const QRegularExpression suffix(R"(^(Participante \d+)\s+\(.+\)$)");
        for(auto line:md.split('\n')) {
            auto text=line.trimmed();
            if(text.startsWith("## ")||text.startsWith("# ")) {
                participants=fold(text).startsWith("## participantes");
                present=true;
            }
            if(participants) {
                auto folded=fold(text);
                if(folded.startsWith("### mencionad")||folded.startsWith("**mencionad")) present=false;
                if(folded.startsWith("### presentes")||folded.startsWith("**presentes")) present=true;
                auto label=bullet.match(text).captured(1).trimmed().replace(suffix,"\\1");
                if(present&&removed.contains(label)) continue;
            }
            kept<<line;
        }
        md=kept.join('\n');
    }
    if(names.isEmpty()) return md;
    QStringList alternatives;
    for(auto key:names.keys()) alternatives<<QRegularExpression::escape(key);
    std::sort(alternatives.begin(),alternatives.end(),[](const QString& a,const QString& b){return a.size()>b.size();});
    QRegularExpression pattern("(?<!\\w)("+alternatives.join('|')+")(?!\\w)",QRegularExpression::UseUnicodePropertiesOption);
    // Resolve replacements simultaneously so renamed people can swap labels.
    auto occurrences=pattern.globalMatch(md);
    qsizetype prev=0;
    QString out;
    while(occurrences.hasNext()) {
        auto match=occurrences.next();
        out+=md.mid(prev,match.capturedStart()-prev);
        out+=names.value(match.captured(1));
        prev=match.capturedEnd();
    }
    return out+md.mid(prev);
}

void enroll(QJsonArray& store,const QString& name,const QJsonArray& values) {
    if(values.isEmpty()) return;
    auto embedding=[](const QJsonArray& data) {
        Embedding vector;
        for(auto v:data) {
            if(!v.isDouble()) throw std::runtime_error("Amostra de voz inválida.");
            vector.push_back(float(v.toDouble()));
        }
        return vector;
    };
    auto sample=embedding(values);
    QJsonObject entry;
    int index=0,n=0;
    for(;index<store.size();++index) {
        auto existing=store.at(index).toObject();
        if(existing["name"].toString().trimmed().compare(name,Qt::CaseInsensitive)!=0) continue;
        entry=existing;
        n=std::max(1,existing["n"].toInt());
        auto previous=embedding(existing["embedding"].toArray());
        if(previous.size()==sample.size()) sample=combine(previous,n,sample,1);
        break;
    }
    QJsonArray data;
    for(auto value:sample) data.append(double(value));
    entry["embedding"]=data;
    entry["name"]=name;
    entry["n"]=n+1;
    entry["updated"]=now();
    if(index==store.size()) store.append(entry); else store[index]=entry;
}

void applyVoiceLabels(const QString& profile,const QString& folder,const QStringList& files,const QJsonObject& original,
                      const VoiceNames& names,const QSet<QString>& removed) {
    if(names.isEmpty()&&removed.isEmpty()) return;
    if(jsonFile(folder+"/voices.json")!=original) throw std::runtime_error("As vozes mudaram. Reabra a janela para revisar.");
    QMap<QString,QByteArray> changes;
    for(const auto& path:files) changes[path]=renameInMarkdown(QString::fromUtf8(readFile(path)),names,removed).toUtf8();
    auto transcript=folder+"/transcript.json",storePath=profile+"/speakers.json";
    if(!names.isEmpty()&&QFile::exists(transcript)) {
        auto doc=QJsonDocument::fromJson(readFile(transcript));
        if(!doc.isArray()) throw std::runtime_error("Transcrição inválida.");
        auto turns=doc.array();
        for(int i=0;i<turns.size();++i) {
            auto turn=turns.at(i).toObject();
            auto speaker=turn["speaker"].toString();
            if(names.contains(speaker)) {turn["speaker"]=names[speaker];turns[i]=turn;}
        }
        changes[transcript]=QJsonDocument(turns).toJson();
    }
    QJsonArray store;
    if(!names.isEmpty()&&QFile::exists(storePath)) {
        auto doc=QJsonDocument::fromJson(readFile(storePath));
        if(!doc.isArray()) throw std::runtime_error("Cadastro de vozes inválido.");
        store=doc.array();
    }
    QJsonObject voices;
    bool learned=false;
    for(auto it=original.begin();it!=original.end();++it) {
        if(removed.contains(it.key())) continue;
        auto name=names.value(it.key(),it.key());
        if(voices.contains(name)) throw std::runtime_error("Use um nome diferente para cada voz.");
        auto data=it.value().toObject();
        if(names.contains(it.key())) {
            data["auto"]=false;
            data["labeled"]=true;
            if(!data["embedding"].toArray().isEmpty()) {
                enroll(store,name,data["embedding"].toArray());
                learned=true;
            }
        }
        voices[name]=data;
    }
    changes[folder+"/voices.json"]=QJsonDocument(voices).toJson();
    if(learned) changes[storePath]=QJsonDocument(store).toJson();
    QMap<QString,QByteArray> backups;
    for(auto file:changes.keys()) if(QFile::exists(file)) backups[file]=readFile(file);
    QStringList committed;
    try {
        for(auto it=changes.cbegin();it!=changes.cend();++it) {
            writeFile(it.key(),it.value());
            committed<<it.key();
        }
    } catch(...) {
        for(auto file:committed) {
            try {
                if(backups.contains(file)) writeFile(file,backups[file]);
                else QFile::remove(file);
            } catch(const std::exception& e) {qWarning("%s",e.what());}
        }
        throw;
    }
}

class VoiceEditor final:public QDialog {
    QSet<QString> removed;
    struct Input {QString label;QLineEdit* name;QCheckBox* active;};
    QList<Input> inputs;
public:
    VoiceEditor(QWidget* parent,const Tokens& t,const QJsonObject& voices,const Rows& people):QDialog(parent) {
        std::vector<ui::VoiceRow> rows;
        const auto dismiss=icon("dismiss",recordToken(t,"muted"));
        for(auto it=voices.begin();it!=voices.end();++it) {
            auto data=it.value().toObject();
            QString guess;
            if(it.key().startsWith("Participante ")) for(auto p:people) if(p["name"].toString()==it.key()) {
                auto role=p["role"].toString().trimmed();
                auto candidate=QRegularExpression(R"(^([\p{Lu}][\p{L}'-]+)(?:\s*\(|\s*[-–—]|$))").match(role);
                guess=candidate.captured(1);
            }
            rows.push_back(ui::voiceRow(t,dismiss,it.key(),guess,data["auto"].toBool(),data["labeled"].toBool()));
        }
        auto controls=ui::Dialog(uintptr_t(this),t,recordToken(t,"font_size").toDouble()/9.).voices(rows);
        if(rows.empty()) return;
        auto status=static_cast<QLabel*>(ui::widget(controls.at("_status")));
        for(size_t i=0;i<rows.size();++i) {
            auto row=ui::widget(controls.at("_voice_row_"+std::to_string(i)));
            auto entry=static_cast<QLineEdit*>(ui::widget(controls.at("_voice_name_"+std::to_string(i))));
            auto name=QString::fromStdString(rows[i].name);
            inputs.append(Input{name,entry,static_cast<QCheckBox*>(ui::widget(rows[i].checkbox))});
            connect(static_cast<QToolButton*>(ui::widget(rows[i].remove)),&QToolButton::clicked,this,[this,name,row,status]{
                removed.insert(name);
                ui::removeVoiceRow(row,status,int(removed.size()));
            });
        }
        connect(static_cast<QPushButton*>(ui::widget(controls.at("_cancel_btn"))),&QPushButton::clicked,this,&QDialog::reject);
        connect(static_cast<QPushButton*>(ui::widget(controls.at("_save_btn"))),&QPushButton::clicked,this,[this,status]{
            QSet<QString> unique;
            for(auto& row:inputs) {
                if(removed.contains(row.label)) continue;
                auto name=row.active->isChecked()?row.name->text().trimmed():row.label;
                if(name.isEmpty()) {status->setText("Dê um nome às vozes marcadas antes de salvar (ou desmarque-as).");return;}
                if(unique.contains(name)) {status->setText("Use um nome diferente para cada voz.");return;}
                unique.insert(name);
            }
            accept();
        });
    }
    VoiceNames renames() const {
        VoiceNames result;
        for(const auto& item:inputs) {
            auto name=item.name->text().trimmed();
            if(item.active->isChecked()&&!removed.contains(item.label)&&name!=item.label) result[item.label]=name;
        }
        return result;
    }
    QSet<QString> removals() const {return removed;}
};
