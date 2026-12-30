#pragma once
#include "records.hpp"
#include "desktop_state.hpp"
#include "timeline.hpp"
#include "wave_io.hpp"
#ifdef SCRIBA_ARCHIVE_AUDIO
#include "speech_archive_write.hpp"
#include <future>
#endif
#include "vendor/toml.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>
#include <stdexcept>

namespace scriba::pure::maintenance {
using Publish = std::function<void(const QString&)>;

inline void say(const QString& message, FILE* out = stdout) {
    const auto bytes = (message + '\n').toUtf8();
    std::fwrite(bytes.data(), 1, size_t(bytes.size()), out);
}

inline void require(bool ok, const QString& message) {
    if (!ok) throw std::runtime_error(message.toStdString());
}

inline bool link(const QFileInfo& info) {
#ifdef Q_OS_WIN
    if (info.isJunction()) return true;
#endif
    return info.isSymLink();
}

inline bool regular(const QString& file) {
    const QFileInfo info(file);
    return info.isFile() && !link(info);
}

inline bool child(const QString& root, const QString& path) {
    if (root.isEmpty() || path.isEmpty()) return false;
    const auto relative = QDir(root).relativeFilePath(path);
    return QDir::isRelativePath(relative) && relative != "." && relative != ".." &&
           !relative.startsWith("../");
}

inline QByteArray loadBytes(const QString& path) {
    QFile input(path);
    require(regular(path) && input.open(QIODevice::ReadOnly), "Arquivo indisponível: " + path);
    auto result = input.readAll();
    require(input.error() == QFileDevice::NoError, "Falha ao ler " + path);
    return result;
}

inline void storeBytes(const QString& path, const QByteArray& bytes) {
    QSaveFile output(path);
    require(output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size() &&
            output.commit(), "Falha ao gravar " + path);
}

struct Settings {
    QString profile, root, exports;
    QString audioFormat;
    bool keepAudio = true;
    int days = 30, printDays = 0;

