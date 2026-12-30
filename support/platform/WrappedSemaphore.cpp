#include "WrappedSemaphore.h"
#include <cerrno>
#include <ctime>

WrappedSemaphore::WrappedSemaphore(int count)
{
    sem_init(&this->semaphoreHandle, 0, 0); // eek pointer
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

// 0 once given, another number when the time is over.
int WrappedSemaphore::twait(long milliseconds)
{
    timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    const long long nanoseconds = until.tv_nsec + milliseconds * 1000000LL;
    until.tv_sec += nanoseconds / 1000000000;
    until.tv_nsec = nanoseconds % 1000000000;
    int late;
    while ((late = sem_timedwait(&this->semaphoreHandle, &until)) != 0 && errno == EINTR) {}
    return late;
}

void WrappedSemaphore::give()
{
    sem_post(&this->semaphoreHandle);
}
