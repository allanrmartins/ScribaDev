#pragma once
#include <string>
#include <vector>
#include <utility>
#include <algorithm>

namespace scriba {
// One poll can request an additional observation. This keeps OS window queries
// lazy, especially on macOS where the accessibility calls may time out.
enum Action {
    Wait, Begin, Grace, Hold, ReturnMic, Expire, Timeout, Resume, ResumeOther,
    SameTitle, SplitOther, SplitGap, Switch, Cycle, SplitSwitch, SplitCycle,
    ReadWindow, ReadTitle
};
struct Poll {
    bool idle, grace, active, different, changed, closed, held;
    bool window = false, has_title = false, same = false;
    double now, deadline, since, maximum, threshold, gap;

    Action decide(bool observed) const {
        if (idle) return active ? Begin : Wait;
        if (!active) {
            if (grace && now < deadline) return Wait;
            if (!observed) return ReadWindow;
            if (!window) return grace ? Expire : Grace;
            if (!grace && now - since > maximum) return Timeout;
            return Hold;
        }
        if (grace) {
            if (different) return threshold > 0 ? SplitOther : ResumeOther;
            if (threshold <= 0 || gap < threshold) return Resume;
            if (!observed) return ReadTitle;
            return same ? SameTitle : SplitGap;
        }
        if (held && !different) return now - since > maximum ? Timeout : ReturnMic;
        if (different) return closed && threshold > 0 ? SplitSwitch : Switch;
        if (changed) {
            if (!observed) return ReadTitle;
            return threshold > 0 && has_title && !same ? SplitCycle : Cycle;
        }
        return now - since > maximum ? Timeout : Wait;
    }
};

inline double session_gap(long long start, long long stop, double elapsed) {
    if (!start || !stop) return elapsed;
    return (start - stop) / 1e7;
}

using Names = std::vector<std::string>;
inline bool common_name(const Names& a, const Names& b) {
    for (const auto& name : a)
        if (std::find(b.begin(), b.end(), name) != b.end()) return true;
    return false;
}

// First mark covers the start. Eliminate brief title changes, rechecking
// adjacency after every deletion (a participant joining is not a new call).
struct Mark {
    double at;
    Names names;
    int original;
};
inline std::vector<Mark> stable_marks(const std::vector<Mark>& input, double total, double minimum) {
    std::vector<Mark> marks;
    for (auto mark : input) {
        if (mark.at >= total) continue;
        mark.at = marks.empty() ? 0 : std::max(mark.at, marks.back().at);
        marks.push_back(mark);
    }
    while (marks.size() > 1) {
        std::vector<Mark> distinct;
        for (const auto& m : marks)
            if (distinct.empty() || !common_name(distinct.back().names, m.names))
                distinct.push_back(m);
        marks.swap(distinct);
        if (marks.size() < 2) break;
        double shortest = minimum;
        size_t drop = marks.size();
        for (size_t i = 0; i < marks.size(); ++i) {
            double end = i+1 == marks.size() ? total : marks[i+1].at;
            if (end - marks[i].at < shortest) {
                shortest = end - marks[i].at;
                drop = i;
            }
        }
        if (drop == marks.size()) break;
        if (drop == 0) marks[1].at = 0;
        marks.erase(marks.begin()+drop);
    }
    return marks;
}
}
