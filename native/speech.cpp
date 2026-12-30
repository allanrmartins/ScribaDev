#include "speech.hpp"
#include "tiny_engine.hpp"
#ifdef __APPLE__
#include <IOKit/ps/IOPowerSources.h>
#include <IOKit/ps/IOPSKeys.h>
#endif
#ifdef SCRIBA_DIARIZATION
#include "diarization.hpp"
#endif
#include "capture.hpp"
#include "mac_capture.hpp"
#include "timeline.hpp"
#ifdef SCRIBA_ARCHIVE_AUDIO
#include "speech_archive.hpp"
#endif
#include <whisper.h>
#include <ggml-backend.h>
#ifdef SCRIBA_CUDA
#include <ggml-backend-impl.h>
#endif
#ifdef _WIN32
#include <audiopolicy.h>
#include <bit>
#endif

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHttpMultiPart>
#include <QHash>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QThread>
#include <QUuid>
#include <QtEndian>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <shared_mutex>
#include <thread>

namespace scriba::pure {
// A desktop session owns at most one idle model. Never share a mutable
// configuration or a decoder with another recording or concurrent preview.
class SpeechCache {
    std::mutex mutex;
    QString path;
    std::shared_ptr<tiny::Model> resident;
public:
    std::shared_ptr<tiny::Model> acquire(const QString& file,const QByteArray& lang,int threads) {
        std::lock_guard lock(mutex);
        const auto dir=QFileInfo(file).absolutePath();
        tiny::Snapshot ids;
        if (resident && (path!=file || !tiny::snapshot(dir,ids) || ids!=resident->ids ||
                         resident->automatic()!=lang.isEmpty()))
            resident.reset();
        if (resident && resident.use_count()==1) {
            resident->configure(lang,threads);
            return resident;
        }
        auto fresh=std::make_shared<tiny::Model>(tiny::verifyPackage(file,lang.isEmpty()),lang,threads);
        if (!resident) {
            path=file;
            resident=fresh;
        }
        return fresh;
    }
};
std::shared_ptr<SpeechCache> createSpeechCache() {return std::make_shared<SpeechCache>();}

static std::shared_ptr<tiny::Model> acquireTiny(const std::shared_ptr<SpeechCache>& cache,
        const QString& path,const QString& code,int threads) {
    const auto lang=tiny::Model::normalize(code);
    if (cache) return cache->acquire(path,lang,threads);
    return std::make_shared<tiny::Model>(tiny::verifyPackage(path,lang.isEmpty()),lang,threads);
}

namespace {
int availableCpuThreads() {
    int count = std::max(1, QThread::idealThreadCount());
#ifdef _WIN32
    // Qt can report the host's full CPU count even when the process has a
    // smaller affinity mask. Extra ggml workers spin waiting at barriers.
    DWORD_PTR processMask = 0, systemMask = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &processMask, &systemMask) && processMask)
        count = std::min(count, std::popcount(processMask));
#endif
    return count;
}

[[noreturn]] void fail(const QString& message) {
    throw std::runtime_error(message.toStdString());
}

void save(const QString& path, const QByteArray& bytes) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        fail(path + " — " + file.errorString());
}

QJsonObject metadata(const QDir& dir) {
    QFile file(dir.filePath("meta.json"));
    if (!file.exists()) return {};
    if (!file.open(QIODevice::ReadOnly)) fail(file.errorString());
    const auto doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) fail("meta.json inválido em " + dir.absolutePath());
    return doc.object();
}

struct Track {
    QString name, device;
    unsigned rate = 48000, channels = 2;
    double offset = 0;
    // Members are destroyed in reverse order. The input callbacks must
    // have completed before the writer thread is drained and joined.
    std::unique_ptr<CaptureWriter> writer;
#ifdef __APPLE__
    std::unique_ptr<mac::Queue> input;
#else
    std::unique_ptr<capture::Input> input;
#endif
    QJsonObject info() const {
        return {{"file", name + ".wav"}, {"device", device}, {"rate", int(rate)},
                {"channels", int(channels)}, {"offset_seconds", offset},
                {"audio_seconds", double(writer->count()) / rate}};
    }
};

#ifdef __APPLE__
QString macDevice(const QString& requested, bool output) {
    const auto selector = output ? kAudioHardwarePropertyDefaultOutputDevice
                                 : kAudioHardwarePropertyDefaultInputDevice;
    if (requested.isEmpty()) {
        AudioDeviceID id = 0;
        mac::check(mac::read(kAudioObjectSystemObject, selector, id), "CoreAudio");
        const auto name = mac::stringProperty(id, kAudioObjectPropertyName);
        if (!name.empty()) return QString::fromStdString(name);
    } else {
        for (auto id : mac::objects(kAudioHardwarePropertyDevices)) {
            const auto name = mac::stringProperty(id, kAudioObjectPropertyName);
            auto label = QString::fromStdString(name);
            if (label.contains(requested, Qt::CaseInsensitive) && !mac::findDevice(name, output).empty())
                return label;
        }
    }
    fail("Dispositivo CoreAudio indisponível: " + requested);
}
#endif
}

QStringList devices() {
    QStringList result;
    for (bool output : {false, true}) {
#ifdef __APPLE__
        auto address = mac::property(kAudioDevicePropertyStreams, output ?
            kAudioObjectPropertyScopeOutput : kAudioObjectPropertyScopeInput);
        for (auto id : mac::objects(kAudioHardwarePropertyDevices)) {
            UInt32 size = 0;
            if (AudioObjectGetPropertyDataSize(id, &address, 0, nullptr, &size) || !size) continue;
            auto label = QString::fromStdString(mac::stringProperty(id, kAudioObjectPropertyName));
            if (!label.isEmpty()) result << (output ? label + " [Loopback]" : label);
        }
#else
        for (const auto& device : capture::endpoints(output))
            result << QString::fromStdString(device.name);
#endif
    }
    return result;
}

#ifdef _WIN32
namespace {
QStringList activeSessions() {
    using capture::ComPtr;
    capture::Apartment apartment;
    auto enumerator = capture::enumerator();
    ComPtr<IMMDeviceCollection> endpoints;
    capture::check(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &endpoints),
                   "EnumAudioEndpoints");
    UINT count = 0;
    capture::check(endpoints->GetCount(&count), "GetCount");
    QStringList result;
    std::vector<wchar_t> path(32768);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        ComPtr<IAudioSessionManager2> manager;
        ComPtr<IAudioSessionEnumerator> sessions;
        int size = 0;
        // An input may disappear at any point, e.g. a disconnected headset.
        if (FAILED(endpoints->Item(i, &device)) ||
            FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_INPROC_SERVER,
                   nullptr, reinterpret_cast<void**>(manager.GetAddressOf()))) ||
            FAILED(manager->GetSessionEnumerator(&sessions)) ||
            FAILED(sessions->GetCount(&size))) continue;
        for (int j = 0; j < size; ++j) {
            ComPtr<IAudioSessionControl> session;
            ComPtr<IAudioSessionControl2> control;
            AudioSessionState state;
            DWORD pid = 0;
            if (FAILED(sessions->GetSession(j, &session)) ||
                FAILED(session->GetState(&state)) || state != AudioSessionStateActive ||
                FAILED(session.As(&control)) || FAILED(control->GetProcessId(&pid)) ||
                !pid || pid == GetCurrentProcessId()) continue;
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (!process) continue;
            DWORD length = DWORD(path.size());
            const auto ok = QueryFullProcessImageNameW(process, 0, path.data(), &length);
            CloseHandle(process);
            if (ok) result << QFileInfo(QString::fromWCharArray(path.data(), length)).fileName().toLower();
        }
    }
    return result;
}
}
#endif

