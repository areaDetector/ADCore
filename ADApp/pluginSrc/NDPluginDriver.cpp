/*
 * NDPluginDriver.cpp
 *
 * Asyn driver for callbacks to save area detector data to files.
 *
 * Author: Mark Rivers
 *
 * Created April 5, 2008
 */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

#include <epicsMessageQueue.h>
#include <cantProceed.h>

#include "NDPluginDriver.h"
#include "throttler.h"

#include <epicsExport.h>

typedef enum {
    ToThreadMessageData,
    ToThreadMessageExit
} ToThreadMessageType_t;

typedef struct {
    ToThreadMessageType_t messageType;
    NDArray *pArray;
} ToThreadMessage_t;

typedef enum {
    FromThreadMessageEnter,
    FromThreadMessageExit
} FromThreadMessageType_t;

typedef struct {
    FromThreadMessageType_t messageType;
    epicsThreadId threadId;
} FromThreadMessage_t;

static const char *driverName="NDPluginDriver";

sortedListElement::sortedListElement(NDArray *pArray, epicsTimeStamp time)
    : pArray_(pArray), insertionTime_(time) {}

static void sortingTaskC(void *drvPvt)
{
    NDPluginDriver *pPvt = (NDPluginDriver *)drvPvt;

    pPvt->sortingTask();
}

/** Constructor for NDPluginDriver; most parameters are simply passed to asynNDArrayDriver::asynNDArrayDriver.
  * After calling the base class constructor this method creates a thread to execute the NDArray callbacks,
  * and sets reasonable default values for all of the parameters defined in NDPluginDriver.h.
  * \param[in] portName The name of the asyn port driver to be created.
  * \param[in] queueSize The number of NDArrays that the input queue for this plugin can hold when
  *            NDPluginDriverBlockingCallbacks=0.  Larger queues can decrease the number of dropped arrays,
  *            at the expense of more NDArray buffers being allocated from the underlying driver's NDArrayPool.
  * \param[in] blockingCallbacks Initial setting for the NDPluginDriverBlockingCallbacks flag.
  *            0=callbacks are queued and executed by the callback thread; 1 callbacks execute in the thread
  *            of the driver doing the callbacks.
  * \param[in] NDArrayPort Name of asyn port driver for initial source of NDArray callbacks.
  * \param[in] NDArrayAddr asyn port driver address for initial source of NDArray callbacks.
  * \param[in] maxAddr The maximum  number of asyn addr addresses this driver supports. 1 is minimum.
  * \param[in] maxBuffers The maximum number of NDArray buffers that the NDArrayPool for this driver is
  *            allowed to allocate. Set this to 0 to allow an unlimited number of buffers.
  * \param[in] maxMemory The maximum amount of memory that the NDArrayPool for this driver is
  *            allowed to allocate. Set this to 0 to allow an unlimited amount of memory.
  * \param[in] interfaceMask Bit mask defining the asyn interfaces that this driver supports.
  * \param[in] interruptMask Bit mask definining the asyn interfaces that can generate interrupts (callbacks)
  * \param[in] asynFlags Flags when creating the asyn port driver; includes ASYN_CANBLOCK and ASYN_MULTIDEVICE.
  * \param[in] autoConnect The autoConnect flag for the asyn port driver.
  * \param[in] priority The thread priority for the asyn port driver thread if ASYN_CANBLOCK is set in asynFlags.
  *            This value should also be used for any other threads this object creates.
  * \param[in] stackSize The stack size for the asyn port driver thread if ASYN_CANBLOCK is set in asynFlags.
  *            This value should also be used for any other threads this object creates.
  * \param[in] maxThreads The maximum number of threads this plugin is allowed to use.
  * \param[in] compressionAware true if the plugin can handle compressed input arrays, false if not.
  */