    explicit Settings(const QString& dir) : profile(dir) {
        require(!dir.isEmpty(), "Perfil vazio");
        const auto path = dir + "/config.toml";
        auto cfg = toml::parse(QFileInfo::exists(path) ? loadBytes(path).toStdString() : std::string{});
        auto place = [&](const char* key, const QString& fallback) {
            auto result = QString::fromStdString(cfg["output"][key].value_or(std::string{})).trimmed();
            if (result.isEmpty()) result = fallback=="gravacoes" ? recordingsDefault(dir) : dir+"/"+fallback;
            if (result.startsWith("~/")) result = QDir::homePath() + result.mid(1);
            return QDir::cleanPath(QDir::fromNativeSeparators(result));
        };
        root = place("recordings_dir", "gravacoes");
        exports = place("export_dir", "Notas");
        audioFormat = QString::fromStdString(cfg["audio"]["archive_format"].value_or(std::string{"opus"})).trimmed().toLower();
        keepAudio = cfg["audio"]["keep_audio"].value_or(true);
        days = cfg["audio"]["retention_days"].value_or(30);
        printDays = cfg["audio"]["prints_retention_days"].value_or(0);
    }
};

// Retire both tracks as one unit. If trash is not available restore the
// sources immediately. Never let a temporary-directory destructor erase them.
inline void retireTracks(const QString& source, const QStringList& names,
                         const std::function<bool(const QString&)>& trash) {
    if (names.isEmpty()) return;
    const auto stage = source + "/.scriba-originals-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    require(QDir().mkdir(stage), "Não foi possível preparar os originais para a lixeira.");
    QStringList moved;
    for (const auto& name : names) {
        const auto path = source + "/" + name;
        if (!regular(path) || link(QFileInfo(stage)) || !QFile::rename(path, stage + "/" + name)) break;
        moved << name;
    }
    if (moved.size() == names.size() && !link(QFileInfo(stage)) && trash(stage)) return;
    for (const auto& name : moved)
        if (!QFile::rename(stage + "/" + name, source + "/" + name))
            say("Aviso: recupere o original preservado em " + stage + "/" + name, stderr);
    QDir().rmdir(stage);
    throw std::runtime_error("Lixeira indisponível. Áudio original preservado.");
}

// Called while holding the meeting lock, after transcription and export.
// Only operate on known tracks of an application-managed meeting. The CLI can
// process media from outside the configured directory without modifying it.
inline void archiveAudio(const QString& profile, const QString& folder,
                         const std::function<bool(const QString&)>& trash =
                             [](const QString& path) { return QFile::moveToTrash(path); }) {
    const Settings cfg(profile);
    const auto root = QFileInfo(cfg.root).canonicalFilePath();
    const auto source = QFileInfo(folder).canonicalFilePath();
    if (root.isEmpty() || QDir(root).isRoot() || root == QDir::home().canonicalPath() ||
        source.isEmpty() || !child(root, source) || link(QFileInfo(folder))) return;
    const auto path = source + "/meta.json";
    const auto raw = loadBytes(path);
    auto meta = QJsonDocument::fromJson(raw).object();
    auto streams = meta["streams"].toObject();
    if (meta["status"] != "done" || streams.isEmpty() || meta["interrupted"].toBool()) return;
    if (!cfg.keepAudio) {
        QStringList originals;
        for (const auto& key : {QStringLiteral("mic"), QStringLiteral("loopback")}) {
            auto stream = streams[key].toObject();
            const auto name = stream["file"].toString();
            if (name != key + ".wav" && name != key + ".opus" && name != key + ".flac") continue;
            const auto track = source + "/" + name;
            if (!regular(track)) continue;
            originals << name;
            stream["file"] = QJsonValue::Null;
            streams[key] = stream;
        }
        if (!originals.isEmpty()) {
            meta["streams"] = streams;
            meta["audio_removed"] = true;
            require(loadBytes(path) == raw, "Metadados alterados durante o arquivamento.");
            storeBytes(path, QJsonDocument(meta).toJson());
            try { retireTracks(source, originals, trash); }
            catch (...) {
                storeBytes(path, raw);
                throw;
            }
        }
        return;
    }
#ifdef SCRIBA_ARCHIVE_AUDIO
    const auto& fmt = cfg.audioFormat;
    if (fmt != "flac" && fmt != "opus") return;
    QTemporaryDir stage(source + "/.scriba-archive-XXXXXX");
    require(stage.isValid(), "Não foi possível criar a pasta temporária para compactação.");
    struct Track {
        QString key, wav, output;
        qint64 size;
        QDateTime modified;
        std::future<uint64_t> frames;
    };
    std::vector<Track> tracks;
    for (const auto& key : {QStringLiteral("mic"), QStringLiteral("loopback")}) {
        if (streams[key].toObject()["file"] != key + ".wav") continue;
        const auto wav = source + "/" + key + ".wav";
        const auto output = key + "." + fmt;
        const QFileInfo info(wav);
        if (!regular(wav) || info.size() <= 44) continue;
        require(!QFileInfo::exists(source + "/" + output), "Arquivo de destino já existe: " + output);
        const auto target = stage.filePath(output);
        tracks.push_back({key, wav, output, info.size(), info.lastModified(),
            std::async(std::launch::async, [wav, target, flac = fmt == "flac"] {
                return archive::encodeRecording(wav.toStdString(), target.toStdString(), flac);
            })});
    }
    if (tracks.empty()) return;
    auto unchanged = [](const Track& track) {
        QFileInfo file(track.wav);
        return regular(track.wav) && file.size() == track.size && file.lastModified() == track.modified;
    };
    for (auto& track : tracks) {
        const auto frames = track.frames.get();
        require(unchanged(track), "O áudio foi alterado durante a compactação.");
        auto stream = streams[track.key].toObject();
        stream["file"] = track.output;
        stream["rate"] = 16000;
        stream["channels"] = 1;
        stream["audio_seconds"] = double(frames) / 16000.;
        streams[track.key] = stream;
    }
    // Keep the original tracks until both verified archives and their metadata
    // are durably published. Never replace pre-existing audio.
    QStringList published;
    try {
        for (const auto& track : tracks) {
            const auto dest = source + "/" + track.output;
            require(QFile::rename(stage.filePath(track.output), dest), "Falha ao publicar " + dest);
            published << dest;
        }
        require(loadBytes(path) == raw, "Metadados alterados durante a compactação.");
        meta["streams"] = streams;
        meta["archive_format"] = fmt;
        storeBytes(path, QJsonDocument(meta).toJson());
    } catch (...) {
        for (const auto& dest : published) QFile::rename(dest, stage.filePath(QFileInfo(dest).fileName()));
        throw;
    }
    QStringList originals;
    for (const auto& track : tracks) {
        require(unchanged(track), "Áudio alterado durante a compactação. Original preservado.");
        originals << QFileInfo(track.wav).fileName();
    }
    retireTracks(source, originals, trash);
#endif
}

inline double parseOffset(const QString& argument) {
    auto fields = argument.trimmed().split(':');
    auto invalid = [] { throw std::invalid_argument("Offset inválido. Use HH:MM:SS, MM:SS ou SS."); };
    if (fields.size() > 3) invalid();
    double seconds = 0.;
    for (const auto& field : fields) {
        bool ok = false;
        auto value = field.toDouble(&ok);
        seconds = seconds * 60. + value;
        if (!ok || value < 0. || !std::isfinite(seconds)) invalid();
    }
    return seconds;
}

inline double seconds(const QJsonObject& row, const QString& key, double fallback = -1.) {
    const auto value = row[key].toDouble(fallback);
    require(value >= 0. && std::isfinite(value), "Tempo inválido: " + key);
    return value;
}

inline void sliceWav(QFile& source, const QString& destination, const WaveInfo& format,
                     uint64_t frame, uint64_t count) {
    const auto stride = format.channels * 2;
    const auto header = wav_header(format.rate, format.channels, count * stride);
    QSaveFile file(destination);
    require(source.seek(qint64(44 + frame * stride)) && file.open(QIODevice::WriteOnly) &&
            file.write(header.data(), 44) == 44, "Falha ao criar " + destination);
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    for (uint64_t left = count * stride; left;) {
        const auto n = qint64(std::min<uint64_t>(left, uint64_t(buffer.size())));
        require(source.read(buffer.data(), n) == n && file.write(buffer.constData(), n) == n,
                "Falha ao dividir " + source.fileName());
        left -= n;
    }
    require(file.commit(), "Falha ao finalizar " + destination);
}

struct Part {
    QJsonObject meta, streams;
    QJsonArray turns, shots;
    QString path, target;