QStringList microphoneUsers() {
    QStringList result;
#ifdef _WIN32
    // Keep all WASAPI interfaces in a dedicated multithreaded COM apartment.
    result = std::async(std::launch::async, activeSessions).get();
#elif defined(__APPLE__)
    for (const auto& entry : mac::inputs()) {
        if (!entry.running || entry.pid == QCoreApplication::applicationPid()) continue;
        result << (entry.bundle.empty() ? "pid" + QString::number(entry.pid)
                                        : QString::fromStdString(entry.bundle).toLower());
    }
#endif
    result.removeDuplicates();
    return result;
}

namespace {
// Compile the user vocabulary once per recording, not per decoded token.
// Exact joins win before correcting a single missing/extra code letter.
class Vocabulary {
    QHash<QString, QString> exact;
    QHash<QString, QStringList> codes;

    static QString normalize(const QString& token) {
        static const QRegularExpression other("[^a-z0-9]");
        return token.normalized(QString::NormalizationForm_KD).toLower().remove(other);
    }
    static QString codeKey(const QString& word) {
        static const QRegularExpression letters("[^0-9]");
        const auto digits = QString(word).remove(letters);
        return digits.isEmpty() ? QString{} : word.left(1) + digits;
    }
    static bool closeCode(const QString& a, const QString& b) {
        if (std::abs(a.size() - b.size()) > 1) return false;
        qsizetype i = 0, j = 0;
        bool changed = false;
        while (i < a.size() && j < b.size()) {
            if (a[i] == b[j]) { ++i; ++j; continue; }
            if (changed) return false;
            changed = true;
            if (a.size() >= b.size()) ++i;
            if (b.size() >= a.size()) ++j;
        }
        return !changed || (i == a.size() && j == b.size());
    }
public:
    explicit Vocabulary(const QString& terms) {
        static const QRegularExpression split("[,;\\n]+"), spaces("\\s+");
        for (auto item : terms.split(terms.contains(split) ? split : spaces, Qt::SkipEmptyParts)) {
            item = item.trimmed();
            auto key = normalize(item);
            if (key.size() < 2 || exact.contains(key)) continue;
            exact.insert(key, item);
            auto code = codeKey(key);
            if (!code.isEmpty()) codes[code].append(key);
        }
    }

    QString fix(QString text) const {
        if (exact.isEmpty()) return text;
        if (exact.contains("sap") || exact.contains("abap")) {
            static const QRegularExpression object(
                R"(\b(tabelas?|programas?|telas?|transaç(?:ão|ões)|campos?|classes?|funç(?:ão|ões)|módulos?|reports?|relatórios?|objetos?|includes?|estruturas?|bapis?|badis?)\s+(?:zê|zé|zeta|z)(?![\w-]))",
                QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
            static const QRegularExpression letter(R"((?<![\w-])z(?![\w-]))",
                                                   QRegularExpression::UseUnicodePropertiesOption);
            text.replace(object, "\\1 Z").replace(letter, "Z");
        }
        static const QRegularExpression words(R"([\p{L}\p{N}_]+)");
        struct Token { qsizetype start, end; QString key; };
        QList<Token> tokens;
        auto matches = words.globalMatch(text);
        while (matches.hasNext()) {
            const auto match = matches.next();
            tokens.push_back({match.capturedStart(), match.capturedEnd(), normalize(match.captured())});
        }
        QString result;
        qsizetype cursor = 0;
        for (qsizetype i = 0; i < tokens.size(); ++i) {
            const auto start = tokens[i].start;
            QString joined, best;
            qsizetype last = i;
            for (qsizetype j = i; j < tokens.size() && j < i + 3; ++j) {
                if (j > i && !text.mid(tokens[j-1].end, tokens[j].start - tokens[j-1].end).trimmed().isEmpty())
                    break;
                joined += tokens[j].key;
                auto term = exact.value(joined);
                if (term.isEmpty() && best.isEmpty() && (j == i || !exact.contains(tokens[j].key))) {
                    const auto options = codes.value(codeKey(joined));
                    for (const auto& key : options) {
                        if (!closeCode(joined, key)) continue;
                        if (!term.isEmpty()) { term.clear(); break; } // ambiguous
                        term = exact.value(key);
                    }
                }
                if (!term.isEmpty()) { best = term; last = j; }
            }
            if (best.isEmpty()) continue;
            static const QRegularExpression technical(R"([\p{Lu}\d_])");
            if (best.contains(technical) || last != i) {
                result += text.mid(cursor, start - cursor) + best;
                cursor = tokens[last].end;
            }
            i = last;
        }
        return result + text.mid(cursor);
    }
};


// One low-priority worker owns both streams and one shared model.
// No live inference, file reads or locks on the audio callback threads.
struct Preview {
    std::mutex mutex;
    std::condition_variable wake;
    std::atomic<bool> cancelled{false};
    QList<LiveLine> lines;
    QString error;
    QByteArray language, prompt;
    std::shared_ptr<SpeechCache> cache;
    bool vocabFix = true;
    int threads = 0;
    std::thread worker;

