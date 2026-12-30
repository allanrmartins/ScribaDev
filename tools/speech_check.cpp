#include "speech.hpp"
#include "wave_io.hpp"
#include <QDir>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QDebug>

// Offline integration check. Never open a microphone or alter the fixture.
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() != 3 && args.size() != 4) return 2;
    const auto target = args.value(3, "auto");
    const bool disabled = target == "--without-cuda";
    if (disabled) qputenv("SCRIBA_DISABLE_CUDA", "1");
    const auto backends = scriba::pure::speechBackends();
    qInfo() << "Whisper backends" << backends;
    if (!backends.contains("cpu") || (disabled && backends.contains("cuda"))) return 18;
    if (!disabled && target != "auto" && !backends.contains(target)) return 19;
    QTemporaryDir tmp(QDir::tempPath() + "/ScribaDev-reunião-XXXXXX");
    if (!tmp.isValid()) return 3;
    for (const auto& name : {"meta.json", "mic.wav"})
        if (!QFile::copy(args.at(1) + "/" + name, tmp.filePath(name))) return 4;
    try {
        auto timer = QElapsedTimer();
        timer.start();
        scriba::pure::SpeechOptions config;
        config.device = "cpu";
        const auto note = scriba::pure::transcribe(tmp.path(), args.at(2), config);
        qInfo() << "Whisper CPU (ms)" << timer.elapsed();
        QFile file(tmp.filePath("transcript.json"));
        if (!file.open(QIODevice::ReadOnly)) return 5;
        const auto turns = QJsonDocument::fromJson(file.readAll()).array();
        if (turns.isEmpty()) return 6;
        const auto turn = turns.first().toObject();
        if (turn["speaker"] != "Eu" || turn["text"].toString().isEmpty() ||
            turn["end"].toDouble() <= turn["start"].toDouble()) return 7;
        QFile markdown(note);
        if (!markdown.open(QIODevice::ReadOnly) || !markdown.readAll().contains(turn["text"].toString().toUtf8()))
            return 8;
        markdown.close();
        file.close();
        qInfo().noquote() << turn["text"].toString();

        // Reprocess a second, offset track at the common 48 kHz stereo
        // mix rate. Repeat each input sample into 3 frames on both channels.
        QFile input(tmp.filePath("mic.wav"));
        if (!input.open(QIODevice::ReadOnly) || !input.seek(44)) return 10;
        const auto pcm = input.readAll();
        QByteArray stereo(pcm.size() * 6, Qt::Uninitialized);
        for (qsizetype i = 0; i < pcm.size() / 2; ++i) {
            for (int k = 0; k < 6; ++k) {
                stereo[i * 12 + 2 * k] = pcm[i * 2];
                stereo[i * 12 + 2 * k + 1] = pcm[i * 2 + 1];
            }
        }
        QFile loop(tmp.filePath("loopback.wav"));
        if (!loop.open(QIODevice::WriteOnly) ||
            loop.write(QByteArray::fromStdString(scriba::wav_header(48000, 2, stereo.size()))) != 44 ||
            loop.write(stereo) != stereo.size()) return 11;
        loop.close();
        QFile meta(tmp.filePath("meta.json"));
        if (!meta.open(QIODevice::ReadOnly)) return 12;
        auto info = QJsonDocument::fromJson(meta.readAll()).object();
        meta.close();
        if (info["status"] != "done" || info["whisper_device"] != "cpu" ||
            info["whisper_device_requested"] != "cpu" || info.contains("whisper_fallback") ||
            info["duration_seconds"].toDouble() < 20) return 13;
        auto streams = info["streams"].toObject();
        streams["loopback"] = QJsonObject{{"file", "loopback.wav"}, {"offset_seconds", 30.0}};
        info["streams"] = streams;
        if (!meta.open(QIODevice::WriteOnly) || meta.write(QJsonDocument(info).toJson()) <= 0) return 14;
        meta.close();
        config.device = disabled ? QString("cuda") : target;
        timer.restart();
        if (note != scriba::pure::transcribe(tmp.path(), args.at(2), config) ||
            !QFile::exists(note + ".bak") || !QFile::exists(file.fileName() + ".bak")) return 15;
        const auto elapsed = timer.elapsed();
        if (!meta.open(QIODevice::ReadOnly)) return 20;
        const auto result = QJsonDocument::fromJson(meta.readAll()).object();
        const auto actual = result["whisper_device"].toString();
        const auto fallback = result["whisper_fallback"].toString();
        qInfo() << "Whisper two tracks (ms)" << elapsed << "device" << actual << "fallback" << fallback;
        if (!backends.contains(actual) || result["whisper_device_requested"].toString() != config.device)
            return 21;
        if (disabled && (actual != "cpu" || fallback != "unavailable")) return 22;
        if (!disabled && target != "auto" && (actual != target || !fallback.isEmpty())) return 23;
        if (target == "auto" && fallback.isEmpty() && actual != backends.first()) return 24;
        if (!file.open(QIODevice::ReadOnly)) return 16;
        auto secondPass = QJsonDocument::fromJson(file.readAll()).array();
        if (secondPass.size() < 2 || secondPass.last().toObject()["speaker"] != "Participantes" ||
            secondPass.last().toObject()["start"].toDouble() < 30) return 17;
    } catch (const std::exception& e) {
        qWarning() << e.what();
        return 9;
    }
}