    void finish() {
        meta["streams"] = streams;
        meta.remove("screenshots");
        if (!shots.isEmpty()) meta["screenshots"] = shots;
        std::vector<Turn> rows;
        rows.reserve(size_t(turns.size()));
        for (const auto& turn : turns) {
            const auto row = turn.toObject();
            rows.push_back({row["start"].toDouble(), row["end"].toDouble(),
                            row["speaker"].toString().toStdString(), row["text"].toString().toStdString()});
        }
        const auto title = meta["title"].toString().simplified();
        QString note = "---\ntitulo: " + title + "\ncliente: " + meta["client"].toString().simplified() +
            "\ndata: " + meta["started_at"].toString() + "\nfim: " + meta["ended_at"].toString() +
            "\nduracao_minutos: " + QString::number(qint64(meta["duration_seconds"].toDouble() / 60)) +
            "\norigem: scriba\n---\n\n# " + title + "\n\n";
        for (const auto& shot : shots)
            note += "![Captura](" + shot.toObject()["file"].toString() + ")\n\n";
        note += "## Transcrição completa\n\n" + QString::fromStdString(markdown(rows)) + '\n';
        storeBytes(path + "/notas.md", note.toUtf8());
        storeBytes(path + "/transcript.json", QJsonDocument(turns).toJson());
        storeBytes(path + "/meta.json", QJsonDocument(meta).toJson());
    }
};

// No in-place cut. Build two complete siblings on the same volume first.
// After publication the original recording remains available for recovery.
inline void split(const Settings& cfg, const QString& folder, double offset, const Publish& publish) {
    const QFileInfo sourceInfo(folder);
    const auto source = sourceInfo.canonicalFilePath();
    require(!folder.isEmpty() && !source.isEmpty() && sourceInfo.isDir() && !link(sourceInfo) &&
            !QDir(source).isRoot(), "Pasta inválida");
    require(regular(source + "/meta.json") && regular(source + "/transcript.json"),
            "A pasta deve conter meta.json e transcript.json");
    QLockFile guard(source + "/.lock");
    guard.setStaleLockTime(0);
    require(!QFileInfo::exists(source + "/.lock") && guard.tryLock(0), "Gravação em processamento");
    auto raw = loadBytes(source + "/meta.json");
    const auto meta = QJsonDocument::fromJson(raw).object();
    const auto state = meta["status"].toString();
    require(state == "done" || state == "failed", "A reunião ainda não foi finalizada");
    auto duration = seconds(meta, "duration_seconds");
    require(5. < offset && offset < duration - 5. && duration <= 86400. * 30,
            "O corte deve deixar mais de cinco segundos de cada lado");
    const auto start = QDateTime::fromString(meta["started_at"].toString(), Qt::ISODate);
    require(start.isValid(), "Data de início inválida");
    const auto cut = start.addMSecs(qRound64(offset * 1000.));
    const auto transcript = QJsonDocument::fromJson(loadBytes(source + "/transcript.json"));
    require(transcript.isArray(), "Transcrição inválida");
    const auto parent = QFileInfo(source).absolutePath();
    QTemporaryDir staging(parent + "/.scriba-split-XXXXXX");
    require(staging.isValid(), "Não foi possível criar a pasta de trabalho do corte");
    Part parts[2];
    for (int i : {0, 1}) {
        auto& part = parts[i];
        part.path = staging.path() + "/" + QString::number(i);
        require(QDir().mkdir(part.path), "Pasta temporária indisponível");
        const auto base = parent + "/" + (i ? cut : start).toString("yyyy-MM-dd_HH-mm-ss") +
                          "_parte" + QString::number(i + 1);
        part.target = base;
        for (int n = 2; QFileInfo::exists(part.target) ||
             QFileInfo::exists(cfg.exports + "/" + QFileInfo(part.target).fileName() + ".md"); ++n)
            part.target = base + "_" + QString::number(n);
        part.meta = meta;
        for (auto key : {"export_path", "error", "split_parts", "title_marks", "speakers_recognized"})
            part.meta.remove(key);
        part.meta["duration_seconds"] = i ? duration - offset : offset;
        part.meta["status"] = "transcribed";
        if (i) {
            part.meta["started_at"] = cut.toString(Qt::ISODateWithMs);
            part.meta["meeting_title"] = "";
        } else part.meta["ended_at"] = cut.toString(Qt::ISODateWithMs);
        auto title = meta["title"].toString(meta["meeting_title"].toString("Reunião"));
        part.meta["title"] = title + " — parte " + QString::number(i + 1);
        if (regular(source + "/voices.json"))
            require(QFile::copy(source + "/voices.json", part.path + "/voices.json"),
                    "Não foi possível preservar as vozes");
    }
    for (const auto& item : transcript.array()) {
        auto turn = item.toObject();
        const auto from = seconds(turn, "start"), to = seconds(turn, "end");
        require(from <= to && turn["text"].isString() && turn["speaker"].isString(),
                "Trecho inválido em transcript.json");
        const bool second = from >= offset;
        if (second) {
            turn["start"] = from - offset;
            turn["end"] = to - offset;
        }
        parts[second].turns.append(turn);
    }
    static const QRegularExpression image(R"(^prints/[\p{L}\p{N} _.-]+\.(?:png|jpe?g|webp|heic|tiff?|bmp|gif)$)",
                                        QRegularExpression::CaseInsensitiveOption);
    for (auto item : meta["screenshots"].toArray()) {
        auto shot = item.toObject();
        auto file = shot["file"].toString();
        auto when = seconds(shot, "offset_seconds", 0.);
        auto& part = parts[when >= offset];
        require(image.match(file).hasMatch() && !link(QFileInfo(source + "/prints")) &&
                regular(source + "/" + file), "Captura inválida ou ausente");
        require(QDir().mkpath(part.path + "/prints") &&
                QFile::copy(source + "/" + file, part.path + "/" + file), "Erro ao copiar a captura");
        if (when >= offset) shot["offset_seconds"] = when - offset;
        part.shots.append(shot);
    }
    auto streams = meta["streams"].toObject();
    require(!streams.isEmpty(), "Sem faixas de áudio");
    for (const auto& key : streams.keys()) {
        auto stream = streams[key].toObject();
        const auto file = stream["file"].toString();
        require((key == "mic" || key == "loopback") &&
                (file == key + ".wav" || file == key + ".opus" || file == key + ".flac") &&
                regular(source + "/" + file), "Faixa de áudio inválida para corte: " + file);
        auto shift = seconds(stream, "offset_seconds", 0.);
        if (file != key + ".wav") {
#ifdef SCRIBA_ARCHIVE_AUDIO
            const auto slice = archive::splitRecording((source + "/" + file).toStdString(),
                (parts[0].path + "/" + file).toStdString(), (parts[1].path + "/" + file).toStdString(),
                file.endsWith(".flac"), offset - shift);
            for (int i : {0, 1}) {
                const auto count = i ? slice.source.frames - slice.pivot : slice.pivot;
                if (!count) continue;
                stream["audio_seconds"] = double(count) / slice.source.rate;
                stream["offset_seconds"] = i ? std::max(0., shift - offset) : shift;
                parts[i].streams[key] = stream;
            }
            continue;
#else
            throw std::runtime_error("O corte de FLAC ou Opus exige os codecs de áudio.");
#endif
        }
        QFile input(source + "/" + file);
        auto wav = inspect_wave(input.fileName().toStdString(), false);
        require(!wav.stale && wav.rate && wav.frames && input.open(QIODevice::ReadOnly) &&
                uint64_t(input.size()) == 44 + wav.frames * wav.channels * 2, "WAV inválido: " + file);
        const auto pivot = uint64_t(std::llround(std::clamp(offset - shift, 0., wav.duration) * wav.rate));
        for (int i : {0, 1}) {
            auto count = i ? wav.frames - pivot : pivot;
            if (!count) continue;
            sliceWav(input, parts[i].path + "/" + file, wav, i ? pivot : 0, count);
            stream["audio_seconds"] = double(count) / wav.rate;
            stream["offset_seconds"] = i ? std::max(0., shift - offset) : shift;
            parts[i].streams[key] = stream;
        }
    }
    for (auto& part : parts) {
        require(!part.streams.isEmpty(), "O corte deixaria uma parte sem áudio");
        part.finish();
    }
    require(loadBytes(source + "/meta.json") == raw, "Metadados alterados durante o corte");
    for (auto& part : parts)
        require(QDir().rename(part.path, part.target), "Não foi possível publicar " + part.target);
    say("dividido em duas reuniões:\n  parte 1: " + parts[0].target + "\n  parte 2: " + parts[1].target);
    for (auto& part : parts) {
        if (publish) publish(part.target);
        auto done = QJsonDocument::fromJson(loadBytes(part.target + "/meta.json")).object();
        require(!done.isEmpty(), "Metadados da parte indisponíveis");
        done["status"] = "done";
        storeBytes(part.target + "/meta.json", QJsonDocument(done).toJson());
        indexMeeting(cfg.profile, part.target);
    }
}

struct Retention {
    const Settings& cfg;
    bool dry = false, scheduled = false;
    int affected = 0, failures = 0;
    QDateTime now = QDateTime::currentDateTime();
    QString root, exports;

