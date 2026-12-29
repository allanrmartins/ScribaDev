// Standalone checks for the same headers used by _scriba_native. No Python or Qt.
#include "audio.hpp"
#include "calls.hpp"
#include "chat.hpp"
#include "index_policy.hpp"
#include "transcription.hpp"
#include "desktop.hpp"
#include "timeline.hpp"
#include "voices.hpp"
#include <iostream>

#define CHECK(expr) do { if (!(expr)) { std::cerr << "failed: " #expr << '\n'; return 1; } } while (false)

int main() {
    using namespace scriba;
    auto selection = scriba::index::select({"or","x\"y"},"Ana","ACME","","2026-01-01","done",false,true);
    CHECK(selection.args.size()==5 && selection.args[3]=="2026-01-01T23:59:59");
    CHECK(selection.args[0]=="{title client participants body} : (\"or\" \"x\"\"y\")");
    CHECK(whisper_decode(2,false,16).batch==16);
    Poll p{};
    p.active = p.idle = true;
    CHECK(p.decide(false) == Begin);
    p.idle = p.active = false;
    p.maximum = 7200;
    CHECK(p.decide(false) == ReadWindow);
    CHECK(p.decide(true) == Grace);
    p.window = true;
    CHECK(p.decide(true) == Hold);
    p.grace = p.active = true;
    p.threshold = 3;
    p.gap = session_gap(133000000030000000LL, 133000000000000000LL, 1);
    CHECK(p.decide(false) == ReadTitle);
    CHECK(p.decide(true) == SplitGap);
    p.same = true;
    CHECK(p.decide(true) == SameTitle);
    CHECK(stable_marks({{10,{"a"},0}, {150,{"b"},1}, {160,{"a"},2}}, 400, 120).size() == 1);

    auto h = wav_header(16000, 1, 0);
    CHECK(h.size() == 44 && repair(h, 32000) == 1);
    CHECK(h == wav_header(16000, 1, 32000));
    unsigned char pcm[] = {0, 0x80, 3};
    CHECK(pcm_peak(pcm, sizeof pcm) == 1);
    CHECK(padding(1, 16000, 8000, .5) == 0);

    SpeechClock clock;
    clock.add(20, 40);
    clock.add(80, 90);
    CHECK(clock.restore(20, true) == 40 && clock.restore(20, false) == 80);
    Timeline t;
    t.track("Eu", 0.25);
    t.append(0, 1, "Olá");
    t.append(1, 2, "Olá");
    t.append(2, 3, "a todos");
    t.track("Ana", 0);
    t.append(4, 5, "Oi!");
    auto turns = t.merge(2, 600);
    CHECK(turns.size() == 2 && turns[0].start == .25);
    CHECK(markdown(turns) == "**[00:00:00] Eu:** Olá a todos\n\n**[00:00:04] Ana:** Oi!");
    CHECK(group_blocks({"ação","x"}, 7, 2).size() == 1);
    CHECK(pause_before({{1,3},{9,15}}, 15, 15) == 6);
    CHECK(assign({{0,1},{2,3}}, {{0,1},{0,1}}) == vector<int>({0,-1}));
    CHECK(assign({{10,11},{0,1}}, {{0,1},{10,11}}) == vector<int>({1,0}));
    CHECK(assign({{0,1},{10,11}}, {{10,11},{0,1}}) == vector<int>({1,0}));
    CHECK(assign({{0,1},{5,6}}, {{0,10},{1,2},{5,6}}) == vector<int>({0,0}));
    chat::Ranking rank;
    rank.add(3,-1);
    rank.add(2,-1);
    rank.add(1,-2);
    CHECK(rank.top(2) == vector<int>({1,3}));
    CHECK(chat::match({"ABC", "d"}) == "\"ABC\" OR \"d\"");
    CHECK(chat::payload("", "oi", {}, {}, "summary") ==
          "Material da reunião:\n\n(sem resumo)\n\n\n\nPergunta: oi\nResposta:");

    vector<Embedding> voices{{1,0},{0,1},{1,0}};
    vector<int> counts{1,1,1};
    CHECK(nearest({1,0}, voices).first == 0);
    CHECK(reduce(voices, counts, 2) == vector<int>({0,1,0}));
    CHECK(counts[0] == 2);
    CHECK(suggest(600, 602, false, 120, 0, 1, 15).second == 615);
    CHECK(conflicts({{"a","09","10"},{"a","10","11"}}).empty());
    CHECK(closest_screen({{-1920,0,1920,1080}}, -5, 20, 334, 44).first == -334);
    std::cout << "ScribaDev core OK\n";
}
