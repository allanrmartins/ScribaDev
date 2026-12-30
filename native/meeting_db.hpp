#pragma once
#include "index_policy.hpp"
#ifdef _WIN32
#include <winsqlite/winsqlite3.h>
#else
#include <sqlite3.h>
#endif
#include <memory>
#include <stdexcept>

namespace scriba::index {
struct Cell {
    string key, value;
    int kind; // 0 null, 1 numeric, 2 text
};
using Fields = std::vector<Cell>;
struct Meeting {
    Fields fields;
    std::vector<Fields> people;
};
using Results = std::vector<Meeting>;

class Database {
    struct Close { void operator()(sqlite3* p) const { sqlite3_close(p); } };
    struct Finalize { void operator()(sqlite3_stmt* p) const { sqlite3_finalize(p); } };
    using Statement=std::unique_ptr<sqlite3_stmt,Finalize>;
    std::unique_ptr<sqlite3,Close> handle;

    void check(int rc) const {
        if (rc!=SQLITE_OK) throw std::runtime_error(handle ? sqlite3_errmsg(handle.get()) : "SQLite indisponível");
    }
    void exec(const string& sql) const {
        check(sqlite3_exec(handle.get(),sql.c_str(),nullptr,nullptr,nullptr));
    }
    Statement prepare(const string& sql) const {
        sqlite3_stmt* s=nullptr;
        check(sqlite3_prepare_v2(handle.get(),sql.c_str(),-1,&s,nullptr));
        return Statement(s);
    }
    bool next(const Statement& stmt) const {
        const auto rc=sqlite3_step(stmt.get());
        if (rc==SQLITE_ROW) return true;
        if (rc!=SQLITE_DONE) check(rc);
        return false;
    }
    static Fields fields(const Statement& stmt) {
        auto s=stmt.get();
        Fields out;
        for (int i=0;i<sqlite3_column_count(s);++i) {
            int type=sqlite3_column_type(s,i);
            auto data=reinterpret_cast<const char*>(sqlite3_column_text(s,i));
            out.push_back({sqlite3_column_name(s,i),data ? string(data,sqlite3_column_bytes(s,i)) : string(),
                          type==SQLITE_NULL ? 0 : (type==SQLITE_INTEGER || type==SQLITE_FLOAT ? 1 : 2)});
        }
        return out;
    }
public:
    explicit Database(const string& file) {
        sqlite3* db=nullptr;
        auto rc=sqlite3_open_v2(file.c_str(),&db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_NOMUTEX,nullptr);
        handle.reset(db);
        check(rc);
        check(sqlite3_busy_timeout(db,5000));
        int user=0;
        {
            auto s=prepare("PRAGMA user_version");
            if (next(s)) user=sqlite3_column_int(s.get(),0);
        }
        // Only the application migration path may replace a divergent index.
        if (user && user!=version) throw std::runtime_error("Versão do índice incompatível");
        if (!user) {
            exec("BEGIN IMMEDIATE");
            for (const auto& ddl : schema()) exec(ddl);
            exec("PRAGMA user_version="+std::to_string(version));
            exec("COMMIT");
        }
    }

    Results search(const Plan& plan, long long limit) const {
        auto rows=prepare(plan.sql);
        int n=0;
        for (const auto& v : plan.args)
            check(sqlite3_bind_text(rows.get(),++n,v.data(),int(v.size()),SQLITE_TRANSIENT));
        check(sqlite3_bind_int64(rows.get(),++n,limit));
        auto people=prepare("SELECT name, role, kind FROM participants WHERE meeting_id = ? ORDER BY kind, name");
        Results results;
        // Keep a single read snapshot and reuse the participant statement.
        while (next(rows)) {
            Meeting row{fields(rows),{}};
            check(sqlite3_bind_int64(people.get(),1,sqlite3_column_int64(rows.get(),0)));
            while (next(people)) row.people.push_back(fields(people));
            check(sqlite3_reset(people.get()));
            results.push_back(std::move(row));
        }
        return results;
    }
};

inline Results search(const string& file, const Plan& plan, long long limit) {
    return Database(file).search(plan,limit);
}
}
