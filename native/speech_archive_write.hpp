#pragma once
#include "wave_io.hpp"

namespace scriba::archive {
// Outputs must be private staging paths. Callers only publish completed files.
uint64_t encodeRecording(const std::string& input, const std::string& output, bool flac);
struct Parts {
    WaveInfo source;
    uint64_t pivot;
};
Parts splitRecording(const std::string& input, const std::string& first, const std::string& second,
                     bool flac, double offset);
}
