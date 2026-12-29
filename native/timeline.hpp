#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scriba {
using std::string;
using std::vector;
using Span = std::pair<double, double>;

// Python measures text limits in Unicode code points, not UTF-8 bytes.
inline size_t characters(const string& text) {
    return std::count_if(text.begin(), text.end(), [](unsigned char c) {
        return (c & 0xc0) != 0x80;
    });
}

struct Turn {
    double start, end;
    string speaker, text;
};

class Timeline {
    vector<Turn> raw;
    string last, speaker;
    double offset = 0;
public:
    vector<Turn>& segments() noexcept { return raw; }
    void track(const string& name, double shift) {
        last.clear();
        speaker = name;
        offset = shift;
    }
    void append(double start, double end, const string& text) {
        if (text.empty() || last == text) return;
        raw.push_back({start + offset, end + offset, speaker, text});
        last = text;
    }
    vector<Turn> merge(double gap, size_t limit) {
        // Equal timestamps retain stream order (mic before loopback).
        std::stable_sort(raw.begin(), raw.end(), [](auto& a, auto& b) {
            return a.start < b.start;
        });
        vector<Turn> out;
        size_t length = 0;
        for (auto& t : raw) {
            auto n = characters(t.text);
            if (!out.empty() && out.back().speaker == t.speaker &&
                t.start - out.back().end <= gap && length + n < limit) {
                auto& prev = out.back();
                prev.text += " " + t.text;
                prev.end = std::max(prev.end, t.end);
                length += n + 1;
            } else {
                out.push_back(std::move(t));
                length = n;
            }
        }
        raw.clear();
        return out;
    }
};

inline string timestamp(long long seconds, bool compact) {
    auto s = std::max(0LL, seconds);
    char buffer[48];
    if (compact && s < 3600)
        std::snprintf(buffer, sizeof buffer, "%02lld:%02lld", s / 60, s % 60);
    else
        std::snprintf(buffer, sizeof buffer, compact ? "%lld:%02lld:%02lld" : "%02lld:%02lld:%02lld",
                      s / 3600, s / 60 % 60, s % 60);
    return buffer;
}

inline string markdown(const vector<Turn>& turns) {
    string result;
    for (const auto& t : turns) {
        if (!result.empty()) result += "\n\n";
        result += "**[" + timestamp(static_cast<long long>(t.start), false) + "] " +
                  t.speaker + ":** " + t.text;
    }
    return result;
}

inline vector<string> group_blocks(const vector<string>& blocks, long long limit, int separator) {
    vector<string> groups;
    long long used = 0;
    for (const auto& block : blocks) {
        auto n = static_cast<long long>(characters(block));
        if (groups.empty() || used + n > limit) {
            groups.emplace_back(block);
            used = 0;
        } else {
            groups.back() += "\n\n" + block;
        }
        used += n + separator;
    }
    return groups;
}

// Place a cut in the largest silence before the first sample of a new title.
inline double pause_before(const vector<Span>& turns, double mark, double window) {
    double cursor = mark - window, longest = 0, cut = mark;
    vector<Span> speech;
    for (auto span : turns)
        if (span.second > cursor && span.first < mark) speech.push_back(span);
    std::sort(speech.begin(), speech.end());
    for (auto [start, end] : speech) {
        if (start - cursor > longest) {
            longest = start - cursor;
            cut = (cursor + start) / 2;
        }
        cursor = std::max(cursor, end);
    }
    return mark - cursor > longest ? (cursor + mark) / 2 : cut;
}

class SpeechClock {
    vector<long long> original, ends;
public:
    void add(long long start, long long end) {
        original.push_back(start);
        ends.push_back((ends.empty() ? 0 : ends.back()) + end - start);
    }
    long long index(long long sample, bool finish) const {
        if (ends.empty()) return -1;
        // The same splice belongs to the previous chunk for an end and the next for a start.
        auto it = finish ? std::lower_bound(ends.begin(), ends.end(), sample)
                         : std::upper_bound(ends.begin(), ends.end(), sample);
        return (it == ends.end() ? it - 1 : it) - ends.begin();
    }
    long long restore(long long sample, bool finish) const {
        auto i = index(sample, finish);
        if (i < 0) return sample;
        auto begin = i ? ends[i-1] : 0;
        return original[i] + std::min(std::max(sample - begin, 0LL), ends[i] - begin);
    }
};

inline vector<int> assign(const vector<Span>& segments, const vector<Span>& voices) {
    vector<int> result;
    result.reserve(segments.size());
    auto by_start = [](const Span& a, const Span& b) { return a.first < b.first; };
    const bool ordered = std::is_sorted(voices.begin(), voices.end(), by_start);
    const bool forward = ordered && std::is_sorted(segments.begin(),segments.end(),by_start);
    size_t first = 0;
    for (auto [a,b] : segments) {
        // A finished prefix can never overlap a later segment. Keep the original
        // order for overlapping speakers and ties, even for unsorted imports.
        if (forward)
            while (first < voices.size() && voices[first].second <= a) ++first;
        double best = 0;
        int index = -1;
        for (size_t i = first; i < voices.size(); ++i) {
            auto [start,end] = voices[i];
            if (ordered && start >= b) break;
            double overlap = std::min(b,end) - std::max(a,start);
            if (overlap > best) {
                best = overlap;
                index = static_cast<int>(i);
            }
        }
        result.push_back(index);
    }
    return result;
}
} // namespace scriba
