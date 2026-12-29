#include "speech_archive.hpp"
#include "speech_archive_write.hpp"
#include <opus.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

// Standalone codec check. No network, devices, Qt runtime or media fixtures.
namespace {
using Bytes = std::vector<unsigned char>;
void check(bool ok) { if (!ok) throw std::runtime_error("archive codec check failed"); }

unsigned crc(const Bytes& bytes, int bits, unsigned polynomial) {
    unsigned value = 0, high = 1u << (bits - 1);
    for (auto byte : bytes) {
        value ^= unsigned(byte) << (bits - 8);
        for (int bit = 0; bit < 8; ++bit)
            value = (value << 1) ^ ((value & high) ? polynomial : 0);
    }
    return value & ((high << 1) - 1);
}

void flacFixture(const std::string& path) {
    // Single 1024-frame verbatim subframe, mono PCM16 at 16 kHz.
    Bytes stream{'f','L','a','C', 128,0,0,34, 4,0,4,0, 0,0,0,0,0,0};
    uint64_t info = (uint64_t(16000) << 44) | (uint64_t(15) << 36) | 1024;
    for (int i = 7; i >= 0; --i) stream.push_back((info >> (8 * i)) & 255);
    stream.resize(42, 0);
    Bytes frame{0xff, 0xf8, 0xa0, 0x08, 0};
    frame.push_back(static_cast<unsigned char>(crc(frame, 8, 7)));
    frame.push_back(2);
    for (int i = 0; i < 1024; ++i) {
        const auto sample = uint16_t(i * 19 - 10000);
        frame.push_back(sample >> 8);
        frame.push_back(sample & 255);
    }
    const auto checksum = crc(frame, 16, 0x8005);
    frame.push_back(checksum >> 8);
    frame.push_back(checksum & 255);
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<char*>(stream.data()), stream.size());
    file.write(reinterpret_cast<char*>(frame.data()), frame.size());
    check(file.good());
}

void opusFixture(const std::string& path) {
    std::ofstream file(path, std::ios::binary);
    int error = 0;
    std::unique_ptr<OpusEncoder, decltype(&opus_encoder_destroy)> encoder(
        opus_encoder_create(48000, 1, OPUS_APPLICATION_AUDIO, &error), &opus_encoder_destroy);
    check(error == OPUS_OK && encoder);
    ogg_stream_state state{};
    check(ogg_stream_init(&state, 7) == 0);
    auto packet = [&](Bytes data, int number, int frames, bool last) {
        ogg_packet block{data.data(), long(data.size()), number == 0, last, frames, number};
        check(ogg_stream_packetin(&state, &block) == 0);
        ogg_page page{};
        while (ogg_stream_flush(&state, &page)) {
            file.write(reinterpret_cast<char*>(page.header), page.header_len);
            file.write(reinterpret_cast<char*>(page.body), page.body_len);
        }
    };
    packet({'O','p','u','s','H','e','a','d',1,1,0,0,128,187,0,0,0,0,0}, 0, 0, false);
    packet({'O','p','u','s','T','a','g','s',0,0,0,0,0,0,0,0}, 1, 0, false);
    for (int i = 0; i < 100; ++i) {
        std::array<int16_t,960> pcm;
        for (int j = 0; j < 960; ++j) pcm[j] = int16_t(12000 * std::sin(0.125 * (i * 960 + j)));
        Bytes encoded(4000);
        const auto n = opus_encode(encoder.get(), pcm.data(), 960, encoded.data(), int(encoded.size()));
        check(n > 0);
        encoded.resize(n);
        packet(std::move(encoded), i + 2, (i + 1) * 960, i == 99);
    }
    check(ogg_stream_clear(&state) == 0 && file.good());
}