NDPluginDriver::NDPluginDriver(const char *portName, int queueSize, int blockingCallbacks,
                               const char *NDArrayPort, int NDArrayAddr, int maxAddr,
                               int maxBuffers, size_t maxMemory, int interfaceMask, int interruptMask,
                               int asynFlags, int autoConnect, int priority, int stackSize, int maxThreads,
                               bool compressionAware)

    : asynNDArrayDriver(portName, maxAddr, maxBuffers, maxMemory,
          interfaceMask | asynInt32Mask | asynFloat64Mask | asynOctetMask | asynInt32ArrayMask | asynDrvUserMask,
          interruptMask | asynInt32Mask | asynFloat64Mask | asynOctetMask | asynInt32ArrayMask,
          asynFlags, autoConnect, priority, stackSize),
    pPrevInputArray_(0),
    pluginStarted_(false),
    shuttingDown_(false),
    firstOutputArray_(true),
    pToThreadMsgQ_(NULL),
    pFromThreadMsgQ_(NULL),
    prevUniqueId_(-1000),
    sortingThreadId_(0),
    compressionAware_(compressionAware),
    throttler_(new Throttler()),
    sortingThreadEvent_(NULL),
    sortingThreadDone_(NULL),
    sortingThreadRun_(false)
{
    asynUser *pasynUser;
    //static const char *functionName = "NDPluginDriver";

    lock();

    /* Initialize some members to 0 */
    memset(&this->lastProcessTime_, 0, sizeof(this->lastProcessTime_));
    memset(&this->dimsPrev_, 0, sizeof(this->dimsPrev_));
    this->pasynGenericPointer_ = NULL;
    this->asynGenericPointerPvt_ = NULL;
    this->asynGenericPointerInterruptPvt_ = NULL;
    this->connectedToArrayPort_ = false;
    this->sortingThreadEvent_ = epicsEventCreate(epicsEventEmpty);
    this->sortingThreadDone_ = epicsEventCreate(epicsEventEmpty);

    if (maxThreads < 1) maxThreads = 1;

    /* Create asynUser for communicating with NDArray port */
    pasynUser = pasynManager->createAsynUser(0, 0);
    pasynUser->userPvt = this;
    this->pasynUserGenericPointer_ = pasynUser;
    this->pasynUserGenericPointer_->reason = NDArrayData;

    createParam(NDPluginDriverArrayPortString,         asynParamOctet, &NDPluginDriverArrayPort);
    createParam(NDPluginDriverArrayAddrString,         asynParamInt32, &NDPluginDriverArrayAddr);
    createParam(NDPluginDriverPluginTypeString,        asynParamOctet, &NDPluginDriverPluginType);
    createParam(NDPluginDriverDroppedArraysString,     asynParamInt32, &NDPluginDriverDroppedArrays);
    createParam(NDPluginDriverQueueSizeString,         asynParamInt32, &NDPluginDriverQueueSize);
    createParam(NDPluginDriverQueueFreeString,         asynParamInt32, &NDPluginDriverQueueFree);
    createParam(NDPluginDriverClearQueueString,        asynParamInt32, &NDPluginDriverClearQueue);
    createParam(NDPluginDriverClearQueueOnDisableString, asynParamInt32, &NDPluginDriverClearQueueOnDisable);
    createParam(NDPluginDriverMaxThreadsString,        asynParamInt32, &NDPluginDriverMaxThreads);
    createParam(NDPluginDriverNumThreadsString,        asynParamInt32, &NDPluginDriverNumThreads);
    createParam(NDPluginDriverSortModeString,          asynParamInt32, &NDPluginDriverSortMode);
    createParam(NDPluginDriverSortTimeString,          asynParamFloat64, &NDPluginDriverSortTime);
    createParam(NDPluginDriverSortSizeString,          asynParamInt32, &NDPluginDriverSortSize);
    createParam(NDPluginDriverSortFreeString,          asynParamInt32, &NDPluginDriverSortFree);
    createParam(NDPluginDriverDisorderedArraysString,  asynParamInt32, &NDPluginDriverDisorderedArrays);
    createParam(NDPluginDriverDroppedOutputArraysString,  asynParamInt32, &NDPluginDriverDroppedOutputArrays);
    createParam(NDPluginDriverEnableCallbacksString,   asynParamInt32, &NDPluginDriverEnableCallbacks);
    createParam(NDPluginDriverBlockingCallbacksString, asynParamInt32, &NDPluginDriverBlockingCallbacks);
    createParam(NDPluginDriverProcessPluginString,     asynParamInt32, &NDPluginDriverProcessPlugin);
    createParam(NDPluginDriverExecutionTimeString,     asynParamFloat64, &NDPluginDriverExecutionTime);
    createParam(NDPluginDriverMinCallbackTimeString,   asynParamFloat64, &NDPluginDriverMinCallbackTime);
    createParam(NDPluginDriverMaxByteRateString,       asynParamFloat64, &NDPluginDriverMaxByteRate);

    /* Here we set the values of read-only parameters and of read/write parameters that cannot
     * or should not get their values from the database.  Note that values set here will override
     * those in the database for output records because if asyn device support reads a value from
     * the driver with no error during initialization then it sets the output record to that value.
     * If a value is not set here then the read request will return an error (uninitialized).
     * Values set here will be overridden by values from save/restore if they exist. */
    setStringParam (NDPluginDriverArrayPort, NDArrayPort);
    setIntegerParam(NDPluginDriverArrayAddr, NDArrayAddr);
    setIntegerParam(NDPluginDriverDroppedArrays, 0);
    setIntegerParam(NDPluginDriverDroppedOutputArrays, 0);
    setIntegerParam(NDPluginDriverQueueSize, queueSize);
    setIntegerParam(NDPluginDriverQueueFree, queueSize);
    setIntegerParam(NDPluginDriverClearQueue, 0);
    setIntegerParam(NDPluginDriverClearQueueOnDisable, 0);
    setIntegerParam(NDPluginDriverMaxThreads, maxThreads);
    setIntegerParam(NDPluginDriverNumThreads, 1);
    setIntegerParam(NDPluginDriverBlockingCallbacks, blockingCallbacks);

    /* Create the callback threads, unless blocking callbacks are disabled with
     * the blockingCallbacks argument here. Even then, if they are enabled
     * subsequently, we will create the threads then. */
    if (!blockingCallbacks) {
        createCallbackThreads();
    }

    unlock();
}

// When the plugin subclass is destructible, this function will be called at IOC
// shutdown.
void NDPluginDriver::shutdownPortDriver() {
    asynPrint(pasynUserSelf, ASYN_TRACE_FLOW, "%s shutting down\n", driverName);

    this->lock();
    if (shuttingDown_) {
        this->unlock();
        return;
    }
    shuttingDown_ = true;
    sortingThreadRun_ = false;
    if (sortingThreadId_ != 0) epicsEventSignal(sortingThreadEvent_);
    this->unlock();

    // Blocking plugins also register an interrupt user, even without a queue.
    setArrayInterrupt(0);

    // Most methods in NDPluginDriver expect to be called with the asynPortDriver mutex locked.
    // Shutdown does not, the mutex should be unlocked before it is called.
    // We lock the mutex because deleteCallbackThreads expects it to be held, but then
    // unlocked it because the mutex is deleted in the asynPortDriver destructor and the
    // mutex must be unlocked before deleting it.
    this->lock();
    deleteCallbackThreads();

    if (sortingThreadId_ != 0) {
        this->unlock();
        epicsEventWait(sortingThreadDone_);
        this->lock();
        sortingThreadId_ = 0;
    }
    while (!sortedNDArrayList_.empty()) {
        std::multiset<sortedListElement>::iterator it = sortedNDArrayList_.begin();
        it->pArray_->release();
        sortedNDArrayList_.erase(it);
    }
    if (pPrevInputArray_) {
        pPrevInputArray_->release();
        pPrevInputArray_ = NULL;
    }
    this->unlock();

    asynNDArrayDriver::shutdownPortDriver();
}

NDPluginDriver::~NDPluginDriver()
{
    // If the driver subclass is not destructible, or asyn is old, or we are not
    // in an IOC (e.g. unit tests), we need to call shutdown ourselves.
    // On newer versions of asyn, we could check with needsShutdown() to see if
    // shutdown has already been done, be we don't want to rely on that.
    if (!shuttingDown_)
        shutdownPortDriver();

    delete throttler_;
    epicsEventDestroy(sortingThreadEvent_);
    epicsEventDestroy(sortingThreadDone_);
}

/** Method that is normally called at the beginning of the processCallbacks
  * method in derived classes.
  * \param[in] pArray  The NDArray from the callback.
  *
  * This method takes care of some bookkeeping for callbacks, updating parameters
  * from data in the class and in the NDArray.  It does asynInt32Array callbacks
  * for the dimensions array if the dimensions of the NDArray data have changed. */
