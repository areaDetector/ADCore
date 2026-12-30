/* Each invocation owns a fresh set of asyn ports and EPICS exit hooks. */
#ifdef _WIN32
// Define Windows integer types before libjpeg's compatibility typedefs.
#include <basetsd.h>
#endif
#include <atomic>
#include <thread>
#include <vector>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <asynPortClient.h>
#include <epicsEvent.h>
#include <epicsThread.h>
#include <NDPluginAttribute.h>
#include <NDPluginAttrPlot.h>
#include <NDPluginCircularBuff.h>
#include <NDPluginCodec.h>
#include <NDPluginColorConvert.h>
#include <NDPluginFFT.h>
#include <NDPluginGather.h>
#include <NDPluginOverlay.h>
#include <NDPluginProcess.h>
#include <NDPluginROI.h>
#include <NDPluginROIStat.h>
#include <NDPluginScatter.h>
#include <NDPluginStdArrays.h>
#include <NDPluginTimeSeries.h>
#include <NDPluginTransform.h>
#include <NDPosPlugin.h>
#include <NDFileNull.h>
#ifdef HAVE_HDF5
#include <NDFileHDF5.h>
#endif
#ifdef HAVE_TIFF
#include <NDFileTIFF.h>
#endif
#ifdef HAVE_JPEG
#include <NDFileJPEG.h>
#endif
#ifdef HAVE_NETCDF
#include <NDFileNetCDF.h>
#endif
#ifdef HAVE_NEXUS
#include <NDFileNexus.h>
#endif
#ifdef HAVE_GRAPHICSMAGICK
#include <NDFileMagick.h>
#endif
#ifdef HAVE_JSON
#include <NDPluginBadPixel.h>
#endif
#ifdef HAVE_PVA
#include <NDPluginPva.h>
#endif
#ifdef HAVE_PVXS
#include <NDPluginPvxs.h>
extern "C" void (*pvar_func_pvxsBaseRegistrar)(void);
#endif

