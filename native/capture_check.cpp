// Offline test for both capture data paths. Never opens an audio endpoint.
#include "capture.hpp"
#include "mac_capture.hpp"
#include <iostream>
int main() {
    using namespace scriba;
    const float samples[]={-1.f,0.f,0.5f,1.f};
    auto raw=std::string(reinterpret_cast<const char*>(samples), sizeof(samples));
    auto pcm=capture::packet(raw,32,true,false);
    if (pcm!=std::string("\0\x80\0\0\0\x40\xff\x7f",8)) return 1;
    mac::Receiver meter(nullptr);
    meter.receive(reinterpret_cast<const unsigned char*>(pcm.data()),pcm.size());
    if (meter.level()<0.99 || meter.age()<0) return 1;
    if (!mac::compatible(48000,2,48000,2) || mac::compatible(48000,2,44100,2)) return 1;
    std::cout<<"Audio capture buffers OK\n";
}
