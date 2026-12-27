// The stack a cspot thread gets. The Vita's pthread_attr_init leaves the size at
// 0, which the kernel turns into its 4 KB minimum: opening a song overflowed it
// on the console, and Vita3K does not notice. The linker wraps both calls
// (tests/playback/run.sh) to play that here.
#include <pthread.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <thread>

#include "Task.h"

static size_t asked = 0;

extern "C" {
int __real_pthread_attr_init(pthread_attr_t *attr);
int __real_pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*fn)(void *), void *arg);

int __wrap_pthread_attr_init(pthread_attr_t *attr) {
    int res = __real_pthread_attr_init(attr);
    pthread_attr_setstacksize(attr, PTHREAD_STACK_MIN);
    return res;
}

int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
    if (attr != nullptr) pthread_attr_getstacksize(attr, &asked);
    return __real_pthread_create(thread, attr, fn, arg);
}
}

class Probe : public bell::Task {
 public:
    Probe() : bell::Task("probe", 4 * 1024, 0, 0) {}
    std::atomic<bool> ran{false};

 protected:
    void runTask() override { ran = true; }
};

int main() {
    // The login that a reconnect runs on such a thread took 12 KB on a Vita.
    constexpr size_t kNeeded = 128 * 1024;
    Probe probe;
    if (!probe.startTask()) {
        std::printf("FAIL the thread did not start\n");
        return 1;
    }
    for (int i = 0; i < 500 && !probe.ran; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (!probe.ran) {
        std::printf("FAIL the thread did not run\n");
        return 1;
    }
    if (asked < kNeeded) {
        std::printf("FAIL a cspot thread asks for %zu bytes of stack, it needs %zu\n", asked, kNeeded);
        return 1;
    }
    std::printf("1 task test passed\n");
    return 0;
}
