// Standalone integration test. Compile this translation unit alone with Qt, SQLite
// and the same definitions as the desktop target. Use -platform offscreen.
#include "records.cpp"
#include <QtCore/QTemporaryDir>
#include <iostream>
namespace scriba::pure {
QIcon icon(const QString&,const QString&) { return {}; }
QString unprotect(const QString&) { throw std::logic_error("unexpected AI call"); }
void check(bool ok,const char* name) {
    if(!ok) throw std::runtime_error(name);
}
void testConversation() {
    check(parseQueries("1. busca: \"Aurora\"\n- prazo\n3) total\n• projeto\nextra")==
        QStringList{"Aurora","prazo","total","projeto"},"planned queries");
    check(parseQueries("SEM_BUSCA\nignorar").isEmpty(),"no search");
    MeetingSearch search(QString(800,'x')+" dado privado\n\n[01:02:03] Cliente Aurora");
    QStringList stages;
    int turns=0;
    auto complete=[&](const QString& system,const std::string& message) {
        auto text=QString::fromStdString(message);
        check(!text.contains("dado privado"),"bounded meeting material");
        ++turns;
        if(system==plannerPrompt) return QString("1) Aurora");
        if(system==answerPrompt) check(text.contains("[01:02:03]"),"retrieved timestamp");
        return QString("resposta");
    };
    auto notify=[&](std::string phase){stages<<QString::fromStdString(phase);};
    check(answerMeeting("Resumo","Cliente?",{},&search,complete,notify)=="resposta","meeting answer");
    check(turns==2&&stages.size()==3,"retrieval phases");
    check(answerMeeting("Resumo","Cliente?",{},nullptr,complete,notify)=="resposta"&&turns==3,"summary answer");
}
void testEntryEditor(Ledger& db,const QString& profile) {
    EntryDraft draft;
    draft.date="2026-07-03";
    draft.client="Nova Empresa";
    draft.project="OS 123456";
    draft.description="Atendimento\ninterno";
    draft.blocks={{"08:00","12:30"},{"13:30","17:00"}};
    draft.save(db,{});
    auto rows=db.run("SELECT e.*,c.name client,p.code project FROM entries e JOIN clients c ON c.id=e.client_id "
        "JOIN projects p ON p.id=e.project_id WHERE e.work_date=? ORDER BY start_time",{draft.date});
    check(rows.size()==2&&rows.first()["minutes"].toInt()==270&&rows.last()["minutes"].toInt()==210,"split durations");
    check(rows.first()["project"]=="123456"&&rows.first()["description"]=="Atendimento interno","canonical entry");
    check(draft.conflictsWith(db,{}).size()==2&&draft.conflictsWith(db,rows).isEmpty(),"overlap detection");
    EntryEditor dialog(nullptr,db,config(profile),rows.first(),{});
    auto add=dialog.findChild<QToolButton*>("addTimeBlock");
    check(add&&dialog.fields().blocks.size()==1,"first block");
    add->click();
    auto remove=dialog.findChild<QToolButton*>("removeTimeBlock");
    check(remove&&dialog.fields().blocks.size()==2,"second block");
    remove->click();
    check(dialog.fields().blocks.size()==1,"block removal");
    draft.blocks[1].start="12:15";
    bool invalid=false;
    try {draft.save(db,{});} catch(const std::invalid_argument&) {invalid=true;}
    check(invalid,"overlapping split rejected");
    auto conflict=rows;
    conflict.last()["client"]="Empresa diferente";
    invalid=false;
    try {mergeEntries(conflict);} catch(const std::invalid_argument&) {invalid=true;}
    check(invalid,"incompatible clients");
    rows.first()["comp_time"]=true;
    check(mergeEntries(rows)["comp_time"].toBool(),"merge comp time");
    rows.last()["overtime"]=true;
    auto merged=mergeEntries(rows);
    check(merged["overtime"].toBool()&&merged["end_time"]=="17:00"&&merged["description"]=="Atendimento interno","merge draft");
    draft.blocks={{"08:00","17:00"}};
    check(!merged["comp_time"].toBool(),"overtime takes precedence");
    draft.overtime=true;
    draft.compTime=true;
    invalid=false;
    try {draft.validate();} catch(const std::invalid_argument&) {invalid=true;}
    check(invalid,"mutually exclusive time categories");
    draft.compTime=false;
    auto stale=rows;
    stale.last()["updated_at"]="stale";
    invalid=false;
    try {draft.save(db,merged,stale);} catch(const std::runtime_error&) {invalid=true;}
    check(invalid&&db.one("SELECT minutes FROM entries WHERE id=?",{merged["id"]})["minutes"].toInt()==270,"stale merge rollback");
    draft.save(db,merged,rows);
    auto remaining=db.run("SELECT * FROM entries WHERE work_date=?",{draft.date});
    check(remaining.size()==1&&remaining.first()["minutes"].toInt()==540,"merge saved");
}
void testVoiceReview(const QString& profile) {
    auto folder=profile+"/voice-test";
    check(QDir().mkpath(folder),"voice temp");
    const QString one="Participante 1",two="Participante 2";
    const QJsonObject data{{one,QJsonObject{{"embedding",QJsonArray{0.5,0.2}}}},{two,QJsonObject{}}};
    writeFile(folder+"/voices.json",QJsonDocument(data).toJson());
    writeFile(folder+"/notas.md","## Participantes\n- **Participante 1**\n- **Participante 2**\n"
             "## Transcrição completa\nParticipante 2: Texto preservado.\nParticipante 1: Resposta.");
    writeFile(folder+"/transcript.json",R"([{"speaker":"Participante 1"},{"speaker":"Participante 2"}])");
    applyVoiceLabels(profile,folder,{folder+"/notas.md"},data,{{one,"Ana"}},{two});
    auto md=readFile(folder+"/notas.md");
    check(md.contains("**Ana**")&&!md.contains("**Participante 2**")&&md.contains("Participante 2: Texto preservado."),"voice roster");
    auto turns=QJsonDocument::fromJson(readFile(folder+"/transcript.json")).array();
    check(turns.at(0).toObject()["speaker"]=="Ana"&&turns.at(1).toObject()["speaker"]==two,"preserve transcript");
    auto store=QJsonDocument::fromJson(readFile(profile+"/speakers.json")).array();
    enroll(store,"Ana",QJsonArray{0.1,0.4});
    check(store.size()==1&&store.at(0).toObject()["n"].toInt()==2,"voice centroid");
    check(renameInMarkdown("Ana e Lia",{{"Ana","Lia"},{"Lia","Ana"}},{})=="Lia e Ana","simultaneous renames");
}
void integration() {
    testConversation();
    QTemporaryDir root;
    check(root.isValid(),"tempdir");
    QString p=root.path(),dir=p+"/recordings/2026-05-10";
    testVoiceReview(p);
    check(QDir().mkpath(dir),"mkdir");
    writeFile(p+"/config.toml",("[output]\nrecordings_dir='"+p+"/recordings'\n[ui]\npending_window_days=0\n[timesheet]\nenabled=true\nsuggest=true\n").toUtf8());
    QJsonObject meta{{"status","done"},{"title","Reunião sintética"},{"client","Árvore"},
        {"started_at","2026-05-10T11:00:00"},{"ended_at","2026-05-10T12:00:00"},{"duration_seconds",3600}};
    writeFile(dir+"/meta.json",QJsonDocument(meta).toJson());
    writeFile(dir+"/notas.md","---\ntitulo: Reunião sintética\n---\n# Reunião sintética\n\n"
        "## Participantes\n- **João** — Dev\n## Pendências e Ações\n- **[Eu]** Rever a proposta [00:05]\n"
        "## Transcrição completa\n\nTeste de transcrição");
    indexMeeting(p,dir);
    indexMeeting(p,dir);
    auto stats=homeStats(p);
    check(stats["total"].toInt()==1&&stats["clients"].toInt()==1&&stats["seconds"].toInt()==3600,"homeStats");
    check(pending(p).size()==1&&pending(p).first()["label"].toString()=="Eu","pending");
    auto plan=index::select({"proposta"},"João","Árvore","","","done",false,true);
    check(index::search((p+"/index.db").toStdString(),plan,-1).size()==1,"FTS5");
    Ledger ledger(p,config(p));
    check(ledger.run("SELECT * FROM entries").size()==1,"dedupe");
    check(ledger.one("SELECT minutes FROM entries")["minutes"].toInt()==60,"minutes");
    Tokens theme{{"highlight","#ffff00"},{"on_highlight","#111111"},{"accent","#dd4444"}};
    std::unique_ptr<QWidget> reader(notes(nullptr,theme,p,dir)),tasks(actions(nullptr,theme,p)),hours(timesheet(nullptr,theme,p));
    check(reader->findChild<QTextBrowser*>()->toPlainText().contains("Rever a proposta"),"viewer");
    auto failed=p+"/recordings/test-failed";
    check(QDir().mkpath(failed),"failed folder");
    writeFile(failed+"/meta.json",R"({"status":"failed","started_at":"2026-05-08T09:00:00","error":"Falha sintética"})");
    std::unique_ptr<QWidget> failure(notes(nullptr,theme,p,failed));
    auto stage=failure->findChild<QLabel*>("noteStage");
    check(stage&&stage->text()=="Falhou","failed meeting");
    writeFile(failed+"/.deleted",{});
    removeMeetingIndex(p,failed);
    auto filter=tasks->findChild<QButtonGroup*>();
    check(filter&&filter->buttons().size()==5,"action hub filters");
    check(tasks->findChild<QComboBox*>("actionClient")->count()==2,"action clients");
    check(labelRank("BLOQUEANTE")==0&&labelRank("OPEN")==1&&labelRank("Eu")==2,"action priority");
    filter->button(1)->click();
    check(!tasks->findChild<QCheckBox*>("actionDone"),"blocking filter");
    filter->button(0)->click();
    auto dismiss=tasks->findChild<QToolButton*>("actionDismiss");
    check(dismiss,"action dismiss button");
    dismiss->click();
    check(pending(p).isEmpty(),"dismissed");
    filter->button(3)->click();
    auto reopen=tasks->findChild<QToolButton*>("actionReopen");
    check(reopen,"action reopen button");
    reopen->click();
    check(pending(p).size()==1,"reopened");
    filter->button(0)->click();
    auto checkbox=tasks->findChild<QCheckBox*>("actionDone");
    check(checkbox&&!checkbox->isChecked(),"action checkbox");
    checkbox->click();
    check(pending(p).isEmpty(),"done");
    ledger.run("UPDATE entries SET status='discarded'");
    indexMeeting(p,dir);
    check(pending(p).isEmpty(),"sidecar");
    check(ledger.one("SELECT status FROM entries")["status"].toString()=="discarded","tombstone");
    auto id=ledger.resolve("Árvore",true);
    check(ledger.resolve("arvore")==id,"aliases");
    check(recordsCli(p,{"reindex"})==0,"reindex");
    check(recordsCli(p,{"show","1","--json","--transcript"})==0,"show");
    QStringList suggestArgs{"timesheet","suggest","--key","unit","--date","2026-05-11","--start","09:00","--end","09:15","--client","arvore"};
    check(recordsCli(p,suggestArgs)==0,"suggest");
    suggestArgs.replaceInStrings("09:15","09:45");
    check(recordsCli(p,suggestArgs)==0,"update");
    check(ledger.one("SELECT minutes FROM entries WHERE source_key='unit'")["minutes"].toInt()==45,"suggested minutes");
    check(recordsCli(p,{"timesheet","list","--month","2026-05","--suggested","--json"})==0,"list");
    check(recordsCli(p,{"timesheet","backup"})==0,"backup");
    ledger.run("UPDATE entries SET comp_time=1 WHERE status='discarded'");
    auto data=workbook(ledger.run("SELECT *,client_text client,project_text project FROM entries WHERE status='discarded'"),{});
    check(data.startsWith("PK")&&data.contains("SUMIF"),"OOXML");
#ifdef SCRIBA_HAS_ZIP_READER
    auto xlsx=p+"/sample.xlsx";
    writeFile(xlsx,data);
    check(recordsCli(p,{"timesheet","import",xlsx,"--dry-run"})==0,"dry-run");
    check(ledger.run("SELECT * FROM entries WHERE origin='import'").isEmpty(),"dry-run unchanged");
    check(recordsCli(p,{"timesheet","import",xlsx})==0,"import");
    check(recordsCli(p,{"timesheet","import",xlsx})==0,"reimport");
    check(ledger.run("SELECT * FROM entries WHERE origin='import'").size()==1,"import idempotence");
    check(ledger.one("SELECT comp_time FROM entries WHERE origin='import'")["comp_time"].toBool(),"comp time XLSX round trip");
#endif
    check(ledger.one("PRAGMA user_version")["user_version"].toInt()==4,"time schema");
    check(recordsCli(p,{"timesheet","add","--date","2026-06-01","--start","08:00","--end","09:00","--client","ACME","--compensar"})==0,"comp time CLI");
    auto comp=ledger.one("SELECT * FROM entries WHERE work_date='2026-06-01' AND comp_time=1");
    check(!comp.isEmpty()&&!comp["overtime"].toBool(),"comp time persisted");
    testEntryEditor(ledger,p);
}
}
int main(int argc,char** argv) {
    QApplication app(argc,argv);
    try { scriba::pure::integration();std::cout<<"records OK\n";return 0; }
    catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
