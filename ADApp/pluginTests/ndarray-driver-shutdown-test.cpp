/* Minimal ADDriver lifecycle and queue-count worker regression, without hardware. */
#include <atomic>
#include <thread>
#include <stdio.h>
#include <stdlib.h>

#include <epicsEvent.h>
#include <ADDriver.h>

namespace {
std::atomic<int> allocated(0), freed(0), checks(0);

void check(bool ok, const char *message)
{
    ++checks;
    if (!ok) {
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

class Driver : public ADDriver {
public:
    explicit Driver(const char *name)
        : ADDriver(name, 1, 0, 0, 0, asynGenericPointerMask, asynGenericPointerMask,
#ifdef ASYN_DESTRUCTIBLE
                   ASYN_DESTRUCTIBLE,
#else
                   0,
#endif
                   1, 0, 0)
    {
        size_t dims = 16;
        pArrays[0] = pNDArrayPool->alloc(1, &dims, NDUInt8, 0, NULL);
        check(pArrays[0] != NULL, "allocate driver cache");
        static_cast<unsigned char *>(pArrays[0]->pData)[0] = 42;
    }

    NDArray *retain()
    {
        pArrays[0]->reserve();
        return pArrays[0];
    }

    void checkStopped()
    {
        size_t dims = 16;
        check(pArrays[0] == NULL, "shutdown released driver cache");
        check(pNDArrayPool->alloc(1, &dims, NDUInt8, 0, NULL) == NULL,
              "shutdown stopped allocations");
        // The wake event must remain valid until deletion: attached pools can
        // still account for downstream queue references after explicit shutdown.
        incrementQueuedArrayCount();
        decrementQueuedArrayCount();
        check(getQueuedArrayCount() == 0, "queue accounting after shutdown");
    }
};

struct Gate {
    epicsEvent entered, resume, shutdownStarted, shutdownDone;
    std::atomic<bool> armed, callbackReturned;
    Gate() : entered(epicsEventEmpty), resume(epicsEventEmpty),
             shutdownStarted(epicsEventEmpty), shutdownDone(epicsEventEmpty),
             armed(false), callbackReturned(false) {}
};

class GatedDriver : public Driver {
    Gate &gate_;
public:
    GatedDriver(const char *name, Gate &gate) : Driver(name), gate_(gate) {}
    ~GatedDriver() { shutdownPortDriver(); }
    using Driver::setIntegerParam;
    asynStatus setIntegerParam(int index, int value)
    {
        bool held = index == NDNumQueuedArrays && gate_.armed.exchange(false);
        if (held) {
            gate_.entered.signal();
            gate_.resume.wait();
        }
        asynStatus status = Driver::setIntegerParam(index, value);
        if (held) gate_.callbackReturned = true;
        return status;
    }
};
}

int main(int argc, char **argv)
{
    int iterations = argc == 2 ? atoi(argv[1]) : 8;
    check(argc <= 2 && iterations > 0 && iterations <= 100, "valid iteration count");
    NDArrayPool::setDefaultFrameMemoryFunctions(allocateFrame, freeFrame);
    for (int i = 0; i < iterations; ++i) {
        for (int shutdowns = 0; shutdowns <= 2; ++shutdowns) {
            char name[80];
            epicsSnprintf(name, sizeof(name), "queueShutdown%d_%d", i, shutdowns);
            Driver *driver = new Driver(name);
            driver->incrementQueuedArrayCount();
            driver->decrementQueuedArrayCount();
            for (int j = 0; j < shutdowns; ++j) {
                driver->shutdownPortDriver();
                driver->checkStopped();
            }
            delete driver;
        }
    }

    Driver *driver = new Driver("queueShutdownRetained");
    NDArray *retained = driver->retain();
    driver->shutdownPortDriver();
    driver->shutdownPortDriver();
    driver->checkStopped();
    delete driver;
    check(static_cast<unsigned char *>(retained->pData)[0] == 42,
          "retained data survives driver deletion");
    retained->pNDArrayPool->incrementQueuedArrayCount();
    retained->pNDArrayPool->decrementQueuedArrayCount();
    check(retained->reserve() == ND_SUCCESS, "reserve after driver deletion");
    check(retained->release() == ND_SUCCESS, "release extra retained reference");
    check(retained->release() == ND_SUCCESS, "release final retained reference");

    Gate gate;
    GatedDriver *gated = new GatedDriver("queueShutdownGated", gate);
    gate.armed = true;
    gated->incrementQueuedArrayCount();
    check(gate.entered.wait(5.0), "queue-count worker entered parameter update");
    std::thread shutdown([&]() {
        gate.shutdownStarted.signal();
        gated->shutdownPortDriver();
        check(gate.callbackReturned, "shutdown waited for active worker update");
        gate.shutdownDone.signal();
    });
    check(gate.shutdownStarted.wait(5.0), "shutdown thread started");
    check(!gate.shutdownDone.wait(0.05), "shutdown waits while worker is held");
    gate.resume.signal();
    shutdown.join();
    gated->decrementQueuedArrayCount();
    gated->shutdownPortDriver();
    gated->checkStopped();
    delete gated;

    check(allocated == freed, "all frame buffers reclaimed");
    NDArrayPool::setDefaultFrameMemoryFunctions(malloc, free);
    printf("PASS: %d checks across %d drivers; direct delete, repeated shutdown, "
           "retained arrays and active queue worker\n", checks.load(), 3 * iterations + 2);
    return 0;
}
