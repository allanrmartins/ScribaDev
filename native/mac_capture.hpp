#pragma once
#include "stream.hpp"
#include <utility>
#include <string>

#ifdef __APPLE__
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <dlfcn.h>
#endif

namespace scriba::mac {
struct InputProcess {
    int pid;
    std::string bundle;
    bool running;
};

inline bool compatible(int hz, int channels, int newHz, int newChannels) {
    return hz == newHz && channels == std::clamp(newChannels,1,2);
}

// CaptureWriter is owned by the Python stream, retained by the binding until
// the last callback has returned. Probe instances have no output file.
class Receiver {
    CaptureWriter* writer;
    std::atomic<double> peak{0};
    std::atomic<int64_t> last{0};
    static int64_t ticks() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }
public:
    explicit Receiver(CaptureWriter* out) : writer(out) { last.store(ticks()); }
    void receive(const unsigned char* data, size_t size) {
        if (!size) return;
        last.store(ticks(),std::memory_order_relaxed);
        if (writer) writer->push(data,size);
        else peak.store(pcm_peak(data,size),std::memory_order_relaxed);
    }
    double level() const { return peak.load(std::memory_order_relaxed); }
    double age() const { return double(ticks()-last.load(std::memory_order_relaxed))/1000.; }
};

#ifdef __APPLE__
inline void check(OSStatus status, const char* operation) {
    if (status != noErr)
        throw std::runtime_error(std::string(operation)+" (OSStatus="+std::to_string(status)+")");
}

template<class T> struct Owned {
    T value;
    explicit Owned(T v) : value(v) {
        if (!value) throw std::runtime_error("CoreFoundation allocation failed");
    }
    Owned(const Owned&)=delete;
    ~Owned() { CFRelease(value); }
};

inline CFStringRef stringRef(const std::string& text) {
    return CFStringCreateWithCString(nullptr,text.c_str(),kCFStringEncodingUTF8);
}

inline AudioObjectPropertyAddress property(UInt32 selector,
        UInt32 scope=kAudioObjectPropertyScopeGlobal) {
    return {selector,scope,0};
}
template<class T>
inline OSStatus read(AudioObjectID object, UInt32 selector,T& value) {
    auto addr=property(selector);
    UInt32 size=sizeof(value);
    return AudioObjectGetPropertyData(object,&addr,0,nullptr,&size,&value);
}

inline std::string stringProperty(AudioObjectID obj,UInt32 selector) {
    CFStringRef raw=nullptr;
    if (read(obj,selector,raw) || !raw) return {};
    Owned<CFStringRef> ref(raw);
    auto n=CFStringGetMaximumSizeForEncoding(CFStringGetLength(raw),kCFStringEncodingUTF8)+1;
    std::vector<char> bytes(n);
    return CFStringGetCString(raw,bytes.data(),n,kCFStringEncodingUTF8) ? bytes.data() : "";
}

inline std::vector<AudioObjectID> objects(UInt32 selector) {
    auto addr=property(selector);
    UInt32 size=0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject,&addr,0,nullptr,&size) ||
        !size || size%sizeof(AudioObjectID)) return {};
    std::vector<AudioObjectID> result(size/sizeof(AudioObjectID));
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject,&addr,0,nullptr,&size,result.data()))
        return {};
    result.resize(size/sizeof(AudioObjectID));
    return result;
}

inline std::vector<InputProcess> inputs() {
    std::vector<InputProcess> result;
    // The process object selectors are available at runtime beginning on macOS 14.
    for (auto id:objects('prs#')) {
        int32_t pid=0;
        UInt32 active=0;
        if (read(id,'ppid',pid)) continue;
        auto running=read(id,'piri',active)==noErr && active;
        result.push_back({pid,stringProperty(id,'pbid'),running});
    }
    return result;
}

inline unsigned defaultOutput() {
    AudioDeviceID device=0;
    check(read(kAudioObjectSystemObject,kAudioHardwarePropertyDefaultOutputDevice,device),
          "sem output default");
    return device;
}
inline std::string uid(unsigned device) {
    return stringProperty(device,kAudioDevicePropertyDeviceUID);
}

inline std::string findDevice(const std::string& request,bool output) {
    if (request.empty()) return {};
    Owned<CFStringRef> filter(stringRef(request));
    auto addr=property(kAudioDevicePropertyStreams,output ?
                       kAudioObjectPropertyScopeOutput : kAudioObjectPropertyScopeInput);
    std::string match;
    for (auto device:objects(kAudioHardwarePropertyDevices)) {
        UInt32 size=0;
        if (AudioObjectGetPropertyDataSize(device,&addr,0,nullptr,&size) || !size) continue;
        auto name=stringProperty(device,kAudioObjectPropertyName);
        if (output) {
            Owned<CFStringRef> text(stringRef(name));
            if (CFStringFind(text.value,filter.value,kCFCompareCaseInsensitive).location!=kCFNotFound)
                return uid(device);
        } else if (name==request) {
            // Duplicate microphones need PortAudio's original device index.
            if (!match.empty()) return {};
            match=uid(device);
        }
    }
    return match;
}

