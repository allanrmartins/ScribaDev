#pragma once
#include "timeline.hpp"
#include <QJsonObject>
#include <QString>

namespace scriba::pure {
struct DiarizationOptions {
    QString profile; // directory containing speakers.json, empty disables matching
    int speakers = 0, minSpeakers = 0, maxSpeakers = 0, threads = 2, chunkSeconds = 0;
};

// Safe to call on a worker. Empty when both runtime and models are available.
QString diarizationError();

// Only modifies "Participantes" turns. Samples are 16 kHz mono, timestamps in
// turns already include offset. Call before Timeline::merge, on a worker thread.
// Returns the voices.json payload without writing to disk. On error throws a
// std::runtime_error and leaves the transcript unchanged.
QJsonObject diarizeRemote(const std::vector<float>& samples, double offset,
                         std::vector<Turn>& turns, const DiarizationOptions& options);
}