    static QString safeRoot(const QString& path) {
        const QFileInfo info(path);
        const auto base = info.canonicalFilePath();
        if (!info.isAbsolute() || !info.isDir() || link(info) || base.isEmpty() ||
            QDir(base).isRoot() || base == QDir::home().canonicalPath()) return {};
        return base;
    }

    void warning(const QString& what) {
        ++failures;
        say("retenção: " + what, stderr);
    }

    static bool screenshot(const QFileInfo& entry) {
        static const QRegularExpression ext(
            R"(^print-\d{2}h\d{2}m\d{2}s(?:_\d+)?\.(?:png|jpe?g|webp|heic|tiff?|bmp|gif)$)",
            QRegularExpression::CaseInsensitiveOption);
        return entry.isFile() && !link(entry) && ext.match(entry.fileName()).hasMatch();
    }

    void prints(const QString& folder, bool test = false) {
        if (!scheduled || dry || (!test && cfg.printDays <= 0)) return;
        const QFileInfo info(folder);
        if (link(info) || !info.isDir() ||
            (!child(root, info.canonicalFilePath()) && !child(exports, info.canonicalFilePath()))) return;
        for (const auto& file : QDir(folder).entryInfoList(QDir::Files | QDir::NoSymLinks)) {
            if (!screenshot(file)) continue;
            if (!test && file.lastModified().secsTo(now) < qint64(cfg.printDays) * 86400) continue;
            if (!QFile::moveToTrash(file.absoluteFilePath())) warning("não foi possível mover " + file.fileName());
        }
        // rmdir only succeeds for an empty directory.
        if (!link(QFileInfo(folder))) QDir().rmdir(folder);
    }