void NDPluginDriver::beginProcessCallbacks(NDArray *pArray)
{
    int arrayCounter;
    int i, dimsChanged;
    int size;
    NDAttribute *pAttribute;
    int colorMode=NDColorModeMono, bayerPattern=NDBayerRGGB;
    //static const char *functionName="beginProcessCallbacks";

    pAttribute = pArray->pAttributeList->find("ColorMode");
    if (pAttribute) pAttribute->getValue(NDAttrInt32, &colorMode);
    pAttribute = pArray->pAttributeList->find("BayerPattern");
    if (pAttribute) pAttribute->getValue(NDAttrInt32, &bayerPattern);

    getIntegerParam(NDArrayCounter, &arrayCounter);
    arrayCounter++;
    setIntegerParam(NDArrayCounter, arrayCounter);
    setIntegerParam(NDNDimensions, pArray->ndims);
    setIntegerParam(NDDataType, pArray->dataType);
    setIntegerParam(NDColorMode, colorMode);
    setIntegerParam(NDBayerPattern, bayerPattern);
    setStringParam(NDCodec, pArray->codec.name);
    setIntegerParam(NDCompressedSize, (int)pArray->compressedSize);
    setIntegerParam(NDUniqueId, pArray->uniqueId);
    setTimeStamp(&pArray->epicsTS);
    setDoubleParam(NDTimeStamp, pArray->timeStamp);
    setIntegerParam(NDEpicsTSSec, pArray->epicsTS.secPastEpoch);
    setIntegerParam(NDEpicsTSNsec, pArray->epicsTS.nsec);
    /* See if the array dimensions have changed.  If so then do callbacks on them. */
    for (i=0, dimsChanged=0; i<ND_ARRAY_MAX_DIMS; i++) {
        size = (int)pArray->dims[i].size;
        if (i >= pArray->ndims) size = 0;
        if (size != this->dimsPrev_[i]) {
            this->dimsPrev_[i] = size;
            dimsChanged = 1;
        }
    }
    if (dimsChanged) {
        doCallbacksInt32Array(this->dimsPrev_, ND_ARRAY_MAX_DIMS, NDDimensions, 0);
    }
    // Save a pointer to the input array for use by ProcessPlugin
    if (pPrevInputArray_) pPrevInputArray_->release();
    pArray->reserve();
    pPrevInputArray_ = pArray;
}

/** Method that is normally called at the end of the processCallbacks())
  * method in derived classes.
  * \param[in] pArray  The NDArray from the callback.
  * \param[in] copyArray This flag should be true if pArray is the original array passed to processCallbacks().
  *            It must be false if the derived class if pArray is a new NDArray that processCallbacks() created
  * \param[in] readAttributes This flag must be true if the derived class has not yet called readAttributes() for pArray.
  *
  * This method does NDArray callbacks to downstream plugins if NDArrayCallbacks is true and SortMode is Unsorted.
  * If SortMode is sorted it inserts the NDArray into the std::multilist for callbacks in SortThread().
  * It keeps track of DisorderedArrays and DroppedOutputArrays.
  * It caches the most recent NDArray in pArrays[0]. */
asynStatus NDPluginDriver::endProcessCallbacks(NDArray *pArray, bool copyArray, bool readAttributes)
{
    int arrayCallbacks;
    int callbacksSorted;
    int droppedOutputArrays;
    NDArray *pArrayOut = pArray;
    static const char *functionName = "endProcessCallbacks";

    getIntegerParam(NDArrayCallbacks, &arrayCallbacks);
    if (arrayCallbacks == 0) {
        // We don't do array callbacks but still want to cache the last array in pArrays[0]
        // If this array has not been copied then we need to increase the reference count
        if (copyArray) pArray->reserve();
        if (this->pArrays[0]) this->pArrays[0]->release();
        this->pArrays[0] = pArray;
        return asynSuccess;
    }

    getIntegerParam(NDPluginDriverSortMode, &callbacksSorted);
    getIntegerParam(NDPluginDriverDroppedOutputArrays, &droppedOutputArrays);
    if (copyArray) {
        pArrayOut = this->pNDArrayPool->copy(pArray, NULL, 1);
    }
    if (NULL != pArrayOut) {
        if (readAttributes) {
            this->getAttributes(pArrayOut->pAttributeList);
        }
        if (this->pArrays[0]) this->pArrays[0]->release();
        this->pArrays[0] = pArrayOut;
    }
    else {
        asynPrint(this->pasynUserSelf, ASYN_TRACE_ERROR,
            "%s::%s: Couldn't allocate output array. Further processing terminated.\n",
            driverName, functionName);
        return asynError;
    }

    // If this array would exceed the maximum output byte rate don't output it
    if (throttled(pArrayOut)) {
        asynPrint(pasynUserSelf, ASYN_TRACE_WARNING,
            "%s::%s maximum byte rate exceeded, dropped array uniqueId=%d\n",
            driverName, functionName, pArrayOut->uniqueId);
        droppedOutputArrays++;
        setIntegerParam(NDPluginDriverDroppedOutputArrays, droppedOutputArrays);
        return asynSuccess;
    }
    bool orderOK = (pArrayOut->uniqueId == prevUniqueId_)   ||
                   (pArrayOut->uniqueId == prevUniqueId_+1);
    if (callbacksSorted && !orderOK) {
        int sortSize;
        int listSize = (int)sortedNDArrayList_.size();
        getIntegerParam(NDPluginDriverSortSize, &sortSize);
        setIntegerParam(NDPluginDriverSortFree, sortSize-listSize);
        if (listSize >= sortSize) {
            asynPrint(pasynUserSelf, ASYN_TRACE_WARNING,
                "%s::%s std::multilist size exceeded, dropped array uniqueId=%d\n",
                driverName, functionName, pArrayOut->uniqueId);
            droppedOutputArrays++;
            setIntegerParam(NDPluginDriverDroppedOutputArrays, droppedOutputArrays);
        } else {
            epicsTimeStamp now;
            epicsTimeGetCurrent(&now);
            pArrayOut->reserve();
            sortedNDArrayList_.insert(sortedListElement(pArrayOut, now));
        }
    } else {
        doCallbacksGenericPointer(pArrayOut, NDArrayData, 0);
        if (!firstOutputArray_ && !orderOK) {
            int disorderedArrays;
            getIntegerParam(NDPluginDriverDisorderedArrays, &disorderedArrays);
            disorderedArrays++;
            setIntegerParam(NDPluginDriverDisorderedArrays, disorderedArrays);
            asynPrint(pasynUserSelf, ASYN_TRACE_WARNING,
                "%s::%s disordered array found uniqueId=%d, prevUniqueId_=%d, orderOK=%d, disorderedArrays=%d\n",
                driverName, functionName, pArrayOut->uniqueId, prevUniqueId_, orderOK, disorderedArrays);
        }
        firstOutputArray_ = false;
        prevUniqueId_ = pArrayOut->uniqueId;
    }
    return asynSuccess;
}


extern "C" {static void driverCallback(void *drvPvt, asynUser *pasynUser, void *genericPointer)
{
    NDPluginDriver *pNDPluginDriver = (NDPluginDriver *)drvPvt;
    pNDPluginDriver->driverCallback(pasynUser, genericPointer);
}}

/* Called with the lock held.
 * Returns true if this plugin is throttled (pArray should be dropped),
 * false otherwise. */
bool NDPluginDriver::throttled(NDArray *pArray)
{
    double needed;
    double maxByteRate;

    getDoubleParam(NDPluginDriverMaxByteRate, &maxByteRate);
    if (maxByteRate == 0) return false;

    if (pArray->codec.empty()) {
        NDArrayInfo info;
        pArray->getInfo(&info);
        needed = (double)info.totalBytes;
    } else {
        needed = (double)pArray->compressedSize;
    }
    return !throttler_->tryTake(needed);
}

