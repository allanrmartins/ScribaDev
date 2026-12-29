#include "diarization.hpp"
#include "voices.hpp"
#include <c-api.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLibrary>
#include <QMap>
#include <QSet>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>

namespace scriba::pure {
namespace {
constexpr int sampleRate = 16000;
constexpr int embeddingSize = 256;
constexpr double enrollmentThreshold = 0.55;
constexpr double relinkThreshold = 0.50;

[[noreturn]] void fail(const QString& message) {
    throw std::runtime_error(message.toStdString());
}

const QDir& models() {
#ifdef Q_OS_MACOS
    static const QDir dir(QCoreApplication::applicationDirPath() + "/../Resources/models/diarization");
#else
    static const QDir dir(QCoreApplication::applicationDirPath() + "/models/diarization");
#endif
    return dir;
}
const auto voiceName = QStringLiteral("wespeaker_en_voxceleb_resnet34_LM.onnx");
const auto segmentationName = QStringLiteral("model.onnx");

void verifyModel(const QString& name, const QByteArray& expected) {
    const auto path = models().filePath(name);
    const QFileInfo info(path);
    if (!info.isFile() || !info.isReadable()) fail("Modelo de diarização ausente: " + name);
    // Hash once per model revision. The settings panel and worker may check
    // the same files concurrently.
    static std::mutex mutex;
    static QMap<QString, std::pair<qint64, QDateTime>> verified;
    const auto stamp = std::make_pair(info.size(), info.lastModified());
    const std::lock_guard guard(mutex);
    if (verified.value(path) == stamp) return;
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file) || hash.result().toHex() != expected)
        fail("Modelo de diarização inválido: " + name);
    verified.insert(path, stamp);
}

// Delay-load both libraries by absolute path, so the remainder of the app
// still starts if an installation loses its optional diarization component.
struct Runtime {
    QLibrary ort, sherpa;

    static void open(QLibrary& library, const QString& name) {
        library.setFileName(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(name));
        library.setLoadHints(QLibrary::PreventUnloadHint);
        if (!library.load()) fail("Não foi possível abrir " + name + ": " + library.errorString());
    }
    Runtime() {
#ifdef Q_OS_MACOS
        open(ort, "../Frameworks/libonnxruntime.dylib");
        open(sherpa, "../Frameworks/libsherpa-onnx-c-api.dylib");
#else
        open(ort, "onnxruntime.dll");
        open(sherpa, "sherpa-onnx-c-api.dll");
#endif
    }

    template<class F> F symbol(const char* name) {
        const auto address = sherpa.resolve(name);
        if (!address) fail("API de diarização incompatível: " + QString::fromLatin1(name));
        return reinterpret_cast<F>(address);
    }
};

struct Api : Runtime {
#define SCRIBA_BIND(method, name) decltype(&SherpaOnnx##name) method = symbol<decltype(&SherpaOnnx##name)>("SherpaOnnx" #name)
    SCRIBA_BIND(version, GetVersionStr);
    SCRIBA_BIND(create, CreateOfflineSpeakerDiarization);
    SCRIBA_BIND(destroy, DestroyOfflineSpeakerDiarization);
    SCRIBA_BIND(rate, OfflineSpeakerDiarizationGetSampleRate);
    SCRIBA_BIND(configure, OfflineSpeakerDiarizationSetConfig);
    SCRIBA_BIND(process, OfflineSpeakerDiarizationProcess);
    SCRIBA_BIND(freeResult, OfflineSpeakerDiarizationDestroyResult);
    SCRIBA_BIND(segments, OfflineSpeakerDiarizationResultSortByStartTime);
    SCRIBA_BIND(freeSegments, OfflineSpeakerDiarizationDestroySegment);
    SCRIBA_BIND(segmentCount, OfflineSpeakerDiarizationResultGetNumSegments);
    SCRIBA_BIND(speakerCount, OfflineSpeakerDiarizationResultGetNumSpeakers);
    SCRIBA_BIND(extractor, CreateSpeakerEmbeddingExtractor);
    SCRIBA_BIND(freeExtractor, DestroySpeakerEmbeddingExtractor);
    SCRIBA_BIND(dimension, SpeakerEmbeddingExtractorDim);
    SCRIBA_BIND(stream, SpeakerEmbeddingExtractorCreateStream);
    SCRIBA_BIND(freeStream, DestroyOnlineStream);
    SCRIBA_BIND(accept, OnlineStreamAcceptWaveform);
    SCRIBA_BIND(finish, OnlineStreamInputFinished);
    SCRIBA_BIND(ready, SpeakerEmbeddingExtractorIsReady);
    SCRIBA_BIND(compute, SpeakerEmbeddingExtractorComputeEmbedding);
    SCRIBA_BIND(freeEmbedding, SpeakerEmbeddingExtractorDestroyEmbedding);
#undef SCRIBA_BIND
    Api() {
        if (QByteArray(version()) != "1.13.8") fail("Versão incompatível do sherpa-onnx.");
    }
};