    // Require the final export to be a separate file within the configured
    // export tree. A standalone, unexported transcription is not disposable.
    QString exportFor(const QJsonObject& meta, const QString& folder) const {
        if (exports.isEmpty()) return {};
        QFileInfo note(meta["export_path"].toString());
        const auto path = note.canonicalFilePath();
        if (!note.isAbsolute() || !regular(note.absoluteFilePath()) || !note.size() ||
            note.suffix().toLower() != "md" || !child(exports, path) || child(folder, path)) return {};
        return path;
    }

    void testExport(const QString& path) {
        if (path.isEmpty() || !regular(path)) return;
        QFile note(path);
        if (!note.open(QIODevice::ReadOnly)) return;
        auto header = note.read(4096).replace("\r\n", "\n");
        note.close();
        auto end = header.indexOf("\n---\n");
        if (end <= 0 || !header.startsWith("---\n") ||
            !header.left(end + 1).contains("\nteste: sim\n")) return;
        if (!QFile::moveToTrash(path)) { warning("nota de teste mantida: " + path); return; }
        auto stem = QFileInfo(path).completeBaseName();
        if (stem.endsWith("_reuniao")) stem.chop(8);
        prints(QFileInfo(path).absolutePath() + "/" + stem + "_prints", true);
    }

    static QStringList candidates(const QString& folder) {
        // No recursive delete and no wildcard operations over arbitrary
        // user files. Only known outputs from this meeting can be moved.
        static const QRegularExpression known(
            R"(^(?:(?:mic|loopback)\.(?:wav|opus|flac|live\.jsonl)|notas\.md|resumo\.md|transcript\.json|voices\.json|process\.log|pipeline\.log|state\.json)(?:\.bak)?$)");
        QStringList files;
        const auto entries = QDir(folder).entryInfoList(
            QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
        for (const auto& entry : entries) {
            const auto name = entry.fileName();
            if (name == ".lock" || name == "meta.json") continue;
            if (name == "prints" && entry.isDir() && !link(entry)) continue;
            if (!entry.isFile() || link(entry) || !known.match(name).hasMatch()) return {};
            files << name;
        }
        if (files.isEmpty()) return {};
        files << "meta.json";
        return files;
    }

    bool retire(const QString& folder, const QByteArray& raw) {
        auto files = candidates(folder);
        if (files.isEmpty() || loadBytes(folder + "/meta.json") != raw) return false;
        const auto stage = folder + "/.scriba-retention-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!QDir().mkdir(stage)) return false;
        QStringList moved;
        for (const auto& name : files) {
            const auto path = folder + "/" + name;
            if (!regular(path) || link(QFileInfo(stage)) ||
                !QFile::rename(path, stage + "/" + name)) break;
            moved << name;
        }
        if (moved.size() == files.size() && !link(QFileInfo(stage)) && QFile::moveToTrash(stage)) return true;
        // Unsupported trash or a concurrent write must not trigger a
        // permanent deletion. Restore each original without overwriting.
        for (auto it = moved.crbegin(); it != moved.crend(); ++it)
            if (!QFile::rename(stage + "/" + *it, folder + "/" + *it))
                warning("recupere o arquivo preservado em " + stage + "/" + *it);
        QDir().rmdir(stage);
        return false;
    }

    void inspect(const QString& folder) {
        if (!child(root, folder) || folder == exports || child(exports, folder) ||
            QFileInfo::exists(folder + "/.lock") || link(QFileInfo(folder + "/.lock"))) return;
        const auto path = folder + "/meta.json";
        if (!regular(path)) {
            static const QRegularExpression recording(
                R"(^(?:\d{4}-\d{2}-\d{2}_)?\d{2}-\d{2}(?:-\d{2})?(?:_parte[12])?(?:_\d+)?$)");
            if (scheduled && !QFileInfo::exists(path) && !link(QFileInfo(path)) &&
                recording.match(QFileInfo(folder).fileName()).hasMatch()) prints(folder + "/prints");
            return;
        }
        const auto raw = loadBytes(path);
        const auto meta = QJsonDocument::fromJson(raw).object();
        const auto status = meta["status"].toString();
        if (status != "done" && status != "failed" && status != "no_audio") return;
        auto stamp = meta["ended_at"].toString();
        if (stamp.isEmpty()) stamp = meta["started_at"].toString();
        const auto when = QDateTime::fromString(stamp, Qt::ISODate);
        if (!when.isValid() || when > now) return;
        auto age = when.secsTo(now) / 86400.;
        const bool test = scheduled && meta["test"].toBool() && age >= 1. &&
                          meta["streams"].isObject();
        const auto note = exportFor(meta, folder);
        const bool normal = cfg.days > 0 && status == "done" && age >= cfg.days &&
                            !note.isEmpty() && regular(folder + "/transcript.json") &&
                            regular(folder + "/notas.md");
        if (!normal && !test && (!scheduled || cfg.printDays <= 0)) return;
        if (dry && candidates(folder).isEmpty()) return;
        if (!dry) {
            QLockFile lock(folder + "/.lock");
            lock.setStaleLockTime(0);
            if (!lock.tryLock(0) || link(QFileInfo(folder)) ||
                !child(root, QFileInfo(folder).canonicalFilePath()) || loadBytes(path) != raw) return;
            if (scheduled) prints(folder + "/prints", test);
            if (!normal && !test) return;
            if (normal && !test && exportFor(meta, folder).isEmpty()) return;
            if (!retire(folder, raw)) { warning("pasta preservada: " + folder); return; }
            if (test) testExport(note);
            lock.unlock();
            QDir().rmdir(folder);
            removeMeetingIndex(cfg.profile, folder);
        }
        ++affected;
        if (!scheduled)
            say("  " + QDir::toNativeSeparators(QDir(root).relativeFilePath(folder)) +
                " (" + QString::number(age, 'f', 0) + " dias)");
    }

    void visit(const QString& folder, int level = 0) {
        if (level > 6) return;
        const auto dirs = QDir(folder).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name);
        for (const auto& entry : dirs) {
            if (link(entry) || entry.fileName().startsWith('.') || entry.fileName() == "prints") continue;
            const auto dir = entry.canonicalFilePath();
            if (!child(root, dir) || dir == exports || child(exports, dir)) continue;
            try {
                if (QFileInfo::exists(dir + "/meta.json") || QFileInfo::exists(dir + "/prints"))
                    inspect(dir);
                else visit(dir, level + 1);
            } catch (const std::exception& error) {
                warning(QString::fromUtf8(error.what()));
            }
        }
    }

