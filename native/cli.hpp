#pragma once
#include "meeting_db.hpp"
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string_view>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#endif

namespace scriba::cli {
namespace fs=std::filesystem;
using namespace scriba::index;

inline std::string pathUtf8(const fs::path& path) {
    const auto bytes = path.u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

inline string quote(const string& text) {
    static constexpr char hex[]="0123456789abcdef";
    string out="\"";
    for (unsigned char c : text) {
        switch(c) {
            case '\\': out+="\\\\"; break;
            case '"': out+="\\\""; break;
            case '\b': out+="\\b"; break;
            case '\t': out+="\\t"; break;
            case '\n': out+="\\n"; break;
            case '\f': out+="\\f"; break;
            case '\r': out+="\\r"; break;
            default:
                if (c<32) { out+="\\u00"; out+=hex[c/16]; out+=hex[c%16]; }
                else out+=static_cast<char>(c);
        }
    }
    return out+'"';
}

inline string get(const Fields& fields, const string& key) {
    for (const auto& c : fields) if (c.key==key) return c.value;
    return {};
}

inline void write_fields(std::ostream& stream,const Fields& values,const char* indent) {
    bool first=true;
    for (const auto& cell : values) {
        if (!first) stream<<",\n";
        first=false;
        stream<<indent<<quote(cell.key)<<": ";
        if (cell.kind==0) stream<<"null";
        else if (cell.kind==1) stream<<cell.value;
        else stream<<quote(cell.value);
    }
}

inline string json(const Results& rows) {
    if (rows.empty()) return "[]\n";
    std::ostringstream stream;
    stream<<"[\n";
    bool first=true;
    for (const auto& row : rows) {
        if (!first) stream<<",\n";
        first=false;
        stream<<"  {\n";
        write_fields(stream,row.fields,"    ");
        stream<<",\n    \"participants\": [";
        bool person=true;
        for (const auto& p : row.people) {
            stream<<(person ? "\n" : ",\n")<<"      {\n";
            person=false;
            write_fields(stream,p,"        ");
            stream<<"\n      }";
        }
        if (!person) stream<<"\n    ";
        stream<<"]\n  }";
    }
    stream<<"\n]\n";
    return std::move(stream).str();
}

inline string summary(const Results& rows) {
    if (rows.empty()) return "nenhuma reunião encontrada.\n";
    std::ostringstream stream;
    for (const auto& row : rows) {
        auto when=get(row.fields,"started_at").substr(0,16);
        std::replace(when.begin(),when.end(),'T',' ');
        if (when.empty()) when="?";
        auto title=get(row.fields,"title"), client=get(row.fields,"client");
        auto seconds=get(row.fields,"duration_s");
        auto mins=seconds.empty() ? 0 : std::stoll(seconds)/60;
        stream<<when<<string(16-when.size(),' ')<<"  "<<(title.empty()?"(sem título)":title);
        if (!client.empty()) stream<<" · "<<client;
        if (mins) stream<<"  ["<<mins<<" min]";
        stream<<"\n";
        bool first=true;
        for (const auto& p : row.people) {
            if (get(p,"kind")!="present") continue;
            stream<<(first ? "    presentes: " : ", ")<<get(p,"name");
            first=false;
        }
        if (!first) stream<<"\n";
        auto path=get(row.fields,"export_path");
        if (!path.empty()) stream<<"    "<<path<<"\n";
    }
    stream<<"\n"<<rows.size()<<" resultado(s)\n";
    return std::move(stream).str();
}

inline fs::path profile() {
#ifdef _WIN32
    for (auto name : {L"LOCALAPPDATA",L"USERPROFILE"}) {
        auto n=GetEnvironmentVariableW(name,nullptr,0);
        if (!n) continue;
        std::wstring dir(n,L'\0');
        auto length=GetEnvironmentVariableW(name,dir.data(),n);
        if (length==0 || length>=n) return {};
        dir.resize(length);
        return fs::path(dir)/"ScribaDev";
    }
    return {};
#elif defined(__APPLE__)
    const char* home=std::getenv("HOME");
    if (!home || !*home) return {};
    return fs::path(home)/"Library/Application Support/ScribaDev";
#else
    if (auto dir=std::getenv("XDG_DATA_HOME")) return fs::path(dir)/"ScribaDev";
    if (auto home=std::getenv("HOME")) return fs::path(home)/".local/share/ScribaDev";
    return {};
#endif
}

// Return nullopt for commands not yet migrated, ambiguous options and syntax
// errors. The existing parser then retains its exact usage messages and codes.
inline std::optional<string> dispatch(const Strings& args, const string& versionText) {
    if (args.size()==1 && args[0]=="--version") return "scribadev v"+versionText+"\n";
    if (args.empty() || args.front()!="search") return {};
    Strings words;
    string participant, client, since, until, status="done";
    long long limit=20;
    bool asJson=false, positional=false, ended=false;
    for (size_t i=1;i<args.size();++i) {
        const auto& token=args[i];
        if (positional || token.empty() || token.front()!='-' || token=="-") {
            if (ended) return {};
            // Uncommon Unicode separators use the full command-line parser.
            auto contains = [&](std::string_view separator) {
#if defined(__cpp_lib_string_contains) && __cpp_lib_string_contains >= 202011L
                return token.contains(separator);
#else
                return token.find(separator)!=string::npos;
#endif
            };
            if (contains("\xc2\xa0") || contains("\xe2\x80") || contains("\xe3\x80\x80")) return {};
            std::istringstream in(token);
            for (string w; in>>w;) words.push_back(w);
            continue;
        }
        if (token=="--") { positional=true; continue; }
        if (!words.empty()) ended=true;
        if (token=="--json") {asJson=true;continue;}
        auto equal=token.find('=');
        string key=token.substr(0,equal), value;
        if (equal!=string::npos) value=token.substr(equal+1);
        else {
            if (++i>=args.size()) return {};
            value=args[i];
            if (value.size()>1 && value.front()=='-' && key!="--limit") return {};
        }
        if (key=="-p" || key=="--participant") participant=value;
        else if (key=="-c" || key=="--client") client=value;
        else if (key=="--since") since=value;
        else if (key=="--until") until=value;
        else if (key=="--status") status=value;
        else if (key=="--limit") {
            auto end=value.data()+value.size();
            auto v=std::from_chars(value.data(),end,limit);
            if (v.ec!=std::errc() || v.ptr!=end) return {};
        } else return {};
    }
    auto dir=profile();
    if (dir.empty() || !dir.is_absolute()) return {};
    fs::create_directories(dir/"logs");
    auto plan=select(words,participant,client,since,until,status,true,asJson);
    auto rows=search(pathUtf8(dir/"index.db"),plan,limit);
    return asJson ? json(rows) : summary(rows);
}
}
