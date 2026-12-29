#pragma once

#include "stream.hpp"
#include <cmath>
#include <cstring>
#include <future>

#ifdef _WIN32
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <wrl/client.h>
#endif

namespace scriba::capture {
struct Endpoint {
    std::string id, name;
    bool preferred;
};
struct Format {
    unsigned rate, channels;
};

// Convert the Windows shared-mode mix to the little-endian PCM16 expected by
// the WAV writer. Both PCM24 packed and left-aligned PCM24 in PCM32 are valid.
inline void convert(std::vector<unsigned char>& output, const unsigned char* data,
                    size_t bytes, unsigned bits, bool floating, bool silent) {
    const unsigned width = bits / 8;
    if ((bits != 16 && bits != 24 && bits != 32) || (floating && bits != 32) || bytes % width)
        throw std::invalid_argument("formato de áudio WASAPI incompatível");
    output.resize(bytes / width * 2);
    if (silent) {
        std::fill(output.begin(),output.end(),0);
        return;
    }
    if (bytes && !data) throw std::invalid_argument("pacote WASAPI inválido");
    for (size_t i = 0, j = 0; i < bytes; i += width, j += 2) {
        if (floating) {
            float sample;
            std::memcpy(&sample,data+i,sizeof(sample));
            if (!std::isfinite(sample)) sample = 0;
            auto value = static_cast<int>(std::clamp(sample*32768.f,-32768.f,32767.f));
            output[j] = static_cast<unsigned char>(value);
            output[j+1] = static_cast<unsigned char>(static_cast<uint16_t>(value) >> 8);
        } else {
            output[j] = data[i+width-2];
            output[j+1] = data[i+width-1];
        }
    }
}

inline std::string packet(const std::string& bytes, unsigned bits, bool floating, bool silent) {
    std::vector<unsigned char> output;
    convert(output,reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size(),bits,floating,silent);
    return std::string(output.begin(),output.end());
}

#ifdef _WIN32
using Microsoft::WRL::ComPtr;

inline void check(HRESULT result, const char* step) {
    if (FAILED(result)) {
        char code[16];
        std::snprintf(code,sizeof code,"0x%08lX",static_cast<unsigned long>(result));
        throw std::runtime_error(std::string("WASAPI ") + step + " (" + code + ")");
    }
}

// Scope all COM interfaces to the MTA thread that creates and uses them.
// Neither endpoint enumeration nor the capture worker changes the Qt apartment.
struct Apartment {
    Apartment() { check(CoInitializeEx(nullptr,COINIT_MULTITHREADED),"CoInitializeEx"); }
    ~Apartment() { CoUninitialize(); }
};

using TaskString = std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)>;
inline std::string utf8(const wchar_t* s) {
    int n = WideCharToMultiByte(CP_UTF8,0,s,-1,nullptr,0,nullptr,nullptr);
    if (!n) throw std::runtime_error("nome de dispositivo inválido");
    std::string out(n,'\0');
    WideCharToMultiByte(CP_UTF8,0,s,-1,out.data(),n,nullptr,nullptr);
    out.pop_back();
    return out;
}
inline ComPtr<IMMDeviceEnumerator> enumerator() {
    ComPtr<IMMDeviceEnumerator> devices;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(&devices)),"MMDeviceEnumerator");
    return devices;
}
inline std::string device_id(IMMDevice* device) {
    LPWSTR p = nullptr;
    check(device->GetId(&p),"GetId");
    TaskString value(p,&CoTaskMemFree);
    return utf8(value.get());
}