    void run() {
        if (!scheduled && cfg.days <= 0) return;
        root = safeRoot(cfg.root);
        exports = safeRoot(cfg.exports);
        if (!root.isEmpty() && root != exports && !child(exports, root)) visit(root);
        if (scheduled && cfg.printDays > 0 && !exports.isEmpty()) {
            const auto dirs = QDir(exports).entryInfoList(QStringList{"*_prints"},
                QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot);
            for (const auto& entry : dirs)
                if (!link(entry)) prints(entry.absoluteFilePath());
        }
    }
};
} // namespace scriba::pure::maintenance

namespace scriba::pure {
inline void runRetention(const QString& profile) {
    try {
        const maintenance::Settings cfg(profile);
        maintenance::Retention{cfg, false, true}.run();
    } catch (const std::exception& e) {
        maintenance::say(QString::fromUtf8(e.what()), stderr);
    }
}

inline std::optional<int> maintenanceCli(const QString& profile, const QStringList& args,
                                         const maintenance::Publish& publish = {}) {
    const auto verb = args.value(0);
    if (verb != "split" && verb != "purge") return std::nullopt;
    try {
        maintenance::Settings cfg(profile);
        if (verb == "split") {
            if (args.size() != 3) throw std::invalid_argument("Uso: scribadev split PASTA HH:MM:SS");
            maintenance::split(cfg, args[1], maintenance::parseOffset(args[2]), publish);
            return 0;
        }
        bool dry = false, overrideDays = false;
        for (qsizetype i = 1; i < args.size(); ++i) {
            const auto& option = args.at(i);
            if (option == "--dry-run") dry = true;
            else if (!overrideDays && (option == "--days" || option.startsWith("--days="))) {
                const auto value = option == "--days" ? args.value(++i) : option.mid(7);
                bool valid = false;
                cfg.days = value.toInt(&valid);
                if (!valid || cfg.days < 0) throw std::invalid_argument("Valor inválido para --days");
                overrideDays = true;
            } else throw std::invalid_argument("Uso: scribadev purge [--days N] [--dry-run]");
        }
        maintenance::Retention action{cfg, dry};
        action.run();
        maintenance::say(QString::number(action.affected) + " gravação(ões) " +
            (dry ? "seria(m) enviada(s) à lixeira" : "enviada(s) à lixeira") +
            " (retenção: " + QString::number(cfg.days) + " dias)");
        return action.failures ? 1 : 0;
    } catch (const std::invalid_argument& error) {
        maintenance::say(QString::fromUtf8(error.what()), stderr);
        return 2;
    } catch (const std::exception& error) {
        maintenance::say(QString::fromUtf8(error.what()), stderr);
        return 1;
    }
}
} // namespace scriba::pure