/** Method that is called from the driver with a new NDArray.
  * It calls the processCallbacks function, which typically is implemented in the
  * derived class.
  * It can either do the callbacks directly (if NDPluginDriverBlockingCallbacks=1) or by queueing
  * the arrays to be processed by a background task (if NDPluginDriverBlockingCallbacks=0).
  * In the latter case arrays can be dropped if the queue is full.  This method should really
  * be private, but it must be called from a C-linkage callback function, so it must be public.
  * \param[in] pasynUser  The pasynUser from the asyn client.
  * \param[in] genericPointer The pointer to the NDArray */
void NDPluginDriver::driverCallback(asynUser *pasynUser, void *genericPointer)
{

    NDArray *pArray = (NDArray *)genericPointer;
    epicsTimeStamp tNow, tEnd;
    double minCallbackTime, deltaTime;
    int status=0;
    int blockingCallbacks;
    int droppedArrays, queueSize, queueFree;
    bool ignoreQueueFull = false;
    static const char *functionName = "driverCallback";

    this->lock();

    if (shuttingDown_) {
        this->unlock();
        return;
    }

    if (!compressionAware_ && !pArray->codec.empty()) {
        getIntegerParam(NDPluginDriverDroppedArrays, &droppedArrays);
        asynPrint(pasynUser, ASYN_TRACE_ERROR,
                  "%s::%s got compressed array and plugin is not compression aware, dropped array uniqueId=%d\n",
                  driverName, functionName, pArray->uniqueId);
        droppedArrays++;
        setIntegerParam(NDPluginDriverDroppedArrays, droppedArrays);

        callParamCallbacks();
        this->unlock();
        return;
    }

    status |= getDoubleParam(NDPluginDriverMinCallbackTime, &minCallbackTime);
    status |= getIntegerParam(NDPluginDriverBlockingCallbacks, &blockingCallbacks);
    status |= getIntegerParam(NDPluginDriverQueueSize, &queueSize);

    epicsTimeGetCurrent(&tNow);
    deltaTime = epicsTimeDiffInSeconds(&tNow, &this->lastProcessTime_);

    this->pNDArrayPool = pArray->pNDArrayPool;

    if ((minCallbackTime == 0.) || (deltaTime > minCallbackTime)) {
        if (pasynUser->auxStatus == asynOverflow) ignoreQueueFull = true;
        pasynUser->auxStatus = asynSuccess;

        /* Time to process the next array */

        /* The callbacks can operate in 2 modes: blocking or non-blocking.
         * If blocking we call processCallbacks directly, executing them
         * in the detector callback thread.
         * If non-blocking we put the array on the queue and it executes
         * in our background thread. */
        /* Update the time we last posted an array */
        epicsTimeGetCurrent(&tNow);
        memcpy(&this->lastProcessTime_, &tNow, sizeof(tNow));
        if (blockingCallbacks) {
            processCallbacks(pArray);
            epicsTimeGetCurrent(&tEnd);
            setDoubleParam(NDPluginDriverExecutionTime, epicsTimeDiffInSeconds(&tEnd, &tNow)*1e3);
        } else {
            /* Increase the reference count again on this array
             * It will be released in the background task when processing is done */
            pArray->reserve();
            /* Try to put this array on the message queue.  If there is no room then return
             * immediately. */
            ToThreadMessage_t msg = {ToThreadMessageData, pArray};
            status = pToThreadMsgQ_->trySend(&msg, sizeof(msg));
            queueFree = queueSize - pToThreadMsgQ_->pending();
            setIntegerParam(NDPluginDriverQueueFree, queueFree);
            if (status) {
                pasynUser->auxStatus = asynOverflow;
                if (!ignoreQueueFull) {
                    status |= getIntegerParam(NDPluginDriverDroppedArrays, &droppedArrays);
                    asynPrint(pasynUser, ASYN_TRACE_FLOW,
                        "%s::%s message queue full, dropped array uniqueId=%d\n",
                        driverName, functionName, pArray->uniqueId);
                    droppedArrays++;
                    status |= setIntegerParam(NDPluginDriverDroppedArrays, droppedArrays);
                }
                /* This buffer needs to be released */
                pArray->release();
            } else {
                pArray->pNDArrayPool->incrementQueuedArrayCount();
            }
        }
    }
    callParamCallbacks();
    this->unlock();
}

/** Method runs as a separate thread, waiting for NDArrays to arrive in a message queue
  * and processing them.
  * This thread is used when NDPluginDriverBlockingCallbacks=0.
  * This method should really be private, but it must be called from a
  * C-linkage callback function, so it must be public. */
void NDPluginDriver::processTask()
{
    /* This thread processes a new array when it arrives */
    int queueSize, queueFree;
    epicsTimeStamp tStart, tEnd;
    int numBytes;
    int status;
    NDArray *pArray=0;
    ToThreadMessage_t toMsg;
    FromThreadMessage_t fromMsg = {FromThreadMessageEnter, epicsThreadGetIdSelf()};
    static const char *functionName = "processTask";

    // Send event indicating that the thread has started. Must do this before taking lock.
    status = pFromThreadMsgQ_->send(&fromMsg, sizeof(fromMsg));
    if (status) {
        asynPrint(pasynUserSelf, ASYN_TRACE_ERROR,
            "%s::%s error sending enter message thread %s\n",
            driverName, functionName, epicsThreadGetNameSelf());
    }
    this->lock();
    /* Loop forever */
    while (1) {

        /* Wait for an array to arrive from the queue. Release the lock while  waiting. */
        this->unlock();
        numBytes = pToThreadMsgQ_->receive(&toMsg, sizeof(toMsg));
        if (numBytes != sizeof(toMsg)) {
            asynPrint(pasynUserSelf, ASYN_TRACE_ERROR,
                "%s::%s error reading message queue, expected size=%d, actual=%d\n",
                driverName, functionName, (int)sizeof(toMsg), numBytes);
        }
        switch (toMsg.messageType) {
            case ToThreadMessageExit:
                asynPrint(pasynUserSelf, ASYN_TRACE_FLOW,
                    "%s::%s received exit message, thread=%s\n",
                    driverName, functionName, epicsThreadGetNameSelf());
                fromMsg.messageType = FromThreadMessageExit;
                pFromThreadMsgQ_->send(&fromMsg, sizeof(fromMsg));
                return; // shutdown thread if special message
                break;
            case ToThreadMessageData:
                pArray = toMsg.pArray;
                break;
            default:
                asynPrint(pasynUserSelf, ASYN_TRACE_ERROR,
                    "%s::%s unknown message type = %d\n",
                    driverName, functionName, toMsg.messageType);
        }

        // Note: the lock must not be taken until after the thread exit logic above
        this->lock();
        epicsTimeGetCurrent(&tStart);
        getIntegerParam(NDPluginDriverQueueSize, &queueSize);
        queueFree = queueSize - pToThreadMsgQ_->pending();
        setIntegerParam(NDPluginDriverQueueFree, queueFree);

        /* Call the function that does the business of this callback.
         * This function should release the lock during time-consuming operations,
         * but of course it must not access any class data when the lock is released. */
        if (!shuttingDown_) processCallbacks(pArray);

        epicsTimeGetCurrent(&tEnd);
        setDoubleParam(NDPluginDriverExecutionTime, epicsTimeDiffInSeconds(&tEnd, &tStart)*1e3);
        pArray->pNDArrayPool->decrementQueuedArrayCount();
        callParamCallbacks();
        /* We are done with this array buffer */
        pArray->release();
    }
}