    void cancel() {
        cancelled.store(true);
        wake.notify_one();
    }
    ~Preview() {
        cancel();
        if (worker.joinable()) worker.join();
    }
    void run(const QDir& folder, const QString& model, const Track& mic, const Track& loop);
};
}

QList<LiveLine> readLiveLines(const QString& folder,const SpeechOptions& opts) {
    const Vocabulary vocab(opts.vocabFix?opts.hotwords:QString{});
    QList<LiveLine> lines;
    for(const QString& stream:QStringList{"mic","loopback"}) {
        QFile file(QDir(folder).filePath(stream+".live.jsonl"));
        if(!file.open(QIODevice::ReadOnly))continue;
        while(!file.atEnd()){
            const auto raw=file.readLine();
            if(!raw.endsWith('\n'))break; // The recorder may still be writing this line.
            const auto row=QJsonDocument::fromJson(raw).object();
            const auto text=row["text"].toString().trimmed();
            const double start=row["start"].toDouble(-1);
            if(text.isEmpty()||start<0||start>1e10)continue;
            lines.append({stream,start,row["end"].toDouble(start),vocab.fix(text)});
        }
    }
    std::stable_sort(lines.begin(),lines.end(),[](const LiveLine& a,const LiveLine& b){return a.start<b.start;});
    return lines;
}

struct Recorder::State {
    QDir dir;
    QElapsedTimer elapsed;
#ifdef __APPLE__
    mac::SystemTap tap;
#endif
    Track mic, loop;
    // Join before destroying either track, including exceptional exits.
    std::unique_ptr<Preview> preview;
    void open(Track& t, bool system, const QString& request) {
        t.name = system ? "loopback" : "mic";
#ifdef __APPLE__
        auto filter = request;
        if (system && filter.endsWith(" [Loopback]")) filter.chop(11);
        t.device = macDevice(filter, system);
        auto name = t.device.toStdString();
        if (system) {
            auto uuid = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
            auto output = mac::findDevice(name, true);
            if (output.empty()) fail("Saída de áudio indisponível: " + t.device);
            name = "ScribaDev-" + uuid;
            tap.open(name, "com.scribadev." + uuid, output);
        } else {
            t.channels = 1;
        }
#else
        auto devices = capture::endpoints(system);
        auto chosen = std::find_if(devices.begin(), devices.end(), [&](const auto& e) {
            return request.isEmpty() ? e.preferred :
                QString::fromStdString(e.name).contains(request, Qt::CaseInsensitive) ||
                QString::fromStdString(e.id) == request;
        });
        if (chosen == devices.end()) fail("Dispositivo de áudio indisponível (" + t.name + "): " + request);
        t.device = QString::fromStdString(chosen->name);
        const auto fmt = capture::format(chosen->id);
        t.rate = fmt.rate;
        t.channels = fmt.channels;
#endif
        t.offset = elapsed.elapsed() / 1000.;
        t.writer = std::make_unique<CaptureWriter>(dir.filePath(t.name + ".wav").toStdString(),
                                                    t.rate, t.channels, 0., system, 0.5);
#ifdef __APPLE__
        t.input = std::make_unique<mac::Queue>(t.writer.get());
        t.input->open(name, t.rate, t.channels);
#else
        t.input = std::make_unique<capture::Input>(chosen->id, system, t.rate, t.channels, t.writer.get());
#endif
    }
    void publish(QJsonObject meta, const QString& status) {
        meta["status"] = status;
        meta["streams"] = QJsonObject{{"mic", mic.info()}, {"loopback", loop.info()}};
        save(dir.filePath("meta.json"), QJsonDocument(meta).toJson());
    }
};

Recorder::Recorder() = default;
Recorder::~Recorder() { try { stop(); } catch (...) {} }
bool Recorder::active() const { return session && session->mic.input->active() && session->loop.input->active(); }

void Recorder::start(const QString& folder, const QString& mic, const QString& loopback) {
    if (session) fail("Há uma gravação em andamento.");
    if (folder.isEmpty() || !QDir().mkpath(folder)) fail("Pasta de gravação inválida.");
    auto next = std::make_unique<State>();
    next->dir = QDir(folder);
    if (next->dir.exists("mic.wav") || next->dir.exists("loopback.wav"))
        fail("A pasta já contém áudio. Escolha outra pasta.");
    auto meta = metadata(next->dir);
    meta["started_at"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    next->elapsed.start();
    next->open(next->mic, false, mic.trimmed());
    next->open(next->loop, true, loopback.trimmed());
    next->publish(meta, "recording");
    session = std::move(next);
}

void Recorder::startLive(const QString& model, const SpeechOptions& opts) {
    if (!session || session->preview) return;
    auto& preview = session->preview;
    preview = std::make_unique<Preview>();
    // Preview is always local. Do not retain provider credentials.
    preview->language = opts.language.trimmed().toLower().toUtf8();
    preview->prompt = opts.hotwords.trimmed().toUtf8();
    preview->threads = opts.cpuThreads;
    preview->cache = opts.cache;
    preview->vocabFix = opts.vocabFix;
    try {
        preview->worker = std::thread([state = session.get(), model, instance = preview.get()] {
            auto& task = *instance;
            try {
                task.run(state->dir, model, state->mic, state->loop);
            } catch (const std::exception& e) {
                std::lock_guard lock(task.mutex);
                task.error = QString::fromUtf8(e.what());
            }
        });
    } catch (const std::exception& e) {
        preview->error = QString::fromUtf8(e.what());
    }
}

QList<LiveLine> Recorder::liveLines() const {
    if (!session || !session->preview) return {};
    std::lock_guard lock(session->preview->mutex);
    return session->preview->lines;
}

QString Recorder::liveError() const {
    if (!session || !session->preview) return {};
    std::lock_guard lock(session->preview->mutex);
    return session->preview->error;
}

void Recorder::stop() {
    if (!session) return;
    const bool interrupted = !active();
    auto current = std::move(session);
    const auto duration = current->elapsed.elapsed() / 1000.;
    const auto ended = QDateTime::currentDateTime().toString(Qt::ISODate);
    if (current->preview) current->preview->cancel();
    current->mic.input->close();
    current->loop.input->close();
    current->mic.writer->close();
    current->loop.writer->close();
    auto meta = metadata(current->dir);
    meta["ended_at"] = ended;
    meta["duration_seconds"] = duration;
    if (interrupted) meta["interrupted"] = true;
    current->publish(meta, "recorded");
    if (interrupted) fail("A captura foi interrompida. O áudio parcial foi salvo.");
}

namespace {
QString resolveModel(const QString& model) {
    const auto override = qEnvironmentVariable("SCRIBA_WHISPER_MODEL");
    if (QFileInfo(model).isAbsolute() && QFileInfo(model).isFile()) return model;
    if (model=="tinyasr" || tiny::isModel(model)) fail("Instale o plugin TinyASR em Configurações antes de transcrever.");
    if (!override.isEmpty() && QFileInfo(override).isFile()) return override;
    auto file = model.isEmpty() ? QString("large-v3-turbo") : model;
    if (file.contains('/') || file.contains('\\') || file.contains("..")) fail("Modelo indisponível: " + model);
    if (!file.startsWith("ggml-")) file.prepend("ggml-");
    if (!file.endsWith(".bin")) file += ".bin";
    const auto app = QCoreApplication::applicationDirPath();
#ifdef _WIN32
    const auto data = qEnvironmentVariable("LOCALAPPDATA", QDir::homePath());
#else
    const auto data = QDir::homePath() + "/Library/Application Support";
#endif
    const QStringList roots{data + "/ScribaDev/models", app + "/models",
                            app + "/../Resources/models"};
    for (const auto& root : roots) {
        auto candidate = QDir(root).filePath(file);
        if (QFileInfo(candidate).isFile()) return candidate;
    }
    fail("Modelo Whisper ausente. Instale " + file + " em " + roots.front());
}

// Protect the registry if a user requests discovery while an explicit
// CPU job is already running. CPU-only invocations never load CUDA.
std::shared_mutex registry;

#ifdef SCRIBA_CUDA
// Use only the application-owned plugin directory and Windows system
// libraries. Missing NVIDIA runtime libraries must never gate the desktop.
void registerCuda() {
    if (qEnvironmentVariableIntValue("SCRIBA_DISABLE_CUDA") == 1) return;
    const auto base = QCoreApplication::applicationDirPath() + "/cuda";
    const QFileInfo directory(base), plugin(base + "/ggml-cuda.dll");
    if (!plugin.isFile() || plugin.isSymLink() || directory.isJunction() || directory.isSymLink()) return;
    struct QuietLoader {
        DWORD previous = 0;
        BOOL changed = SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
                                          SEM_NOOPENFILEERRORBOX, &previous);
        ~QuietLoader() { if (changed) SetThreadErrorMode(previous, nullptr); }
    } quiet;
    const auto filename = QDir::toNativeSeparators(plugin.absoluteFilePath()).toStdWString();
    auto module = LoadLibraryExW(filename.c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) return;
    using Initialize = ggml_backend_reg_t (*)();
    auto init = reinterpret_cast<Initialize>(GetProcAddress(module, "ggml_backend_init"));
    auto backend = init ? init() : nullptr;
    if (!backend || backend->api_version != GGML_BACKEND_API_VERSION ||
        QByteArray(ggml_backend_reg_name(backend)) != "CUDA") {
        FreeLibrary(module);
        return;
    }
    // ggml stores function pointers into the module for process lifetime.
    // Keep the LoadLibrary reference alive, just like the ggml registry.
    std::unique_lock registration(registry);
    ggml_backend_register(backend);
}
#endif

struct Accelerator {
    QString backend;
    int index = -1;
    ggml_backend_dev_t device = nullptr;
};

const std::vector<Accelerator>& accelerators() {
    // Only discovery and GPU requests initialize this list.
    static const auto devices = [] {
        std::vector<Accelerator> result;
#ifdef SCRIBA_CUDA
        registerCuda();
#endif
        int index = 0;
        for (size_t i = 0; i < ggml_backend_dev_count(); ++i) {
            auto dev = ggml_backend_dev_get(i);
            const auto type = ggml_backend_dev_type(dev);
            if (type != GGML_BACKEND_DEVICE_TYPE_GPU && type != GGML_BACKEND_DEVICE_TYPE_IGPU) continue;
            auto reg = ggml_backend_dev_backend_reg(dev);
            const auto name = QString::fromLatin1(ggml_backend_reg_name(reg)).toLower();
            bool usable = name == "cuda";
            if (name == "metal") {
                // ggml can enumerate a Metal slot even if macOS has no default GPU.
                size_t available=0,total=0;
                ggml_backend_dev_memory(dev,&available,&total);
                if (total) {
                    if (auto probe=ggml_backend_dev_init(dev,nullptr)) {
                        ggml_backend_free(probe);
                        usable=true;
                    }
                }
            }
            if (usable) result.push_back({name, index, dev});
            ++index;
        }
        return result;
    }();
    return devices;
}

struct InferenceFailure : std::runtime_error {
    using std::runtime_error::runtime_error;
};


using Context = std::unique_ptr<whisper_context, decltype(&whisper_free)>;
Context loadModel(const QString& path, int gpuIndex = -1) {
    std::shared_lock reading(registry);
    // QFile handles Unicode model paths on Windows without reading a
    // second copy of the weights into memory.
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) fail(path + " — " + file.errorString());
    whisper_model_loader loader{};
    loader.context = &file;
    loader.read = [](void* ptr, void* dst, size_t n) -> size_t {
        auto got = static_cast<QFile*>(ptr)->read(static_cast<char*>(dst), qint64(n));
        return got > 0 ? size_t(got) : 0;
    };
    loader.eof = [](void* ptr) { return static_cast<QFile*>(ptr)->atEnd(); };
    loader.close = [](void* ptr) { static_cast<QFile*>(ptr)->close(); };
    auto params = whisper_context_default_params();
    params.use_gpu = gpuIndex >= 0;
    params.gpu_device = std::max(0, gpuIndex);
    Context context(whisper_init_with_params(&loader, params), &whisper_free);
    if (!context) throw InferenceFailure(("Falha ao carregar o modelo Whisper: " + path).toStdString());
    return context;
}

class AudioFile {
    QFile input;
#ifdef SCRIBA_ARCHIVE_AUDIO
    std::unique_ptr<archive::Reader> archiveReader;
#endif
public:
    WaveInfo format;
    explicit AudioFile(const QString& path) : input(path) {
        const auto extension = QFileInfo(path).suffix().toLower();
        if (extension == "wav") {
            format = inspect_wave(path.toStdString(), false);
            if (!format.rate || format.rate > 384000 || format.rate < 8000 || format.channels > 32)
                fail("É necessário WAV PCM de 16 bits: " + path);
            if (!input.open(QIODevice::ReadOnly) || !input.seek(44)) fail(path + " — " + input.errorString());
        } else {
#ifdef SCRIBA_ARCHIVE_AUDIO
            archiveReader = std::make_unique<archive::Reader>(path.toStdString(), extension == "flac");
            format = archiveReader->format;
#else
            fail("Esta compilação não inclui os leitores Opus e FLAC.");
#endif
        }
    }
    QString fileName() const { return input.fileName(); }
    qint64 read(char* destination, qint64 bytes) {
#ifdef SCRIBA_ARCHIVE_AUDIO
        if (archiveReader) return archiveReader->read(destination, bytes);
#endif
        return input.read(destination, bytes);
    }
};

// Read at most one second of interleaved PCM at a time. Each source
// frame occupies WHISPER_SAMPLE_RATE ticks, each output sample 'rate'
// ticks. Splitting boundary frames proportionally also handles 44.1 kHz.
template<class Input>
std::vector<float> readSamples(Input& file, const WaveInfo& wav, uint64_t frames) {
    std::vector<float> result;
    result.reserve(size_t(frames * WHISPER_SAMPLE_RATE / wav.rate));
    QByteArray buffer(int(wav.rate * wav.channels * 2), Qt::Uninitialized);
    unsigned left = wav.rate;
    double sum = 0;
    while (frames) {
        const auto count = std::min<uint64_t>(frames, wav.rate);
        const auto bytes = qint64(count * wav.channels * 2);
        if (file.read(buffer.data(), bytes) != bytes) fail("WAV truncado: " + file.fileName());
        auto data = buffer.constData();
        for (uint64_t i = 0; i < count; ++i) {
            int mono = 0;
            for (unsigned c = 0; c < wav.channels; ++c, data += 2)
                mono += qFromLittleEndian<qint16>(data);
            unsigned ticks = WHISPER_SAMPLE_RATE;
            while (ticks) {
                const auto take = std::min(left, ticks);
                sum += double(mono) * take;
                left -= take;
                ticks -= take;
                if (!left) {
                    result.push_back(float(sum / (wav.rate * 32768. * wav.channels)));
                    left = wav.rate;
                    sum = 0;
                }
            }
        }
        frames -= count;
    }
    return result;
}

// Full-context TinyASR, streamed from disk in whole seconds to preserve the
// resampling phase at 44.1 kHz. A separate decoder owns each track's clock.
double decodeTiny(tiny::Model& model, Timeline& timeline, const QString& path,
                  const SpeechOptions& cfg, QString& language) {
    AudioFile source(path);
    const auto& fmt=source.format;
    const auto& api=model.api;
    std::unique_ptr<tiny::tinyasr_file,decltype(api.tinyasr_file_free)> file(nullptr,api.tinyasr_file_free);
    double skipped=0;
    const auto prompt=cfg.hotwords.trimmed().toUtf8();
    const auto duration=double(fmt.frames)/fmt.rate;
    auto drain=[&]{
        while (const auto* encoded=api.tinyasr_file_next(file.get())) {
            tiny::Phrase phrase;
            auto flush=[&]{
                if (phrase.text.isEmpty()) return;
                const auto start=skipped+phrase.start;
                const auto end=std::min(duration,skipped+phrase.end);
                if (end>start) timeline.append(start,end,phrase.text.toStdString());
                phrase={};
            };
            for (const auto& value : tiny::array(encoded)) {
                const auto word=value.toObject();
                if (!phrase.text.isEmpty() && (word["start"].toDouble()-phrase.end>0.6 ||
                    phrase.end-phrase.start>=3.0 || phrase.text.endsWith('.') ||
                    phrase.text.endsWith('?') || phrase.text.endsWith('!'))) flush();
                phrase.add(word);
            }
            flush();
        }
    };
    for (uint64_t frame=0;frame<fmt.frames;) {
        auto n=std::min<uint64_t>(fmt.frames-frame,fmt.rate*uint64_t(!file && model.automatic()?15:2));
        const auto audio=readSamples(source,fmt,n);
        frame+=n;
        if (audio.empty()) continue;
        if (!file) {
            const auto lang=model.detect(audio);
            if (lang.isEmpty()) { skipped=double(frame)/fmt.rate; continue; }
            language=QString::fromLatin1(lang);
            char error[512]{};
            file.reset(api.tinyasr_file_new(model.get(),lang.constData(),std::clamp(cfg.beamSize,0,8),error,sizeof error));
            if (!file) fail("TinyASR: "+QString::fromUtf8(error));
            if (!prompt.isEmpty()) api.tinyasr_file_set_context(file.get(),prompt.constData(),nullptr,nullptr,0);
        }
        api.tinyasr_file_push(file.get(),audio.data(),audio.size());
        drain();
    }
    if (file) {
        api.tinyasr_file_finish(file.get());
        drain();
    }
    return duration;
}

// Downstream clients also consume the legacy .live.jsonl files. Reading
// only complete PCM frames avoids trusting the still-open WAV header.
struct Tail {
    const Track& source;
    QFile input, output;
    uint64_t cursor = 0;
    Tail(const QDir& dir, const Track& track)
        : source(track), input(dir.filePath(track.name + ".wav")),
          output(dir.filePath(track.name + ".live.jsonl")) {
        if (!input.open(QIODevice::ReadOnly)) fail(input.errorString());
        if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly)) fail(output.errorString());
    }
    void writeLine(const QJsonObject& data) {
        auto line = QJsonDocument(data).toJson(QJsonDocument::Compact) + '\n';
        if (output.write(line) != line.size() || !output.flush()) fail(output.errorString());
    }
    std::vector<float> streamChunk() {
        const auto stride=source.channels*2;
        const auto bytes=input.size();
        if (bytes<=44) return {};
        const auto available=uint64_t(bytes-44)/stride;
        if (available<cursor+source.rate) return {};
        const auto frames=std::min<uint64_t>((available-cursor)/source.rate,4)*source.rate;
        if (!input.seek(qint64(cursor*stride+44))) fail(input.errorString());
        WaveInfo format;
        format.rate=source.rate;
        format.channels=source.channels;
        auto result=readSamples(input,format,frames);
        cursor+=frames;
        return result;
    }
    std::vector<float> next() {
        const auto rate = source.rate;
        const unsigned stride = source.channels * 2;
        auto bytes = input.size();
        if (bytes < 44) return {};
        const uint64_t available = uint64_t(bytes - 44) / stride;
        if (available < cursor + 5ULL * rate) return {};
        const auto frames = std::min<uint64_t>((available - cursor) / rate, 12) * rate;
        if (!input.seek(qint64(cursor * stride + 44))) fail(input.errorString());
        WaveInfo format;
        format.rate = rate;
        format.channels = source.channels;
        auto samples = readSamples(input, format, frames);
        // Choose the quietest 100 ms in the last second. The next
        // window starts exactly there, including at 44.1 kHz.
        constexpr size_t step = WHISPER_SAMPLE_RATE / 10;
        double lowest = std::numeric_limits<double>::max();
        size_t cut = samples.size();
        for (size_t n = samples.size(); n > samples.size() - WHISPER_SAMPLE_RATE; n -= step) {
            double energy = 0.;
            for (auto i = n - step; i < n; ++i) energy += samples[i] * samples[i];
            if (energy < lowest) {
                lowest = energy;
                cut = n - step / 2;
            }
        }
        samples.resize(cut);
        cursor += cut * rate / WHISPER_SAMPLE_RATE;
        return samples;
    }
};

