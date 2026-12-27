#include "NetWorker.h"
#include "Threads.h"
#include "Utils.h"
#include <Logger.h>
#include <deque>
#include <exception>
#include <utility>

// curl + mbed TLS handshakes and cJSON parsing need far more than the 64 KB the
// other threads get; 512 KB leaves room for a TLS 1.2 handshake with margin.
static const int NET_STACK_SIZE = 0x80000;

void NetWorker::start(const char *name, int threads) {
    name_ = name;
    for (int i = 0; i < threads; i++) {
        // A pthread, not sceKernelCreateThread: loop() waits on cv_ (see Utils.h).
        if (!start_pthread(threadMain, this, NET_STACK_SIZE)) {
            CSPOT_LOG(error, "%s worker: thread creation failed", name);
        }
    }
}

void *NetWorker::threadMain(void *arg) {
    auto *worker = static_cast<NetWorker *>(arg);
    Threads::enter(worker->name_);
    worker->loop();
    return nullptr;
}

void NetWorker::post(Job job, bool urgent) {
    {
        std::lock_guard<std::mutex> g(mutex_);
        (urgent ? urgent_ : jobs_).push_back(std::move(job));
        pending_++;
    }
    cv_.notify_one();
}

void NetWorker::deliver(Job done) {
    std::lock_guard<std::mutex> g(resultsMutex_);
    results_.push_back(std::move(done));
}

bool NetWorker::drainResults() {
    std::deque<Job> ready;
    {
        std::lock_guard<std::mutex> g(resultsMutex_);
        ready.swap(results_);
    }
    for (auto &r : ready) {
        r();
    }
    return !ready.empty();
}

void NetWorker::loop() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lk(mutex_);
            cv_.wait(lk, [this] { return !urgent_.empty() || !jobs_.empty(); });
            std::deque<Job> &next = urgent_.empty() ? jobs_ : urgent_;
            job = std::move(next.front());
            next.pop_front();
        }
        // A job that throws must not take the process down with it: the UI
        // just keeps its previous state and the user can retry.
        try {
            job();
        } catch (const std::exception &e) {
            CSPOT_LOG(error, "net job failed: %s", e.what());
        } catch (...) {
            CSPOT_LOG(error, "net job failed (unknown exception)");
        }
        pending_--;
    }
}
