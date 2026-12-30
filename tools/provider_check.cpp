// Offline CLI integration test. Only loopback, synthetic speech and dummy keys.
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QDebug>
#include <stdexcept>

static void require(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}
static QByteArray read(const QString& path) {
    QFile f(path);
    require(f.open(QIODevice::ReadOnly),"open result");
    return f.readAll();
}
static void write(const QString& path,const QByteArray& data) {
    QFile f(path);
    require(f.open(QIODevice::WriteOnly) && f.write(data)==data.size(),"write config");
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {
        const auto args=app.arguments();
        require(args.size()==3,"expected CLI and fixture");
        QTemporaryDir home;
        require(home.isValid(),"temporary profile");
#ifdef Q_OS_MACOS
        const auto profile=home.filePath("Library/Application Support/ScribaDev");
#else
        const auto profile=home.filePath("ScribaDev");
#endif
        const auto folder=home.filePath("reunião");
        require(QDir().mkpath(folder) && QDir().mkpath(profile),"create folders");
        for(auto file:{"meta.json","mic.wav"})
            require(QFile::copy(args[2]+"/"+file,folder+"/"+file),"copy fixture");
        QTcpServer server;
        require(server.listen(QHostAddress::LocalHost,0),"listen");
        const auto base="http://127.0.0.1:"+QByteArray::number(server.serverPort());
        QProcess child;
        auto env=QProcessEnvironment::systemEnvironment();
        env.insert("HOME",home.path());
        env.insert("LOCALAPPDATA",home.path());
        env.insert("QT_QPA_PLATFORM","offscreen");
        env.insert("NO_PROXY","127.0.0.1,localhost");
        child.setProcessEnvironment(env);
        auto start=[&](const QString& command,const QByteArray& provider){
            write(profile+"/config.toml",
                "[whisper]\nengine='cloud'\ncloud_base_url='"+base+"/v1'\ncloud_api_key='asr-fixture'\ncloud_model='test-asr'\n"
                "[summary]\nenabled=true\nprovider='"+provider+"'\nopenai_base_url='"+base+"/v1'\n"
                "openai_api_key='chat-fixture'\nollama_base_url='"+base+"'\n"
                "[audio]\narchive_format='wav'\n[output]\nexport_dir='"+home.path().toUtf8()+"/export'\n"
                "recordings_dir='"+home.path().toUtf8()+"/recordings'\n");
            child.start(args[1],{command,folder});
            require(child.waitForStarted(4000),"CLI launch");
        };
        auto reply=[&](const QByteArray& endpoint,const QByteArray& key,const QByteArray& body,bool audio=false){
            require(server.waitForNewConnection(8000),"expected local request");
            auto socket=server.nextPendingConnection();
            QByteArray req;
            int n=-1;
            qsizetype payload=0;
            while(n<0 || req.size()<payload+n){
                require(socket->bytesAvailable() || socket->waitForReadyRead(4000),"incomplete request");
                req+=socket->readAll();
                require(req.size()<2000000,"unexpected payload size");
                if(!payload && req.contains("\r\n\r\n")){
                    payload=req.indexOf("\r\n\r\n")+4;
                    for(const auto& h:req.left(payload).toLower().split('\n'))
                        if(h.startsWith("content-length:")) n=h.mid(15).trimmed().toInt();
                    require(n>0,"missing content length");
                }
            }
            require(req.startsWith("POST "+endpoint+" "),"wrong endpoint");
            const auto headers=req.left(payload).toLower();
            require(key.isEmpty() ? !headers.contains("authorization:") :
                    headers.contains("authorization: bearer "+key+"\r\n"),"unexpected credentials");
            if(audio) {
                require(req.contains("test-asr") && req.contains("verbose_json") &&
                        req.contains("RIFF") && req.contains("audio/wav") && !req.contains("chat-fixture"),"audio contract");
            } else {
                const auto obj=QJsonDocument::fromJson(req.mid(payload)).object();
                require(obj["messages"].toArray().size()==2 && req.contains("Fala local") &&
                        !req.contains("RIFF") && !req.contains("asr-fixture"),"chat contract");
            }
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "+
                          QByteArray::number(body.size())+"\r\n\r\n"+body);
            socket->disconnectFromHost();
            if(socket->state()!=QAbstractSocket::UnconnectedState) socket->waitForDisconnected(4000);
        };
        auto done=[&](bool expected){
            require(child.waitForFinished(8000),"CLI timeout");
            const auto log=child.readAllStandardError();
            require(!log.contains("asr-fixture") && !log.contains("chat-fixture"),"credential in log");
            if ((child.exitCode()==0)!=expected) qWarning()<<log;
            require(child.exitStatus()==QProcess::NormalExit && (child.exitCode()==0)==expected,"unexpected exit");
        };
        start("process","openai");
        reply("/v1/audio/transcriptions","asr-fixture",R"({"segments":[{"start":0.2,"end":2.3,"text":"Fala local"}]})",true);
        reply("/v1/chat/completions","chat-fixture",R"({"choices":[{"message":{"content":"Resumo um"}}]})");
        done(true);
        require(read(folder+"/notas.md").contains("Resumo um"),"OpenAI summary");
        start("summarize","ollama");
        reply("/api/chat","",R"({"message":{"content":"Resumo dois"}})");
        done(true);
        require(read(folder+"/notas.md").contains("Resumo dois"),"Ollama summary");
        const auto original=read(folder+"/transcript.json");
        start("transcribe","ollama");
        reply("/v1/audio/transcriptions","asr-fixture",R"({"bad":true})",true);
        done(false);
        require(read(folder+"/transcript.json")==original,"invalid reply damaged transcript");
        return 0;
    } catch(const std::exception& e) { qWarning()<<e.what(); return 1; }
}