/** Register or unregister to receive asynGenericPointer (NDArray) callbacks from the driver.
  * Note: this function must be called with the lock released, otherwise a deadlock can occur
  * in the call to cancelInterruptUser.
  * \param[in] enableCallbacks 1 to enable callbacks, 0 to disable callbacks */
asynStatus NDPluginDriver::setArrayInterrupt(int enableCallbacks)
{
    asynStatus status = asynSuccess;
    static const char *functionName = "setArrayInterrupt";

    if (enableCallbacks && connectedToArrayPort_ && !this->asynGenericPointerInterruptPvt_) {
        status = this->pasynGenericPointer_->registerInterruptUser(
                    this->asynGenericPointerPvt_, this->pasynUserGenericPointer_,
                    ::driverCallback, this, &this->asynGenericPointerInterruptPvt_);
        if (status != asynSuccess) {
            asynPrint(this->pasynUserSelf, ASYN_TRACE_ERROR,
                "%s::%s ERROR: Can't register for interrupt callbacks on detector port: %s\n",
                driverName, functionName, this->pasynUserGenericPointer_->errorMessage);
            return(status);
        }
    }
    if (!enableCallbacks && connectedToArrayPort_ && this->asynGenericPointerInterruptPvt_) {
        status = this->pasynGenericPointer_->cancelInterruptUser(this->asynGenericPointerPvt_,
                        this->pasynUserGenericPointer_, this->asynGenericPointerInterruptPvt_);
        this->asynGenericPointerInterruptPvt_ = NULL;
        if (status != asynSuccess) {
            asynPrint(this->pasynUserSelf, ASYN_TRACE_ERROR,
                "%s::%s ERROR: Can't unregister for interrupt callbacks on detector port: %s\n",
                driverName, functionName, this->pasynUserGenericPointer_->errorMessage);
            return(status);
        }
    }
    return(asynSuccess);
}

/** Connect this plugin to an NDArray port driver; disconnect from any existing driver first, register
  * for callbacks if enabled. */
asynStatus NDPluginDriver::connectToArrayPort(void)
{
    asynStatus status;
    asynInterface *pasynInterface;
    int enableCallbacks;
    std::string arrayPort;
    int arrayAddr;
    static const char *functionName = "connectToArrayPort";

    getStringParam(NDPluginDriverArrayPort, arrayPort);
    getIntegerParam(NDPluginDriverArrayAddr, &arrayAddr);
    getIntegerParam(NDPluginDriverEnableCallbacks, &enableCallbacks);

    /* If we are currently connected to an array port cancel interrupt request */
    if (this->connectedToArrayPort_) {
        status = setArrayInterrupt(0);
    }

    /* Disconnect the array port from our asynUser.  Ignore error if there is no device
     * currently connected. */
    pasynManager->disconnect(this->pasynUserGenericPointer_);
    this->connectedToArrayPort_ = false;

    /* Connect to the array port driver */
    status = pasynManager->connectDevice(this->pasynUserGenericPointer_, arrayPort.c_str(), arrayAddr);
    if (status != asynSuccess) {
        asynPrint(this->pasynUserSelf, ASYN_TRACE_ERROR,
                  "%s::%s Error calling pasynManager->connectDevice to array port %s address %d, status=%d, error=%s\n",
                  driverName, functionName, arrayPort.c_str(), arrayAddr, status, this->pasynUserGenericPointer_->errorMessage);
        return (status);
    }

    /* Find the asynGenericPointer interface in that driver */
    pasynInterface = pasynManager->findInterface(this->pasynUserGenericPointer_, asynGenericPointerType, 1);
    if (!pasynInterface) {
        asynPrint(this->pasynUserSelf, ASYN_TRACE_ERROR,
                  "%s::connectToPort ERROR: Can't find asynGenericPointer interface on array port %s address %d\n",
                  driverName, arrayPort.c_str(), arrayAddr);
        return(asynError);
    }
    pasynGenericPointer_ = (asynGenericPointer *)pasynInterface->pinterface;
    asynGenericPointerPvt_ = pasynInterface->drvPvt;
    connectedToArrayPort_ = true;

    /* Enable or disable interrupt callbacks */
    status = setArrayInterrupt(enableCallbacks);

    return(status);
}

/** Method runs as a separate thread, periodically doing NDArray callbacks to downstream plugins.
  * This thread is used when SortMode=1.
  * This method should really be private, but it must be called from a
  * C-linkage callback function, so it must be public. */
void NDPluginDriver::sortingTask()
{
    double sortTime;
    epicsTimeStamp now;
    int sortSize;
    double deltaTime;
    int listSize;
    std::multiset<sortedListElement>::iterator pListElement;
    static const char *functionName = "sortingTask";

    lock();
    while (1) {
        if (!sortingThreadRun_) break;
        getDoubleParam(NDPluginDriverSortTime, &sortTime);
        unlock();
        epicsEventWaitWithTimeout(sortingThreadEvent_, sortTime);
        lock();
        if (!sortingThreadRun_) break;
        epicsTimeGetCurrent(&now);
        getIntegerParam(NDPluginDriverSortSize, &sortSize);
        while ((listSize=(int)sortedNDArrayList_.size()) > 0) {
            bool orderOK;
            pListElement = sortedNDArrayList_.begin();
            deltaTime = epicsTimeDiffInSeconds(&now, &pListElement->insertionTime_);
            asynPrint(pasynUserSelf, ASYN_TRACEIO_DRIVER,
                "%s::%s, deltaTime=%f, list size=%d, uniqueId=%d\n",
                driverName, functionName, deltaTime, listSize, pListElement->pArray_->uniqueId);
            orderOK = (pListElement->pArray_->uniqueId == prevUniqueId_)   ||
                      (pListElement->pArray_->uniqueId == prevUniqueId_+1);
            if ((!firstOutputArray_ && orderOK) || (deltaTime > sortTime)) {
                doCallbacksGenericPointer(pListElement->pArray_, NDArrayData, 0);
                if (!firstOutputArray_ && !orderOK) {
                    int disorderedArrays;
                    getIntegerParam(NDPluginDriverDisorderedArrays, &disorderedArrays);
                    disorderedArrays++;
                    setIntegerParam(NDPluginDriverDisorderedArrays, disorderedArrays);
                    asynPrint(pasynUserSelf, ASYN_TRACE_WARNING,
                        "%s::%s disordered array found uniqueId=%d, prevUniqueId_=%d, orderOK=%d, disorderedArrays=%d\n",
                        driverName, functionName, pListElement->pArray_->uniqueId, prevUniqueId_,
                        orderOK, disorderedArrays);
                }
                prevUniqueId_ = pListElement->pArray_->uniqueId;
                pListElement->pArray_->release();
                sortedNDArrayList_.erase(pListElement);
                firstOutputArray_ = false;
            } else  {
                break;
            }
        }
        listSize=(int)sortedNDArrayList_.size();
        setIntegerParam(NDPluginDriverSortFree, sortSize-listSize);
        callParamCallbacks();
    }
    unlock();
    epicsEventSignal(sortingThreadDone_);
}