void Preview::run(const QDir& folder, const QString& model, const Track& mic, const Track& loop) {
    QThread::currentThread()->setPriority(QThread::LowPriority);
    const auto path = resolveModel(model);
    Tail first(folder, mic), second(folder, loop);
    const Vocabulary vocab(vocabFix ? QString::fromUtf8(prompt) : QString{});
    if (tiny::isModel(path)) {
        const auto limit=std::min(availableCpuThreads(),3);
        auto asr=acquireTiny(cache,path,QString::fromUtf8(language),std::min(threads>0?threads:2,limit));
        tiny::Stream channels[]={tiny::Stream(*asr),tiny::Stream(*asr)};
        QList<LiveLine> committed;
        while (!cancelled.load()) {
            auto snapshot=committed;
            for (Tail* tail : {&first,&second}) {
                if (cancelled.load()) break;
                auto& stream=channels[tail==&first?0:1];
                const auto& source=tail->source;
                auto samples=tail->streamChunk();
                auto line=[&](const tiny::Phrase& text){
                    return LiveLine{source.name,source.offset+text.start,source.offset+text.end,vocab.fix(text.text)};
                };
                if (!samples.empty()) stream.push(samples,prompt,[&](const tiny::Phrase& phrase){
                    auto entry=line(phrase);
                    tail->writeLine({{"start",entry.start},{"end",entry.end},{"text",entry.text}});
                    committed.append(entry);
                    snapshot.append(entry);
                });
                if (!stream.partial.text.isEmpty()) snapshot.append(line(stream.partial));
            }
            if (committed.size()>40) committed.remove(0,committed.size()-40);
            std::stable_sort(snapshot.begin(),snapshot.end(),[](const auto& a,const auto& b){return a.start<b.start;});
            std::unique_lock lock(mutex);
            lines=std::move(snapshot);
            wake.wait_for(lock,std::chrono::milliseconds(200),[this]{return cancelled.load();});
        }
        first.writeLine({{"done",true}});
        second.writeLine({{"done",true}});
        return;
    }
    Context context(nullptr, &whisper_free);
    auto options = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    options.greedy.best_of = 1;
    options.temperature_inc = 0;
    if (!language.isEmpty() && language != "auto" && whisper_lang_id(language.constData()) < 0)
        fail("Idioma inválido para a transcrição ao vivo.");
    options.language = language.isEmpty() ? "auto" : language.constData();
    options.initial_prompt = prompt.isEmpty() ? nullptr : prompt.constData();
    options.no_context = true;
    options.print_progress = options.print_realtime = options.print_timestamps = options.print_special = false;
    options.n_threads = std::clamp(availableCpuThreads() / 3, 1, 3);
    if (threads > 0) options.n_threads = std::min(options.n_threads, threads);
    options.abort_callback_user_data = &cancelled;
    options.abort_callback = [](void* flag) { return static_cast<std::atomic<bool>*>(flag)->load(); };
    while (!cancelled.load()) {
        for (Tail* tail : {&first, &second}) {
            if (cancelled.load()) break;
            auto& source = tail->source;
            const auto start = source.offset + double(tail->cursor) / source.rate;
            auto samples = tail->next();
            // Avoid model loading on silence, and avoid hallucinations
            // from room noise or a silent remote participant.
            if (samples.empty()) continue;
            double total = 0.;
            for (auto sample : samples) total += sample * sample;
            if (total < samples.size() * 1e-6 || cancelled.load()) continue;
            if (!context) context = loadModel(path);
            if (cancelled.load()) break;
            std::shared_lock reading(registry);
            int code = whisper_full(context.get(), options, samples.data(), int(samples.size()));
            reading.unlock();
            if (cancelled.load()) break;
            if (code) fail("Falha na transcrição ao vivo de " + source.name);
            const auto limit = start + double(samples.size()) / WHISPER_SAMPLE_RATE;
            auto count = whisper_full_n_segments(context.get());
            QList<LiveLine> fresh;
            for (int i = 0; i < count; ++i) {
                const auto from = start + whisper_full_get_segment_t0(context.get(), i) / 100.;
                const auto to = std::min(limit, start + whisper_full_get_segment_t1(context.get(), i) / 100.);
                const auto text = QString::fromUtf8(whisper_full_get_segment_text(context.get(), i)).trimmed();
                if (text.isEmpty() || from >= to) continue;
                tail->writeLine({{"start", from}, {"end", to}, {"text", text}});
                fresh.append(LiveLine{source.name, from, to, vocab.fix(text)});
            }
            if (!fresh.isEmpty()) {
                std::lock_guard lock(mutex);
                lines.append(fresh);
                std::stable_sort(lines.begin(), lines.end(), [](const LiveLine& a, const LiveLine& b) {
                    return a.start < b.start;
                });
                if (lines.size() > 40) lines.remove(0, lines.size() - 40);
            }
        }
        std::unique_lock lock(mutex);
        wake.wait_for(lock, std::chrono::milliseconds(500), [this]{ return cancelled.load(); });
    }
    first.writeLine({{"done", true}});
    second.writeLine({{"done", true}});
}

