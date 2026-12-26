#include "platform/WrappedSemaphore.h"
#include <cerrno>
#include <ctime>

WrappedSemaphore::WrappedSemaphore(int count)
{
    sem_init(&this->semaphoreHandle, 0, 0);
}

WrappedSemaphore::~WrappedSemaphore()
{
    sem_destroy(&this->semaphoreHandle);
}

int WrappedSemaphore::wait()
{
    sem_wait(&this->semaphoreHandle);
    return 0;
}

// 0 once given, another value after `milliseconds`.
// Upstream never carried tv_nsec into tv_sec, and dropped the whole seconds: a
// 10 ms wait returned at once 1 % of the time, a 200 ms wait 20 % of the time.
int WrappedSemaphore::twait(long milliseconds)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += milliseconds / 1000;
    ts.tv_nsec += (milliseconds % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000)
    {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000;
    }
    int result;
    do
    {
        result = sem_timedwait(&this->semaphoreHandle, &ts);
    } while (result != 0 && errno == EINTR);
    return result;
}

void WrappedSemaphore::give()
{
    sem_post(&this->semaphoreHandle);
}
