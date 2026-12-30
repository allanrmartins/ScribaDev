#include "diarization.hpp"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtEndian>
#include <cstdio>
#include <set>

using namespace scriba;
using namespace scriba::pure;

namespace {
void require(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

// Public 16-second test recording with one speaker in each half. The CMake
// fixture hash fixes format, duration and ordering; never use local captures.
std::vector<float> readFixture(const QString& path) {
    QFile wav(path);
    require(wav.open(QIODevice::ReadOnly), "Missing diarization test audio");
    const auto bytes = wav.readAll();
    require(bytes.size() == 44 + 16 * 32000, "Unexpected test audio length");
    std::vector<float> input;
    input.reserve(16 * 16000);
    for (int i = 44; i < bytes.size(); i += 2)
        input.push_back(qFromLittleEndian<qint16>(bytes.constData() + i) / 32768.f);
    return input;
}

QJsonObject check(const std::vector<float>& input, const DiarizationOptions& opts, bool learned) {
    constexpr double offset = 10.;
    std::vector<Turn> turns{{0, 16, "Eu", "mic"}, {1, 2, "Participantes", "before"}};
    for (double t = 0; t < 16; t += .5)
        turns.push_back({offset + t, offset + t + .5, "Participantes", "remote"});
    QElapsedTimer timer;
    timer.start();
    const auto voices = diarizeRemote(input, offset, turns, opts);
    std::printf("Diarization: voices=%lld chunk=%d fixed=%d elapsed=%lld ms\n",
                static_cast<long long>(voices.size()), opts.chunkSeconds, opts.speakers,
                static_cast<long long>(timer.elapsed()));
    require(turns[0].speaker == "Eu", "Mic changed");
    require(turns[1].speaker == "Participantes", "Track offset ignored");
    require(voices.size() == 2, "Expected two separate embeddings");
    const QString first = learned ? "Fixture" : "Participante 1";
    const auto entry = voices.value(first).toObject();
    require(entry.value("embedding").toArray().size() == 256, "Missing WeSpeaker embedding");
    require(entry.value("auto").toBool() == learned, "Unexpected automatic assignment");
    require(voices.contains("Participante 2"), "Second voice was lost");
    std::set<std::string> spoken;
    for (size_t i = 2; i < turns.size(); ++i) {
        require(turns[i].text == "remote", "Transcript content changed");
        spoken.insert(turns[i].speaker);
    }
    require(spoken.count(first.toStdString()) && spoken.count("Participante 2"), "Missing speaker label");
    return entry;
}
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        require(argc == 2, "Expected one test fixture");
        QTemporaryDir profile;
        require(profile.isValid(), "Unable to create isolated profile");
        const auto input = readFixture(app.arguments().at(1));
        DiarizationOptions opts;
        opts.profile = profile.path();
        const auto voice = check(input, opts, false);
        QFile db(profile.filePath("speakers.json"));
        require(db.open(QIODevice::WriteOnly), "Cannot open temporary speaker store");
        const auto record = QJsonObject{{"name", "Fixture"}, {"embedding", voice["embedding"]}, {"n", 1}};
        const auto bytes = QJsonDocument(QJsonArray{record}).toJson();
        require(db.write(bytes) == bytes.size(), "Cannot write temporary speaker store");
        db.close();
        opts.speakers = 2;
        check(input, opts, true);
        opts.chunkSeconds = 8;
        check(input, opts, true);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