inline std::vector<Endpoint> endpoints(bool loopback) {
    return std::async(std::launch::async,[loopback] {
        Apartment apartment;
        auto devices = enumerator();
        auto direction = loopback ? eRender : eCapture;
        ComPtr<IMMDevice> current;
        std::string preferred;
        if (SUCCEEDED(devices->GetDefaultAudioEndpoint(direction,eConsole,&current)))
            preferred = device_id(current.Get());
        ComPtr<IMMDeviceCollection> collection;
        check(devices->EnumAudioEndpoints(direction,DEVICE_STATE_ACTIVE,&collection),"EnumAudioEndpoints");
        UINT count = 0;
        check(collection->GetCount(&count),"GetCount");
        std::vector<Endpoint> out;
        // PKEY_Device_FriendlyName from functiondiscoverykeys_devpkey.h.
        constexpr PROPERTYKEY friendly = {{0xa45c254e,0xdf1c,0x4efd,
            {0x80,0x20,0x67,0xd1,0x46,0xa8,0x50,0xe0}},14};
        for (UINT i=0; i<count; ++i) {
            ComPtr<IMMDevice> device;
            ComPtr<IPropertyStore> props;
            if (FAILED(collection->Item(i,&device)) ||
                FAILED(device->OpenPropertyStore(STGM_READ,&props))) continue;
            struct Value {
                PROPVARIANT data{};
                ~Value() { PropVariantClear(&data); }
            } value;
            if (FAILED(props->GetValue(friendly,&value.data)) ||
                value.data.vt!=VT_LPWSTR || !value.data.pwszVal) continue;
            std::string id = device_id(device.Get());
            auto name = utf8(value.data.pwszVal);
            if (loopback) name += " [Loopback]";
            out.push_back({id,name,id==preferred});
        }
        return out;
    }).get();
}

struct Client {
    ComPtr<IAudioClient> audio;
    std::unique_ptr<WAVEFORMATEX,decltype(&CoTaskMemFree)> mix{nullptr,&CoTaskMemFree};
    bool floating = false;
    explicit Client(const std::string& id) {
        auto devices = enumerator();
        auto n = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,id.c_str(),-1,nullptr,0);
        if (!n) throw std::invalid_argument("id WASAPI inválido");
        std::wstring wide(n,L'\0');
        MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,id.c_str(),-1,wide.data(),n);
        ComPtr<IMMDevice> endpoint;
        check(devices->GetDevice(wide.c_str(),&endpoint),"GetDevice");
        check(endpoint->Activate(__uuidof(IAudioClient),CLSCTX_INPROC_SERVER,nullptr,
              reinterpret_cast<void**>(audio.GetAddressOf())),"Activate");
        WAVEFORMATEX* raw = nullptr;
        check(audio->GetMixFormat(&raw),"GetMixFormat");
        mix.reset(raw);
        DWORD tag = mix->wFormatTag;
        if (tag == WAVE_FORMAT_EXTENSIBLE) {
            if (mix->cbSize < sizeof(WAVEFORMATEXTENSIBLE)-sizeof(WAVEFORMATEX))
                throw std::runtime_error("WAVEFORMATEXTENSIBLE inválido");
            const auto& subtype = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(raw)->SubFormat;
            GUID standard = {subtype.Data1,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71}};
            if (!IsEqualGUID(subtype,standard)) throw std::runtime_error("subtipo WASAPI incompatível");
            tag = subtype.Data1;
        }
        floating = tag == WAVE_FORMAT_IEEE_FLOAT;
        auto bits = mix->wBitsPerSample;
        // Let the compatibility backend negotiate non-standard/surround layouts.
        if ((!floating && tag != WAVE_FORMAT_PCM) || (floating && bits != 32) ||
            (bits != 16 && bits != 24 && bits != 32) || mix->nChannels < 1 ||
            mix->nChannels > 2 || !mix->nSamplesPerSec || mix->nBlockAlign!=mix->nChannels*bits/8)
            throw std::runtime_error("mix WASAPI incompatível com o WAV mono/estéreo");
    }
};

inline Format format(const std::string& id) {
    return std::async(std::launch::async,[id] {
        Apartment apartment;
        Client client(id);
        return Format{client.mix->nSamplesPerSec,client.mix->nChannels};
    }).get();
}

