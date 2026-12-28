// The real MercuryManager while its link to Spotify is lost: the thread of the
// buttons goes on, and nothing is sent until the new link is there.
#include <atomic>
#include <chrono>  // NOLINT
#include <memory>
#include <thread>  // NOLINT
#include <utility>
#include <vector>

#include "../check.h"
#include "MercuryManager.h"

void spotivita_fail_next_write() {}

namespace {
// Whether a second connection gets through, and what it was asked.
std::atomic<bool> networkAnswers{true};
std::atomic<int> looks{0};
}  // namespace
bool spotivita_network_answers(uint64_t) {
    looks++;
    return networkAnswers;
}
void spotivita_end_probe() { looks = 0; }

namespace {

template <class Ready>
bool within(int ms, Ready ready) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!ready()) {
        if (std::chrono::steady_clock::now() > limit) return false;
        Server::pause();
    }
    return true;
}

void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// Keys refused, or given up for want of an answer.
std::atomic<int> refused{0};
std::atomic<int> keyAnswers{0};

// What a button does: tells the other devices, asks for a key, runs a pass.
void useButtons(MercuryManager *manager) {
    mercuryCallback answer = [](std::unique_ptr<MercuryResponse>) {};
    audioKeyCallback key = [](bool ok, std::vector<uint8_t>) {
        refused += !ok;
        keyAnswers++;
    };
    mercuryParts parts({{1}});
    manager->execute(MercuryType::SEND, "hm://remote/user/someone/", answer, parts);
    manager->requestAudioKey({1}, {2}, key);
    manager->updateQueue(1);
}

}  // namespace

