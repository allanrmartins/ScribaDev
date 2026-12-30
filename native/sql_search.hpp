#pragma once
#include "chat.hpp"
#ifdef _WIN32
#include <winsqlite/winsqlite3.h>
#else
#include <sqlite3.h>
#endif
#include <memory>
#include <mutex>
#include <stdexcept>

namespace scriba::chat {
// One transient FTS index per meeting. Calls can be made from successive
// worker threads. The lock also protects a window closing during a search.
class TranscriptIndex {
    struct Close { void operator()(sqlite3* db) const noexcept { sqlite3_close(db); } };
    struct Finish { void operator()(sqlite3_stmt* stmt) const noexcept { sqlite3_finalize(stmt); } };
    using Statement = std::unique_ptr<sqlite3_stmt,Finish>;
    std::unique_ptr<sqlite3,Close> db;
    Statement query;
    std::mutex mutex;
    using Hits = std::vector<std::pair<int,double>>;
    // Each index is immutable. Only keep row IDs and scores for recent searches,
    // never a second copy of the transcript. Bound both keys and result counts.
    std::map<std::pair<string,int>,Hits> recent;

    void require(int status) const {
        if (status!=SQLITE_OK) throw std::runtime_error(db ? sqlite3_errmsg(db.get()) : "SQLite indisponível");
    }
    void execute(const char* sql) { require(sqlite3_exec(db.get(),sql,nullptr,nullptr,nullptr)); }
    Statement prepare(const char* sql) {
        sqlite3_stmt* raw = nullptr;
        require(sqlite3_prepare_v2(db.get(),sql,-1,&raw,nullptr));
        return Statement(raw);
    }
public:
    explicit TranscriptIndex(const Lines& chunks) {
        sqlite3* raw = nullptr;
        const int rc = sqlite3_open_v2(":memory:", &raw, SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_NOMUTEX,nullptr);
        db.reset(raw);
        require(rc);
        execute("CREATE VIRTUAL TABLE t USING fts5(body)");
        execute("BEGIN");
        auto insert = prepare("INSERT INTO t (body) VALUES (?)");
        for (const auto& chunk : chunks) {
            // chunks lives until after the prepared insert is finalized.
            require(sqlite3_bind_text(insert.get(),1,chunk.data(),int(chunk.size()),SQLITE_STATIC));
            if (sqlite3_step(insert.get())!=SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db.get()));
            require(sqlite3_reset(insert.get()));
        }
        execute("COMMIT");
        query = prepare("SELECT rowid, bm25(t) AS s FROM t WHERE t MATCH ? ORDER BY s LIMIT ?");
    }
    std::vector<int> search(const Lines& queries, int perQuery, int total) {
        std::lock_guard<std::mutex> lock(mutex);
        auto stmt = query.get();
        if (!stmt) return {};
        Ranking ranking;
        for (const auto& q : queries) {
            if (q.empty()) continue;
            const bool cacheable = perQuery > 0 && perQuery <= 20 && q.size() <= 4096;
            if (cacheable) {
                auto known = recent.find({q,perQuery});
                if (known != recent.end()) {
                    for (auto hit : known->second) ranking.add(hit.first,hit.second);
                    continue;
                }
            }
            sqlite3_reset(stmt);
            require(sqlite3_bind_text(stmt,1,q.data(),int(q.size()),SQLITE_TRANSIENT));
            require(sqlite3_bind_int(stmt,2,perQuery));
            int rc;
            Hits batch;
            while ((rc=sqlite3_step(stmt))==SQLITE_ROW)
                batch.emplace_back(sqlite3_column_int(stmt,0),sqlite3_column_double(stmt,1));
            if (rc==SQLITE_DONE) {
                for (auto hit : batch) ranking.add(hit.first,hit.second);
                if (cacheable) {
                    if (recent.size() >= 64) recent.clear();
                    recent.emplace(std::make_pair(q,perQuery),std::move(batch));
                }
            } else if (rc!=SQLITE_ERROR) require(rc);
        }
        sqlite3_reset(stmt);
        sqlite3_clear_bindings(stmt);
        return ranking.top(total);
    }
    void close() {
        std::lock_guard<std::mutex> lock(mutex);
        query.reset();
        db.reset();
        recent.clear();
    }
};
}