/** Called when asyn clients call pasynInt32->write().
  * This function performs actions for some parameters, including NDPluginDriverEnableCallbacks and
  * NDPluginDriverArrayAddr.
  * For all parameters it sets the value in the parameter library and calls any registered callbacks..
  * \param[in] pasynUser pasynUser structure that encodes the reason and address.
  * \param[in] value Value to write. */
asynStatus NDPluginDriver::writeInt32(asynUser *pasynUser, epicsInt32 value)
{
    int function;
    int addr;
    const char *paramName;
    asynStatus status = asynSuccess;
    static const char* functionName = "writeInt32";

    status = parseAsynUser(pasynUser, &function, &addr, &paramName);
    if (status != asynSuccess) goto done;

    /* If this parameter belongs to a base class call its method */
    if (function < FIRST_NDPLUGIN_PARAM) {
        return asynNDArrayDriver::writeInt32(pasynUser, value);
    }

    /* Set the parameter in the parameter library. */
    status = (asynStatus) setIntegerParam(addr, function, value);
    if (status != asynSuccess) goto done;

    /* If blocking callbacks are being disabled but the callback threads have
     * not been created yet, create them here. */
    if (function == NDPluginDriverBlockingCallbacks && !value && pThreads_.size() == 0) {
         createCallbackThreads();
     }

    if (function == NDPluginDriverEnableCallbacks) {
        if (value) {
            /* We need to register to be called with interrupts from the detector driver on
             * the asynGenericPointer interface. Must do this with the lock released. */
            this->unlock();
            status = setArrayInterrupt(1);
            this->lock();
            if (status != asynSuccess) goto done;
        } else {
            this->unlock();
            status = setArrayInterrupt(0);
            this->lock();
            if (status != asynSuccess) goto done;
            int clearQueueOnDisable;
            getIntegerParam(NDPluginDriverClearQueueOnDisable, &clearQueueOnDisable);
            if (clearQueueOnDisable) clearQueue();
            // Release the input NDArray
            if (pPrevInputArray_) {
                pPrevInputArray_->release();
                pPrevInputArray_ = 0;
            }
        }

    } else if (function == NDPluginDriverArrayAddr) {
        this->unlock();
        status = connectToArrayPort();
        this->lock();
        if (status != asynSuccess) goto done;

    } else if ((function == NDPluginDriverQueueSize) ||
               (function == NDPluginDriverNumThreads)) {
        if ((status = deleteCallbackThreads())) goto done;
        if ((status = createCallbackThreads())) goto done;

    } else if ((function == NDPluginDriverClearQueue) && value) {
        clearQueue();
        setIntegerParam(addr, NDPluginDriverClearQueue, 0);

    } else if ((function == NDPluginDriverSortMode) &&
               (value == 1)) {
        status = createSortingThread();

    } else if (function == NDPluginDriverProcessPlugin) {
        if (pPrevInputArray_) {
            driverCallback(pasynUserSelf, pPrevInputArray_);
        } else {
            asynPrint(pasynUser, ASYN_TRACE_WARNING,
                "%s::%s cannot do ProcessPlugin, no input array cached\n",
                driverName, functionName);
        }
    }

    done:
    /* Do callbacks so higher layers see any changes */
    callParamCallbacks(addr);

    if (status)
        asynPrint(pasynUser, ASYN_TRACE_ERROR,
              "%s::%s ERROR, status=%d, function=%d, paramName=%s, value=%d, connectedToArrayPort_=%d\n",
              driverName, functionName, status, function, paramName, value, this->connectedToArrayPort_);
    else
        asynPrint(pasynUser, ASYN_TRACEIO_DRIVER,
              "%s::%s function=%d, paramName=%s, value=%d, connectedToArrayPort_=%d\n",
              driverName, functionName, function, paramName, value, connectedToArrayPort_);
    return status;
}

/** Called when asyn clients call pasynFloat64->write().
  * This function performs actions for NDPluginDriverMaxByteRate.
  * For all parameters it sets the value in the parameter library and calls any registered callbacks..
  * \param[in] pasynUser pasynUser structure that encodes the reason and address.
  * \param[in] value Value to write. */
asynStatus NDPluginDriver::writeFloat64(asynUser *pasynUser, epicsFloat64 value)
{
    int function;
    int addr;
    const char *paramName;
    asynStatus status = asynSuccess;

    status = parseAsynUser(pasynUser, &function, &addr, &paramName);
    if (status != asynSuccess) goto done;

    /* Set the parameter in the parameter library. */
    status = (asynStatus) setDoubleParam(addr, function, value);
    if (status != asynSuccess) goto done;

    /* If this parameter belongs to a base class call its method */
    if (function < FIRST_NDPLUGIN_PARAM) {
        return asynNDArrayDriver::writeFloat64(pasynUser, value);
    }

    if (function == NDPluginDriverMaxByteRate) {
        throttler_->reset(value);
    }

done:
    callParamCallbacks(addr);
    return status;
}

/** Called when asyn clients call pasynOctet->write().
  * This function performs actions for some parameters, including NDPluginDriverArrayPort.
  * For all parameters it sets the value in the parameter library and calls any registered callbacks..
  * \param[in] pasynUser pasynUser structure that encodes the reason and address.
  * \param[in] value Address of the string to write.
  * \param[in] nChars Number of characters to write.
  * \param[out] nActual Number of characters actually written. */
