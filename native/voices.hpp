#pragma once
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>
#include <vector>

namespace scriba {
using Embedding = std::vector<float>;

inline double cosine(const Embedding& a, const Embedding& b) {
    if (a.size() != b.size()) throw std::invalid_argument("embeddings de dimensões diferentes");
    float dot = 0, aa = 0, bb = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += a[i] * b[i];
        aa += a[i] * a[i];
        bb += b[i] * b[i];
    }
    if (!aa || !bb) return 0;
    return dot / (std::sqrt(aa) * std::sqrt(bb));
}

inline Embedding combine(const Embedding& a, int na, const Embedding& b, int nb) {
    if (a.size() != b.size() || na < 1 || nb < 1)
        throw std::invalid_argument("amostras de voz incompatíveis");
    Embedding result(a.size());
    for (size_t i = 0; i < a.size(); ++i)
        result[i] = (a[i]*na + b[i]*nb) / (float(na) + nb);
    return result;
}

inline std::pair<int, double> nearest(const Embedding& voice, const std::vector<Embedding>& db) {
    std::pair<int, double> best{-1, -1};
    for (size_t i = 0; i < db.size(); ++i) {
        if (db[i].empty()) continue;
        double score = cosine(voice, db[i]);
        if (score > best.second) best = {int(i), score};
    }
    return best;
}

// Return an original index for every cluster, including chained mergers.
inline std::vector<int> reduce(std::vector<Embedding>& db, std::vector<int>& weights, int target) {
    if (db.size() != weights.size()) throw std::invalid_argument("pesos incompatíveis");
    std::vector<int> owner;
    for (size_t i = 0; i < db.size(); ++i) owner.push_back(int(i));
    for (int count = int(db.size()); target > 0 && count > target; --count) {
        int left = -1, right = -1;
        double best = -2;
        for (int i = 0; i < int(db.size()); ++i) {
            if (owner[i] != i) continue;
            for (int j = i + 1; j < int(db.size()); ++j) {
                if (owner[j] != j) continue;
                auto score = cosine(db[i], db[j]);
                if (score > best) {
                    left = i;
                    right = j;
                    best = score;
                }
            }
        }
        if (left < 0) throw std::invalid_argument("embedding inválido");
        db[left] = combine(db[left], weights[left], db[right], weights[right]);
        weights[left] += weights[right];
        std::replace(owner.begin(), owner.end(), right, left);
    }
    return owner;
}
}
