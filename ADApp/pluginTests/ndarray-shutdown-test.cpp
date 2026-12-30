/* Regression for an NDArray retained until a later EPICS exit callback. */
#include <stdio.h>
#include <stdlib.h>

#include <epicsExit.h>
#include <asynNDArrayDriver.h>

namespace {
int allocated = 0, freed = 0;
bool driverDestroyed = false, lateReleaseRan = false;
NDArray *retained = NULL;

void check(bool condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        abort();
    }
}

void *allocateFrame(size_t size)
{
    void *data = malloc(size);
    if (data) ++allocated;
    return data;
}

void freeFrame(void *data)
{
    if (data) ++freed;
    free(data);
}

class ShutdownTestDriver : public asynNDArrayDriver {
public:
    ShutdownTestDriver()
        : asynNDArrayDriver("shutdownTest", 2, 0, 0,
              asynGenericPointerMask, asynGenericPointerMask,
#ifdef ASYN_DESTRUCTIBLE
              ASYN_DESTRUCTIBLE,
#else
              0,
#endif
              1, 0, 0)
    {
        size_t dims = 16;
        for (int i = 0; i < 2; ++i) {
            pArrays[i] = pNDArrayPool->alloc(1, &dims, NDUInt8, 0, NULL);
            check(pArrays[i] != NULL, "allocate cached array");
        }
        retained = pArrays[0];
        retained->reserve();
        static_cast<unsigned char *>(retained->pData)[0] = 42;
        NDArray *spare = pNDArrayPool->alloc(1, &dims, NDUInt8, 0, NULL);
        check(spare != NULL, "allocate spare array");
        spare->release();
    }
    ~ShutdownTestDriver() { driverDestroyed = true; }
};

#ifndef ASYN_DESTRUCTIBLE
void destroyDriver(void *arg) { delete static_cast<ShutdownTestDriver *>(arg); }
#endif

void releaseRetainedArray(void *)
{
    check(driverDestroyed, "driver exit callback runs before the late release");
    check(freed == 2, "cached and free arrays were reclaimed");
    check(static_cast<unsigned char *>(retained->pData)[0] == 42,
          "retained array data remains valid after driver destruction");
    size_t dims = 16;
    NDArrayPool *pool = retained->pNDArrayPool;
    check(pool->alloc(1, &dims, NDUInt8, 0, NULL) == NULL,
          "no allocations after shutdown");
    pool->incrementQueuedArrayCount();
    pool->decrementQueuedArrayCount();
    check(retained->reserve() == ND_SUCCESS, "reserve retained array");
    check(retained->release() == ND_SUCCESS, "release extra reference");
    check(retained->release() == ND_SUCCESS, "release final reference");
    retained = NULL;
    lateReleaseRan = true;
}

void verifyCleanup(void *)
{
    check(lateReleaseRan, "later exit callback completed");
    check(allocated == 3 && freed == allocated, "all frame buffers were freed");
}
}

int main()
{
    NDArrayPool::setDefaultFrameMemoryFunctions(allocateFrame, freeFrame);
    // Reverse registration order: asyn deletes the driver, then the retained
    // array is released, then cleanup is verified, all on the same thread.
    check(epicsAtExit(verifyCleanup, NULL) == 0, "register cleanup verification");
    check(epicsAtExit(releaseRetainedArray, NULL) == 0, "register late release");
    ShutdownTestDriver *driver = new ShutdownTestDriver();
#ifndef ASYN_DESTRUCTIBLE
    check(epicsAtExit(destroyDriver, driver) == 0, "register driver deletion");
#else
    (void)driver;
#endif
    epicsExitCallAtExits();
    check(lateReleaseRan, "exit callbacks returned without hanging");
    NDArrayPool::setDefaultFrameMemoryFunctions(malloc, free);
    puts("PASS: driver shutdown, later array release, and complete buffer cleanup");
    return 0;
}
