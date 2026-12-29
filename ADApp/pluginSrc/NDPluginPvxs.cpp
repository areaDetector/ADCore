#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <iostream>

#include <pvxs/server.h>
#include <pvxs/sharedpv.h>
#include <pvxs/nt.h>
#include <pvxs/iochooks.h>
#include <pvxs/version.h>

#include <iocsh.h>

#include <ntndArrayConverterPvxs.h>

#include "NDPluginPvxs.h"

#include <epicsExport.h>

static const char *driverName="NDPluginPvxs";

using namespace std;

class NDPLUGIN_API NTNDArrayRecordPvxs {

private:
    NTNDArrayRecordPvxs(string const & name, pvxs::Value value) : m_name(name), m_value(value) {};
    NTNDArrayConverterPvxsPtr m_converter;
    string m_name;
    pvxs::Value m_value;
    pvxs::server::SharedPV m_pv;
    pvxs::server::Server m_server;

public:
    virtual ~NTNDArrayRecordPvxs () {};
    static NTNDArrayRecordPvxsPtr create (string const & name);
    virtual bool init ();
    virtual void process () {}
    void update (NDArray *pArray);
    void close ();
};

NTNDArrayRecordPvxsPtr NTNDArrayRecordPvxs::create (string const & name)
{
    pvxs::Value value = pvxs::nt::NTNDArray{}.build().create();
    NTNDArrayRecordPvxsPtr pvRecord(new NTNDArrayRecordPvxs(name, value));
    
    if(!pvRecord->init())
        pvRecord.reset();
    
    return pvRecord;
}

bool NTNDArrayRecordPvxs::init ()
{
    m_pv = pvxs::server::SharedPV(pvxs::server::SharedPV::buildReadonly());
    m_pv.open(m_value);
    // use singleton pvxs server
    m_server = pvxs::ioc::server();
    m_server.addPV(m_name, m_pv);
    m_converter.reset(new NTNDArrayConverterPvxs(m_value));
    return true;
}

void NTNDArrayRecordPvxs::update(NDArray *pArray)
{
    m_converter->fromArray(pArray);
    m_pv.post(m_value);
}

void NTNDArrayRecordPvxs::close()
{
    // Keep the server handle valid even if its IOC exit hook ran first.
    m_server.removePV(m_name);
    m_pv.close();
    m_converter.reset();
    m_value = pvxs::Value();
    m_server = pvxs::server::Server();
}

void NDPluginPvxs::shutdownPortDriver()
{
    NDPluginDriver::shutdownPortDriver();
    if (m_record) {
        m_record->close();
        m_record.reset();
    }
}

NDPluginPvxs::~NDPluginPvxs()
{
    shutdownPortDriver();
}

/** Callback function that is called by the NDArray driver with new NDArray
  * data.
  * \param[in] pArray  The NDArray from the callback.
  */
void NDPluginPvxs::processCallbacks(NDArray *pArray)
{
    static const char *functionName = "processCallbacks";

    NDPluginDriver::beginProcessCallbacks(pArray);   // Base class method

    // Most plugins can rely on endProcessCallbacks() to check for throttling, but this one cannot
    // because the output is not an NDArray but a pvAccess server.  Need to check here.
    if (throttled(pArray)) {
        int droppedOutputArrays;
        int arrayCounter;
        getIntegerParam(NDPluginDriverDroppedOutputArrays, &droppedOutputArrays);
        asynPrint(pasynUserSelf, ASYN_TRACE_WARNING,
            "%s::%s maximum byte rate exceeded, dropped array uniqueId=%d\n",
            driverName, functionName, pArray->uniqueId);
        droppedOutputArrays++;
        setIntegerParam(NDPluginDriverDroppedOutputArrays, droppedOutputArrays);
        // Since this plugin has done no useful work we also decrement ArrayCounter
        getIntegerParam(NDArrayCounter, &arrayCounter);
        arrayCounter--;
        setIntegerParam(NDArrayCounter, arrayCounter);
    }
    m_record->update(pArray);

    // Do NDArray callbacks.  We need to copy the array and get the attributes
    NDPluginDriver::endProcessCallbacks(pArray, true, true);

    callParamCallbacks();
}

