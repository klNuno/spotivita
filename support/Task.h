// An object with a thread of its own, which runs runTask() once.
#pragma once
#include <pthread.h>

#ifdef VITA
namespace Threads { void enter(const char *name); }   // the app's order of priority
#endif

class Task {
    const char *name;

    static void *enter(void *self) {
        auto task = static_cast<Task *>(self);
#ifdef VITA
        Threads::enter(task->name);
#endif
        task->runTask();
        // Its owner may have deleted it by now.
        return nullptr;
    }

 public:
    explicit Task(const char *name) : name(name) {}
    virtual ~Task() = default;

    bool startTask() {
        pthread_attr_t options;
        pthread_attr_init(&options);
        // Always named: the Vita's pthread_attr_init leaves 0, which gives 4 KB,
        // and decoding a song takes over 8 KB. As much as the thread that logs
        // in, since a reconnect does the same on one of these.
        pthread_attr_setstacksize(&options, 256 * 1024);
        // Nobody waits for its end: the thread gives its stack back by itself.
        pthread_attr_setdetachstate(&options, PTHREAD_CREATE_DETACHED);
        pthread_t thread;
        const bool started = pthread_create(&thread, &options, enter, this) == 0;
        pthread_attr_destroy(&options);
        return started;
    }

 protected:
    virtual void runTask() = 0;
};
