#pragma once
#include "audio.hpp"
#include <cstdio>
#include <memory>
#include <ios>
#include <system_error>
#ifdef _MSC_VER
#include <filesystem>
#endif

namespace scriba {
using File = std::unique_ptr<FILE, decltype(&std::fclose)>;

inline File open_wave(const std::string& path, const char* mode) {
    if (path.find('\0') != std::string::npos) throw std::invalid_argument("caminho WAV inválido");
#ifdef _MSC_VER
    auto p = std::filesystem::u8path(path);
    FILE* fp = _wfopen(p.c_str(), mode[0] == 'w' ? L"wb" : mode[1] == '+' ? L"r+b" : L"rb");
#else
    FILE* fp = std::fopen(path.c_str(), mode);
#endif
    if (!fp) throw std::system_error(errno, std::generic_category(), "abrir " + path);
    return File(fp, &std::fclose);
}

inline void wave_io(bool success) {
    if (!success) throw std::ios_base::failure("falha de E/S no WAV");
}

inline void update_wave(FILE* fp, const std::string& header) {
    // Rewrite just the two length fields. Avoid 32-bit ftell on Windows.
    for (int pos : {4, 40}) {
        wave_io(std::fseek(fp, pos, SEEK_SET) == 0);
        wave_io(std::fwrite(header.data()+pos, 1, 4, fp) == 4);
    }
    wave_io(std::fflush(fp) == 0);
    wave_io(std::fseek(fp, 0, SEEK_END) == 0);
}

class WaveWriter {
    File file{nullptr, &std::fclose};
    std::string header;
    unsigned frame_size;
    uint64_t frames = 0;
    double last_patch;

public:
    WaveWriter(const std::string& path, unsigned rate, unsigned channels, double now)
        : header(wav_header(rate, channels, 0)), frame_size(2*channels), last_patch(now) {
        if (!rate || !channels) throw std::invalid_argument("formato WAV inválido");
        file = open_wave(path, "wb");
        wave_io(std::fwrite(header.data(), 1, 44, file.get()) == 44);
        wave_io(std::fflush(file.get()) == 0);
    }
    uint64_t count() const { return frames; }
    void patch() {
        if (!file) throw std::invalid_argument("WAV fechado");
        patch_sizes(header, frames * frame_size);
        update_wave(file.get(), header);
    }
    void write(const unsigned char* data, size_t size, double now) {
        if (!file) throw std::invalid_argument("WAV fechado");
        if (size) wave_io(std::fwrite(data, 1, size, file.get()) == size);
        frames += size / frame_size;
        if (now - last_patch >= 5.0) {
            patch();
            last_patch = now;
        }
    }
    void silence(uint64_t count, double now) {
        // Bound memory even when the system has been asleep for hours.
        unsigned char zeros[8192]{};
        if (frame_size > sizeof zeros) throw std::invalid_argument("canais demais");
        while (count) {
            auto n = std::min<uint64_t>(count, sizeof zeros / frame_size);
            write(zeros, n * frame_size, now);
            count -= n;
        }
    }
    void close() {
        if (!file) return;
        patch();
        wave_io(std::fclose(file.release()) == 0);
    }
};

struct WaveInfo {
    uint64_t frames = 0;
    unsigned rate = 0, channels = 0;
    bool stale = false;
    double duration = 0;
};

inline WaveInfo inspect_wave(const std::string& path, bool fix) {
    auto file = open_wave(path, fix ? "r+b" : "rb");
    auto fp = file.get();
    std::string h(44, '\0');
    if (std::fread(h.data(), 1, 44, fp) != 44 || h.compare(0,4,"RIFF") ||
        h.compare(8,8,"WAVEfmt ") || get(h,16) != 16 || get(h,20,2) != 1 ||
        get(h,34,2) != 16 || h.compare(36,4,"data")) return {};
    unsigned channels = get(h,22,2), rate = get(h,24);
    if (!channels || !rate || get(h,32,2) != channels*2) return {};
    wave_io(std::fseek(fp, 0, SEEK_END) == 0);
#ifdef _MSC_VER
    auto end = _ftelli64(fp);
#else
    auto end = std::ftell(fp);
#endif
    wave_io(end >= 44);
    auto bytes = uint64_t(end-44);
    bool stale = get(h,40) != bytes || get(h,4) != bytes+36;
    if (stale && fix) {
        patch_sizes(h, bytes);
        update_wave(fp,h);
    }
    return {bytes/(channels*2), rate, channels, stale, bytes/(2.0*channels*rate)};
}
}
