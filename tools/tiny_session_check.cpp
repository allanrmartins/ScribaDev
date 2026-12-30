#include "speech.hpp"
#include "tiny_plugin.hpp"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QDateTime>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <algorithm>
#include <future>
#include <iostream>
#include <vector>

using namespace scriba::pure;

static void check(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {
        const auto args=app.arguments();
        if (args.size()!=3) return 2;
        QTemporaryDir home;
        check(home.isValid(),"temporary directory");
        const auto package=tiny::folder(home.path());
        check(QDir().mkpath(package),"plugin directory");
        for (const auto& a : tiny::assets)
            check(QFile::copy(QDir(args[2]).filePath(a.name),QDir(package).filePath(a.name)),"copy component");
        const auto path=tiny::modelFile(package);
        SpeechOptions opts;
        opts.cache=createSpeechCache();
        opts.device="cpu";
        opts.language="pt";
        QElapsedTimer clock;
        clock.start();
        std::async(std::launch::async,[&]{prepareTinySpeech(path,opts);}).get();
        std::cout<<"preload_ms="<<clock.elapsed()<<'\n';
        QByteArray reference;
        auto run=[&] {
            QTemporaryDir rec;
            check(rec.isValid(),"create recording");
            for (const auto name:{"mic.wav","meta.json"})
                check(QFile::copy(QDir(args[1]).filePath(name),rec.filePath(name)),"copy input");
            clock.restart();
            transcribe(rec.path(),path,opts);
            const auto ms=clock.nsecsElapsed()/1e6;
            QFile transcript(rec.filePath("transcript.json"));
            check(transcript.open(QIODevice::ReadOnly),"read transcript");
            auto bytes=transcript.readAll();
            check(!QJsonDocument::fromJson(bytes).array().isEmpty(),"empty transcript");
            if (reference.isEmpty()) reference=bytes;
            check(reference==bytes,"different transcript after reuse");
            return ms;
        };
        std::cout<<"first_after_preload_ms="<<run()<<'\n';
        std::vector<double> warm;
        for (int i=0;i<5;++i) warm.push_back(run());
        std::sort(warm.begin(),warm.end());
        std::cout<<"warm_ms="<<warm[2]<<" min_ms="<<warm.front()<<" max_ms="<<warm.back()<<'\n';

        // Even fixed-language sessions require all components intact. Restore
        // mtime after writing the same number of bytes to exercise change time.
        QFile file(QDir(package).filePath("tinylid.bin"));
        check(file.open(QIODevice::ReadWrite),"open private copy");
        auto stamp=file.fileTime(QFileDevice::FileModificationTime);
        auto original=file.read(1);
        auto replace=[&](char byte){
            check(file.seek(0) && file.putChar(byte) && file.flush(),"write test byte");
            check(file.setFileTime(stamp,QFileDevice::FileModificationTime),"restore modification time");
            file.close();
        };
        check(original.size()==1,"read test byte");
        replace(original.at(0)^1);
        bool rejected=false;
        try { prepareTinySpeech(path,opts); }
        catch (const std::exception&) { rejected=true; }
        check(rejected,"modified component reused");
        check(file.open(QIODevice::ReadWrite),"reopen component");
        replace(original.at(0));
        opts.language="auto";
        run();
        opts.language="pt-BR";
        run();
        std::cout<<"cache invalidation, language switch and transcript OK\n";
    } catch (const std::exception& ex) {
        std::cerr<<ex.what()<<'\n';
        return 1;
    }
}