asynStatus NDPluginDriver::writeOctet(asynUser *pasynUser, const char *value,
                                    size_t nChars, size_t *nActual)
{
    int function;
    int addr;
    const char *paramName;
    asynStatus status = asynSuccess;
    static const char *functionName = "writeOctet";

    status = parseAsynUser(pasynUser, &function, &addr, &paramName);

    /* Set the parameter in the parameter library. */
    status = (asynStatus)setStringParam(addr, function, (char *)value);

    if (function == NDPluginDriverArrayPort) {
        this->unlock();
        connectToArrayPort();
        this->lock();
    } else {
        /* If this parameter belongs to a base class call its method */
        if (function < FIRST_NDPLUGIN_PARAM)
            status = asynNDArrayDriver::writeOctet(pasynUser, value, nChars, nActual);
    }

     /* Do callbacks so higher layers see any changes */
    status = (asynStatus)callParamCallbacks(addr);

    if (status)
        epicsSnprintf(pasynUser->errorMessage, pasynUser->errorMessageSize,
                  "%s::%s: status=%d, function=%d, paramName=%s, value=%s",
                  driverName, functionName, status, function, paramName, value);
    else
        asynPrint(pasynUser, ASYN_TRACEIO_DRIVER,
              "%s::%s: function=%d, paramName=%s, value=%s\n",
              driverName, functionName, function, paramName, value);
    *nActual = nChars;
    return status;
}

/** Called when asyn clients call pasynInt32Array->read().
  * Returns the value of the array dimensions for the last NDArray.
  * \param[in] pasynUser pasynUser structure that encodes the reason and address.
  * \param[in] value Pointer to the array to read.
  * \param[in] nElements Number of elements to read.
  * \param[out] nIn Number of elements actually read. */
asynStatus NDPluginDriver::readInt32Array(asynUser *pasynUser, epicsInt32 *value,
                                         size_t nElements, size_t *nIn)
{
    int function;
    int addr;
    const char *paramName;
    size_t ncopy;
    asynStatus status = asynSuccess;
    static const char *functionName = "readInt32Array";

    status = parseAsynUser(pasynUser, &function, &addr, &paramName);
    if (status != asynSuccess) return(status);

    if (function == NDDimensions) {
            ncopy = ND_ARRAY_MAX_DIMS;
            if (nElements < ncopy) ncopy = nElements;
            memcpy(value, this->dimsPrev_, ncopy*sizeof(*this->dimsPrev_));
            *nIn = ncopy;
    } else {
        /* If this parameter belongs to a base class call its method */
        if (function < FIRST_NDPLUGIN_PARAM)
            status = asynNDArrayDriver::readInt32Array(pasynUser, value, nElements, nIn);
    }
    if (status)
        epicsSnprintf(pasynUser->errorMessage, pasynUser->errorMessageSize,
                  "%s::%s: status=%d, function=%d, paramName=%s",
                  driverName, functionName, status, function, paramName);
    else
        asynPrint(pasynUser, ASYN_TRACEIO_DRIVER,
              "%s::%s: function=%d\n",
              driverName, functionName, function);
    return status;
}

/** Starts the plugin threads.  This method must be called after the derived class object is fully constructed. */
asynStatus NDPluginDriver::start(void)
{
    assert(!this->pluginStarted_);
    //static const char *functionName = "start";

    this->pluginStarted_ = true;
    // If the plugin was started with BlockingCallbacks=Yes then pThreads_.size() will be 0
    if (pThreads_.size() == 0) return asynSuccess;

    return startCallbackThreads();
}

/** Starts the plugin threads.
  * This method is called from NDPluginDriver::start and whenever the number of threads is changed. */
asynStatus NDPluginDriver::startCallbackThreads(void)
{
    asynStatus status = asynSuccess;
    int i;
    int numBytes;
    FromThreadMessage_t fromMsg;
    static const char *functionName = "startCallbackThreads";

    for (i=0; i<numThreads_; i++) {
        pThreads_[i]->start();

        // Wait for the thread to say its running
        numBytes = pFromThreadMsgQ_->receive(&fromMsg, sizeof(fromMsg), 2.0);
        if (numBytes != sizeof(fromMsg)) {
            asynPrint(pasynUserSelf, ASYN_TRACE_ERROR,
                "%s::%s timeout waiting for plugin thread %d start message\n",
                driverName, functionName, i);
            status = asynError;
        } else if (fromMsg.messageType != FromThreadMessageEnter) {
            asynPrint(pasynUserSelf, ASYN_TRACE_ERROR,
                "%s::%s incorrect response from plugin thread %d = %d\n",
                driverName, functionName, i, fromMsg.messageType);
            status = asynError;

        } else if (fromMsg.threadId != pThreads_[i]->getId()) {
            asynPrint(pasynUserSelf, ASYN_TRACE_ERROR,
                "%s::%s incorrect thread ID from plugin thread %d = %p should be %p\n",
                driverName, functionName, i, fromMsg.threadId, pThreads_[i]->getId());
            status = asynError;
        }
    }
    return status;
}

/** Starts the thread that receives NDArrays from the epicsMessageQueue. */
void NDPluginDriver::run()
{
    this->processTask();
}

/** Creates the plugin threads.
  * This method is called when BlockingCallbacks is 0, and whenever QueueSize or NumThreads is changed. */
asynStatus NDPluginDriver::createCallbackThreads()
{
    assert(this->pThreads_.size() == 0);
    assert(this->pToThreadMsgQ_ == 0);
    assert(this->pFromThreadMsgQ_ == 0);

    int queueSize;
    int numThreads;
    int maxThreads;
    int enableCallbacks;
    int i;
    int status = asynSuccess;
    static const char *functionName = "createCallbackThreads";

    getIntegerParam(NDPluginDriverMaxThreads, &maxThreads);
    getIntegerParam(NDPluginDriverNumThreads, &numThreads);
    getIntegerParam(NDPluginDriverQueueSize, &queueSize);
    if (numThreads > maxThreads) {
        asynPrint(pasynUserSelf, ASYN_TRACE_ERROR,
            "%s::%s error, numThreads=%d must be <= maxThreads=%d, setting to %d\n",
            driverName, functionName, numThreads, maxThreads, maxThreads);
        status = asynError;
        numThreads = maxThreads;
    }
    if (numThreads < 1) {
        asynPrint(pasynUserSelf, ASYN_TRACE_ERROR,
            "%s::%s error, numThreads=%d must be >= 1, setting to 1\n",
            driverName, functionName, numThreads);
        status = asynError;
        numThreads = 1;
    }
    setIntegerParam(NDPluginDriverNumThreads, numThreads);
    numThreads_ = numThreads;
    if (queueSize < 1) {
        asynPrint(pasynUserSelf, ASYN_TRACE_ERROR,
            "%s::%s error, queueSize=%d must be >= 1, setting to 1\n",
            driverName, functionName, queueSize);
        status = asynError;
        queueSize = 1;
        setIntegerParam(NDPluginDriverQueueSize, queueSize);
    }

    pThreads_.resize(numThreads);

    /* Create the message queue for the input arrays */
    pToThreadMsgQ_ = new epicsMessageQueue(queueSize, sizeof(ToThreadMessage_t));
    if (!pToThreadMsgQ_) {
        /* We don't handle memory errors above, so no point in handling this. */
        cantProceed("NDPluginDriver::createCallbackThreads epicsMessageQueueCreate failure\n");
    }
    pFromThreadMsgQ_ = new epicsMessageQueue(numThreads, sizeof(FromThreadMessage_t));
    if (!pFromThreadMsgQ_) {
        /* We don't handle memory errors above, so no point in handling this. */
        cantProceed("NDPluginDriver::createCallbackThreads epicsMessageQueueCreate failure\n");
    }

    for (i=0; i<numThreads; i++) {
        /* Create the thread (but not start). */
        char taskName[256];
        epicsSnprintf(taskName, sizeof(taskName)-1, "%s_Plugin_%d", portName, i+1);
        pThreads_[i] = new epicsThread(*this, taskName, this->threadStackSize_, this->threadPriority_);
    }

    /* If start() was already run, we also need to start the threads. */
    if (this->pluginStarted_) {
        status |= startCallbackThreads();
    }
    getIntegerParam(NDPluginDriverEnableCallbacks, &enableCallbacks);
    setIntegerParam(NDPluginDriverQueueFree, queueSize);
    if (enableCallbacks) this->setArrayInterrupt(1);
    return (asynStatus) status;
}

