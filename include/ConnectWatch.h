#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>  // NOLINT
#include <string>

#include "DealerHosts.h"

class API;
struct cJSON;

// What Spotify Connect says the account is playing, on any device, this Vita
// included. Filled from the cluster that connect-state sends.
struct ConnectState {
    bool valid = false;            // a cluster arrived
    std::string activeId;          // active device, "" when none
    std::string deviceName;        // its name
    std::string deviceType;        // "SMARTPHONE", "COMPUTER", ...
    std::string trackUri;
    std::string title;             // from the cluster, may be empty
    std::string artist;
    std::string imageUrl;          // https://i.scdn.co/image/<hex>, or ""
    int durationMs = 0;
    int volume = -1;               // of the active device, 0..65535, -1 unknown
    int64_t positionMs = 0;        // at receivedAtUs
    bool playing = false;          // playing and not paused
    uint64_t receivedAtUs = 0;     // process time the state was received
    std::string devices;           // "id=name/type, ..." (devkit)
    unsigned version = 0;          // bumped on each change
};

// Whether the dealer still answers. A console that slept, or changed networks,
// keeps a socket that looks open and says nothing for good. Times in us.
class DealerPulse {
 public:
    explicit DealerPulse(uint64_t now) : askedAt_(now) {}

    // Anything that came from the dealer.
    void heard() { owed_ = false; }

    // Whether it is time to send a ping. It counts as sent.
    bool asks(uint64_t now, bool hurry) {
        if (!hurry && now - askedAt_ < PING_US) return false;
        // One that waits for an answer already does not get more time.
        if (!owed_) askedAt_ = now;
        limitUs_ = hurry ? HURRY_US : ANSWER_US;
        owed_ = true;
        return true;
    }

    bool dead(uint64_t now) const { return owed_ && now - askedAt_ >= limitUs_; }

 private:
    // The dealer drops a connection that stays silent; the web player pings
    // every 30 s.
    static constexpr uint64_t PING_US = 30000000;
    // The console's Wi-Fi goes silent for up to 12 s, then delivers everything.
    static constexpr uint64_t ANSWER_US = 15000000;
    static constexpr uint64_t HURRY_US = 5000000;

    uint64_t askedAt_;
    uint64_t limitUs_ = ANSWER_US;
    bool owed_ = false;
};

// A hidden observer on the dealer websocket, the way the web player listens:
// it opens a websocket to one of the dealers, reads the connection id, registers a
// hidden device that cannot play (PUT connect-state/v1/devices/hobs_<id>) and
// then receives every cluster update of the account. Runs on its own thread
// and reconnects on its own.
class ConnectWatch {
 public:
    explicit ConnectWatch(API *api) : api_(api) {}
    void start();
    // The console woke up or found a network: an open connection has to answer
    // now, and one that waits to be tried again no longer does. Any thread.
    void kick();
    ConnectState snapshot() const;
    // Of the snapshot, without the copy. GUI thread, all the time: it drops a
    // state that nothing confirms any more.
    unsigned version();
    std::string debugJson() const;

    // Asks device targetId to pause, resume, skip_next, skip_prev or seek_to
    // valueMs. Blocking, like the two below: call from the net worker.
    bool command(const std::string &targetId, const std::string &endpoint, int64_t valueMs = -1);
    // Moves playback from the active device to targetId, where it continues.
    bool transfer(const std::string &targetId);
    // Replaces the state as if a cluster said so and holds it against real
    // clusters until release() (devkit tests).
    void inject(ConnectState s);
    void release();

 private:
    static void *threadMain(void *arg);
    void loop();
    bool session();
    bool handleMessage(const std::string &msg);
    bool registerObserver();
    void applyCluster(cJSON *cluster);
    void setStatus(const std::string &s);

    API *api_;
    DealerHosts hosts_;            // of the thread alone
    std::atomic<bool> started_{false};
    std::atomic<bool> kicked_{false};
    int nap_ = -1;                 // semaphore a kick gives, to end a wait
    mutable std::mutex mutex_;
    ConnectState state_;
    uint64_t lostAtUs_ = 0;        // when the last session ended, 0 while one listens
    std::string status_ = "idle";
    std::string connectionId_;
    std::string hobsId_;
    std::string sample_;           // start of the last cluster (devkit)
    int messages_ = 0;
    int clusters_ = 0;
    bool injected_ = false;
};
