// Offline recovery tool. Never overwrite a non-canonical recording.
#include "wave_io.hpp"
#include <iostream>

int main(int argc, char** argv) {
    if (argc < 3 || (std::string(argv[1]) != "inspect" && std::string(argv[1]) != "repair")) {
        std::cerr << "scriba-wav inspect|repair mic.wav [loopback.wav ...]\n";
        return 2;
    }
    const bool fix = std::string(argv[1]) == "repair";
    int status = 0;
    for (int i=2; i<argc; ++i) {
        try {
            auto info = scriba::inspect_wave(argv[i],fix);
            if (!info.rate) throw std::invalid_argument("formato diferente de PCM16 ScribaDev");
            std::cout << argv[i] << "\t" << info.rate << " Hz\t" << info.channels
                      << " ch\t" << info.frames << " frames\t" << info.duration << " s\t"
                      << (info.stale ? (fix ? "repaired" : "stale") : "ok") << '\n';
        } catch (const std::exception& e) {
            std::cerr << argv[i] << ": " << e.what() << '\n';
            status = 1;
        }
    }
    return status;
}