const Api& api() {
    verifyModel(segmentationName, "220ad67ca923bef2fa91f2390c786097bf305bceb5e261d4af67b38e938e1079");
    verifyModel(voiceName, "ce2c5db3fb2c438f1d58de35577c951bc27ea0d41ef74968de4a480a1a59e39b");
    static const Api runtime;
    return runtime;
}

template<class T, class F> auto owned(const T* value, F destroy) {
    if (!value) fail("O motor local de diarização não retornou dados.");
    return std::unique_ptr<const T, F>(value, destroy);
}

struct VoiceStore {
    std::vector<Embedding> entries;
    QStringList names;
    explicit VoiceStore(const QString& profile) {
        if (profile.isEmpty()) return;
        QFile file(QDir(profile).filePath("speakers.json"));
        if (!file.open(QIODevice::ReadOnly)) return;
        const auto records = QJsonDocument::fromJson(file.readAll()).array();
        for (const auto record : records) {
            const auto person = record.toObject();
            const auto name = person["name"].toString().trimmed();
            const auto values = person["embedding"].toArray();
            if (name.isEmpty() || values.size() != embeddingSize) continue;
            Embedding vector;
            for (const auto value : values) {
                if (!value.isDouble() || !std::isfinite(float(value.toDouble()))) break;
                vector.push_back(float(value.toDouble()));
            }
            if (vector.size() != embeddingSize) continue;
            entries.push_back(std::move(vector));
            names.push_back(name);
        }
    }
};

// Extract from unambiguous portions only. Keep a bounded length per speaker
// so a long monologue cannot inflate the feature matrix for enrollment.
using Interval = std::pair<int, int>;
using Regions = std::map<int, std::vector<Interval>>;
Regions isolatedSpeech(const SherpaOnnxOfflineSpeakerDiarizationSegment* segments, int count, int n) {
    std::map<int, std::vector<std::pair<int,int>>> events;
    for (int i = 0; i < count; ++i) {
        const auto& segment = segments[i];
        const int start = std::clamp(int(segment.start * sampleRate), 0, n);
        const int end = std::clamp(int(segment.end * sampleRate), 0, n);
        if (start >= end) continue;
        events[start].emplace_back(segment.speaker, 1);
        events[end].emplace_back(segment.speaker, -1);
    }
    Regions regions;
    std::map<int,int> active;
    int start = 0;
    for (const auto& [end, changes] : events) {
        if (active.size() == 1 && end > start)
            regions[active.begin()->first].emplace_back(start, end);
        for (auto [speaker, delta] : changes)
            if (!(active[speaker] += delta)) active.erase(speaker);
        start = end;
    }
    return regions;
}

Embedding embed(const Api& lib, const SherpaOnnxSpeakerEmbeddingExtractor* extractor,
                const float* input, std::vector<Interval> regions) {
    std::stable_sort(regions.begin(), regions.end(), [](auto a, auto b) {
        return a.second - a.first > b.second - b.first;
    });
    const auto stream = owned(lib.stream(extractor), lib.freeStream);
    int length = 0;
    constexpr int maxLength = sampleRate * 15;
    for (auto [start, end] : regions) {
        const int n = std::min(end - start, maxLength - length);
        if (n <= 0) break;
        lib.accept(stream.get(), sampleRate, input + start, n);
        length += n;
    }
    if (length < sampleRate / 2) return {};
    lib.finish(stream.get());
    if (!lib.ready(extractor, stream.get())) return {};
    const auto data = lib.compute(extractor, stream.get());
    if (!data) return {};
    const auto guard = owned(data, lib.freeEmbedding);
    Embedding result(data, data + embeddingSize);
    if (!std::all_of(result.begin(), result.end(), [](float v) { return std::isfinite(v); }) ||
        !(cosine(result, result) > 0)) return {};
    return result;
}

