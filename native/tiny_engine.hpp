#pragma once
#include "tiny_plugin.hpp"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace scriba::pure::tiny {

// Only the opaque handles and function signatures used from TinyASR's
// C API v10 (include/tinyasr.h and include/tinylid.h, dkaraush/tinyasr).
// Neither the plugin SDK nor Rust is needed to build the host.
struct tinyasr_models;
struct tinyasr_session;
struct tinyasr_file;
struct TinylidModel;

class Api {
    // Hold one explicit load reference for as long as any decoder, session
    // or model uses these function pointers, also during stack unwinding.
    struct Library : QLibrary {
        explicit Library(const QString& model) : QLibrary(model) {
            setLoadHints(QLibrary::ResolveAllSymbolsHint);
            if (!load()) throw std::runtime_error(("Não foi possível carregar o plugin TinyASR: " + errorString()).toStdString());
        }
        ~Library() override { unload(); }
    } library;

    template<class Signature>
    Signature* resolve(const char* name) {
        const auto symbol=library.resolve(name);
        if (!symbol) throw std::runtime_error(std::string("Plugin TinyASR incompleto. Símbolo ausente: ") + name);
        return reinterpret_cast<Signature*>(symbol);
    }

public:
    explicit Api(const VerifiedPackage& package) : library(package.library) {
        if (tinyasr_version()!=10)
            throw std::runtime_error("Versão incompatível do plugin TinyASR. Instale a versão para a API 10.");
    }

#define SCRIBA_TINY_IMPORT(name, signature) std::add_pointer_t<signature> name = resolve<signature>(#name)
    SCRIBA_TINY_IMPORT(tinyasr_version, uint32_t());
    SCRIBA_TINY_IMPORT(tinyasr_load, tinyasr_models*(const uint8_t*,size_t,const uint8_t*,size_t,char*,size_t));
    SCRIBA_TINY_IMPORT(tinyasr_free, void(tinyasr_models*));
    SCRIBA_TINY_IMPORT(tinyasr_set_threads, void(tinyasr_models*,uint32_t));
    SCRIBA_TINY_IMPORT(tinyasr_file_new, tinyasr_file*(const tinyasr_models*,const char*,uint32_t,char*,size_t));
    SCRIBA_TINY_IMPORT(tinyasr_file_set_context, void(tinyasr_file*,const char*,const char*,const char*,float));
    SCRIBA_TINY_IMPORT(tinyasr_file_push, void(tinyasr_file*,const float*,size_t));
    SCRIBA_TINY_IMPORT(tinyasr_file_next, const char*(tinyasr_file*));
    SCRIBA_TINY_IMPORT(tinyasr_file_finish, void(tinyasr_file*));
    SCRIBA_TINY_IMPORT(tinyasr_file_free, void(tinyasr_file*));
    SCRIBA_TINY_IMPORT(tinyasr_session_new, tinyasr_session*(const tinyasr_models*,const char*,double(*)(),uint32_t,int,char*,size_t));
    SCRIBA_TINY_IMPORT(tinyasr_session_set_context, void(tinyasr_session*,const char*,const char*,const char*,float));
    SCRIBA_TINY_IMPORT(tinyasr_session_push, const char*(tinyasr_session*,const float*,size_t));
    SCRIBA_TINY_IMPORT(tinyasr_session_free, void(tinyasr_session*));
    SCRIBA_TINY_IMPORT(tinylid_load, TinylidModel*(const uint8_t*,size_t));
    SCRIBA_TINY_IMPORT(tinylid_free, void(TinylidModel*));
    SCRIBA_TINY_IMPORT(tinylid_set_threads, void(TinylidModel*,uint32_t));
    SCRIBA_TINY_IMPORT(tinylid_set_vad, int32_t(TinylidModel*,const uint8_t*,size_t));
    SCRIBA_TINY_IMPORT(tinylid_detect, int32_t(const TinylidModel*,const float*,size_t,const char*,char*,size_t,float*));
#undef SCRIBA_TINY_IMPORT
};

inline bool isModel(const QString& path) {
    return path.endsWith(".tzf", Qt::CaseInsensitive);
}

inline QJsonArray array(const char* json) {
    const auto data = QJsonDocument::fromJson(json ? QByteArray(json) : QByteArray());
    if (!data.isArray()) throw std::runtime_error("Resposta inválida do TinyASR.");
    return data.array();
}

// Use the word times for turn boundaries and keep punctuation attached to words.
struct Phrase {
    double start{}, end{};
    QString text;
    void add(const QJsonObject& word) {
        const auto value=word["text"].toString();
        if (value.isEmpty()) return;
        if (text.isEmpty()) start=word["start"].toDouble();
        else if (!word["join"].toBool()) text+=' ';
        end=std::max(start+0.01,word["end"].toDouble());
        text+=value;
    }
};

