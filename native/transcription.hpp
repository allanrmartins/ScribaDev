#pragma once
#include <string>

namespace scriba {

// Zero in these fields means "omit this override", leaving Silero's own
// defaults in place for both local Whisper and the MLX preprocessing step.
struct VadOptions {
    long long silence_ms;
    double threshold;
};

inline VadOptions whisper_vad(long long silence_ms, double threshold) {
    return {silence_ms > 0 ? silence_ms : 0, threshold > 0 ? threshold : 0.0};
}

struct DecodeOptions {
    long long beam;
    long long batch; // zero selects the regular pipeline
};

inline DecodeOptions whisper_decode(long long beam, bool use_default, long long batch) {
    // The configured default is 3. A negative explicit value selects greedy
    // decoding, as does beam=1. A single item never needs a batch pipeline.
    return {use_default ? 3 : (beam < 1 ? 1 : beam), batch > 1 ? batch : 0};
}

struct WhisperTarget {
    const char* device;
    const char* precision;
};

// Loading may probe CUDA. A failed CUDA load or inference has exactly one
// fallback. CPU failures propagate to the caller without a second attempt.
inline WhisperTarget whisper_target(const std::string& device, bool force_cpu, bool retry) {
    if (retry && device != "cuda") return {nullptr, nullptr};
    if (!retry && !force_cpu && (device == "auto" || device == "cuda"))
        return {"cuda", "float16"};
    return {"cpu", "int8"};
}

} // namespace scriba
