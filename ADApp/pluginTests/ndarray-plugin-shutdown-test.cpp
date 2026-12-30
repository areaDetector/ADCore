/* Run each mode in a separate process: these tests consume EPICS exit hooks. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <epicsExit.h>
#include <epicsThread.h>
#include <iocsh.h>
#include <asynPortClient.h>
#include <NDPluginROI.h>
#include <NDPluginStats.h>
#ifdef HAVE_PVA
#include <NDPluginPva.h>
#include <pv/pvDatabase.h>
#endif

extern "C" {
NDPLUGIN_API extern void (*pvar_func_NDStatsRegister)(void);
#ifdef HAVE_PVA
NDPLUGIN_API extern void (*pvar_func_NDPvaRegister)(void);
#endif
}

namespace {
int allocated = 0, freed = 0;
void check(bool ok, const char *message) {
    if (!ok) { fprintf(stderr, "FAIL: %s\n", message); abort(); }
}
void *allocateFrame(size_t size) { void *p = malloc(size); if (p) ++allocated; return p; }
void freeFrame(void *p) { if (p) ++freed; free(p); }
void setInt(const char *port, const char *name, int value) {
    asynInt32Client client(port, 0, name);
    check(client.write(value) == asynSuccess, name);
}
class Source : public asynNDArrayDriver {
public:
    Source() : asynNDArrayDriver("shutdownSource", 1, 0, 0,
        asynGenericPointerMask, asynGenericPointerMask,
#ifdef ASYN_DESTRUCTIBLE
        ASYN_DESTRUCTIBLE,
#else
        0,
#endif
        1, 0, 0) {
        size_t dims[2] = {16, 16};
        pArrays[0] = pNDArrayPool->alloc(2, dims, NDUInt8, 0, NULL);
        check(pArrays[0] != NULL, "source allocation");
        memset(pArrays[0]->pData, 42, 256);
    }
    void publish() { doCallbacksGenericPointer(pArrays[0], NDArrayData, 0); }
};
class HeldROI : public NDPluginROI {
public:
    epicsEventId started, resume, done;
    HeldROI() : NDPluginROI("shutdownPlugin", 4, 0, "shutdownSource", 0, 0, 0, 0, 0, 1),
        started(epicsEventMustCreate(epicsEventEmpty)),
        resume(epicsEventMustCreate(epicsEventEmpty)), done(epicsEventMustCreate(epicsEventEmpty)) {}
    ~HeldROI() {
        shutdownPortDriver();
        epicsEventDestroy(started); epicsEventDestroy(resume); epicsEventDestroy(done);
    }
    void processCallbacks(NDArray *array) {
        unlock(); epicsEventSignal(started); epicsEventMustWait(resume); lock();
        NDPluginROI::processCallbacks(array);
        epicsEventSignal(done);
    }
};
}

int main(int argc, char **argv)
{
    check(argc == 2, "specify stats, pva, pva-snapshot, roi-stopped, roi-scaled or roi-source-first");
    const bool pva = strncmp(argv[1], "pva", 3) == 0;
#ifndef HAVE_PVA
    if (pva) { puts("SKIP: PVA support disabled"); return 0; }
#endif
    NDArrayPool::setDefaultFrameMemoryFunctions(allocateFrame, freeFrame);
    Source *source = new Source();
    if (strncmp(argv[1], "roi-", 4) == 0) {
        HeldROI *roi = new HeldROI();
        roi->start();
        setInt("shutdownPlugin", NDPluginDriverEnableCallbacksString, 1);
        if (strcmp(argv[1], "roi-scaled") == 0) {
            setInt("shutdownPlugin", NDPluginROIEnableScaleString, 1);
            asynFloat64Client scale("shutdownPlugin", 0, NDPluginROIScaleString);
            check(scale.write(2.0) == asynSuccess, "scale");
        }
        source->publish();
        check(epicsEventWaitWithTimeout(roi->started, 2.0) == epicsEventWaitOK, "callback started");
        source->shutdownPortDriver();
        if (strcmp(argv[1], "roi-source-first") == 0) { delete source; source = NULL; }
        epicsEventSignal(roi->resume);
        check(epicsEventWaitWithTimeout(roi->done, 2.0) == epicsEventWaitOK, "callback returned safely");
        delete roi;
        delete source;
    } else {
#ifdef ASYN_DESTRUCTIBLE
        if (pva) {
#ifdef HAVE_PVA
            (*pvar_func_NDPvaRegister)();
            check(iocshCmd("NDPvaConfigure shutdownPlugin 4 1 shutdownSource 0 "
                           "ADCORE-SHUTDOWN:Image 0 0 0 0") == 0, "configure PVA");
#endif
        } else {
            check(strcmp(argv[1], "stats") == 0, "valid mode");
            (*pvar_func_NDStatsRegister)();
            check(iocshCmd("NDStatsConfigure shutdownPlugin 4 1 shutdownSource 0 "
                           "0 0 0 0 1") == 0, "configure Stats");
        }
        setInt("shutdownPlugin", NDPluginDriverEnableCallbacksString, 1);
        setInt("shutdownPlugin", NDArrayCallbacksString, 0);
        source->publish();
        {
            asynInt32Client count("shutdownPlugin", 0, NDArrayCounterString);
            epicsInt32 frames = 0;
            for (int i = 0; i < 200 && !frames; ++i) { epicsThreadSleep(0.01); count.read(&frames); }
            check(frames == 1, "plugin received frame");
        }
        // Blocking input callbacks make publication complete before publish()
        // returns; the asynchronous queue path is tested separately above.
#ifdef HAVE_PVA
        epics::pvData::shared_vector<const uint8_t> snapshot;
        if (strcmp(argv[1], "pva-snapshot") == 0) {
            epics::pvDatabase::PVRecordPtr record = epics::pvDatabase::PVDatabase::getMaster()->findRecord("ADCORE-SHUTDOWN:Image");
            check(!!record, "published record");
            snapshot = record->getPVStructure()->getSubField<epics::pvData::PVUnion>("value")->get<epics::pvData::PVUByteArray>()->view();
        }
#endif
        epicsExitCallAtExits();
#ifdef HAVE_PVA
        if (pva) check(!epics::pvDatabase::PVDatabase::getMaster()->findRecord("ADCORE-SHUTDOWN:Image"), "published record removed");
        if (!snapshot.empty()) {
            check(snapshot.size() == 256 && snapshot[0] == 42, "late snapshot remains valid");
            check(freed == allocated - 1, "only snapshot buffer retained");
            snapshot = epics::pvData::shared_vector<const uint8_t>();
        }
#endif
#else
        delete source;
        puts("SKIP: automatic plugin destruction requires asyn R4-45");
#endif
    }
    check(allocated > 0 && allocated == freed, "all frame buffers freed");
    NDArrayPool::setDefaultFrameMemoryFunctions(malloc, free);
    puts("PASS: plugin shutdown and complete buffer cleanup");
    return 0;
}