/** Constructor for NDPluginPvxs
  * This plugin cannot block (ASYN_CANBLOCK=0) and is not multi-device (ASYN_MULTIDEVICE=0).
  * \param[in] portName The name of the asyn port driver to be created.
  * \param[in] queueSize The number of NDArrays that the input queue for this
  *            plugin can hold when NDPluginDriverBlockingCallbacks=0.
  *            Larger queues can decrease the number of dropped arrays, at the
  *            expense of more NDArray buffers being allocated from the
  *            underlying driver's NDArrayPool.
  * \param[in] blockingCallbacks Initial setting for the
  *            NDPluginDriverBlockingCallbacks flag. 0=callbacks are queued and
  *            executed by the callback thread; 1 callbacks execute in the
  *            thread of the driver doing the callbacks.
  * \param[in] NDArrayPort Name of asyn port driver for initial source of
  *            NDArray callbacks.
  * \param[in] NDArrayAddr asyn port driver address for initial source of
  *            NDArray callbacks.
  * \param[in] pvName Name of the PV that will be served by the EPICSv4 server.
  * \param[in] maxBuffers The maximum number of NDArray buffers that the NDArrayPool for this driver is
  *            allowed to allocate. Set this to 0 to allow an unlimited number of buffers.
  * \param[in] maxMemory The maximum amount of memory that the NDArrayPool for this driver is
  *            allowed to allocate. Set this to 0 to allow an unlimited amount of memory.
  * \param[in] priority The thread priority for the asyn port driver thread if ASYN_CANBLOCK is set in asynFlags.
  *            This value should also be used for any other threads this object creates.
  * \param[in] stackSize The stack size for the asyn port driver thread if ASYN_CANBLOCK is set in asynFlags.
  *            This value should also be used for any other threads this object creates.
  */
NDPluginPvxs::NDPluginPvxs(const char *portName, int queueSize,
        int blockingCallbacks, const char *NDArrayPort, int NDArrayAddr,
        const char *pvName, int maxBuffers, size_t maxMemory, int priority, int stackSize)
    /* Invoke the base class constructor */
    : NDPluginDriver(portName, queueSize, blockingCallbacks,
            NDArrayPort, NDArrayAddr, 1, maxBuffers, maxMemory, 0, 0,
            0, 1, priority, stackSize, 1, true),
      m_record(NTNDArrayRecordPvxs::create(pvName))
{
    createParam(NDPluginPvxsPvNameString, asynParamOctet, &NDPluginPvxsPvName);

    /* Set the plugin type string */
    setStringParam(NDPluginDriverPluginType, "NDPluginPvxs");

    unsigned long pvxsVersion = pvxs::version_int();
    char sdkVersion[40];
    epicsSnprintf(sdkVersion, sizeof(sdkVersion), "%lu.%lu.%lu",
                  (pvxsVersion >> 24) & 0xff, (pvxsVersion >> 16) & 0xff, (pvxsVersion >> 8) & 0xff);
    setStringParam(ADSDKVersion, sdkVersion);

    /* Set PvName */
    setStringParam(NDPluginPvxsPvName, pvName);

    /* Try to connect to the NDArray port */
    connectToArrayPort();
}

/* Configuration routine.  Called directly, or from the iocsh function */
extern "C" int NDPvxsConfigure(const char *portName, int queueSize,
        int blockingCallbacks, const char *NDArrayPort, int NDArrayAddr,
        const char *pvName, int maxBuffers, size_t maxMemory, int priority, int stackSize)
{
    NDPluginPvxs *pPlugin = new NDPluginPvxs(portName, queueSize, blockingCallbacks, NDArrayPort,
                                           NDArrayAddr, pvName, maxBuffers, maxMemory, priority, stackSize);
    return pPlugin->start();
}

/* EPICS iocsh shell commands */
static const iocshArg initArg0 = { "portName",iocshArgString};
static const iocshArg initArg1 = { "frame queue size",iocshArgInt};
static const iocshArg initArg2 = { "blocking callbacks",iocshArgInt};
static const iocshArg initArg3 = { "NDArrayPort",iocshArgString};
static const iocshArg initArg4 = { "NDArrayAddr",iocshArgInt};
static const iocshArg initArg5 = { "pvName",iocshArgString};
static const iocshArg initArg6 = { "maxBuffers",iocshArgInt};
static const iocshArg initArg7 = { "maxMemory",iocshArgInt};
static const iocshArg initArg8 = { "priority",iocshArgInt};
static const iocshArg initArg9 = { "stack size",iocshArgInt};
static const iocshArg * const initArgs[] = {&initArg0,
                                            &initArg1,
                                            &initArg2,
                                            &initArg3,
                                            &initArg4,
                                            &initArg5,
                                            &initArg6,
                                            &initArg7,
                                            &initArg8,
                                            &initArg9,};
static const iocshFuncDef initFuncDef = {"NDPvxsConfigure",10,initArgs};
static void initCallFunc(const iocshArgBuf *args)
{
    NDPvxsConfigure(args[0].sval, args[1].ival, args[2].ival,
                   args[3].sval, args[4].ival, args[5].sval,
                   args[6].ival, args[7].ival, args[8].ival,
                   args[9].ival);
}

extern "C" void NDPvxsRegister(void)
{
    iocshRegister(&initFuncDef,initCallFunc);
}

extern "C" {
epicsExportRegistrar(NDPvxsRegister);
}