// CATapDescription is an Objective-C class. Keep that single class boundary
// here so the rest of the implementation builds as ordinary C++17.
template<class Result,class... Args>
inline Result send(id object,const char* name, Args... args) {
    using Message=Result(*)(id,SEL,Args...);
    return reinterpret_cast<Message>(objc_msgSend)(object,sel_registerName(name),args...);
}
struct Obj {
    id value;
    explicit Obj(id v):value(v) { if (!v) throw std::runtime_error("CoreAudio object unavailable"); }
    Obj(const Obj&)=delete;
    ~Obj(){ send<void>(value,"release"); }
};

class SystemTap {
    using Destroy=OSStatus(*)(AudioObjectID);
    Destroy destroy=nullptr;
public:
    AudioObjectID tap=0,aggregate=0;
    std::string clock;
    SystemTap()=default;
    SystemTap(const SystemTap&)=delete;
    ~SystemTap() { close(); }
    void close() noexcept {
        if (aggregate) AudioHardwareDestroyAggregateDevice(std::exchange(aggregate,0));
        if (tap && destroy) destroy(std::exchange(tap,0));
    }
    void open(const std::string& name,const std::string& identifier,const std::string& output) {
#if defined(kAudioAggregateDeviceTapListKey) && defined(kAudioAggregateDeviceTapAutoStartKey)
        using Create=OSStatus(*)(id,AudioObjectID*);
        auto create=reinterpret_cast<Create>(dlsym(RTLD_DEFAULT,"AudioHardwareCreateProcessTap"));
        destroy=reinterpret_cast<Destroy>(dlsym(RTLD_DEFAULT,"AudioHardwareDestroyProcessTap"));
        id cls=reinterpret_cast<id>(objc_getClass("CATapDescription"));
        if (!create || !destroy || !cls) throw std::runtime_error("process tap exige macOS 14.2");
        clock=output.empty()?uid(defaultOutput()):output;
        if (clock.empty()) throw std::runtime_error("sem UID do dispositivo de saída");
        Owned<CFStringRef> label(stringRef(name)),device(stringRef(clock)),key(stringRef(identifier));
        Obj pool(send<id>(send<id>(reinterpret_cast<id>(objc_getClass("NSAutoreleasePool")),
                                  "alloc"),"init"));
        Owned<CFArrayRef> exclusions(CFArrayCreate(nullptr,nullptr,0,&kCFTypeArrayCallBacks));
        Obj desc(send<id>(send<id>(cls,"alloc"),"initStereoGlobalTapButExcludeProcesses:",exclusions.value));
        send<void>(desc.value,"setName:",label.value);
        send<void>(desc.value,"setPrivate:",static_cast<BOOL>(1));
        AudioObjectID created=0;
        check(create(desc.value,&created),"AudioHardwareCreateProcessTap falhou");
        tap=created;
        auto tapID=stringProperty(tap,'tuid');
        if (tapID.empty()) throw std::runtime_error("kAudioTapPropertyUID falhou");
        Owned<CFStringRef> tapKey(stringRef(tapID));
        auto dictionary=[] {
            return CFDictionaryCreateMutable(nullptr,0,&kCFTypeDictionaryKeyCallBacks,
                                             &kCFTypeDictionaryValueCallBacks);
        };
        Owned<CFMutableDictionaryRef> composition(dictionary()),subDevice(dictionary()),subTap(dictionary());
        auto d=composition.value;
        CFDictionarySetValue(d,CFSTR(kAudioAggregateDeviceUIDKey),key.value);
        CFDictionarySetValue(d,CFSTR(kAudioAggregateDeviceNameKey),label.value);
        // HAL composition flags are CFNumber values, as in the original
        // NSDictionary. CFBoolean is not a CFNumber at the CoreFoundation layer.
        const int enabled=1;
        Owned<CFNumberRef> flag(CFNumberCreate(nullptr,kCFNumberIntType,&enabled));
        CFDictionarySetValue(d,CFSTR(kAudioAggregateDeviceIsPrivateKey),flag.value);
        CFDictionarySetValue(d,CFSTR(kAudioAggregateDeviceMainSubDeviceKey),device.value);
        CFDictionarySetValue(d,CFSTR(kAudioAggregateDeviceTapAutoStartKey),flag.value);
        CFDictionarySetValue(subDevice.value,CFSTR(kAudioSubDeviceUIDKey),device.value);
        CFDictionarySetValue(subTap.value,CFSTR(kAudioSubTapUIDKey),tapKey.value);
        CFDictionarySetValue(subTap.value,CFSTR(kAudioSubTapDriftCompensationKey),flag.value);
        const void* dev=subDevice.value;
        const void* source=subTap.value;
        Owned<CFArrayRef> devices(CFArrayCreate(nullptr,&dev,1,&kCFTypeArrayCallBacks));
        Owned<CFArrayRef> taps(CFArrayCreate(nullptr,&source,1,&kCFTypeArrayCallBacks));
        CFDictionarySetValue(d,CFSTR(kAudioAggregateDeviceSubDeviceListKey),devices.value);
        CFDictionarySetValue(d,CFSTR(kAudioAggregateDeviceTapListKey),taps.value);
        created=0;
        check(AudioHardwareCreateAggregateDevice(d,&created),"AudioHardwareCreateAggregateDevice falhou");
        aggregate=created;
#else
        throw std::runtime_error("process tap exige SDK macOS 14.2 ou mais recente");
#endif
    }
};