namespace {
std::atomic<int> allocated(0), freed(0);
const char *sourcePort = "auditSource", *pluginPort = "auditPlugin";
void check(bool ok, const char *message) {
    if (!ok) { fprintf(stderr, "FAIL: %s (allocated=%d freed=%d)\n", message, allocated.load(), freed.load()); abort(); }
}
void *allocateFrame(size_t size) { void *p = malloc(size); if (p) ++allocated; return p; }
void freeFrame(void *p) { if (p) ++freed; free(p); }
asynStatus writeInt(const char *name, int value) {
    asynInt32Client client(pluginPort, 0, name);
    return client.write(value);
}
void setInt(const char *name, int value) { check(writeInt(name, value) == asynSuccess, name); }
void setString(const char *name, const char *value) {
    asynOctetClient client(pluginPort, 0, name); size_t actual = 0;
    check(client.write(value, strlen(value), &actual) == asynSuccess, name);
}
class Source : public asynNDArrayDriver {
public:
    Source() : asynNDArrayDriver(sourcePort, 1, 0, 0,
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
struct Gate {
    epicsEvent started, resume, done, disconnected;
    std::atomic<int> callbacks, opened, closed;
    bool hold;
    Gate(bool pause) : started(epicsEventEmpty), resume(epicsEventEmpty), done(epicsEventEmpty),
        disconnected(epicsEventEmpty), callbacks(0), opened(0), closed(0), hold(pause) {}
};
template <class Plugin> class HeldPlugin : public Plugin {
    Gate &gate_;
public:
    template <typename... Args> HeldPlugin(Gate &gate, Args... args) : Plugin(args...), gate_(gate) {}
    ~HeldPlugin() { this->shutdownPortDriver(); }
    asynStatus setArrayInterrupt(int enabled) {
        asynStatus status = Plugin::setArrayInterrupt(enabled);
        if (!enabled) gate_.disconnected.signal();
        return status;
    }
    void processCallbacks(NDArray *array) {
        if (gate_.hold) {
            gate_.hold = false;
            this->unlock(); gate_.started.signal(); gate_.resume.wait(); this->lock();
        }
        Plugin::processCallbacks(array);
        ++gate_.callbacks;
        gate_.done.signal();
    }
};
template <class Plugin> class HeldFilePlugin : public HeldPlugin<Plugin> {
    Gate &gate_;
public:
    template <typename... Args> HeldFilePlugin(Gate &gate, Args... args)
        : HeldPlugin<Plugin>(gate, args...), gate_(gate) {}
    ~HeldFilePlugin() { this->shutdownPortDriver(); }
    asynStatus openFile(const char *name, NDFileOpenMode_t mode, NDArray *array) {
        asynStatus status = Plugin::openFile(name, mode, array);
        if (status == asynSuccess) ++gate_.opened;
        return status;
    }
    asynStatus closeFile() {
        check(gate_.opened == gate_.closed + 1, "close only an open file");
        ++gate_.closed;
        return Plugin::closeFile();
    }
};
NDPluginDriver *createPlugin(const char *name, int blocking, Gate &gate) {
#define COMMON pluginPort, 4, blocking, sourcePort, 0
#define SIMPLE(TYPE) new HeldPlugin<TYPE>(gate, COMMON, 0, size_t(0), 0, 0)
#define THREADED(TYPE) new HeldPlugin<TYPE>(gate, COMMON, 0, size_t(0), 0, 0, 1)
    if (!strcmp(name, "transform")) return THREADED(NDPluginTransform);
    if (!strcmp(name, "overlay")) return new HeldPlugin<NDPluginOverlay>(gate, COMMON, 1, 0, size_t(0), 0, 0, 1);
    if (!strcmp(name, "color")) return THREADED(NDPluginColorConvert);
    if (!strcmp(name, "attribute")) return new HeldPlugin<NDPluginAttribute>(gate, COMMON, 2, 0, size_t(0), 0, 0);
    if (!strcmp(name, "fft")) return THREADED(NDPluginFFT);
    if (!strcmp(name, "process")) return SIMPLE(NDPluginProcess);
    if (!strcmp(name, "circular")) return SIMPLE(NDPluginCircularBuff);
    if (!strcmp(name, "scatter")) return SIMPLE(NDPluginScatter);
    if (!strcmp(name, "gather")) return new HeldPlugin<NDPluginGather>(gate, pluginPort, 4, blocking, 2, 0, size_t(0), 0, 0);
    if (!strcmp(name, "roi")) return THREADED(NDPluginROI);
    if (!strcmp(name, "roistat")) return new HeldPlugin<NDPluginROIStat>(gate, COMMON, 2, 0, size_t(0), 0, 0, 1);
    if (!strcmp(name, "stdarrays")) return THREADED(NDPluginStdArrays);
    if (!strcmp(name, "timeseries")) return new HeldPlugin<NDPluginTimeSeries>(gate, COMMON, 16, 0, size_t(0), 0, 0);
    if (!strcmp(name, "codec")) return THREADED(NDPluginCodec);
    if (!strcmp(name, "position")) return SIMPLE(NDPosPlugin);
    if (!strcmp(name, "attrplot")) {
        HeldPlugin<NDPluginAttrPlot> *plugin = new HeldPlugin<NDPluginAttrPlot>(gate,
            pluginPort, 2, 16, 1, sourcePort, 0, 4, blocking, 0, 0);
        plugin->start_expose();
        return plugin;
    }
    if (!strcmp(name, "file")) return new HeldFilePlugin<NDFileNull>(gate, COMMON, 0, 0);
#ifdef HAVE_HDF5
    if (!strcmp(name, "file-hdf5")) return new HeldFilePlugin<NDFileHDF5>(gate, COMMON, 0, 0);
#endif
#ifdef HAVE_TIFF
    if (!strcmp(name, "file-tiff")) return new HeldFilePlugin<NDFileTIFF>(gate, COMMON, 0, 0);
#endif
#ifdef HAVE_JPEG
    if (!strcmp(name, "file-jpeg")) return new HeldFilePlugin<NDFileJPEG>(gate, COMMON, 0, 0);
#endif
#ifdef HAVE_NETCDF
    if (!strcmp(name, "file-netcdf")) return new HeldFilePlugin<NDFileNetCDF>(gate, COMMON, 0, 0);
#endif
#ifdef HAVE_NEXUS
    if (!strcmp(name, "file-nexus")) return new HeldFilePlugin<NDFileNexus>(gate, COMMON, 0, 0);
#endif
#ifdef HAVE_GRAPHICSMAGICK
    if (!strcmp(name, "file-magick")) {
        // Direct construction bypasses the initialization in NDFileMagickConfigure.
        Magick::InitializeMagick(NULL);
        return new HeldFilePlugin<NDFileMagick>(gate, COMMON, 0, 0);
    }
#endif
#ifdef HAVE_JSON
    if (!strcmp(name, "badpixel")) return THREADED(NDPluginBadPixel);
#endif
#ifdef HAVE_PVA
    if (!strcmp(name, "pva")) return new HeldPlugin<NDPluginPva>(gate, COMMON, "ADCORE-AUDIT:Image", 0, size_t(0), 0, 0);
#endif
#ifdef HAVE_PVXS
    if (!strcmp(name, "pvxs")) return new HeldPlugin<NDPluginPvxs>(gate, COMMON, "ADCORE-AUDIT:Image", 0, size_t(0), 0, 0);
#endif
#undef THREADED
#undef SIMPLE
#undef COMMON
    return NULL;
}
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--list")) {
        puts("transform overlay color attribute fft process circular scatter gather roi roistat stdarrays timeseries codec position attrplot file");
#ifdef HAVE_JSON
        puts("badpixel");
#endif
#ifdef HAVE_PVA
        puts("pva");
#endif
#ifdef HAVE_PVXS
        puts("pvxs");
#endif
#ifdef HAVE_HDF5
        puts("file-hdf5");
#endif
#ifdef HAVE_TIFF
        puts("file-tiff");
#endif
#ifdef HAVE_JPEG
        puts("file-jpeg");
#endif
#ifdef HAVE_NETCDF
        puts("file-netcdf");
#endif
#ifdef HAVE_NEXUS
        puts("file-nexus");
#endif
#ifdef HAVE_GRAPHICSMAGICK
        puts("file-magick");
#endif
        return 0;
    }
    check(argc == 3, "specify plugin and shutdown mode");
    const char *name = argv[1], *mode = argv[2];
    const char *outputFile = !strcmp(name, "file-magick") ? "shutdown-image.png" : "shutdown-image";
    bool capture = !strcmp(mode, "capture") || !strcmp(mode, "capture-source-first");
    bool queuedStream = !strcmp(mode, "stream-queued");
    bool stoppedStream = !strcmp(mode, "stream-stopped");
    bool stream = !strcmp(mode, "stream") || queuedStream || stoppedStream;
    bool cacheStopped = !strcmp(mode, "cache-stopped");
    bool blocking = !strcmp(mode, "blocking-stopped") || capture || (stream && !queuedStream) || cacheStopped;
    bool queued = !strcmp(mode, "queued") || queuedStream;
    bool live = !strcmp(mode, "live") || !strcmp(mode, "disabled") || queued;
    check(live || blocking || !strcmp(mode, "stopped") || !strcmp(mode, "source-first"), "valid mode");
    NDArrayPool::setDefaultFrameMemoryFunctions(allocateFrame, freeFrame);
#ifdef HAVE_PVXS
    if (!strcmp(name, "pvxs")) pvar_func_pvxsBaseRegistrar();
#endif
    Source *source = new Source();
    Gate gate(!blocking && !queuedStream);
    NDPluginDriver *plugin = createPlugin(name, blocking, gate);
    if (!plugin) {
        delete source;
        check(!strcmp(name, "pva") || !strcmp(name, "pvxs") || !strcmp(name, "badpixel") || !strncmp(name, "file-", 5), "known optional plugin");
        printf("SKIP: plugin %s unavailable\n", name);
        return 0;
    }
    if (!strcmp(name, "gather") || !strcmp(name, "attrplot"))
        setString(NDPluginDriverArrayPortString, sourcePort);
    if (!strcmp(name, "color")) setInt(NDPluginColorConvertColorModeOutString, NDColorModeRGB1);
#ifdef HAVE_ZLIB
    if (!strcmp(name, "codec")) setInt(NDCodecCompressorString, NDCODEC_ZLIB);
#endif
    if (!strcmp(name, "process")) {
        setInt(NDPluginProcessDataTypeString, -1);
        setInt(NDPluginProcessEnableFilterString, 1);
        setInt(NDPluginProcessNumFilterString, 2);
    }
    if (!strcmp(name, "circular")) {
        setInt(NDCircBuffPreTriggerString, 2);
        setInt(NDCircBuffControlString, 1);
    }
    if (!strcmp(name, "timeseries")) {
        setInt(TSNumPointsString, 1);
        setInt(TSAcquireString, 1);
    }
    if (!strcmp(name, "fft")) {
        setInt(FFTNumAverageString, 1);
        setInt(FFTResetAverageString, 1);
    }
    if (!strcmp(name, "position")) {
        setString(str_NDPos_Filename, "<pos_layout><dimension name=\"x\"/><positions><position x=\"1\"/></positions></pos_layout>");
        setInt(str_NDPos_Running, 1);
    }
    plugin->start();
    setInt(NDPluginDriverEnableCallbacksString, 1);
    setInt(NDArrayCallbacksString, 1);
    if (capture || stream) {
        check(!strncmp(name, "file", 4), "file lifecycle mode requires a file plugin");
        source->publish();
        check(gate.done.wait(3.0), "file plugin warmup completed");
        if (stream) {
            setString(NDFilePathString, "./");
            setString(NDFileNameString, "shutdown-image");
            setString(NDFileTemplateString, !strcmp(name, "file-magick") ? "%s%s.png" : "%s%s");
            setInt(NDAutoIncrementString, 0);
#ifdef HAVE_NEXUS
            if (!strcmp(name, "file-nexus")) {
                FILE *layout = fopen("shutdown-layout.xml", "w");
                check(layout != NULL, "create NeXus layout");
                fputs("<NXroot><NXentry name=\"entry\"><NXdata name=\"data\">"
                      "<data type=\"pArray\"/></NXdata></NXentry></NXroot>", layout);
                check(fclose(layout) == 0, "write NeXus layout");
                setString(NDFileNexusTemplatePathString, "./");
                setString(NDFileNexusTemplateFileString, "shutdown-layout.xml");
            }
#endif
        }
        setInt(NDFileWriteModeString, stream ? NDFileModeStream : NDFileModeCapture);
        setInt(NDFileNumCaptureString, 3);
        setInt(NDAutoSaveString, 0);
        setInt(NDFileCaptureString, 1);
        if (stream && static_cast<NDPluginFile *>(plugin)->supportsMultipleArrays)
            check(gate.opened == 1 && gate.closed == 0, "stream leaves a file open for shutdown");
        if (queuedStream) gate.hold = true;
    }
    if (!strcmp(mode, "blocking-stopped")) source->pNDArrayPool->stopAllocations();
    source->publish();
    std::thread shutdown;
    if (!blocking) {
        check(gate.started.wait(3.0), "callback entered");
        if (queued) {
            for (int i = 0; i < 3; ++i) source->publish();
            gate.disconnected.tryWait();
            shutdown = std::thread([plugin]() { plugin->shutdownPortDriver(); });
            check(gate.disconnected.wait(3.0), "shutdown disconnected input");
        }
        if (!live) source->shutdownPortDriver();
        if (!strcmp(mode, "source-first")) { delete source; source = NULL; }
        gate.resume.signal();
    }
    check(gate.done.wait(3.0), "callback completed");
    if (queued) {
        shutdown.join();
        check(gate.callbacks == (queuedStream ? 2 : 1), "queued arrays discarded during shutdown");
    }
    if (!strcmp(mode, "disabled")) setInt(NDPluginDriverEnableCallbacksString, 0);
    if (!strcmp(name, "process") && (live || cacheStopped) && !queued) {
        setInt(NDPluginProcessSaveBackgroundString, 1);
        setInt(NDPluginProcessSaveFlatFieldString, 1);
    }
    if (cacheStopped) {
        source->pNDArrayPool->stopAllocations();
        if (!strcmp(name, "process")) {
            check(writeInt(NDPluginProcessSaveBackgroundString, 1) == asynError, "background allocation failure reported");
            check(writeInt(NDPluginProcessSaveFlatFieldString, 1) == asynError, "flat-field allocation failure reported");
        } else {
            check(!strcmp(name, "timeseries"), "cache mode requires Process or TimeSeries");
            check(writeInt(TSReadString, 1) == asynError, "time-series output allocation failure reported");
            check(writeInt(TSReadString, 1) == asynError, "repeated failed read remains safe");
            check(writeInt(TSNumPointsString, 2) == asynError, "time-series resize failure reported");
            setInt(TSAcquireString, 1);
        }
    }
    if (!strcmp(mode, "capture-source-first")) { delete source; source = NULL; }
    if (!strcmp(name, "process") && !live && !cacheStopped) {
        check(writeInt(NDPluginProcessSaveBackgroundString, 1) == asynSuccess, "no cached output to save");
    }
    if (stoppedStream) {
        setInt(NDFileCaptureString, 0);
        check(gate.opened == gate.closed, "explicit stream stop closed the file");
    }
    plugin->shutdownPortDriver();
    check(gate.opened == gate.closed, "shutdown closed every successfully opened file");
    int closed = gate.closed.load();
    plugin->shutdownPortDriver();
    check(gate.closed == closed, "repeated shutdown did not close the file again");
    if (stream) {
        check(gate.opened > 0, "stream opened a file");
        int status = -1;
        { asynInt32Client client(pluginPort, 0, NDFileWriteStatusString); check(client.read(&status) == asynSuccess, "file status readable"); }
        check(status == NDFileWriteOK, "stream closed without errors");
        FILE *file = fopen(outputFile, "rb");
        check(file != NULL, "stream output exists");
        check(fseek(file, 0, SEEK_END) == 0 && ftell(file) > 0, "stream output is nonempty");
        fclose(file);
#ifdef HAVE_HDF5
        if (!strcmp(name, "file-hdf5") || !strcmp(name, "file-nexus")) {
            check(H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_FILE) == 0, "HDF5 writer closed");
            hid_t saved = H5Fopen(outputFile, H5F_ACC_RDONLY, H5P_DEFAULT);
            check(saved >= 0, "HDF5 output readable");
            hid_t data = H5Dopen2(saved, "/entry/data/data", H5P_DEFAULT);
            check(data >= 0, "HDF5 image dataset exists");
            hid_t space = H5Dget_space(data);
            // NeXus preallocates all three capture slots; only the first is written.
            size_t points = !strcmp(name, "file-nexus") ? 3 * 256 : 256;
            check(H5Sget_simple_extent_npoints(space) == hssize_t(points), "HDF5 saved frame size");
            std::vector<unsigned char> pixels(points);
            check(H5Dread(data, H5T_NATIVE_UCHAR, H5S_ALL, H5S_ALL, H5P_DEFAULT, pixels.data()) >= 0, "HDF5 saved frame readable");
            for (int i = 0; i < 256; ++i) check(pixels[i] == 42, "HDF5 saved pixels preserved");
            H5Sclose(space); H5Dclose(data); H5Fclose(saved);
        }
#endif
    }
    delete plugin;
    check(gate.closed == closed, "destruction after shutdown did not close the file again");
    delete source;
    check(allocated.load() > 0 && allocated.load() == freed.load(), "all frame buffers freed");
    NDArrayPool::setDefaultFrameMemoryFunctions(malloc, free);
    printf("PASS: %s %s; %d buffers freed\n", name, mode, freed.load());
    return 0;
}
