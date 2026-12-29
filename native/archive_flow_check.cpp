#include "maintenance.hpp"
#include <QCoreApplication>
#include <iostream>

// The public CLI test covers the real index. Here we assert that split only
// publishes complete parts and that the original recording stays intact.
namespace scriba::pure {
static QStringList indexed;
void indexMeeting(const QString&, const QString& folder) { indexed << folder; }
}

int main(int argc, char** argv) {
    using namespace scriba::pure::maintenance;
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    if (!tmp.isValid() || app.arguments().size() != 2) return 1;
    try {
        const auto wav = loadBytes(app.arguments().at(1));
        const auto profile = tmp.path();
        const auto source = profile + "/gravações/mês";
        const auto path = source + "/meta.json";
        const auto config = profile + "/config.toml";
        const auto output = "\n[output]\nrecordings_dir='" + profile + "/gravações'\n";
        require(QDir().mkpath(source), "Pasta de teste indisponível");
        for (const QString ext : {"flac", "opus"}) {
            // Also exercise default Opus selection with archive_format absent.
            const auto audio = ext == "opus" ? "[audio]" : "[audio]\narchive_format='flac'";
            storeBytes(config, (audio + output).toUtf8());
            storeBytes(path, R"({"status":"done","started_at":"2026-07-09T10:00:00","duration_seconds":21.759,
                "streams":{"mic":{"file":"mic.wav"},"loopback":{"file":"loopback.wav","offset_seconds":1.5}}})");
            storeBytes(source + "/transcript.json", "[]");
            for (const QString track : {"mic", "loopback"}) storeBytes(source + "/" + track + ".wav", wav);
            const auto initial = loadBytes(path);
            const auto existing = source + "/loopback." + ext;
            storeBytes(existing, "do not replace");
            bool blocked = false;
            auto rejectTrash = [](const QString&) { return false; };
            try { archiveAudio(profile, source, rejectTrash); }
            catch (const std::exception&) { blocked = true; }
            if (!blocked || loadBytes(existing) != "do not replace" || loadBytes(path) != initial) return 2;
            if (!QFile::rename(existing, profile + "/unchanged." + ext)) return 3;

            // Simulate the trash in the isolated profile. Never touch the OS bin.
            const auto originals = profile + "/originals-" + ext;
            archiveAudio(profile, source, [&](const QString& stage) { return QDir().rename(stage, originals); });
            for (const QString track : {"mic", "loopback"})
                if (loadBytes(originals + "/" + track + ".wav") != wav) return 4;
            const auto before = loadBytes(path);
            const auto meta = QJsonDocument::fromJson(before).object();
            if (meta["archive_format"] != ext) return 5;
            const auto mic = source + "/mic." + ext;
            const auto compressed = loadBytes(mic);
            scriba::pure::indexed.clear();
            split(Settings(profile), source, 10., {});
            if (loadBytes(mic) != compressed || loadBytes(path) != before || scriba::pure::indexed.size() != 2) return 6;
            for (int i : {0, 1}) {
                const auto part = scriba::pure::indexed.at(i);
                const auto data = QJsonDocument::fromJson(loadBytes(part + "/meta.json")).object();
                const auto track = data["streams"].toObject()["loopback"].toObject();
                if (data["status"] != "done" || track["offset_seconds"].toDouble() != (i ? 0. : 1.5) ||
                    (!i && track["audio_seconds"].toDouble() != 8.5) ||
                    !regular(part + "/loopback." + ext) || !regular(part + "/mic." + ext)) return 7;
            }
            storeBytes(config, ("[audio]\nkeep_audio=false" + output).toUtf8());
            bool unavailable = false;
            try { archiveAudio(profile, source, rejectTrash); }
            catch (const std::exception&) { unavailable = true; }
            if (!unavailable || loadBytes(mic) != compressed || loadBytes(path) != before) return 8;
            archiveAudio(profile, source, [&](const QString& stage) {
                return QDir().rename(stage, profile + "/retired-" + ext);
            });
            if (!QJsonDocument::fromJson(loadBytes(path)).object()["audio_removed"].toBool()) return 9;
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 10;
    }
}