struct Meeting {
    std::vector<Span> regions;
    std::vector<int> owners;
    std::vector<Embedding> voices;
    std::vector<int> weights;
    int unknown = -1;

    // Different local identities in the same block are relinked at most once
    // each to identities from earlier blocks. No prior meeting is needed.
    void add(const Api& lib, const SherpaOnnxSpeakerEmbeddingExtractor* extractor,
             const float* input, int n, double start,
             const SherpaOnnxOfflineSpeakerDiarizationResult* result) {
        const int count = lib.segmentCount(result);
        if (count < 1) return;
        const auto handle = owned(lib.segments(result), lib.freeSegments);
        const auto segments = handle.get();
        const auto available = int(voices.size());
        std::map<int,int> remap;
        QSet<int> used;
        for (auto& [speaker, spans] : isolatedSpeech(segments, count, n)) {
            auto sample = embed(lib, extractor, input, std::move(spans));
            if (sample.empty()) continue;
            double best = relinkThreshold;
            int index = -1;
            for (int i = 0; i < available; ++i) {
                if (used.contains(i)) continue;
                const auto score = cosine(sample, voices[i]);
                if (score >= best) { best = score; index = i; }
            }
            if (index < 0) {
                index = int(voices.size());
                voices.push_back(std::move(sample));
                weights.push_back(1);
            } else {
                voices[index] = combine(voices[index], weights[index], sample, 1);
                ++weights[index];
            }
            remap[speaker] = index;
            used.insert(index);
        }
        for (int i = 0; i < count; ++i) {
            const auto& s = segments[i];
            const auto end = std::min(double(s.end), double(n) / sampleRate);
            if (end <= s.start) continue;
            if (!remap.count(s.speaker)) remap[s.speaker] = unknown--;
            owners.push_back(remap.at(s.speaker));
            regions.emplace_back(start + std::max(0.f, s.start), start + end);
        }
    }

    void cap(int maxSpeakers) {
        if (maxSpeakers < 1 || int(voices.size()) <= maxSpeakers) return;
        const auto merged = reduce(voices, weights, maxSpeakers);
        for (auto& owner : owners)
            if (owner >= 0) owner = merged[owner];
    }

    QJsonObject apply(std::vector<Turn>& turns, const QString& profile) const {
        std::vector<Span> remote;
        for (const auto& turn : turns)
            if (turn.speaker == "Participantes") remote.emplace_back(turn.start, turn.end);
        const auto matches = assign(remote, regions);
        std::map<int, QString> labels;
        std::vector<int> order;
        QSet<QString> reserved{"eu", "participantes"};
        for (const auto match : matches) {
            if (match < 0) continue;
            const auto owner = owners[match];
            if (labels.count(owner)) continue;
            order.push_back(owner);
            labels[owner] = QString("Participante %1").arg(order.size());
            reserved.insert(labels[owner].toCaseFolded());
        }
        const VoiceStore store(profile);
        QJsonObject json;
        for (const auto owner : order) {
            if (owner < 0) continue;
            auto& label = labels.at(owner);
            const auto& vector = voices[owner];
            const auto [index, score] = nearest(vector, store.entries);
            const auto name = index < 0 ? QString() : store.names.at(index);
            const bool automatic = !name.isEmpty() && score >= enrollmentThreshold &&
                                   !reserved.contains(name.toCaseFolded());
            if (automatic) {
                label = name;
                reserved.insert(name.toCaseFolded());
            }
            QJsonArray embedding;
            for (auto value : vector) embedding.push_back(value);
            json.insert(label, QJsonObject{{"embedding", embedding}, {"auto", automatic},
                        {"score", index < 0 ? 0. : std::round(score * 1000.) / 1000.}});
        }
        // Commit after all allocations, so a failed inference leaves the
        // original speaker labels intact and the notes can still be built.
        std::vector<std::string> replacements;
        replacements.reserve(matches.size());
        for (const auto i : matches)
            replacements.push_back(i < 0 ? std::string() : labels.at(owners[i]).toStdString());
        size_t k = 0;
        for (auto& turn : turns) {
            if (turn.speaker != "Participantes") continue;
            auto& name = replacements[k++];
            if (!name.empty()) turn.speaker.swap(name);
        }
        return json;
    }
};
} // namespace