QUrl cloudEndpoint(const SpeechOptions& cfg) {
    const auto key = cfg.cloudApiKey.trimmed();
    if (key.isEmpty() || key.contains('\n') || key.contains('\r'))
        fail("Configure uma chave válida para a transcrição na nuvem.");
    if (cfg.cloudModel.trimmed().isEmpty()) fail("Informe o modelo de transcrição na nuvem.");
    auto base = cfg.cloudBaseUrl.trimmed();
    if (base.isEmpty()) base = "https://api.groq.com/openai/v1";
    while (base.endsWith('/')) base.chop(1);
    const QUrl url(base + "/audio/transcriptions", QUrl::StrictMode);
    const bool local = url.host() == "127.0.0.1" || url.host() == "::1" || url.host() == "localhost";
    if (!url.isValid() || url.host().isEmpty() || url.hasQuery() || url.hasFragment() ||
        !url.userInfo().isEmpty() || !(url.scheme() == "https" || (local && url.scheme() == "http")))
        fail("Endpoint inválido para transcrição. Use HTTPS ou um servidor local.");
    return url;
}

QJsonArray uploadAudio(QNetworkAccessManager& network, const SpeechOptions& cfg, const QByteArray& wav) {
    if (cfg.engine.trimmed().toLower() != "cloud") fail("Envio de áudio não habilitado.");
    QNetworkRequest request(cloudEndpoint(cfg));
    // Never forward a recording or token to a redirect target.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setRawHeader("Authorization", "Bearer " + cfg.cloudApiKey.trimmed().toUtf8());
    QHttpMultiPart body(QHttpMultiPart::FormDataType);
    auto field = [&](const QString& name, const QString& value) {
        QHttpPart part;
        part.setHeader(QNetworkRequest::ContentDispositionHeader, "form-data; name=\"" + name + "\"");
        part.setBody(value.toUtf8());
        body.append(part);
    };
    field("model", cfg.cloudModel.trimmed());
    field("response_format", "verbose_json");
    const auto language = cfg.language.trimmed().toLower();
    if (!language.isEmpty() && language != "auto") field("language", language);
    if (!cfg.hotwords.trimmed().isEmpty()) field("prompt", cfg.hotwords.trimmed());
    QHttpPart file;
    file.setHeader(QNetworkRequest::ContentDispositionHeader,
                   QStringLiteral("form-data; name=\"file\"; filename=\"chunk.wav\""));
    file.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("audio/wav"));
    file.setBody(wav);
    body.append(file);

    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    std::unique_ptr<QNetworkReply> reply(network.post(request, &body));
    QObject::connect(&timeout, &QTimer::timeout, reply.get(), &QNetworkReply::abort);
    QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
    constexpr qint64 limit = 8 * 1024 * 1024;
    QObject::connect(reply.get(), &QNetworkReply::readyRead, &loop, [&] {
        if (reply->bytesAvailable() > limit) reply->abort();
    });
    timeout.start(300000);
    if (!reply->isFinished()) loop.exec();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!timeout.isActive()) fail("A transcrição na nuvem excedeu o limite de 300 segundos.");
    if (reply->error() != QNetworkReply::NoError || status < 200 || status >= 300)
        fail(QString("Falha na transcrição na nuvem (HTTP %1). O áudio local foi preservado.").arg(status));
    if (reply->bytesAvailable() > limit) fail("Resposta de transcrição muito grande.");
    const auto response = QJsonDocument::fromJson(reply->readAll()).object();
    if (!response["segments"].isArray()) fail("Resposta de transcrição sem segmentos temporizados.");
    return response["segments"].toArray();
}