int main() {
    // Never deleted: the thread that receives may still be on its way out.
    static auto *manager = new MercuryManager(std::make_unique<Session>());
    static std::atomic<int> reconnected{0};
    static std::atomic<int> rounds{0};
    manager->reconnectedCallback = [] { reconnected++; };
    manager->networkUp = [] { return !Server::noWifi; };
    manager->startTask();
    CHECK(within(2000, [] { return manager->isRunning.load(); }));
    CHECK(manager->isConnected());
    CHECK(manager->countryCode[0] == 0 && manager->countryCode[1] == 0);   // not known yet

    useButtons(manager);
    CHECK_EQ(Server::sent.load(), 2);
    std::vector<uint8_t> aes(16);
    auto pending = manager->fetchAudioChunk({3}, aes, 1);
    CHECK_EQ(Server::sent.load(), 3);

    // The link dies and the network is away.
    Server::away = true;
    Server::cut = true;
    CHECK(within(2000, [] { return !manager->isConnected(); }));
    CHECK(within(2000, [&] { return pending->isFailed.load(); }));   // its reader asks again

    std::thread buttons([] {
        std::vector<uint8_t> k(16);
        for (int i = 0; i < 3; i++) {
            useButtons(manager);
            if (manager->fetchAudioChunk({3}, k, 1)->isFailed) rounds++;
        }
    });
    CHECK(within(2000, [] { return rounds == 3; }));
    CHECK_EQ(Server::sent.load(), 3);
    CHECK_EQ(reconnected.load(), 0);

    // Back: one login, then requests go out again.
    sleepMs(AUDIO_KEY_TIMEOUT_MS);
    Server::away = false;
    buttons.join();
    CHECK(within(2000, [] { return reconnected == 1; }));
    CHECK(manager->isConnected());
    CHECK_EQ(Server::logins.load(), 1);
    CHECK(!manager->timeoutHandler());   // the new link gets its time before the first ping
    useButtons(manager);
    CHECK_EQ(Server::sent.load(), 5);
    CHECK_EQ(refused.load(), 0);         // the key asked before the loss went with it
    sleepMs(5);
    Server::answers = true;              // this one gets no answer from a link that works
    CHECK(within(2000, [] {
        manager->updateQueue(1);
        return refused == 1;
    }));
    // Nor does the next one, and nothing else comes: that link is made again,
    // and the key was not given up meanwhile.
    useButtons(manager);
    CHECK(within(3000, [] {
        manager->updateQueue(1);
        return reconnected == 2;
    }));
    CHECK_EQ(refused.load(), 1);

    // The same for a song's page, which next asks for.
    static mercuryCallback page = [](std::unique_ptr<MercuryResponse>) {};
    manager->execute(MercuryType::GET, "hm://metadata/3/track/00", page);
    CHECK(within(3000, [] { return reconnected == 3; }));
    manager->execute(MercuryType::GET, "hm://metadata/3/track/00", page);
    Server::answers = true;
    CHECK(within(2000, [] { return !Server::answers; }));
    manager->updateQueue(100);
    sleepMs(AUDIOCHUNK_TIMEOUT_MS + 200);
    CHECK_EQ(reconnected.load(), 3);

    // A refused login is no link.
    Server::refuses = true;
    Server::cut = true;
    CHECK(within(2000, [] { return !manager->isConnected(); }));
    sleepMs(3 * RECONNECTION_RETRY_MS);
    CHECK(!manager->isConnected());
    CHECK_EQ(reconnected.load(), 3);
    Server::refuses = false;
    CHECK(within(2000, [] { return reconnected == 4; }));

    // The start of a range came, then silence: seen on a Vita, where the song
    // stayed mute 15 s before anything was asked again.
    manager->updateQueue(1);
    auto half = manager->fetchAudioChunk({3}, aes, 0);
    Server::audio = half->seqId;
    CHECK(within(2000, [&] { return half->headerFileSize != AudioChunk::kSizeUnknown; }));
    CHECK(within(AUDIOCHUNK_TIMEOUT_MS + 1000, [] { return reconnected == 5; }));
    CHECK(half->linkLost);
    // Nobody waits for this one any more: its silence says nothing.
    auto skipped = manager->fetchAudioChunk({3}, aes, 0);
    Server::audio = skipped->seqId;
    CHECK(within(2000, [&] { return skipped->headerFileSize != AudioChunk::kSizeUnknown; }));
    skipped.reset();
    sleepMs(AUDIOCHUNK_TIMEOUT_MS + 200);
    CHECK_EQ(reconnected.load(), 5);

    // The console lost its Wi-Fi: nothing to try before it is back, and no
    // pause left to sit through then.
    Server::noWifi = true;
    Server::tries = 0;
    Server::cut = true;
    CHECK(within(2000, [] { return !manager->isConnected(); }));
    sleepMs(20 * RECONNECTION_RETRY_MS);
    CHECK(Server::tries <= 1);
    Server::noWifi = false;
    CHECK(within(1000, [] { return reconnected == 6; }));

    // The whole network is silent, as a Vita's Wi-Fi is for up to 12 s, and
    // then delivers what it held: the same link goes on.
    manager->updateQueue(100);
    networkAnswers = false;
    manager->execute(MercuryType::GET, "hm://metadata/3/track/00", page);
    sleepMs(2 * AUDIOCHUNK_TIMEOUT_MS);
    CHECK(looks > 0);
    CHECK_EQ(reconnected.load(), 6);
    Server::answers = true;
    CHECK(within(1000, [] { return looks == 0; }));
    sleepMs(AUDIOCHUNK_TIMEOUT_MS + 200);
    CHECK_EQ(reconnected.load(), 6);
    // It never comes back, and what is asked again meanwhile changes nothing.
    std::thread again([] {
        for (int i = 0; i < 20; i++) {
            manager->execute(MercuryType::GET, "hm://metadata/3/track/00", page);
            sleepMs(200);
        }
    });
    CHECK(within(LINK_SILENCE_MS + 500, [] { return reconnected == 7; }));
    again.join();
    Server::answers = true;
    CHECK(within(1000, [] { return !Server::answers; }));

    // The ping is late: the same questions, though nothing else is owed.
    networkAnswers = false;
    Server::pingLimitMs = 0;
    sleepMs(2 * AUDIOCHUNK_TIMEOUT_MS);
    CHECK_EQ(reconnected.load(), 7);
    networkAnswers = true;
    CHECK(within(1000, [] { return reconnected == 8; }));
    Server::pingLimitMs = 125000;

    // A key asked during a silence has its whole time once the link is back.
    networkAnswers = false;
    manager->updateQueue(1);
    useButtons(manager);
    sleepMs(2 * AUDIOCHUNK_TIMEOUT_MS);
    Server::answers = true;
    CHECK(within(1000, [] { return !Server::answers; }));
    manager->updateQueue(1);
    manager->updateQueue(1);
    CHECK_EQ(refused.load(), 1);
    sleepMs(AUDIO_KEY_TIMEOUT_MS);
    manager->updateQueue(1);
    CHECK_EQ(refused.load(), 2);
    CHECK_EQ(reconnected.load(), 8);

    // Nothing is owed: a link that died while the console slept looks fine
    // until something is asked.
    networkAnswers = true;
    manager->updateQueue(1);
    sleepMs(AUDIOCHUNK_TIMEOUT_MS + 200);
    CHECK_EQ(reconnected.load(), 8);
    manager->checkLink();
    CHECK(within(AUDIOCHUNK_TIMEOUT_MS + 1000, [] { return reconnected == 9; }));
    // One that answers stays, and the song that plays with it.
    manager->checkLink();
    Server::answers = true;
    CHECK(within(1000, [] { return !Server::answers; }));
    manager->updateQueue(100);
    sleepMs(AUDIOCHUNK_TIMEOUT_MS + 200);
    CHECK_EQ(reconnected.load(), 9);

    // Too many keys asked for: a rest for all of them, until one is given.
    auto keyAnswer = [](int code) {
        useButtons(manager);
        const int before = refused, answers = keyAnswers;
        Server::keyCode = code;
        CHECK(within(1000, [&] {
            manager->updateQueue(1);
            return keyAnswers > answers;
        }));
        return refused - before;
    };
    CHECK_EQ(manager->keyRestMs(), 0u);
    CHECK_EQ(keyAnswer(1), 1);
    CHECK_EQ(manager->keyRestMs(), 0u);   // about that song alone
    CHECK_EQ(keyAnswer(2), 1);
    CHECK(manager->keyRestMs() > 500 && manager->keyRestMs() <= 1000);
    CHECK_EQ(keyAnswer(2), 1);
    CHECK(manager->keyRestMs() > 2000);
    CHECK_EQ(keyAnswer(0), 0);
    CHECK_EQ(manager->keyRestMs(), 0u);

    // Refused by one access point after the other: it says so once, and stops.
    static std::atomic<int> told{0};
    static std::atomic<bool> toldFirst{false};
    manager->loginRefused = [] {
        toldFirst = !manager->gaveUp();
        told++;
    };
    // A refusal that is not about the credentials never ends it.
    int tries = Server::tries;
    Server::refusesForNow = true;
    Server::cut = true;
    CHECK(within(5000, [&] { return Server::tries > tries + 6; }));
    CHECK_EQ(told.load(), 0);
    CHECK(!manager->gaveUp());
    Server::refusesForNow = false;
    CHECK(within(2000, [] { return reconnected == 10; }));
    tries = Server::tries;
    Server::refuses = true;
    Server::cut = true;
    CHECK(within(5000, [] { return told == 1; }));
    CHECK_EQ(Server::tries.load(), tries + 5);
    sleepMs(7 * RECONNECTION_RETRY_MS);
    CHECK_EQ(Server::tries.load(), tries + 5);
    CHECK_EQ(told.load(), 1);
    CHECK(!manager->isConnected());
    CHECK(manager->gaveUp());
    CHECK(toldFirst.load());

    manager->stop();
    return check_report("link", 6);
}