class Model {
public:
    const Api api;
private:
    std::unique_ptr<tinyasr_models, decltype(api.tinyasr_free)> asr{nullptr,api.tinyasr_free};
    std::unique_ptr<TinylidModel, decltype(api.tinylid_free)> lid{nullptr,api.tinylid_free};
    QByteArray language;
    int workers=0;
    static const uint8_t* raw(const QByteArray& b) {
        return reinterpret_cast<const uint8_t*>(b.constData());
    }
public:
    const Snapshot ids;
    static QByteArray normalize(QString code) {
        auto lang=code.trimmed().toLower().replace('_','-').section('-',0,0).toUtf8();
        if (lang=="auto") lang.clear();
        if (!lang.isEmpty() && lang!="pt" && lang!="es" && lang!="it" && lang!="en")
            throw std::runtime_error("O plugin TinyASR reconhece português, espanhol, italiano e inglês. Selecione outro modelo para este idioma.");
        return lang;
    }
    Model(VerifiedPackage package,const QByteArray& code,int threads)
        : api(package), language(code), ids(package.ids) {
        char error[512]{};
        asr.reset(api.tinyasr_load(raw(package.asr),package.asr.size(),raw(package.vad),
                                   package.vad.size(),error,sizeof error));
        if (!asr) throw std::runtime_error(std::string("TinyASR: ")+error);
        package.asr.clear();
        if (language.isEmpty()) {
            lid.reset(api.tinylid_load(raw(package.lid),package.lid.size()));
            if (!lid || api.tinylid_set_vad(lid.get(),raw(package.vad),package.vad.size())!=0)
                throw std::runtime_error("Não foi possível inicializar a identificação de idioma do TinyASR.");
        }
        configure(code,threads);
    }
    // Only while idle, before creating a new file decoder or live session.
    void configure(const QByteArray& code,int threads) {
        language=code;
        const int count=std::clamp(threads,1,32);
        if (count==workers) return;
        api.tinyasr_set_threads(asr.get(),count);
        if (lid) api.tinylid_set_threads(lid.get(),count);
        workers=count;
    }
    auto get() const { return asr.get(); }
    bool automatic() const { return bool(lid); }
    QByteArray detect(const std::vector<float>& samples) const {
        if (!lid) return language;
        char code[32]{};
        const int result=api.tinylid_detect(lid.get(),samples.data(),samples.size(),"pt,es,it,en",code,sizeof code,nullptr);
        if (result<0) throw std::runtime_error("Falha ao identificar o idioma da gravação.");
        return code;
    }
};

// One state per track. The model outlives the session and is shared by both
// tracks on the preview thread. Never send live audio to a remote service.
class Stream {
    Model& model;
    std::unique_ptr<tinyasr_session, decltype(model.api.tinyasr_session_free)> session{nullptr,model.api.tinyasr_session_free};
    std::vector<float> pending;
    double skipped=0;
public:
    explicit Stream(Model& owner) : model(owner) {}
    Phrase partial;
    template<typename Emit>
    void push(const std::vector<float>& samples,const QByteArray& prompt,Emit emitPhrase) {
        const float* data=samples.data();
        size_t count=samples.size();
        if (!session) {
            if (model.automatic()) {
                pending.insert(pending.end(),samples.begin(),samples.end());
                if (pending.size()<48000) return;
                data=pending.data();
                count=pending.size();
            }
            const auto code=model.detect(model.automatic()?pending:samples);
            if (code.isEmpty()) { skipped+=double(count)/16000; pending.clear(); return; }
            char error[512]{};
            session.reset(model.api.tinyasr_session_new(model.get(),code.constData(),nullptr,1,1,error,sizeof error));
            if (!session) throw std::runtime_error(error);
            if (!prompt.isEmpty()) model.api.tinyasr_session_set_context(session.get(),prompt.constData(),nullptr,nullptr,0);
        }
        auto events=array(model.api.tinyasr_session_push(session.get(),data,count));
        pending.clear();
        for (auto event : events) {
            const auto obj=event.toObject();
            const auto type=obj["type"].toString();
            if (type!="commit" && type!="partial") continue;
            Phrase line;
            for (const auto& word : obj[type=="commit"?"words":"open"].toArray()) line.add(word.toObject());
            if (type=="partial")
                for (const auto& word : obj["tail"].toArray()) line.add(word.toObject());
            line.start+=skipped;
            line.end+=skipped;
            if (type=="partial") partial=std::move(line);
            else {
                partial={};
                if (!line.text.isEmpty()) emitPhrase(line);
            }
        }
    }
};
}