// Ten minutes at 16 kHz/mono/PCM16 take at most 19,200,044 bytes.
// Convert in small blocks and upload from memory, without temporary audio.
double decodeCloud(QNetworkAccessManager& network, const SpeechOptions& cfg,
                   Timeline& timeline, const QString& path) {
    AudioFile input(path);
    const auto& wav = input.format;
    if (wav.stale) fail("A transcrição na nuvem requer áudio finalizado.");
    const uint64_t chunk = 600ULL * wav.rate;
    for (uint64_t pos = 0; pos < wav.frames; pos += chunk) {
        const auto frames = std::min(chunk, wav.frames - pos);
        const auto bytes = 2 * (frames * WHISPER_SAMPLE_RATE / wav.rate);
        if (!bytes) continue;
        auto pcm = QByteArray::fromStdString(wav_header(WHISPER_SAMPLE_RATE, 1, bytes));
        pcm.resize(qsizetype(bytes + 44));
        auto dest = pcm.data() + 44;
        bool audible = false;
        for (uint64_t done = 0; done < frames;) {
            const auto size = std::min<uint64_t>(wav.rate * 10, frames - done);
            auto samples = readSamples(input, wav, size);
            for (auto sample : samples) {
                const auto amplitude = std::clamp(qRound(sample * 32768.f), -32768, 32767);
                audible |= std::abs(amplitude) > 3;
                qToLittleEndian<qint16>(qint16(amplitude), dest);
                dest += 2;
            }
            done += size;
        }
        if (!audible) continue;
        if (dest != pcm.constData() + pcm.size()) fail("Tamanho incorreto do trecho de áudio.");
        const auto segments = uploadAudio(network, cfg, pcm);
        const double shift = double(pos) / wav.rate;
        const double duration = double(frames) / wav.rate;
        for (const auto& segment : segments) {
            const auto row = segment.toObject();
            const auto text = row["text"].toString().trimmed();
            const double start = row["start"].toDouble(-1.);
            const double end = row["end"].toDouble(-1.);
            if (text.isEmpty()) continue;
            if (start < 0 || end < start || start > duration + 1.)
                fail("Tempos de transcrição inválidos na resposta do provedor.");
            timeline.append(shift + std::min(start, duration), shift + std::min(end, duration), text.toStdString());
        }
    }
    return wav.duration;
}


QByteArray vadModel() {
    const auto app = QCoreApplication::applicationDirPath();
    for (const auto& root : QStringList{app + "/models", app + "/../Resources/models"}) {
        const auto file = root + "/ggml-silero-v5.1.2.bin";
        if (QFileInfo(file).isFile()) return file.toUtf8();
    }
    return {};
}