class Input {
    using Clock = std::chrono::steady_clock;
    struct Event {
        HANDLE handle = CreateEventW(nullptr,FALSE,FALSE,nullptr);
        Event() { if (!handle) throw std::runtime_error("WASAPI CreateEvent"); }
        ~Event() { CloseHandle(handle); }
    };
    Event stop;
    std::mutex finish;
    std::atomic<bool> running{false};
    std::atomic<double> peak{0};
    std::atomic<long long> last{0};
    std::thread worker;
    static long long now() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            Clock::now().time_since_epoch()).count();
    }
    void capture(const std::string& id, bool loopback, Format expected, CaptureWriter* writer,
                 std::promise<void>& started) {
        Apartment apartment;
        Event data;
        Client client(id);
        const auto& fmt = *client.mix;
        if (expected.rate != fmt.nSamplesPerSec || expected.channels != fmt.nChannels)
            throw std::runtime_error("formato WASAPI mudou durante abertura");
        auto audio = client.audio.Get();
        DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
        if (loopback) flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
        check(audio->Initialize(AUDCLNT_SHAREMODE_SHARED,flags,1000000,0,client.mix.get(),nullptr),
              "Initialize");
        check(audio->SetEventHandle(data.handle),"SetEventHandle");
        ComPtr<IAudioCaptureClient> input;
        check(audio->GetService(IID_PPV_ARGS(&input)),"GetService");
        std::vector<unsigned char> pcm;
        HANDLE events[] = {stop.handle,data.handle};
        check(audio->Start(),"Start");
        last = now();
        running = true;
        started.set_value();
        bool done = false;
        while (!done) {
            DWORD wait = WaitForMultipleObjects(2,events,FALSE,100);
            if (wait == WAIT_FAILED) throw std::runtime_error("WASAPI WaitForMultipleObjects");
            done = wait == WAIT_OBJECT_0;
            if (done) audio->Stop();
            for (;;) {
                UINT32 frames = 0;
                check(input->GetNextPacketSize(&frames),"GetNextPacketSize");
                if (!frames) break;
                BYTE* buffer = nullptr;
                DWORD status = 0;
                HRESULT hr = input->GetBuffer(&buffer,&frames,&status,nullptr,nullptr);
                if (hr == AUDCLNT_S_BUFFER_EMPTY) break;
                check(hr,"GetBuffer");
                try {
                    convert(pcm,buffer,size_t(frames)*fmt.nBlockAlign,fmt.wBitsPerSample,
                            client.floating,(status&AUDCLNT_BUFFERFLAGS_SILENT)!=0);
                } catch (...) {
                    input->ReleaseBuffer(frames);
                    throw;
                }
                check(input->ReleaseBuffer(frames),"ReleaseBuffer");
                last = now();
                if (writer) writer->push(pcm.data(),pcm.size());
                else peak = pcm_peak(pcm.data(),pcm.size());
            }
        }
    }
public:
    Input(const std::string& id, bool loopback, unsigned rate, unsigned channels, CaptureWriter* writer) {
        std::promise<void> started;
        auto ready = started.get_future();
        worker = std::thread([this,id,loopback,rate,channels,writer,p=std::move(started)]() mutable {
            try { capture(id,loopback,{rate,channels},writer,p); }
            catch (...) { if (!running) p.set_exception(std::current_exception()); }
            running = false;
        });
        try { ready.get(); }
        catch (...) { worker.join(); throw; }
    }
    ~Input() { close(); }
    bool active() const { return running.load(); }
    double level() const { return peak.load(); }
    double idle() const { return (now()-last.load())/1000.0; }
    void close() {
        std::lock_guard<std::mutex> lock(finish);
        if (worker.joinable()) {
            SetEvent(stop.handle);
            worker.join();
        }
    }
};
#else
inline std::vector<Endpoint> endpoints(bool) { throw std::runtime_error("WASAPI requer Windows"); }
inline Format format(const std::string&) { throw std::runtime_error("WASAPI requer Windows"); }
class Input {
public:
    Input(const std::string&,bool,unsigned,unsigned,CaptureWriter*) {
        throw std::runtime_error("WASAPI requer Windows");
    }
    bool active() const { return false; }
    double idle() const { return 0; }
    double level() const { return 0; }
    void close() {}
};
#endif
}