class Queue {
    AudioQueueRef queue=nullptr;
    Receiver receiver;
    std::atomic<bool> running{false};

    static void callback(void* ctx,AudioQueueRef q,AudioQueueBufferRef b,const AudioTimeStamp*,
                         UInt32,const AudioStreamPacketDescription*) noexcept {
        auto& self=*static_cast<Queue*>(ctx);
        if (!self.running.load()) return;
        try {
            self.receiver.receive(static_cast<const unsigned char*>(b->mAudioData),b->mAudioDataByteSize);
            if (self.running.load() && AudioQueueEnqueueBuffer(q,b,0,nullptr))
                self.running.store(false);
        } catch (...) { self.running.store(false); }
    }
public:
    explicit Queue(CaptureWriter* writer):receiver(writer) {}
    Queue(const Queue&)=delete;
    ~Queue() { close(); }
    void open(const std::string& name,unsigned hz,unsigned channels) {
        auto device=findDevice(name,false);
        if (device.empty()) throw std::runtime_error("entrada CoreAudio indisponível ou ambígua");
        Owned<CFStringRef> key(stringRef(device));
        AudioStreamBasicDescription format{};
        format.mSampleRate=hz;
        format.mFormatID=kAudioFormatLinearPCM;
        format.mFormatFlags=kLinearPCMFormatFlagIsSignedInteger|kLinearPCMFormatFlagIsPacked;
        format.mChannelsPerFrame=channels;
        format.mBitsPerChannel=16;
        format.mFramesPerPacket=1;
        format.mBytesPerFrame=format.mBytesPerPacket=2*channels;
        check(AudioQueueNewInput(&format,&callback,this,nullptr,nullptr,0,&queue),"AudioQueueNewInput");
        check(AudioQueueSetProperty(queue,kAudioQueueProperty_CurrentDevice,&key.value,sizeof(key.value)),
              "AudioQueueSetProperty");
        for (int i=0;i<3;++i) {
            AudioQueueBufferRef buffer=nullptr;
            check(AudioQueueAllocateBuffer(queue,1024*format.mBytesPerFrame,&buffer),"AudioQueueAllocateBuffer");
            check(AudioQueueEnqueueBuffer(queue,buffer,0,nullptr),"AudioQueueEnqueueBuffer");
        }
        running.store(true);
        check(AudioQueueStart(queue,nullptr),"AudioQueueStart");
    }
    void close() noexcept {
        running.store(false);
        if (!queue) return;
        AudioQueueStop(queue,true);
        AudioQueueDispose(queue,true);
        queue=nullptr;
    }
    bool active() const {
        if (!running.load() || !queue) return false;
        UInt32 state=0,size=sizeof(state);
        return !AudioQueueGetProperty(queue,kAudioQueueProperty_IsRunning,&state,&size) && state;
    }
    double age() const { return receiver.age(); }
    double level() const { return receiver.level(); }
};
#else
inline std::vector<InputProcess> inputs() { return {}; }
inline unsigned defaultOutput() { return 0; }
inline std::string uid(unsigned) { return {}; }
inline std::string findDevice(const std::string&,bool) { return {}; }
class SystemTap {
public:
    unsigned tap=0,aggregate=0;
    std::string clock;
    void open(const std::string&,const std::string&,const std::string&) {
        throw std::runtime_error("CoreAudio exige macOS");
    }
    void close() {}
};
class Queue {
public:
    explicit Queue(CaptureWriter*) {}
    void open(const std::string&,unsigned,unsigned) { throw std::runtime_error("CoreAudio exige macOS"); }
    void close() {}
    bool active() const { return false; }
    double age() const { return 0; }
    double level() const { return 0; }
};
#endif
}