Bytes content(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    check(input.good());
    return Bytes(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

void roundTrip(const std::filesystem::path& root, bool flac, unsigned rate) {
    constexpr unsigned channels = 2;
    const auto wav = (root / "source.wav").string();
    const auto encoded = (root / (flac ? "archive.flac" : "archive.opus")).string();
    const auto first = (root / "first").string(), second = (root / "second").string();
    // Deliberately not aligned with Opus packet boundaries.
    const unsigned frames = 2 * rate + 73;
    std::vector<int16_t> pcm(frames * channels);
    for (unsigned i = 0; i < frames; ++i)
        pcm[i * 2] = pcm[i * 2 + 1] = int16_t(14000 * std::sin(2. * 3.14159265359 * 600 * i / rate));
    scriba::WaveWriter source(wav, rate, channels, 0.);
    source.write(reinterpret_cast<const unsigned char*>(pcm.data()), pcm.size() * 2, 0.);
    source.close();
    const auto original = content(wav);
    const auto count = scriba::archive::encodeRecording(wav, encoded, flac);
    check(count == frames * 16000 / rate && content(wav) == original);
    const auto archive = content(encoded);
    check(!archive.empty() && archive.size() < original.size());
    const auto info = scriba::archive::splitRecording(encoded, first, second, flac, 1.005);
    const auto clock = flac ? 16000u : 48000u;
    check(info.source.channels == 1 && info.source.rate == clock &&
          info.source.frames == count * (clock / 16000) && info.pivot == clock + clock / 200);
    check(content(encoded) == archive);
    {
        scriba::archive::Reader a(first, flac), b(second, flac);
        check(a.format.frames == info.pivot && b.format.frames == info.source.frames - info.pivot);
        std::array<int16_t, 2400> samples;
        a.read(reinterpret_cast<char*>(samples.data()), sizeof(samples));
        check(*std::max_element(samples.begin(), samples.end()) > 9000);
        if (flac && rate == 16000) for (unsigned i = 0; i < samples.size(); ++i)
            check(samples[i] == pcm[i * 2]);
        b.read(reinterpret_cast<char*>(samples.data()), sizeof(samples));
        check(*std::max_element(samples.begin(), samples.end()) > 9000);
        if (flac && rate == 16000) for (unsigned i = 0; i < samples.size(); ++i)
            check(samples[i] == pcm[(i + info.pivot) * 2]);
    }
    std::filesystem::remove(first);
    std::filesystem::remove(second);
    const auto late = scriba::archive::splitRecording(encoded, first, second, flac, -1.);
    check(!late.pivot && !std::filesystem::exists(first) && content(second) == archive);
    std::filesystem::remove(second);
    std::filesystem::remove(wav);
    std::filesystem::remove(encoded);
}
}

int main() {
    namespace fs = std::filesystem;
    auto tmp = fs::path("archive-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    try {
        check(fs::create_directory(tmp));
        for (auto rate : {16000u, 44100u, 48000u})
            for (auto flac : {false, true}) roundTrip(tmp, flac, rate);
        auto flac = (tmp / "mic.flac").string(), opus = (tmp / "loopback.opus").string();
        flacFixture(flac);
        opusFixture(opus);
        {
            scriba::archive::Reader reader(flac, true);
            check(reader.format.frames == 1024 && reader.format.rate == 16000 && reader.format.channels == 1);
            std::array<int16_t, 512> samples;
            for (int i = 0; i < 2; ++i) {
                reader.read(reinterpret_cast<char*>(samples.data()), sizeof(samples));
                for (int j = 0; j < 512; ++j) check(samples[j] == (i * 512 + j) * 19 - 10000);
            }
        }
        {
            scriba::archive::Reader reader(opus, false);
            check(reader.format.frames == 96000 && reader.format.rate == 48000 && reader.format.channels == 1);
            std::vector<int16_t> samples(48000);
            for (int i = 0; i < 2; ++i) {
                reader.read(reinterpret_cast<char*>(samples.data()), 96000);
                check(*std::max_element(samples.begin(), samples.end()) > 8000);
            }
        }
        fs::remove(flac);
        fs::remove(opus);
        fs::remove(tmp);
        std::cout << "FLAC/Opus archives verified: encode stereo at 16/44.1/48 kHz, "
                     "split, delayed tracks, original files and fixture decoding\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
