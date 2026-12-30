#pragma once
#include <QList>
#include <QString>
#include <QStringList>
#include <memory>

namespace scriba::pure {

class SpeechCache;
std::shared_ptr<SpeechCache> createSpeechCache();

struct SpeechOptions {
    std::shared_ptr<SpeechCache> cache;
    QString engine = "local", language = "pt", hotwords;
    QString device = "auto";
    QString cloudBaseUrl, cloudApiKey, cloudModel = "whisper-large-v3-turbo";
    int cpuThreads = 0, beamSize = 3;
    bool vadFilter = true, vocabFix = true;
    int vadMinSilenceMs = 0;
    double vadThreshold = 0.;
    bool diarization = false, onlyOnAC = true;
    QString profile;
    int minSpeakers=0, maxSpeakers=0, chunkSeconds=180;
};

// Runtime discovery. CUDA may be compiled but absent on the target PC.
QStringList speechBackends();
bool onBattery();

struct LiveLine {
    QString stream;  // "mic" or "loopback"
    double start = 0., end = 0.;
    QString text;
};

QList<LiveLine> readLiveLines(const QString& folder,const SpeechOptions& opts);

class Recorder {
    struct State;
    std::unique_ptr<State> session;
public:
    Recorder();
    ~Recorder();
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;
    void start(const QString& folder, const QString& mic, const QString& loopback);
    // Opt in after start() when whisper.live is enabled. Preview errors
    // never stop recording. Query snapshots on the Recorder owner thread.
    void startLive(const QString& model, const SpeechOptions& opts = {});
    QList<LiveLine> liveLines() const;
    QString liveError() const;
    void stop();
    bool active() const;
};

// Only call on a background worker. A missing optional plugin is never downloaded here.
void prepareTinySpeech(const QString& path,const SpeechOptions& options);

// Synchronous. Invoke on a worker thread. Only engine="cloud" allows
// audio uploads. No fallback between providers, even on failure.
QString transcribe(const QString& folder, const QString& model, const SpeechOptions& opts = {});

// Loopback endpoints carry a " [Loopback]" suffix. Microphone users are
// lower-case executable names on Windows and bundle identifiers on macOS.
QStringList devices();
QStringList microphoneUsers();

}
