#ifndef WRAPPEDSEMAPHORE_H
#define WRAPPEDSEMAPHORE_H

#include <time.h>
#include <semaphore.h>

class WrappedSemaphore
{
private:
    sem_t semaphoreHandle;
public:
    WrappedSemaphore(int maxVal = 200);
    ~WrappedSemaphore();

    int wait();
    int twait(long milliseconds = 10);
    void give();
};

#endif
