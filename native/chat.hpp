#pragma once
#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace scriba::chat {
using std::string;
using History = std::vector<std::pair<string,string>>;
using Lines = std::vector<string>;

inline string payload(const string& summary, const string& question, const History& history,
                      const Lines& snippets, const string& mode) {
    // Keep the full transcript outside every outbound request.
    string s = mode == "summary" ? "Material da reunião:" : "RESUMO DA REUNIÃO:";
    s += "\n\n" + (summary.empty() ? "(sem resumo)" : summary);
    if (mode == "answer") {
        s += "\n\n\n\n";
        if (snippets.empty()) s += "(A busca não retornou trechos da transcrição para esta pergunta.)";
        else {
            s += "## Trechos da transcrição (recuperados por busca)";
            int n = 0;
            for (const auto& part : snippets)
                s += "\n\n[trecho " + std::to_string(++n) + "]\n" + part;
        }
    }
    s += "\n\n";
    const bool plan = mode == "plan";
    for (size_t i = history.size() > 50 ? history.size()-50 : 0; i<history.size(); ++i)
        s += string(plan ? "\n\nPergunta anterior: " : "\n\nPergunta: ") +
             history[i].first + "\nResposta: " + history[i].second;
    if (plan) return s + "\n\nPERGUNTA ATUAL: " + question;
    return s + "\n\nPergunta: " + question + "\nResposta:";
}

inline string match(const Lines& words) {
    string out;
    for (const auto& word : words) {
        if (!out.empty()) out += " OR ";
        out += '"';
        for (char c : word) {
            if (c=='"') out += '"';
            out += c;
        }
        out += '"';
    }
    return out;
}

// SQLite returns lower BM25 for better hits. Preserve discovery order on ties.
class Ranking {
    std::map<int,size_t> index;
    std::vector<std::pair<int,double>> hits;
public:
    void add(int id, double score) {
        auto item = index.emplace(id,hits.size());
        if (item.second) hits.emplace_back(id,score);
        else {
            auto& prev = hits[item.first->second].second;
            prev = std::min(prev,score);
        }
    }
    std::vector<int> top(int limit) const {
        auto ordered = hits;
        std::stable_sort(ordered.begin(),ordered.end(),[](auto a, auto b) {return a.second < b.second;});
        if (limit < 0) limit = std::max(0,int(ordered.size())+limit);
        std::vector<int> ids;
        for (const auto& h : ordered) {
            if (int(ids.size()) == limit) break;
            ids.push_back(h.first);
        }
        std::sort(ids.begin(),ids.end());
        return ids;
    }
};

class Conversation {
public:
    History history;
    bool busy = false;
    bool warned = false;
    bool accept(const string& q, const string& a) {
        busy = false;
        if (a.empty()) return false;
        history.emplace_back(q,a);
        if (warned || history.size() < 6) return false;
        warned = true;
        return true;
    }
    void reset() { history.clear(); warned = busy = false; }
};
}
