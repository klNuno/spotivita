// Spotivita: bookkeeping for MercuryManager, kept free of cspot types so
// tests/playback can run it on a PC.
#ifndef SPOTIVITA_MERCURY_MANAGER_SUPPORT_H
#define SPOTIVITA_MERCURY_MANAGER_SUPPORT_H

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

namespace spotivita {

// The answer to a login that is not a welcome. It opens with its reason (field 10
// of APLoginFailed). True when that says nothing about the credentials: another
// access point may take them, or this one later.
inline bool refusalMayPass(uint8_t command, const std::vector<uint8_t> &answer) {
    constexpr uint8_t kDeclined = 0xAD, kReason = 10 << 3;
    constexpr uint8_t kTryAnotherAP = 2, kBadConnectionId = 5, kCouldNotValidateCredentials = 13;
    if (command != kDeclined) return true;
    if (answer.size() < 2 || answer[0] != kReason) return false;
    return answer[1] == kTryAnotherAP || answer[1] == kBadConnectionId || answer[1] == kCouldNotValidateCredentials;
}

// Audio key requests waiting for an answer, by sequence id. Upstream kept one
// callback and answered only the newest sequence: a second request (the
// preloaded next track) replaced the first one's callback, and an answer to an
// older request was dropped, so its track waited at 0:00 forever.
// Not locked: MercuryManager holds its callback mutex around every call.
template <typename Callback>
class AudioKeyTable {
 public:
    struct Entry {
        Callback callback;
        const void *owner = nullptr;
        uint64_t sentAtMs = 0;
    };

    void add(uint32_t seq, Callback callback, const void *owner, uint64_t nowMs) {
        Entry entry;
        entry.callback = std::move(callback);
        entry.owner = owner;
        entry.sentAtMs = nowMs;
        entries_[seq] = std::move(entry);
    }

    // Moves the entry for `seq` out; false when nobody waits for it.
    bool take(uint32_t seq, Entry *out) {
        auto it = entries_.find(seq);
        if (it == entries_.end()) return false;
        *out = std::move(it->second);
        entries_.erase(it);
        return true;
    }

    // Drops every request of `owner`, or all of them when owner is null.
    void removeOwner(const void *owner) {
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (owner == nullptr || it->second.owner == owner) {
                it = entries_.erase(it);
            } else {
                ++it;
            }
        }
    }

    // Moves out the requests whose date is `late`.
    template <class Late>
    void takeExpired(Late late, std::vector<std::pair<uint32_t, Entry>> *expired) {
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (late(it->second.sentAtMs)) {
                expired->emplace_back(it->first, std::move(it->second));
                it = entries_.erase(it);
            } else {
                ++it;
            }
        }
    }

    size_t size() const { return entries_.size(); }

 private:
    std::map<uint32_t, Entry> entries_;
};

// Calls to run later on the cspot thread (MercuryManager::updateQueue): key
// retries, and events the player thread hands over to spirc, which is not
// thread-safe. Any thread may add; each call has an owner, so an object that
// dies drops its own pending calls.
class DeferredCalls {
 public:
    using Fn = std::function<void()>;

    void add(uint64_t dueMs, Fn fn, const void *owner) {
        std::lock_guard<std::mutex> guard(mutex_);
        Item item;
        item.id = ++lastId_;
        item.fn = std::move(fn);
        item.owner = owner;
        items_.emplace(dueMs, std::move(item));
    }

    void cancelOwner(const void *owner) {
        std::lock_guard<std::mutex> guard(mutex_);
        for (auto it = items_.begin(); it != items_.end();) {
            if (it->second.owner == owner) {
                it = items_.erase(it);
            } else {
                ++it;
            }
        }
    }

    // Id of the newest call; pass it to popDue so one pass runs only the calls
    // that existed when it began (a call that adds another with no delay waits
    // for the next pass instead of looping).
    uint64_t lastId() {
        std::lock_guard<std::mutex> guard(mutex_);
        return lastId_;
    }

    // Moves out the earliest call due at `nowMs` with an id up to `maxId`.
    bool popDue(uint64_t nowMs, uint64_t maxId, Fn *out) {
        std::lock_guard<std::mutex> guard(mutex_);
        for (auto it = items_.begin(); it != items_.end() && it->first <= nowMs; ++it) {
            if (it->second.id > maxId) continue;
            *out = std::move(it->second.fn);
            items_.erase(it);
            return true;
        }
        return false;
    }

    // Milliseconds until the earliest call is due, `maxMs` at most.
    uint32_t dueInMs(uint64_t nowMs, uint32_t maxMs) {
        std::lock_guard<std::mutex> guard(mutex_);
        if (items_.empty()) return maxMs;
        const uint64_t due = items_.begin()->first;
        if (due <= nowMs) return 0;
        return due - nowMs < maxMs ? static_cast<uint32_t>(due - nowMs) : maxMs;
    }

    size_t size() {
        std::lock_guard<std::mutex> guard(mutex_);
        return items_.size();
    }

 private:
    struct Item {
        uint64_t id = 0;
        Fn fn;
        const void *owner = nullptr;
    };
    std::mutex mutex_;
    std::multimap<uint64_t, Item> items_;   // by due time, then insertion order
    uint64_t lastId_ = 0;
};

}  // namespace spotivita

#endif
