#pragma once

#include "wave_io.hpp"
#include <dr_flac.h>
#include <opusfile.h>
#include <climits>
#include <cstring>
#include <vector>

namespace scriba::archive {

// File callbacks share the UTF-8-aware WAV opener. Both decoders operate
// on the original file and never write a second recording to disk.
class Reader {
    File input;
    std::unique_ptr<drflac, decltype(&drflac_close)> flac{nullptr, &drflac_close};
    std::unique_ptr<OggOpusFile, decltype(&op_free)> opus{nullptr, &op_free};
    std::vector<int16_t> scratch;

    static int seek(void* data, opus_int64 offset, int origin) {
#ifdef _WIN32
        return _fseeki64(static_cast<FILE*>(data), offset, origin);
#else
        return fseeko(static_cast<FILE*>(data), offset, origin);
#endif
    }
    static opus_int64 tell(void* data) {
#ifdef _WIN32
        return _ftelli64(static_cast<FILE*>(data));
#else
        return ftello(static_cast<FILE*>(data));
#endif
    }
    void openFlac() {
        auto read = [](void* data, void* dest, size_t bytes) -> size_t {
            return std::fread(dest, 1, bytes, static_cast<FILE*>(data));
        };
        auto reposition = [](void* data, int offset, drflac_seek_origin from) -> drflac_bool32 {
            const int origin = from == DRFLAC_SEEK_CUR ? SEEK_CUR :
                               from == DRFLAC_SEEK_END ? SEEK_END : SEEK_SET;
            return Reader::seek(data, offset, origin) == 0;
        };
        auto position = [](void* data, drflac_int64* result) -> drflac_bool32 {
            *result = Reader::tell(data);
            return *result >= 0;
        };
        flac.reset(drflac_open(read, reposition, position, input.get(), nullptr));
        if (!flac) throw std::runtime_error("Arquivo FLAC inválido.");
        format.rate = flac->sampleRate;
        format.channels = flac->channels;
        format.frames = flac->totalPCMFrameCount;
    }
    void openOpus() {
        static const OpusFileCallbacks callbacks{
            [](void* data, unsigned char* dest, int bytes) -> int {
                auto file = static_cast<FILE*>(data);
                auto count = std::fread(dest, 1, size_t(bytes), file);
                return count || !std::ferror(file) ? int(count) : -1;
            },
            &seek, &tell, nullptr
        };
        int error = 0;
        opus.reset(op_open_callbacks(input.get(), &callbacks, nullptr, 0, &error));
        if (!opus) throw std::runtime_error("Arquivo Ogg Opus inválido (" + std::to_string(error) + ").");
        if (op_link_count(opus.get()) != 1)
            throw std::runtime_error("O arquivo Opus contém múltiplas faixas encadeadas.");
        const auto frames = op_pcm_total(opus.get(), -1);
        if (frames <= 0) throw std::runtime_error("Duração Opus inválida.");
        // Opus always decodes at 48 kHz. libopusfile handles pre-skip,
        // last-page trimming and the OpusHead gain before resampling.
        format.rate = 48000;
        format.frames = uint64_t(frames);
        format.channels = unsigned(op_channel_count(opus.get(), 0));
    }

public:
    WaveInfo format;
    explicit Reader(const std::string& path, bool isFlac) : input(open_wave(path, "rb")) {
        if (isFlac) openFlac();
        else openOpus();
        if (format.rate < 8000 || format.rate > 384000 || !format.channels ||
            format.channels > 8 || !format.frames)
            throw std::runtime_error("Formato ou duração de áudio inválidos.");
        format.duration = double(format.frames) / format.rate;
    }

    // The caller requests at most one second of interleaved PCM16.
    int64_t read(char* destination, int64_t bytes) {
        const int stride = int(format.channels * 2);
        if (bytes < 0 || bytes > int64_t(format.rate) * stride || bytes % stride != 0)
            throw std::invalid_argument("Bloco de áudio inválido.");
        const auto frames = int(bytes / stride);
        scratch.resize(size_t(bytes / 2));
        if (flac) {
            const auto got = drflac_read_pcm_frames_s16(flac.get(), frames, scratch.data());
            if (got != uint64_t(frames)) throw std::runtime_error("Áudio FLAC truncado.");
        } else {
            for (int done = 0; done < frames;) {
                const int got = op_read(opus.get(), scratch.data() + done * format.channels,
                                        int((frames - done) * format.channels), nullptr);
                if (got <= 0) throw std::runtime_error("Áudio Opus truncado ou corrompido.");
                done += got;
            }
        }
        // Windows and macOS targets use little-endian PCM.
        if (bytes) std::memcpy(destination, scratch.data(), size_t(bytes));
        return bytes;
    }
};

} // namespace scriba::archive
