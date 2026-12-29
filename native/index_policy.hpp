#pragma once
#include <string>
#include <vector>

namespace scriba::index {
using std::string;
using Strings = std::vector<string>;
inline constexpr int version = 3;
inline Strings schema() {
    return {
        R"sql(CREATE TABLE IF NOT EXISTS meetings (
        id            INTEGER PRIMARY KEY,
        folder        TEXT UNIQUE NOT NULL,
        started_at    TEXT,
        ended_at      TEXT,
        duration_s    INTEGER,
        status        TEXT,
        title         TEXT,
        client        TEXT,
        meeting_title TEXT,
        export_path   TEXT,
        indexed_at    TEXT
    ))sql",
        R"sql(CREATE INDEX IF NOT EXISTS ix_meetings_started ON meetings(started_at))sql",
        R"sql(CREATE INDEX IF NOT EXISTS ix_meetings_client  ON meetings(client))sql",
        R"sql(CREATE TABLE IF NOT EXISTS participants (
        meeting_id INTEGER NOT NULL REFERENCES meetings(id) ON DELETE CASCADE,
        name       TEXT NOT NULL,
        role       TEXT,
        kind       TEXT                 -- 'present' | 'mentioned'
    ))sql",
        R"sql(CREATE INDEX IF NOT EXISTS ix_part_name    ON participants(name))sql",
        R"sql(CREATE INDEX IF NOT EXISTS ix_part_meeting ON participants(meeting_id))sql",
        R"sql(CREATE TABLE IF NOT EXISTS action_items (
        meeting_id INTEGER NOT NULL REFERENCES meetings(id) ON DELETE CASCADE,
        key        TEXT NOT NULL,
        label      TEXT,
        text       TEXT,
        state      TEXT NOT NULL DEFAULT 'open',
        position   INTEGER
    ))sql",
        R"sql(CREATE INDEX IF NOT EXISTS ix_action_meeting ON action_items(meeting_id))sql",
        R"sql(CREATE INDEX IF NOT EXISTS ix_action_state   ON action_items(state))sql",
        R"sql(CREATE VIRTUAL TABLE IF NOT EXISTS meetings_fts USING fts5(title, client, participants, body, transcript))sql"
    };
}

// A whitespace-delimited phrase is always literal, including FTS operators.
inline string match(const Strings& words, bool transcript) {
    string terms;
    for (const auto& word : words) {
        if (word.empty()) continue;
        if (!terms.empty()) terms += ' ';
        terms += '"';
        for (char ch : word) {
            if (ch=='"') terms += '"';
            terms += ch;
        }
        terms += '"';
    }
    if (!transcript && !terms.empty()) return "{title client participants body} : ("+terms+")";
    return terms;
}

struct Plan {
    string sql;
    Strings args;
};
inline Plan select(const Strings& words, const string& participant, const string& client,
                   const string& since, const string& until, const string& status,
                   bool transcript, bool snippets) {
    auto terms = match(words,transcript);
    Plan plan;
    plan.sql = "SELECT m.*";
    if (!terms.empty() && snippets)
        plan.sql += ", snippet(meetings_fts, -1, '«', '»', ' … ', 14) AS snippet";
    plan.sql += " FROM meetings m";
    auto add = [&](const string& clause, const string& arg) {
        plan.sql += plan.args.empty() ? " WHERE " : " AND ";
        plan.sql += clause;
        plan.args.push_back(arg);
    };
    if (!terms.empty()) {
        plan.sql += " JOIN meetings_fts ON meetings_fts.rowid = m.id";
        add("meetings_fts MATCH ?",terms);
    }
    if (!participant.empty()) add("m.id IN (SELECT meeting_id FROM participants WHERE name LIKE ?)", "%"+participant+"%");
    if (!client.empty()) add("m.client LIKE ?", "%"+client+"%");
    if (!since.empty()) add("m.started_at >= ?",since);
    if (!until.empty()) add("m.started_at <= ?",until.size()==10 ? until+"T23:59:59" : until);
    if (!status.empty()) add("m.status = ?",status);
    plan.sql += " ORDER BY m.started_at DESC LIMIT ?";
    return plan;
}
}