/** Releases all NDArrays waiting in the input queue without processing them.
  * Arrays already being processed by a plugin thread are not affected.
  * Must be called with the lock held. */
void NDPluginDriver::clearQueue()
{
    ToThreadMessage_t msg;
    int droppedArrays, queueSize;
    int numCleared = 0;
    static const char *functionName = "clearQueue";

    if (!pToThreadMsgQ_) return;

    while (pToThreadMsgQ_->tryReceive(&msg, sizeof(msg)) == sizeof(msg)) {
        if (msg.messageType != ToThreadMessageData) {
            // Put back the exit message from deleteCallbackThreads so a plugin thread still receives it
            pToThreadMsgQ_->trySend(&msg, sizeof(msg));
            break;
        }
        msg.pArray->pNDArrayPool->decrementQueuedArrayCount();
        msg.pArray->release();
        numCleared++;
    }

    getIntegerParam(NDPluginDriverDroppedArrays, &droppedArrays);
    setIntegerParam(NDPluginDriverDroppedArrays, droppedArrays + numCleared);
    getIntegerParam(NDPluginDriverQueueSize, &queueSize);
    setIntegerParam(NDPluginDriverQueueFree, queueSize - pToThreadMsgQ_->pending());

    asynPrint(pasynUserSelf, ASYN_TRACE_FLOW,
        "%s::%s dropped %d arrays from input queue\n",
        driverName, functionName, numCleared);
}

/** Deletes the plugin threads.
  * This method is called on shutdown and whenever QueueSize or NumThreads is changed. */
asynStatus NDPluginDriver::deleteCallbackThreads()
{
    ToThreadMessage_t toMsg = {ToThreadMessageExit, 0};
    FromThreadMessage_t fromMsg;
    asynStatus status = asynSuccess;
    int i;
    int pending;
    int numBytes;
    static const char *functionName = "deleteCallbackThreads";

    //  Disable callbacks from driver so the threads will empty the message queue
    if (pToThreadMsgQ_ != 0) {
        this->unlock();
        this->setArrayInterrupt(0);
        if (shuttingDown_) {
            // Drop queued arrays during shutdown instead of running callbacks
            // after the derived plugin has begun shutting down.
            this->lock();
            clearQueue();
            this->unlock();
        } else {
            while ((pending=pToThreadMsgQ_->pending()) > 0) {
                asynPrint(pasynUserSelf, ASYN_TRACE_FLOW,
                    "%s::%s waiting for queue to empty, pending=%d\n",
                    driverName, functionName, pending);
                epicsThreadSleep(0.05);
            }
        }
        // Send a kill message to the threads and wait for reply.
        // Must do this with lock released else the threads may not be able to receive the message
        for (i=0; i<numThreads_; i++) {
            if (pToThreadMsgQ_->send(&toMsg, sizeof(toMsg)) != 0) {
                asynPrint(pasynUserSelf, ASYN_TRACE_ERROR,
                    "%s::%s error sending plugin thread %d exit message\n",
                    driverName, functionName, i);
                status = asynError;
            }
            asynPrint(pasynUserSelf, ASYN_TRACE_FLOW,
                "%s::%s sent exit message %d\n",
                driverName, functionName, i);
            numBytes = pFromThreadMsgQ_->receive(&fromMsg, sizeof(fromMsg), 2.0);
            if (numBytes != sizeof(fromMsg)) {
                asynPrint(pasynUserSelf, ASYN_TRACE_ERROR,
                    "%s::%s timeout waiting for plugin thread %d exit message\n",
                    driverName, functionName, i);
                status = asynError;
            } else if (fromMsg.messageType != FromThreadMessageExit) {
                asynPrint(pasynUserSelf, ASYN_TRACE_ERROR,
                    "%s::%s incorrect response from plugin thread %d = %d\n",
                    driverName, functionName, i, fromMsg.messageType);
                status = asynError;
            }
        }
        this->lock();
        // All threads have now been stopped.  Delete them.
        for (i=0; i<numThreads_; i++) {
            delete pThreads_[i]; // The epicsThread destructor waits for the thread to return
        }
        pThreads_.resize(0);
        delete pToThreadMsgQ_;
        pToThreadMsgQ_ = 0;
    }
    if (pFromThreadMsgQ_) {
        delete pFromThreadMsgQ_;
        pFromThreadMsgQ_ = 0;
    }

    return status;
}

/** Creates the sorting thread.
  * This method is called when SortMode is set to Sorted. */
asynStatus NDPluginDriver::createSortingThread()
{
    char taskName[256];
    static const char *functionName = "createSortingThread";

    // If the thread already exists return
    if (sortingThreadId_ != 0) return asynSuccess;

    /* Create the thread that outputs sorted NDArrays */
    sortingThreadRun_ = true;
    epicsSnprintf(taskName, sizeof(taskName)-1, "%s_Plugin_Sort", portName);
    sortingThreadId_ = epicsThreadCreate(taskName,
                                         this->threadPriority_,
                                         this->threadStackSize_,
                                         (EPICSTHREADFUNC)sortingTaskC, this);
    if (sortingThreadId_ == 0) {
        sortingThreadRun_ = false;
        asynPrint(pasynUserSelf, ASYN_TRACE_ERROR,
            "%s::%s error creating sortingTask thread\n",
            driverName, functionName);
        return asynError;
    }
    return asynSuccess;
}