double decode(whisper_context* context, Timeline& timeline, const QString& path, const SpeechOptions& cfg) {
    AudioFile file(path);
    const auto& wav = file.format;
    const auto language = cfg.language.trimmed().toLower().toUtf8();
    const auto prompt = cfg.hotwords.trimmed().toUtf8();
    if (!language.isEmpty() && language != "auto" && whisper_lang_id(language.constData()) < 0)
        fail("Idioma Whisper inválido: " + cfg.language);
    // The legacy "0" selects the application default. whisper.cpp
    // v1.8.2 rejects more than WHISPER_MAX_DECODERS (8) hypotheses.
    const int beam = cfg.beamSize == 0 ? 3 : std::clamp(cfg.beamSize, 1, 8);
    auto opts = whisper_full_default_params(beam == 1 ? WHISPER_SAMPLING_GREEDY : WHISPER_SAMPLING_BEAM_SEARCH);
    opts.n_threads = cfg.cpuThreads > 0 ? std::min(64, cfg.cpuThreads)
                                        : std::clamp(availableCpuThreads() - 1, 1, 6);
    opts.beam_search.beam_size = beam;
    if (beam == 1) opts.greedy.best_of = 1;
    opts.language = language.isEmpty() ? "auto" : language.constData();
    opts.initial_prompt = prompt.isEmpty() ? nullptr : prompt.constData();
    const auto vad = cfg.vadFilter ? vadModel() : QByteArray{};
    if (!vad.isEmpty()) {
        opts.vad = true;
        opts.vad_model_path = vad.constData();
        if (cfg.vadThreshold > 0.) opts.vad_params.threshold = float(std::min(1., cfg.vadThreshold));
        if (cfg.vadMinSilenceMs > 0) opts.vad_params.min_silence_duration_ms = cfg.vadMinSilenceMs;
    }
    opts.print_progress = opts.print_realtime = opts.print_timestamps = opts.print_special = false;
    opts.no_context = true;
    // Bound memory even for multi-hour meetings. This is an integer
    // number of seconds, so the sample clock resets exactly each pass.
    const uint64_t chunk = 300ULL * wav.rate;
    for (uint64_t pos = 0; pos < wav.frames; pos += chunk) {
        auto samples = readSamples(file, wav, std::min(chunk, wav.frames - pos));
        if (std::none_of(samples.begin(), samples.end(), [](float x){ return std::abs(x) > 0.0001f; }))
            continue;
        std::shared_lock reading(registry);
        if (whisper_full(context, opts, samples.data(), int(samples.size())) != 0)
            throw InferenceFailure(("O Whisper não conseguiu transcrever " + path).toStdString());
        reading.unlock();
        const double shift = double(pos) / wav.rate;
        const int n = whisper_full_n_segments(context);
        for (int i = 0; i < n; ++i) {
            auto text = QString::fromUtf8(whisper_full_get_segment_text(context, i)).trimmed();
            const auto start = shift + whisper_full_get_segment_t0(context, i) / 100.;
            const auto end = std::min(wav.duration, shift + whisper_full_get_segment_t1(context, i) / 100.);
            if (start < end) timeline.append(start, end, text.toStdString());
        }
    }
    return wav.duration;
}

QString renderNote(const QJsonObject& meta, const std::vector<Turn>& turns) {
    const auto title = meta["title"].toString().simplified();
    const auto client = meta["client"].toString().simplified();
    const auto started = meta["started_at"].toString();
    const auto minutes = QString::number(int(meta["duration_seconds"].toDouble() / 60));
    auto line = started.left(16).replace('T', ' ');
    if (minutes != "0") line += " · " + minutes + " min";
    if (!client.isEmpty()) line += " · Cliente: " + client;
    return "---\ntitulo: " + title + "\ncliente: " + client + "\ndata: " + started +
        "\nfim: " + meta["ended_at"].toString() + "\nduracao_minutos: " + minutes +
        "\norigem: scriba\n" + (meta["test"].toBool() ? "teste: sim\n" : "") +
        "whisper: " + meta["whisper_model"].toString() + " (" + meta["whisper_device"].toString() +
        ")\n---\n\n# " + title +
        "\n\n*" + line + "*\n\n---\n\n## Transcrição completa\n\n" +
        QString::fromStdString(markdown(turns)) + "\n";
}

void backup(const QString& path) {
    if (!QFileInfo::exists(path)) return;
    QFile previous(path);
    if (!previous.open(QIODevice::ReadOnly)) fail(previous.errorString());
    auto bytes = previous.readAll();
    if (previous.error() != QFile::NoError) fail(previous.errorString());
    save(path + ".bak", bytes);
}
}

bool onBattery() {
#ifdef _WIN32
    SYSTEM_POWER_STATUS power{};
    return GetSystemPowerStatus(&power) && power.ACLineStatus==0 && !(power.BatteryFlag&128);
#elif defined(__APPLE__)
    auto info=IOPSCopyPowerSourcesInfo();
    if(!info)return false;
    auto source=IOPSGetProvidingPowerSourceType(info);
    const bool battery=source && CFEqual(source,CFSTR(kIOPSBatteryPowerValue));
    CFRelease(info);
    return battery;
#else
    return false;
#endif
}

QStringList speechBackends() {
    QStringList result;
    for (const auto& gpu : accelerators())
        if (!result.contains(gpu.backend)) result << gpu.backend;
    return result << "cpu";
}

static int tinyThreads(const SpeechOptions& opts) {
    const auto limit=availableCpuThreads();
    return opts.cpuThreads>0 ? std::min(opts.cpuThreads,limit) : std::clamp(limit/3,1,4);
}

void prepareTinySpeech(const QString& path,const SpeechOptions& opts) {
    if (opts.cache && opts.engine!="cloud" && tiny::isModel(path))
        acquireTiny(opts.cache,path,opts.language,tinyThreads(opts));
}