QString diarizationError() {
    try {
        api();
        return {};
    } catch (const std::exception& e) {
        return QString::fromUtf8(e.what());
    } catch (...) {
        return "Falha ao verificar os componentes de diarização.";
    }
}

QJsonObject diarizeRemote(const std::vector<float>& samples, double offset,
                         std::vector<Turn>& turns, const DiarizationOptions& options) {
    if (samples.empty() || std::none_of(turns.begin(), turns.end(),
            [](const Turn& t) { return t.speaker == "Participantes"; })) return {};
    const auto& lib = api();
    const auto segmentPath = models().filePath(segmentationName).toUtf8();
    const auto embeddingPath = models().filePath(voiceName).toUtf8();
    const auto maxSpeakers = options.speakers > 0 ? options.speakers :
                             (options.maxSpeakers > 1 ? options.maxSpeakers : 0);
    const auto minSpeakers = std::min(std::max(1, options.minSpeakers),
                                      maxSpeakers > 0 ? maxSpeakers : 1000);
    // Keep a short tail with its predecessor whenever possible.
    const size_t block = options.chunkSeconds > 0 ? size_t(options.chunkSeconds) * sampleRate : samples.size();
    const bool chunked = samples.size() > block;
    const int fixed = chunked ? 0 : std::max(0, options.speakers);

    SherpaOnnxOfflineSpeakerDiarizationConfig cfg{};
    cfg.segmentation.pyannote.model = segmentPath.constData();
    cfg.embedding.model = embeddingPath.constData();
    cfg.segmentation.num_threads = cfg.embedding.num_threads = std::clamp(options.threads, 1, 8);
    cfg.segmentation.provider = cfg.embedding.provider = "cpu";
    cfg.clustering.num_clusters = fixed;
    cfg.clustering.threshold = .5f;
    cfg.min_duration_on = .3f;
    cfg.min_duration_off = .5f;
    const auto engine = owned(lib.create(&cfg), lib.destroy);
    const auto extractor = owned(lib.extractor(&cfg.embedding), lib.freeExtractor);
    if (lib.dimension(extractor.get()) != embeddingSize || lib.rate(engine.get()) != sampleRate)
        fail("Modelo de voz incompatível com a gravação.");

    Meeting meeting;
    for (size_t pos = 0; pos < samples.size();) {
        const size_t remaining = samples.size() - pos;
        const size_t length = remaining < block + sampleRate * 5 ? remaining : block;
        if (length > size_t(std::numeric_limits<int32_t>::max()))
            fail("Áudio muito longo para processar sem dividir em blocos.");
        const auto input = samples.data() + pos;
        auto run = [&](int clusters) {
            if (clusters != cfg.clustering.num_clusters) {
                cfg.clustering.num_clusters = clusters;
                lib.configure(engine.get(), &cfg);
            }
            return owned(lib.process(engine.get(), input, int(length)), lib.freeResult);
        };
        auto result = run(fixed);
        const int count = lib.speakerCount(result.get());
        // Bounds in automatic mode trigger a second clustering pass only
        // when violated. Never force every speaker to occur in every chunk.
        if (!fixed && count > 0) {
            if (maxSpeakers > 0 && count > maxSpeakers) result = run(maxSpeakers);
            else if (!chunked && count < minSpeakers) result = run(minSpeakers);
        }
        meeting.add(lib, extractor.get(), input, int(length), offset + double(pos) / sampleRate, result.get());
        pos += length;
    }
    meeting.cap(maxSpeakers);
    return meeting.apply(turns, options.profile);
}
} // namespace scriba::pure
