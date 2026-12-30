#include "speech_archive_write.hpp"
#include "speech_archive.hpp"

#include <FLAC/stream_encoder.h>
#include <opus.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

namespace scriba::archive {
namespace {
void ensure(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

class FlacWriter {
    std::unique_ptr<FLAC__StreamEncoder, decltype(&FLAC__stream_encoder_delete)>
        encoder{FLAC__stream_encoder_new(), &FLAC__stream_encoder_delete};
    unsigned channels;
    std::vector<FLAC__int32> buffer;
public:
    FlacWriter(const std::string& path, unsigned rate, unsigned channels, uint64_t frames)
        : channels(channels) {
        auto e = encoder.get();
        ensure(e && FLAC__stream_encoder_set_compression_level(e, 5) &&
               FLAC__stream_encoder_set_verify(e, true) &&
               FLAC__stream_encoder_set_channels(e, channels) &&
               FLAC__stream_encoder_set_sample_rate(e, rate) &&
               FLAC__stream_encoder_set_bits_per_sample(e, 16) &&
               FLAC__stream_encoder_set_total_samples_estimate(e, frames),
               "Configuração FLAC inválida.");
        // libFLAC owns and closes this FILE*, including on early destruction.
        auto out = open_wave(path, "wb");
        ensure(FLAC__stream_encoder_init_FILE(e, out.release(), nullptr, nullptr) ==
               FLAC__STREAM_ENCODER_INIT_STATUS_OK, "Erro ao iniciar arquivo FLAC.");
    }
    void write(const int16_t* pcm, unsigned frames) {
        buffer.assign(pcm, pcm + frames * channels);
        ensure(FLAC__stream_encoder_process_interleaved(encoder.get(), buffer.data(), frames),
               "Erro ao compactar FLAC.");
    }
    void finish() {
        ensure(FLAC__stream_encoder_finish(encoder.get()), "Erro ao finalizar FLAC.");
    }
};

using Bytes = std::vector<unsigned char>;

class OggWriter {
    File output;
    ogg_stream_state stream{};
    ogg_int64_t sequence = 0;

public:
    explicit OggWriter(const std::string& path) : output(open_wave(path, "wb")) {
        static std::atomic<int> serial{1};
        ensure(!ogg_stream_init(&stream, serial.fetch_add(1)), "Falha ao inicializar Ogg.");
    }
    ~OggWriter() { ogg_stream_clear(&stream); }
    void packet(unsigned char* data, long size, int64_t end, bool last = false) {
        ogg_packet packet{data, size, sequence == 0, last, end, sequence};
        ensure(!ogg_stream_packetin(&stream, &packet), "Pacote Ogg inválido.");
        // Separate the two headers from audio. Bound page latency to one second.
        const bool flush = sequence < 2 || last || (sequence - 1) % 50 == 0;
        ++sequence;
        ogg_page page{};
        while (flush ? ogg_stream_flush(&stream, &page) : ogg_stream_pageout(&stream, &page)) {
            for (auto pair : {std::pair{page.header, page.header_len}, std::pair{page.body, page.body_len}})
                wave_io(std::fwrite(pair.first, 1, size_t(pair.second), output.get()) == size_t(pair.second));
        }
        if (last) wave_io(std::fclose(output.release()) == 0);
    }
    void head(Bytes bytes, uint64_t skip) {
        ensure(bytes.size() >= 19 && skip <= 65535, "Cabeçalho Opus inválido.");
        bytes[10] = static_cast<unsigned char>(skip);
        bytes[11] = static_cast<unsigned char>(skip >> 8);
        packet(bytes.data(), long(bytes.size()), 0);
    }
};

class OpusWriter {
    OggWriter writer;
    std::unique_ptr<OpusEncoder, decltype(&opus_encoder_destroy)> encoder{nullptr, &opus_encoder_destroy};
    static constexpr unsigned block = 320; // 20 ms at 16 kHz
    std::array<int16_t, block> samples{};
    unsigned used = 0;
    uint64_t duration, sent = 0;

    void encode() {
        std::array<unsigned char, 4000> buffer;
        auto size = opus_encode(encoder.get(), samples.data(), block, buffer.data(), int(buffer.size()));
        ensure(size > 0, "Falha ao compactar Opus.");
        sent += block * 3; // Ogg granules always count 48 kHz PCM, even for 16 kHz input.
        writer.packet(buffer.data(), size, int64_t(std::min(sent, duration)), sent >= duration);
        used = 0;
    }
public:
    OpusWriter(const std::string& path, uint64_t count) : writer(path) {
        int code = 0;
        encoder.reset(opus_encoder_create(16000, 1, OPUS_APPLICATION_VOIP, &code));
        opus_int32 lookahead = 0;
        ensure(code == OPUS_OK && encoder &&
               opus_encoder_ctl(encoder.get(), OPUS_SET_BITRATE(24000)) == OPUS_OK &&
               opus_encoder_ctl(encoder.get(), OPUS_GET_LOOKAHEAD(&lookahead)) == OPUS_OK &&
               lookahead >= 0, "Erro ao iniciar o codificador Opus.");
        const auto skip = uint64_t(lookahead) * 3;
        duration = skip + count * 3;
        writer.head({'O','p','u','s','H','e','a','d',1,1,0,0,128,62,0,0,0,0,0}, skip);
        Bytes tags{'O','p','u','s','T','a','g','s',9,0,0,0,'S','c','r','i','b','a','D','e','v',0,0,0,0};
        writer.packet(tags.data(), long(tags.size()), 0);
    }
    void write(const int16_t* pcm, unsigned frames) {
        while (frames) {
            const auto part = std::min(frames, block - used);
            std::copy_n(pcm, part, samples.data() + used);
            used += part;
            pcm += part;
            frames -= part;
            if (used == block) encode();
        }
    }
    void finish() {
        while (sent < duration) {
            std::fill(samples.begin() + used, samples.end(), 0);
            encode();
        }
    }
};

// The same area-weighted conversion used by recognition, with a continuous
// fractional clock through the entire stream, including 44.1 kHz sources.
template<class Output>
void convert(FILE* input, const WaveInfo& source, Output& output) {
    std::vector<int16_t> pcm(source.rate * source.channels);
    std::array<int16_t, 16000> mono;
    uint64_t pending = source.rate;
    int64_t sum = 0;
    for (auto remaining = source.frames; remaining;) {
        auto frames = unsigned(std::min<uint64_t>(remaining, source.rate));
        wave_io(std::fread(pcm.data(), 2 * source.channels, frames, input) == frames);
        unsigned written = 0;
        auto ptr = pcm.data();
        for (unsigned i = 0; i < frames; ++i) {
            int value = 0;
            for (unsigned c = 0; c < source.channels; ++c) value += *ptr++;
            for (uint64_t ticks = 16000; ticks;) {
                const auto take = std::min(pending, ticks);
                sum += int64_t(value) * int64_t(take);
                pending -= take;
                ticks -= take;
                if (!pending) {
                    mono[written++] = int16_t(sum / int64_t(source.rate * source.channels));
                    pending = source.rate;
                    sum = 0;
                }
            }
        }
        if (written) output.write(mono.data(), written);
        remaining -= frames;
    }
    output.finish();
}

struct OggInput {
    ogg_sync_state sync{};
    ogg_stream_state stream{};
    OggInput() { ensure(!ogg_sync_init(&sync), "Erro ao ler Ogg."); }
    ~OggInput() {
        if (stream.body_data) ogg_stream_clear(&stream);
        ogg_sync_clear(&sync);
    }
};

// Re-page the original Opus packets without another lossy encode. The second
// file retains up to 80 ms of decoder pre-roll, skipped via OpusHead.
void splitOpus(const std::string& path, const std::string& first, const std::string& second,
               uint64_t pivot, uint64_t total) {
    auto file = open_wave(path, "rb");
    OggInput input;
    OggWriter a(first), b(second);
    Bytes head, tags;
    uint64_t position = 0, start = 0;
    bool started = false, done = false;
    int serial = 0;
    while (!done) {
        ogg_page page{};
        const auto result = ogg_sync_pageout(&input.sync, &page);
        ensure(result >= 0, "Página Ogg inválida.");
        if (!result) {
            auto bytes = ogg_sync_buffer(&input.sync, 8192);
            ensure(bytes != nullptr, "Memória insuficiente para ler Ogg.");
            const auto n = std::fread(bytes, 1, 8192, file.get());
            ensure(n && !ogg_sync_wrote(&input.sync, long(n)), "Arquivo Opus truncado.");
            continue;
        }
        if (!input.stream.body_data) {
            serial = ogg_page_serialno(&page);
            ensure(!ogg_stream_init(&input.stream, serial), "Falha ao ler o fluxo Opus.");
        }
        ensure(ogg_page_serialno(&page) == serial && !ogg_stream_pagein(&input.stream, &page),
               "Fluxo Opus inválido.");
        for (;;) {
            ogg_packet packet{};
            const auto status = ogg_stream_packetout(&input.stream, &packet);
            if (!status) break;
            ensure(status > 0 && packet.bytes > 0, "Pacote Opus ausente.");
            auto data = packet.packet;
            if (head.empty()) {
                ensure(packet.bytes >= 19 && !std::memcmp(data, "OpusHead", 8) &&
                       data[18] == 0 && data[9] <= 2, "O corte Opus requer mono ou estéreo.");
                const unsigned skip = data[10] + 256 * data[11];
                pivot += skip;
                total += skip;
                head.assign(data, data + packet.bytes);
                a.head(head, skip);
            } else if (tags.empty()) {
                ensure(packet.bytes >= 16 && !std::memcmp(data, "OpusTags", 8), "Metadados Opus inválidos.");
                tags.assign(data, data + packet.bytes);
                a.packet(data, packet.bytes, 0);
            } else {
                const int frames = opus_packet_get_nb_samples(data, packet.bytes, 48000);
                ensure(frames > 0 && position < total, "Duração Opus inválida.");
                const auto end = position + unsigned(frames);
                if (position < pivot) a.packet(data, packet.bytes, std::min(end, pivot), end >= pivot);
                if (!started && end + 3840 > pivot) {
                    started = true;
                    start = position;
                    b.head(head, pivot - start);
                    b.packet(tags.data(), long(tags.size()), 0);
                }
                if (started) b.packet(data, packet.bytes, std::min(end, total) - start, end >= total);
                position = end;
                if (position >= total) { done = true; break; }
            }
        }
    }
}

void verify(const std::string& path, bool flac, unsigned rate, unsigned channels, uint64_t frames) {
    Reader reader(path, flac);
    ensure(reader.format.rate == rate && reader.format.channels == channels &&
           reader.format.frames == frames, "A duração ou o formato do arquivo mudou durante a conversão.");
    // Validate every page and the last frame before publication.
    std::vector<char> buffer(rate * channels * 2);
    while (frames) {
        const auto chunk = std::min<uint64_t>(frames, rate);
        reader.read(buffer.data(), int64_t(chunk * channels * 2));
        frames -= chunk;
    }
}
} // namespace

uint64_t encodeRecording(const std::string& input, const std::string& output, bool flac) {
    const auto source = inspect_wave(input, false);
    ensure(!source.stale && source.frames && source.channels <= 32 && source.rate >= 8000 &&
           source.rate <= 384000, "Gravação WAV inválida ou incompleta.");
    const auto count = source.frames * 16000 / source.rate;
    ensure(count > 0, "Gravação curta demais para arquivar.");
    auto file = open_wave(input, "rb");
    wave_io(!std::fseek(file.get(), 44, SEEK_SET));
    if (flac) {
        FlacWriter writer(output, 16000, 1, count);
        convert(file.get(), source, writer);
    } else {
        OpusWriter writer(output, count);
        convert(file.get(), source, writer);
    }
    verify(output, flac, flac ? 16000 : 48000, 1, flac ? count : 3 * count);
    return count;
}

Parts splitRecording(const std::string& input, const std::string& first, const std::string& second,
                     bool flac, double offset) {
    Reader reader(input, flac);
    const auto& info = reader.format;
    const auto pivot = uint64_t(std::llround(std::clamp(offset, 0., info.duration) * info.rate));
    const auto rest = info.frames - pivot;
    if (pivot && rest) {
        if (flac) {
            std::vector<int16_t> pcm(info.rate * info.channels);
            for (const auto& part : {std::pair{&first, pivot}, std::pair{&second, rest}}) {
                FlacWriter writer(*part.first, info.rate, info.channels, part.second);
                for (auto left = part.second; left;) {
                    const auto frames = unsigned(std::min<uint64_t>(left, info.rate));
                    reader.read(reinterpret_cast<char*>(pcm.data()), frames * info.channels * 2);
                    writer.write(pcm.data(), frames);
                    left -= frames;
                }
                writer.finish();
            }
        } else splitOpus(input, first, second, pivot, info.frames);
        verify(first, flac, info.rate, info.channels, pivot);
        verify(second, flac, info.rate, info.channels, rest);
    } else {
        // A delayed stream might belong wholly to one side.
        auto in = open_wave(input, "rb");
        auto out = open_wave(pivot ? first : second, "wb");
        std::array<char, 65536> data;
        while (auto n = std::fread(data.data(), 1, data.size(), in.get()))
            wave_io(std::fwrite(data.data(), 1, n, out.get()) == n);
        wave_io(!std::ferror(in.get()) && std::fclose(out.release()) == 0);
    }
    return {info, pivot};
}
} // namespace scriba::archive