QString transcribe(const QString& folder, const QString& model, const SpeechOptions& opts) {
    const QDir dir(folder);
    if (folder.isEmpty() || !dir.exists()) fail("Pasta de gravação inválida: " + folder);
    auto meta = metadata(dir);
    const auto streams = meta["streams"].toObject();
    const bool cloud = opts.engine.trimmed().toLower() == "cloud";
    const auto modelPath = cloud ? QString{} : resolveModel(model);
    const bool compact=!cloud && tiny::isModel(modelPath);
    QJsonObject languages;
    std::unique_ptr<QNetworkAccessManager> network;
    if (cloud) {
        cloudEndpoint(opts);
        network = std::make_unique<QNetworkAccessManager>();
    }
    auto requested = cloud ? QString("cloud") : opts.device.trimmed().toLower();
    if (requested.isEmpty()) requested = "auto";
    QString device = cloud ? "cloud" : "cpu";
    QString fallback;
    const Accelerator* gpu = nullptr;
    if (compact && requested!="cpu" && requested!="auto") fallback="cpu-only";
    if (!cloud && !compact && requested != "cpu") {
        for (const auto& candidate : accelerators()) {
            if (requested == "auto" || requested == candidate.backend) {
                gpu = &candidate;
                break;
            }
        }
        if (!gpu && requested != "auto") fallback = "unavailable";
    }
    struct Source {
        QString name, path;
        double offset;
    };
    std::vector<Source> sources;
    double duration = meta["duration_seconds"].toDouble();
    for (const QString& name : QStringList{"mic", "loopback"}) {
        const auto stream = streams[name].toObject();
        const auto filename = stream["file"].toString(name + ".wav");
        const QFileInfo expected(filename);
        const QStringList extensions{"opus", "flac", "wav"};
        if (expected.fileName() != filename || filename.contains(':') || filename.contains('\\') ||
            !extensions.contains(expected.suffix().toLower()) || expected.completeBaseName().isEmpty())
            fail("Nome de arquivo de áudio inválido: " + filename);
        if (cloud && expected.completeBaseName() != name)
            fail("O envio à nuvem requer arquivos de áudio da própria gravação.");
        // Legacy archive jobs could finish converting a WAV before updating
        // meta.json. Only search for alternate extensions of that same track.
        auto path = dir.filePath(filename);
        if (!QFileInfo::exists(path)) {
            for (const auto& ext : extensions) {
                auto other = dir.filePath(expected.completeBaseName() + "." + ext);
                if (QFileInfo(other).isFile()) { path = other; break; }
            }
        }
        const QFileInfo file(path);
        if (!file.isFile() || file.size() <= 44) continue;
        if (file.isSymLink() || file.canonicalPath() != dir.canonicalPath())
            fail("Áudio fora da pasta da gravação: " + filename);
        sources.push_back({name, path, stream["offset_seconds"].toDouble()});
    }
    if (sources.empty()) fail("Não há áudio para transcrever em " + dir.absolutePath());
    auto infer = [&](int gpuIndex) {
        // Keep all partial results local to one attempt. A CPU retry
        // replays both tracks from zero with a newly loaded context.
        Context context(nullptr, &whisper_free);
        std::shared_ptr<tiny::Model> compactModel;
        if (compact) {
            compactModel=acquireTiny(opts.cache,modelPath,opts.language,tinyThreads(opts));
        } else if (!cloud) context = loadModel(modelPath, gpuIndex);
        Timeline timeline;
        double total = duration;
        for (const auto& source : sources) {
            timeline.track(source.name == "mic" ? "Eu" : "Participantes", source.offset);
            QString detected;
            const auto length = compact ? decodeTiny(*compactModel,timeline,source.path,opts,detected)
                                      : cloud ? decodeCloud(*network, opts, timeline, source.path)
                                      : decode(context.get(), timeline, source.path, opts);
            if (!detected.isEmpty()) languages[source.name]=detected;
            total = std::max(total, source.offset + length);
        }
        duration = total;
        return timeline;
    };
    Timeline timeline;
    if (gpu) {
        // Keep parallel meeting jobs from allocating a full model each
        // on the same GPU. Other CPU and network jobs remain independent.
        static std::mutex gpuAccess;
        std::lock_guard lock(gpuAccess);
        try {
            size_t available = 0, total = 0;
            ggml_backend_dev_memory(gpu->device, &available, &total);
            const auto required = uint64_t(QFileInfo(modelPath).size()) + 192ULL * 1024 * 1024;
            if (total && (available > total || available < required)) {
                fallback = "memory";
            } else {
                auto probe = ggml_backend_dev_init(gpu->device, nullptr);
                if (!probe) throw InferenceFailure("GPU indisponível");
                ggml_backend_free(probe);
                timeline = infer(gpu->index);
                device = gpu->backend;
            }
        } catch (const InferenceFailure&) {
            fallback = "inference";
        } catch (const std::bad_alloc&) {
            fallback = "memory";
        }
    }
    if (!gpu || !fallback.isEmpty()) timeline = infer(-1);
    // The decoder has been released. Keep the mic label and apply
    // speaker boundaries before joining adjacent remote transcript turns.
    QJsonObject voices;
    QString voiceError;
    bool deferred = false;
    if (opts.diarization) for (const auto& source : sources) {
        if (source.name != "loopback") continue;
#ifdef SCRIBA_DIARIZATION
        if (opts.onlyOnAC && onBattery()) { deferred = true; break; }
        try {
            DiarizationOptions options;
            options.profile = opts.profile;
            options.speakers = meta["num_speakers"].toInt(meta["speakers"].toInt());
            options.minSpeakers = opts.minSpeakers;
            options.maxSpeakers = opts.maxSpeakers;
            options.chunkSeconds = opts.chunkSeconds;
            AudioFile audio(source.path);
            auto samples = readSamples(audio, audio.format, audio.format.frames);
            voices = diarizeRemote(samples, source.offset, timeline.segments(), options);
        } catch (const std::exception& error) {
            voiceError = QString::fromUtf8(error.what());
        }
#else
        voiceError = "Motor de separação de vozes ausente.";
#endif
    }
    auto turns = timeline.merge(2., 600);
    if (turns.empty()) fail("Nenhuma fala detectada no áudio.");
    if (opts.vocabFix && !opts.hotwords.isEmpty()) {
        const Vocabulary vocab(opts.hotwords);
        for (auto& turn : turns) turn.text = vocab.fix(QString::fromStdString(turn.text)).toStdString();
    }
    QJsonArray json;
    for (const auto& t : turns) {
        json.append(QJsonObject{{"start", t.start}, {"end", t.end},
                    {"speaker", QString::fromStdString(t.speaker)}, {"text", QString::fromStdString(t.text)}});
    }
    const auto notes = dir.absoluteFilePath("notas.md");
    const auto transcript = dir.filePath("transcript.json");
    backup(transcript);
    backup(notes);
    if (!voices.isEmpty()) {
        const auto path = dir.filePath("voices.json");
        backup(path);
        save(path, QJsonDocument(voices).toJson());
    }
    save(transcript, QJsonDocument(json).toJson());
    meta = metadata(dir);
    if (deferred) meta["diarization_deferred"]="battery";
    else meta.remove("diarization_deferred");
    if (voiceError.isEmpty()) meta.remove("diarization_error");
    else meta["diarization_error"] = voiceError;
    auto updated = meta["streams"].toObject();
    for (const auto& source : sources) {
        auto record = updated[source.name].toObject();
        if (record["file"] != streams[source.name].toObject()["file"]) continue;
        record["file"] = QFileInfo(source.path).fileName();
        updated[source.name] = record;
    }
    meta["streams"] = updated;
    meta["duration_seconds"] = duration;
    auto label = QFileInfo(modelPath).completeBaseName();
    if (label.startsWith("ggml-")) label.remove(0, 5);
    meta["asr_engine"]=cloud?"cloud":compact?"tinyasr":"whisper.cpp";
    if (compact) meta["asr_languages"]=languages;
    else meta.remove("asr_languages");
    meta["whisper_model"] = compact ? QString("tinyasr") : cloud ? opts.cloudModel.trimmed() : label;
    meta["whisper_device"] = device;
    meta["whisper_vad"] = compact || (!cloud && opts.vadFilter && !vadModel().isEmpty());
    meta["whisper_device_requested"] = requested;
    if (fallback.isEmpty()) meta.remove("whisper_fallback");
    else meta["whisper_fallback"] = fallback;
    meta["status"] = "transcribed";
    if (meta["title"].toString().isEmpty())
        meta["title"] = meta["meeting_title"].toString("Reunião " + dir.dirName());
    save(dir.filePath("meta.json"), QJsonDocument(meta).toJson());
    save(notes, renderNote(meta, turns).toUtf8());
    meta["status"] = "done";
    save(dir.filePath("meta.json"), QJsonDocument(meta).toJson());
    return notes;
}
} // namespace scriba::pure
