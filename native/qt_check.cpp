// Exercise the actual desktop components without initializing CPython or PySide.
#include "qt_chat.hpp"
#include "qt_records.hpp"
#include "qt_http.hpp"
#include "qt_tray.hpp"
#include "qt_dialogs.hpp"
#include "transcription.hpp"
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
#include "sql_search.hpp"
#include <QtWidgets/QApplication>
#include <iostream>
#include <thread>

#define VERIFY(e) do { if (!(e)) { std::cerr << "failed: " #e "\n"; return 1; } } while (false)

int main(int argc, char** argv) {
    QApplication app(argc,argv);
    using namespace scriba;
    Tokens t{{"font_size","9"},{"font_size_small","8"},{"text","#d4d4d4"},
             {"surface","#252526"},{"accent","#0e639c"},{"border","#333333"},{"muted","#9d9d9d"}};
    t.emplace("highlight","#ffff00");
    t.emplace("accent_hover","#1177bb");
    t.emplace("on_highlight","#000000");
    auto ptr=[](QWidget* w){return reinterpret_cast<uintptr_t>(w);};
    QWidget prompt;
    auto controls=ui::Dialog(ptr(&prompt),t,1).ask("2");
    auto number=static_cast<QLineEdit*>(ui::widget(controls.at("_entry")));
    VERIFY(number->text()=="2" && number->hasAcceptableInput());
    number->setText("1000");
    VERIFY(!number->hasAcceptableInput());
    QWidget home, settings, wizard, notes, sheet;
    auto view=ui::dashboard(ptr(&home),t,1,ptr(new QLabel),ptr(new QLabel),ptr(new QWidget));
    VERIFY(view.count("_lt_view") && view.count("_settings_btn"));
    auto prefs=ui::preferences(ptr(&settings),t,false,{});
    auto holder=ui::settingsForm(prefs.at("_tabs"),"Áudio",false);
    VERIFY(ui::settingsForm(holder,"Dispositivo",true));
    auto onboarding=ui::preferences(ptr(&wizard),t,true,{"tiny","base"});
    VERIFY(onboarding.count("_model_1"));
    auto pages=static_cast<QStackedWidget*>(ui::widget(onboarding.at("_stack")));
    VERIFY(pages->count()==6 && pages->currentIndex()==0);
    VERIFY(!onboarding.count("_hf_token") && !onboarding.count("_hf_eye"));
    VERIFY(pages->widget(3)->isAncestorOf(ui::widget(onboarding.at("_voices_next"))));
    VERIFY(pages->widget(3)->isAncestorOf(ui::widget(onboarding.at("_voices_skip"))));
    VERIFY(pages->widget(3)->findChildren<QLineEdit*>().isEmpty());
    auto records=ui::records(ptr(&notes),t,1,ptr(new QWidget),ptr(new QLabel),ptr(new QLabel));
    auto doc=records.at("_view");
    static_cast<QTextBrowser*>(ui::widget(doc))->setPlainText("Reunião\nreunião");
    VERIFY(ui::highlight(doc,"reunião",t)==2);
    ui::gotoHit(doc,1);
    VERIFY(static_cast<QTextBrowser*>(ui::widget(doc))->textCursor().selectedText()=="reunião");
    VERIFY(ui::highlight(doc,"",t)==0);
    auto tabs=ui::records(ptr(&sheet),t,1,0,0,0);
    VERIFY(static_cast<QTabWidget*>(ui::widget(tabs.at("_tabs")))->count()==4);
    auto body=http::payload("model","história","prompt");
    VERIFY(body.find("história")!=std::string::npos);
    VERIFY(http::answer(R"({"choices":[{"message":{"content":" sim "}}]})",true)=="sim");
    QTcpServer server;
    VERIFY(server.listen(QHostAddress::LocalHost,0));
    auto endpoint="http://127.0.0.1:"+std::to_string(server.serverPort())+"/api/chat";
    http::Response response;
    std::thread caller([&]{ response=http::post(endpoint,body,"test",3000); });
    QByteArray received;
    if (server.waitForNewConnection(5000)) {
        auto client=server.nextPendingConnection();
        while (!received.contains(body.c_str()) &&
               (client->bytesAvailable() || client->waitForReadyRead(2000)))
            received.append(client->readAll());
        QByteArray json=R"({"message":{"content":" certo "}})";
        client->write("HTTP/1.1 200 OK\r\nContent-Length: "+QByteArray::number(json.size())+
                      "\r\nConnection: close\r\n\r\n"+json);
        while (client->bytesToWrite() && client->waitForBytesWritten(2000)) {}
        client->disconnectFromHost();
    }
    caller.join();
    VERIFY(received.contains("POST /api/chat") && received.contains("Bearer test"));
    if (!response.error.empty()) std::cerr << response.status << " " << response.error << "\n";
    VERIFY(response.handled && response.status==200 && response.error.empty());
    VERIFY(http::answer(response.body,false)=="certo");
    QMenu menu;
    ui::TrayMenu tray(ptr(&menu),"Iniciar",{"Automático","Claro"});
    auto action=[&](const char* key){return reinterpret_cast<QAction*>(tray.bindings().at(key));};
    tray.sync("Ativo",true,false,4,true,0);
    VERIFY(action("_act_stop")->isVisible() && !action("_act_record")->isVisible());
    VERIFY(!action("_act_timesheet")->isVisible() && action("_act_autostart")->isChecked());
    VERIFY(action("_act_speakers")->menu()->actions().at(3)->isChecked());
    tray.sync("Pronto",false,true,0,false,1);
    VERIFY(!action("_act_stop")->isVisible() && action("_act_record")->isVisible());
    VERIFY(action("_act_timesheet")->isVisible() && !action("_act_autostart")->isChecked());
    VERIFY(whisper_decode(-1,false,1).beam==1 && whisper_decode(0,true,8).batch==8);
    VERIFY(std::string(whisper_target("cuda",false,true).device)=="cpu");
    QWidget window;
    ui::ChatPanel panel(&window,nullptr,t);
    window.resize(640,620);
    window.show();
    app.processEvents();
    auto entry = window.findChild<QLineEdit*>("chatEntry");
    VERIFY(entry);
    entry->setText("  entrega?  ");
    VERIFY(panel.ask()=="entrega?");
    VERIFY(panel.busy());
    entry->setText("outra pergunta");
    VERIFY(panel.ask().empty());
    chat::TranscriptIndex index({"Prazo de entrega", "Revisão de orçamento"});
    std::vector<int> result;
    std::thread worker([&] { result=index.search({chat::match({"entrega"})},5,10); });
    worker.join();
    VERIFY(result==std::vector<int>{1});
    VERIFY(index.search({chat::match({"orcamento"})},5,10)==std::vector<int>{2});
    panel.answer("entrega?", "**sexta**");
    VERIFY(!panel.busy() && panel.history().size()==1);
    bool markdown=false;
    for (auto label : window.findChildren<QLabel*>())
        if (label->text()=="**sexta**" && label->textFormat()==Qt::MarkdownText) markdown=true;
    VERIFY(markdown);
    for (int i=0;i<5;++i) panel.answer("qual?", "este");
    VERIFY(panel.warned());
    app.processEvents();
    VERIFY(!window.grab().isNull());
    entry->setText("/CLEAR");
    VERIFY(panel.ask().empty() && !panel.warned() && panel.history().empty());
    index.close();
    VERIFY(index.search({"entrega"},5,10).empty());
    std::cout << "ScribaDev native Qt + SQLite OK\n";
}
