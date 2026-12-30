#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>

namespace scriba {
inline double pcm_peak(const unsigned char* data, size_t size) {
    int peak = 0;
    for (size_t i = 1; i < size; i += 2) {
        int value = data[i-1] | (int(data[i]) << 8);
        if (value >= 32768) value -= 65536;
        peak = std::max(peak, std::abs(value));
    }
    return peak / 32768.0;
}

inline void put(std::string& buf, size_t pos, uint64_t value, int bytes = 4) {
    if (value >> (bytes * 8)) throw std::overflow_error("campo WAV fora do limite");
    for (int i = 0; i < bytes; ++i) {
        buf.at(pos+i) = char(value & 255);
        value >>= 8;
    }
}

inline uint32_t get(const std::string& buf, size_t pos, int bytes = 4) {
    uint32_t result = 0;
    for (int i = 0; i < bytes; ++i)
        result |= uint32_t(static_cast<unsigned char>(buf.at(pos+i))) << (8*i);
    return result;
}

inline void patch_sizes(std::string& header, uint64_t size) {
    if (size > std::numeric_limits<uint32_t>::max() - 36)
        throw std::overflow_error("gravação excede o limite do RIFF");
    put(header, 4, size + 36);
    put(header, 40, size);
}

inline std::string wav_header(uint32_t rate, uint32_t channels, uint64_t size) {
    std::string h(44, '\0');
    h.replace(0, 4, "RIFF");
    h.replace(8, 8, "WAVEfmt ");
    h.replace(36, 4, "data");
    put(h, 16, 16);
    put(h, 20, 1, 2);
    put(h, 22, channels, 2);
    put(h, 24, rate);
    put(h, 28, uint64_t(rate) * channels * 2);
    put(h, 32, channels * 2, 2);
    put(h, 34, 16, 2);
    patch_sizes(h, size);
    return h;
}

inline double repair(std::string& header, uint64_t size) {
    if (header.size() != 44) return 0;
    auto channels = get(header, 22, 2), rate = get(header, 24);
    if (get(header, 40) != size) patch_sizes(header, size);
    return channels && rate ? size / (2.0 * channels * rate) : 0;
}

inline long long padding(double elapsed, int rate, long long frames, double threshold) {
    auto missing = static_cast<long long>(elapsed * rate) - frames;
    return missing > rate * threshold ? missing : 0;
}
}
