#pragma once
#include "wave_io.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace scriba {
// WASAPI and CoreAudio callbacks hand us borrowed buffers. The worker owns
// the only filesystem handle, never enters Python, and drains before close.
class CaptureWriter {
    using Clock = std::chrono::steady_clock;
    using Block = std::vector<unsigned char>;
    const Clock::time_point start = Clock::now();
    const double offset, threshold;
    const unsigned rate;
    const bool pad;
    WaveWriter wave;
    std::atomic<uint64_t> written{0};
    std::mutex mutex, finish;
    std::condition_variable ready;
    bool stopping = false;
    std::deque<Block> pending;
    std::vector<Block> reuse;
    std::exception_ptr failure;
    std::thread worker;

    void drain() noexcept {
        try {
            for (;;) {
                Block data;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    auto wake = [this]{ return stopping || !pending.empty(); };
                    if (pad) ready.wait_for(lock, std::chrono::milliseconds(500), wake);
                    else ready.wait(lock, wake);
                    if (pending.empty()) {
                        if (stopping) break;
                    } else {
                        data = std::move(pending.front());
                        pending.pop_front();
                    }
                }
                const double now = std::chrono::duration<double>(Clock::now() - start).count();
                if (pad) {
                    auto n = padding(now + offset, rate, wave.count(), threshold);
                    if (n > 0) wave.silence(n, now);
                }
                if (!data.empty()) wave.write(data.data(), data.size(), now);
                written.store(wave.count(), std::memory_order_relaxed);
                if (!data.empty()) {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (reuse.size() < 8) reuse.push_back(std::move(data));
                }
            }
            wave.close();
        } catch (...) {
            std::lock_guard<std::mutex> lock(mutex);
            failure = std::current_exception();
            stopping = true;
            try { wave.close(); } catch (...) {}
        }
    }

public:
    CaptureWriter(const std::string& path, unsigned hz, unsigned channels,
                  double elapsed, bool silence, double limit)
        : offset(elapsed), threshold(limit), rate(hz), pad(silence),
          wave(path,hz,channels,0), worker(&CaptureWriter::drain,this) {}
    ~CaptureWriter() { try { close(); } catch (...) {} }
    uint64_t count() const { return written.load(std::memory_order_relaxed); }
    void push(const unsigned char* data, size_t size) {
        if (!size) return;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (stopping) return;
            Block block;
            if (!reuse.empty()) {
                block = std::move(reuse.back());
                reuse.pop_back();
            }
            block.assign(data,data+size);
            pending.push_back(std::move(block));
        }
        ready.notify_one();
    }
    void close() {
        std::lock_guard<std::mutex> once(finish);
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
        }
        ready.notify_one();
        if (worker.joinable()) worker.join();
        if (failure) std::rethrow_exception(failure);
    }
};
}
