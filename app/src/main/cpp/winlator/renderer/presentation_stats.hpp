#pragma once

#include <atomic>
#include <cstdint>
#include <cerrno>
#include <mutex>
#include <vector>
#include <poll.h>
#include <unistd.h>

// One monitored window. Completion callbacks hold their own reference, so a
// window switch cannot attribute old transactions to the new window.
struct PresentationStats {
    explicit PresentationStats(int id) : windowId(id) {}
    const int windowId;
    std::atomic<int64_t> received{0}, rejected{0};

    struct Sample {
        int native = 0, synthetic = 0;
        int64_t attempts = 0, generationNs = 0, generated = 0, submitted = 0;
        bool available = true;
    };

    void recordGeneration(bool generated, bool submitted, int64_t durationNs) {
        std::lock_guard<std::mutex> lock(mutex);
        ++sample.attempts;
        sample.generationNs += durationNs;
        sample.generated += generated;
        sample.submitted += submitted;
    }

    void completed(int fd, bool synthetic) {
        std::lock_guard<std::mutex> lock(mutex);
        if (fd < 0 || pending.size() >= 128) {
            if (fd >= 0) close(fd);
            sample.available = false;
            return;
        }
        if (!collect(fd, synthetic)) pending.push_back({fd, synthetic});
    }

    Sample drain() {
        std::lock_guard<std::mutex> lock(mutex);
        size_t keep = 0;
        for (auto item : pending) {
            if (!collect(item.fd, item.synthetic)) pending[keep++] = item;
        }
        pending.resize(keep);
        Sample result = sample;
        sample = {};
        return result;
    }

    ~PresentationStats() {
        for (auto item : pending) close(item.fd);
    }

private:
    struct Entry { int fd; bool synthetic; };
    std::mutex mutex;
    std::vector<Entry> pending;
    Sample sample;

    bool collect(int fd, bool synthetic) {
        pollfd descriptor{fd, POLLIN, 0};
        const int ready = poll(&descriptor, 1, 0);
        if (!ready || (ready < 0 && errno == EINTR)) return false;
        if (ready > 0 && (descriptor.revents & POLLIN) &&
                !(descriptor.revents & (POLLERR | POLLNVAL))) {
            if (synthetic) ++sample.synthetic;
            else ++sample.native;
        } else {
            sample.available = false;
        }
        close(fd);
        return true;
    }
};
