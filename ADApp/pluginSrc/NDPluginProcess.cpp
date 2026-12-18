/*
 * NDPluginProcess.cpp
 *
 * Image processing plugin
 * Author: Mark Rivers
 *
 * Created March 12, 2010
 */

#include <math.h>

#include <iocsh.h>

#include "NDPluginProcess.h"

#include <epicsExport.h>

static const char *driverName="NDPluginProcess";

namespace {

// Block size used for processing chunks of the image at a time
// Keeping this small enough to fit into CPU cache speeds up processing performance
const size_t processBlockSize = 256;

// Types for function pointers used to load and store blocks of pixels
typedef void (*LoadBlockFn)(const void *pIn, size_t offset, double *pOut, size_t n);
typedef void (*StoreBlockFn)(const double *pIn, void *pOut, size_t offset, size_t n);

/**
 * Loads a block of data from the input array starting at the given offset.
 */
template <typename epicsType>
void loadBlock(const void *pIn, size_t offset, double *pOut, size_t n)
{
    const epicsType *pData = (const epicsType *)pIn + offset;
    for (size_t i=0; i<n; i++) pOut[i] = (double)pData[i];
}

/**
 * Stores a block of data into the output array starting at the given offset.
 */
template <typename epicsType>
void storeBlock(const double *pIn, void *pOut, size_t offset, size_t n)
{
    epicsType *pData = (epicsType *)pOut + offset;
    for (size_t i=0; i<n; i++) pData[i] = (epicsType)pIn[i];
}

/**
 * Returns a function pointer to the appropriate loadBlock function for the given NDDataType_t.
 * Returns NULL if the data type is not supported.
 */
LoadBlockFn getLoadBlockFn(NDDataType_t dataType) {
    switch (dataType) {
        case NDInt8:    return loadBlock<epicsInt8>;
        case NDUInt8:   return loadBlock<epicsUInt8>;
        case NDInt16:   return loadBlock<epicsInt16>;
        case NDUInt16:  return loadBlock<epicsUInt16>;
        case NDInt32:   return loadBlock<epicsInt32>;
        case NDUInt32:  return loadBlock<epicsUInt32>;
        case NDInt64:   return loadBlock<epicsInt64>;
        case NDUInt64:  return loadBlock<epicsUInt64>;
        case NDFloat32: return loadBlock<epicsFloat32>;
        case NDFloat64: return loadBlock<epicsFloat64>;
        default:        return NULL;
    }
}

/**
 * Returns a function pointer to the appropriate storeBlock function for the given NDDataType_t.
 * Returns NULL if the data type is not supported.
 */
StoreBlockFn getStoreBlockFn(NDDataType_t dataType) {
    switch (dataType) {
        case NDInt8:    return storeBlock<epicsInt8>;
        case NDUInt8:   return storeBlock<epicsUInt8>;
        case NDInt16:   return storeBlock<epicsInt16>;
        case NDUInt16:  return storeBlock<epicsUInt16>;
        case NDInt32:   return storeBlock<epicsInt32>;
        case NDUInt32:  return storeBlock<epicsUInt32>;
        case NDInt64:   return storeBlock<epicsInt64>;
        case NDUInt64:  return storeBlock<epicsUInt64>;
        case NDFloat32: return storeBlock<epicsFloat32>;
        case NDFloat64: return storeBlock<epicsFloat64>;
        default:        return NULL;
    }
}

/**
 * Applies all enabled operations in a single pass over the data
 * 
 * \param[in] load Function pointer to the appropriate loadBlock function for the input data type.
 * \param[in] pIn Pointer to the input array.
 * \param[in] store Function pointer to the appropriate storeBlock function for the output data type.
 * \param[in] pOut Pointer to the output array.
 * \param[in] nElements Number of elements in the input and output arrays.
 * \param[in] autoOffsetScale Whether to automatically compute offset and scale.
 * \param[in,out] pMinValue Pointer to store the minimum value found (if autoOffsetScale is enabled).
 * \param[in,out] pMaxValue Pointer to store the maximum value found (if autoOffsetScale is enabled).
 * \param[in] background Pointer to the background array (NULL if not used).
 * \param[in] flatFieldMult Pointer to the flat field multiplier array (NULL if not used).
 * \param[in] enableOffsetScale Whether to apply offset and scale.
 * \param[in] offset Offset value to apply.
 * \param[in] scale Scale value to apply.
 * \param[in] enableHighClip Whether to apply high clipping.
 * \param[in] highClipThresh Threshold for high clipping.
 * \param[in] highClipValue Value to set for high clipping.
 * \param[in] enableLowClip Whether to apply low clipping.
 * \param[in] lowClipThresh Threshold for low clipping.
 * \param[in] lowClipValue Value to set for low clipping.
 * \param[in,out] filter Pointer to the filter array (NULL if not used).
 * \param[in] initFilter Whether to initialize the filter with the processed data.
 * \param[in] resetFilter Whether to reset the filter.
 * \param[in] rOffset Recursive filter offset.
 * \param[in] rc1 Recursive filter coefficient 1.
 * \param[in] rc2 Recursive filter coefficient 2.
 * \param[in] oOffset Output offset.
 * \param[in] O1 Output coefficient 1.
 * \param[in] O2 Output coefficient 2.
 * \param[in] fOffset Filter offset.
 * \param[in] F1 Filter coefficient 1.
 * \param[in] F2 Filter coefficient 2.
 */
void processKernel(LoadBlockFn load, const void *pIn, StoreBlockFn store, void *pOut, size_t nElements,
                   bool autoOffsetScale, double *pMinValue, double *pMaxValue,
                   const double *background, const double *flatFieldMult,
                   bool enableOffsetScale, double offset, double scale,
                   bool enableHighClip, double highClipThresh, double highClipValue,
                   bool enableLowClip, double lowClipThresh, double lowClipValue,
                   double *filter, bool initFilter, bool resetFilter,
                   double rOffset, double rc1, double rc2,
                   double oOffset, double O1, double O2,
                   double fOffset, double F1, double F2)
{
    double v[processBlockSize];
    double minValue = 0, maxValue = 1;

    // Process the input array in blocks of size processBlockSize
    for (size_t start=0; start<nElements; start+=processBlockSize) {
        size_t n = nElements - start;
        if (n > processBlockSize) n = processBlockSize;
        size_t i;

        // Get the next block of input data
        load(pIn, start, v, n);

        // Compute min and max values if auto offset/scale is enabled
        if (autoOffsetScale) {
            if (start == 0) minValue = maxValue = v[0];
            for (i=0; i<n; i++) {
                minValue = (v[i] < minValue) ? v[i] : minValue;
                maxValue = (v[i] > maxValue) ? v[i] : maxValue;
            }
        }
        // Subtract background if provided
        if (background) {
            const double *b = background + start;
            for (i=0; i<n; i++) v[i] -= b[i];
        }
        // Multiply by flat field if provided
        if (flatFieldMult) {
            const double *m = flatFieldMult + start;
            for (i=0; i<n; i++) v[i] *= m[i];
        }
        // Apply offset and scale if enabled
        if (enableOffsetScale) {
            for (i=0; i<n; i++) v[i] = (v[i] + offset)*scale;
        }
        // Apply high clipping if enabled
        if (enableHighClip) {
            for (i=0; i<n; i++) v[i] = (v[i] > highClipThresh) ? highClipValue : v[i];
        }
        // Apply low clipping if enabled
        if (enableLowClip) {
            for (i=0; i<n; i++) v[i] = (v[i] < lowClipThresh) ? lowClipValue : v[i];
        }
        // Apply filter if provided
        if (filter) {
            double *f = filter + start;
            if (initFilter) {
                for (i=0; i<n; i++) f[i] = v[i];
            }
            if (resetFilter) {
                for (i=0; i<n; i++) {
                    double newFilter = rOffset;
                    if (rc1) newFilter += rc1*f[i];
                    if (rc2) newFilter += rc2*v[i];
                    f[i] = newFilter;
                }
            }
            for (i=0; i<n; i++) {
                double newData = oOffset;
                if (O1) newData += O1 * f[i];
                if (O2) newData += O2 * v[i];
                double newFilter = fOffset;
                if (F1) newFilter += F1 * f[i];
                if (F2) newFilter += F2 * v[i];
                v[i] = newData;
                f[i] = newFilter;
            }
        }
        // Store the processed block if a store function is provided
        if (store) store(v, pOut, start, n);
    }
    // Update the output min and max values
    *pMinValue = minValue;
    *pMaxValue = maxValue;
}

} // namespace


/** Callback function that is called by the NDArray driver with new NDArray data.
  * Does image processing.
  * \param[in] pArray  The NDArray from the callback.
  */
void NDPluginProcess::processCallbacks(NDArray *pArray)
{
    /* This function does array processing.
     * It is called with the mutex already locked.  It unlocks it during long calculations when private
     * structures don't need to be protected.
     */
    size_t i;
    NDArrayInfo arrayInfo;
    NDArray *pBackgroundLocal=NULL, *pFlatFieldMultLocal=NULL;
    size_t  nElements;
    size_t  dimSizes[ND_ARRAY_MAX_DIMS];
    int     saveBackground, enableBackground, validBackground;
    int     saveFlatField,  enableFlatField,  validFlatField;
    double  scaleFlatField;
    int     enableOffsetScale, autoOffsetScale;
    double  offset=0, scale=1, minValue, maxValue;
    double  lowClipThresh=0, highClipThresh=0;
    double  lowClipValue=0, highClipValue=0;
    int     enableLowClip, enableHighClip;
    int     resetFilter, autoResetFilter, filterCallbacks, doCallbacks=1;
    int     enableFilter, numFilter=0;
    int     dataType;
    int     anyProcess;
    double  oOffset=0, fOffset=0, rOffset=0, oScale=0, fScale=0;
    double  oc1=0, oc2=0, oc3=0, oc4=0;
    double  fc1=0, fc2=0, fc3=0, fc4=0;
    double  rc1=0, rc2=0;
    bool    initFilter = false;
    LoadBlockFn  load = NULL;
    StoreBlockFn store = NULL;
    void    *pOut = NULL;
    const double *background = NULL, *flatFieldMult = NULL;
    double  *filter = NULL;
    double  O1 = 0, O2 = 0, F1 = 0, F2 = 0;

    NDArray *pArrayOut = NULL;
    static const char* functionName = "processCallbacks";

    /* Call the base class method */
    NDPluginDriver::beginProcessCallbacks(pArray);

    /* Need to fetch all of these parameters while we still have the mutex */
    getIntegerParam(NDPluginProcessDataType,            &dataType);
    getIntegerParam(NDPluginProcessSaveBackground,      &saveBackground);
    getIntegerParam(NDPluginProcessEnableBackground,    &enableBackground);
    getIntegerParam(NDPluginProcessSaveFlatField,       &saveFlatField);
    getIntegerParam(NDPluginProcessEnableFlatField,     &enableFlatField);
    getDoubleParam (NDPluginProcessScaleFlatField,      &scaleFlatField);
    getIntegerParam(NDPluginProcessEnableOffsetScale,   &enableOffsetScale);
    getIntegerParam(NDPluginProcessAutoOffsetScale,     &autoOffsetScale);
    getIntegerParam(NDPluginProcessEnableLowClip,       &enableLowClip);
    getIntegerParam(NDPluginProcessEnableHighClip,      &enableHighClip);
    getIntegerParam(NDPluginProcessEnableFilter,        &enableFilter);
    getIntegerParam(NDPluginProcessResetFilter,         &resetFilter);
    getIntegerParam(NDPluginProcessAutoResetFilter,     &autoResetFilter);
    getIntegerParam(NDPluginProcessFilterCallbacks,     &filterCallbacks);

    if (enableOffsetScale) {
        getDoubleParam (NDPluginProcessScale,           &scale);
        getDoubleParam (NDPluginProcessOffset,          &offset);
    }
    if (enableLowClip) {
        getDoubleParam (NDPluginProcessLowClipThresh,   &lowClipThresh);
        getDoubleParam (NDPluginProcessLowClipValue,    &lowClipValue);
    }
    if (enableHighClip) {
        getDoubleParam (NDPluginProcessHighClipThresh,  &highClipThresh);
        getDoubleParam (NDPluginProcessHighClipValue,   &highClipValue);
    }
    if (resetFilter) {
        setIntegerParam(NDPluginProcessResetFilter, 0);
    }
    if (enableFilter) {
        getIntegerParam(NDPluginProcessNumFilter,       &numFilter);
        getDoubleParam (NDPluginProcessOOffset,         &oOffset);
        getDoubleParam (NDPluginProcessOScale,          &oScale);
        getDoubleParam (NDPluginProcessOC1,             &oc1);
        getDoubleParam (NDPluginProcessOC2,             &oc2);
        getDoubleParam (NDPluginProcessOC3,             &oc3);
        getDoubleParam (NDPluginProcessOC4,             &oc4);
        getDoubleParam (NDPluginProcessFOffset,         &fOffset);
        getDoubleParam (NDPluginProcessFScale,          &fScale);
        getDoubleParam (NDPluginProcessFC1,             &fc1);
        getDoubleParam (NDPluginProcessFC2,             &fc2);
        getDoubleParam (NDPluginProcessFC3,             &fc3);
        getDoubleParam (NDPluginProcessFC4,             &fc4);
        getDoubleParam (NDPluginProcessROffset,         &rOffset);
        getDoubleParam (NDPluginProcessRC1,             &rc1);
        getDoubleParam (NDPluginProcessRC2,             &rc2);
    }

    /* Special case for automatic data type */
    if (dataType == -1) dataType = (int)pArray->dataType;

    pArray->getInfo(&arrayInfo);
    nElements = arrayInfo.nElements;

    validBackground = 0;
    if (this->pBackground && (nElements == this->nBackgroundElements)) validBackground = 1;
    setIntegerParam(NDPluginProcessValidBackground, validBackground);
    validFlatField = 0;
    if (this->pFlatField && (nElements == this->nFlatFieldElements)) validFlatField = 1;
    setIntegerParam(NDPluginProcessValidFlatField, validFlatField);

    /* Hold references so writeInt32() can replace these arrays while we process without the lock */
    if (validBackground && enableBackground) {
        pBackgroundLocal = this->pBackground;
        pBackgroundLocal->reserve();
    }
    if (validFlatField && enableFlatField) {
        /* Cache scaleFlatField/flatField so the per-pixel work is a multiply instead of a divide */
        if (!this->pFlatFieldMult || (this->flatFieldMultScale != scaleFlatField)) {
            if (this->pFlatFieldMult) this->pFlatFieldMult->release();
            this->pFlatFieldMult = this->pNDArrayPool->alloc(1, &nElements, NDFloat64, 0, NULL);
            if (this->pFlatFieldMult) {
                const double *flatField = (const double *)this->pFlatField->pData;
                double *mult = (double *)this->pFlatFieldMult->pData;
                for (i=0; i<nElements; i++) {
                    mult[i] = (flatField[i] != 0.) ? scaleFlatField / flatField[i] : 1.0;
                }
                this->flatFieldMultScale = scaleFlatField;
            } else {
                asynPrint(this->pasynUserSelf, ASYN_TRACE_ERROR,
                    "%s:%s cannot allocate flat field array; flat field correction not applied.\n",
                    driverName, functionName);
            }
        }
        if (this->pFlatFieldMult) {
            pFlatFieldMultLocal = this->pFlatFieldMult;
            pFlatFieldMultLocal->reserve();
        }
    }

    anyProcess = ((enableBackground && validBackground) ||
                  (enableFlatField && validFlatField)   ||
                   enableOffsetScale                    ||
                   autoOffsetScale                      ||
                   enableHighClip                       ||
                   enableLowClip                        ||
                   enableFilter);

    /* Release the lock now that we are only doing things that don't involve memory other thread
     * cannot access */
    this->unlock();
    /* If no processing is to be done just convert the input array and do callbacks */
    if (!anyProcess) {
        /* Convert the array to the desired output data type */
        this->pNDArrayPool->convert(pArray, &pArrayOut, (NDDataType_t)dataType);
        goto doCallbacks;
    }

    // Based on the data type of the input array and requested output, get function pointers
    // that can be used to load/store blocks of pixels.
    load  = getLoadBlockFn(pArray->dataType);
    store = getStoreBlockFn((NDDataType_t)dataType);
    if (!pArray->codec.empty() || !load || !store) {
        asynPrint(this->pasynUserSelf, ASYN_TRACE_ERROR,
            "%s:%s Processing aborted; unsupported compressed data or data type.\n",
            driverName, functionName);
        goto doCallbacks;
    }

    // Get pointers to the background and flat field data if available
    if (pBackgroundLocal)    background    = (const double *)pBackgroundLocal->pData;
    if (pFlatFieldMultLocal) flatFieldMult = (const double *)pFlatFieldMultLocal->pData;

    for (i=0; i<(size_t)pArray->ndims; i++) dimSizes[i] = pArray->dims[i].size;

    // If we're filtering, check if the current filter array matches the input array size and allocate if necessary
    if (enableFilter) {
        if (this->pFilter) {
            NDArrayInfo filterInfo;
            this->pFilter->getInfo(&filterInfo);
            if (nElements != filterInfo.nElements) {
                this->pFilter->release();
                this->pFilter = NULL;
            }
        }
        if (!this->pFilter) {
            /* There is not a current filter array; it is seeded with the processed data */
            this->pFilter = this->pNDArrayPool->alloc(pArray->ndims, dimSizes, NDFloat64, 0, NULL);
            if (NULL == this->pFilter) {
                asynPrint(this->pasynUserSelf, ASYN_TRACE_ERROR,
                    "%s:%s Processing aborted; cannot allocate an NDArray to store the filter.\n",
                    driverName,functionName);
                goto doCallbacks;
            }
            initFilter = true;
            resetFilter = 1;
        }
        if ((this->numFiltered >= numFilter) && autoResetFilter)
          resetFilter = 1;
        if (resetFilter) this->numFiltered = 0;
        if (this->numFiltered < numFilter) this->numFiltered++;
        filter = (double *)this->pFilter->pData;
        O1 = oScale * (oc1 + oc2/this->numFiltered);
        O2 = oScale * (oc3 + oc4/this->numFiltered);
        F1 = fScale * (fc1 + fc2/this->numFiltered);
        F2 = fScale * (fc3 + fc4/this->numFiltered);
        if ((this->numFiltered != numFilter) && filterCallbacks)
          doCallbacks = 0;
    }

    if (doCallbacks) {
        /* Write the processed data directly into an array of the desired output data type */
        pArrayOut = this->pNDArrayPool->alloc(pArray->ndims, dimSizes, (NDDataType_t)dataType, 0, NULL);
        if (NULL == pArrayOut) {
            asynPrint(this->pasynUserSelf, ASYN_TRACE_ERROR,
                "%s:%s Processing aborted; cannot allocate an NDArray for the output.\n",
                driverName, functionName);
            goto doCallbacks;
        }
        this->pNDArrayPool->copy(pArray, pArrayOut, false, true, false);
        pOut = pArrayOut->pData;
    } else {
        // Without callbacks, we set the store function to NULL so that the processed data is not stored anywhere
        store = NULL;
    }

    processKernel(load, pArray->pData, store, pOut, nElements,
                  autoOffsetScale != 0, &minValue, &maxValue,
                  background, flatFieldMult,
                  enableOffsetScale != 0, offset, scale,
                  enableHighClip != 0, highClipThresh, highClipValue,
                  enableLowClip != 0, lowClipThresh, lowClipValue,
                  filter, initFilter, resetFilter != 0,
                  rOffset, rc1, rc2,
                  oOffset, O1, O2,
                  fOffset, F1, F2);

    // If auto offset and scale is enabled, update the scale and offset based on the processed data
    if (autoOffsetScale && (NULL != pArrayOut)) {
        pArrayOut->getInfo(&arrayInfo);
        double maxScale = pow(2., arrayInfo.bytesPerElement*8) - 1;
        scale = maxScale /(maxValue-minValue);
        offset = -minValue;
        setDoubleParam (NDPluginProcessScale,             scale);
        setDoubleParam (NDPluginProcessOffset,            offset);
        setDoubleParam (NDPluginProcessLowClipThresh,     0);
        setDoubleParam (NDPluginProcessHighClipThresh,    maxScale);
        setIntegerParam(NDPluginProcessEnableOffsetScale, 1);
        setIntegerParam(NDPluginProcessEnableLowClip,     1);
        setIntegerParam(NDPluginProcessEnableHighClip,    1);
    }

    doCallbacks:
    // Release any local background or flat field arrays
    if (pBackgroundLocal)    pBackgroundLocal->release();
    if (pFlatFieldMultLocal) pFlatFieldMultLocal->release();

    /* We must exit with the mutex locked */
    this->lock();

    if (doCallbacks && (NULL != pArrayOut)) {
        NDPluginDriver::endProcessCallbacks(pArrayOut, false, true);
    } else if (NULL != pArrayOut) {
        pArrayOut->release();
    }

    setIntegerParam(NDPluginProcessNumFiltered, this->numFiltered);
    if (autoOffsetScale && this->pArrays[0] != NULL) {
        setIntegerParam(NDPluginProcessAutoOffsetScale, 0);
    }
    callParamCallbacks();
}

/** Called when asyn clients call pasynInt32->write().
  * This function performs actions for some parameters.
  * For all parameters it sets the value in the parameter library and calls any registered callbacks..
  * \param[in] pasynUser pasynUser structure that encodes the reason and address.
  * \param[in] value Value to write. */
asynStatus NDPluginProcess::writeInt32(asynUser *pasynUser, epicsInt32 value)
{
    int function = pasynUser->reason;
    int addr=0;
    NDArrayInfo arrayInfo;
    asynStatus status = asynSuccess;
    static const char *functionName = "writeInt32";

    status = getAddress(pasynUser, &addr); if (status != asynSuccess) return(status);

    /* Set the parameter in the parameter library. */
    status = (asynStatus) setIntegerParam(addr, function, value);

    if (function == NDPluginProcessSaveBackground) {
        setIntegerParam(NDPluginProcessSaveBackground, 0);
        if (this->pBackground) this->pBackground->release();
        this->pBackground = NULL;
        setIntegerParam(NDPluginProcessValidBackground, 0);
        if (this->pArrays[0]) {
            /* Make a copy of the current array, converted to double type */
            this->pNDArrayPool->convert(this->pArrays[0], &this->pBackground, NDFloat64);
            this->pBackground->getInfo(&arrayInfo);
            this->nBackgroundElements = arrayInfo.nElements;
            setIntegerParam(NDPluginProcessValidBackground, 1);
        }
    } else if (function == NDPluginProcessSaveFlatField) {
        setIntegerParam(NDPluginProcessSaveFlatField, 0);
        if (this->pFlatField) this->pFlatField->release();
        this->pFlatField = NULL;
        if (this->pFlatFieldMult) this->pFlatFieldMult->release();
        this->pFlatFieldMult = NULL;
        setIntegerParam(NDPluginProcessValidFlatField, 0);
        if (this->pArrays[0]) {
            /* Make a copy of the current array, converted to double type */
            this->pNDArrayPool->convert(this->pArrays[0], &this->pFlatField, NDFloat64);
            this->pFlatField->getInfo(&arrayInfo);
            this->nFlatFieldElements = arrayInfo.nElements;
            setIntegerParam(NDPluginProcessValidFlatField, 1);
        }
    } else {
        /* If this parameter belongs to a base class call its method */
        if (function < FIRST_NDPLUGIN_PROCESS_PARAM)
            status = NDPluginDriver::writeInt32(pasynUser, value);
    }

    /* Do callbacks so higher layers see any changes */
    status = (asynStatus) callParamCallbacks(addr);

    if (status)
        epicsSnprintf(pasynUser->errorMessage, pasynUser->errorMessageSize,
                  "%s:%s: status=%d, function=%d, value=%d",
                  driverName, functionName, status, function, value);
    else
        asynPrint(pasynUser, ASYN_TRACEIO_DRIVER,
              "%s:%s: function=%d, value=%d\n",
              driverName, functionName, function, value);
    return status;
}



/** Constructor for NDPluginProcess; most parameters are simply passed to NDPluginDriver::NDPluginDriver.
  * After calling the base class constructor this method sets reasonable default values for all of the
  * parameters.
  * \param[in] portName The name of the asyn port driver to be created.
  * \param[in] queueSize The number of NDArrays that the input queue for this plugin can hold when
  *            NDPluginDriverBlockingCallbacks=0.  Larger queues can decrease the number of dropped arrays,
  *            at the expense of more NDArray buffers being allocated from the underlying driver's NDArrayPool.
  * \param[in] blockingCallbacks Initial setting for the NDPluginDriverBlockingCallbacks flag.
  *            0=callbacks are queued and executed by the callback thread; 1 callbacks execute in the thread
  *            of the driver doing the callbacks.
  * \param[in] NDArrayPort Name of asyn port driver for initial source of NDArray callbacks.
  * \param[in] NDArrayAddr asyn port driver address for initial source of NDArray callbacks.
  * \param[in] maxBuffers The maximum number of NDArray buffers that the NDArrayPool for this driver is
  *            allowed to allocate. Set this to -1 to allow an unlimited number of buffers.
  * \param[in] maxMemory The maximum amount of memory that the NDArrayPool for this driver is
  *            allowed to allocate. Set this to -1 to allow an unlimited amount of memory.
  * \param[in] priority The thread priority for the asyn port driver thread if ASYN_CANBLOCK is set in asynFlags.
  * \param[in] stackSize The stack size for the asyn port driver thread if ASYN_CANBLOCK is set in asynFlags.
  */
NDPluginProcess::NDPluginProcess(const char *portName, int queueSize, int blockingCallbacks,
                         const char *NDArrayPort, int NDArrayAddr,
                         int maxBuffers, size_t maxMemory,
                         int priority, int stackSize)
    /* Invoke the base class constructor */
    : NDPluginDriver(portName, queueSize, blockingCallbacks,
                   NDArrayPort, NDArrayAddr, 1, maxBuffers, maxMemory,
                   asynInt32ArrayMask | asynFloat64ArrayMask | asynGenericPointerMask,
                   asynInt32ArrayMask | asynFloat64ArrayMask | asynGenericPointerMask,
                   ASYN_MULTIDEVICE, 1, priority, stackSize, 1),
    numFiltered(0)
{
    //static const char *functionName = "NDPluginProcess";

    /* Background array subtraction */
    createParam(NDPluginProcessSaveBackgroundString,    asynParamInt32,     &NDPluginProcessSaveBackground);
    createParam(NDPluginProcessEnableBackgroundString,  asynParamInt32,     &NDPluginProcessEnableBackground);
    createParam(NDPluginProcessValidBackgroundString,   asynParamInt32,     &NDPluginProcessValidBackground);

    /* Flat field normalization */
    createParam(NDPluginProcessSaveFlatFieldString,     asynParamInt32,     &NDPluginProcessSaveFlatField);
    createParam(NDPluginProcessEnableFlatFieldString,   asynParamInt32,     &NDPluginProcessEnableFlatField);
    createParam(NDPluginProcessValidFlatFieldString,    asynParamInt32,     &NDPluginProcessValidFlatField);
    createParam(NDPluginProcessScaleFlatFieldString,    asynParamFloat64,   &NDPluginProcessScaleFlatField);

    /* High and low clipping */
    createParam(NDPluginProcessLowClipThreshString,     asynParamFloat64,   &NDPluginProcessLowClipThresh);
    createParam(NDPluginProcessLowClipValueString,      asynParamFloat64,   &NDPluginProcessLowClipValue);
    createParam(NDPluginProcessEnableLowClipString,     asynParamInt32,     &NDPluginProcessEnableLowClip);
    createParam(NDPluginProcessHighClipThreshString,    asynParamFloat64,   &NDPluginProcessHighClipThresh);
    createParam(NDPluginProcessHighClipValueString,     asynParamFloat64,   &NDPluginProcessHighClipValue);
    createParam(NDPluginProcessEnableHighClipString,    asynParamInt32,     &NDPluginProcessEnableHighClip);

    /* Scale and offset */
    createParam(NDPluginProcessEnableOffsetScaleString, asynParamInt32,     &NDPluginProcessEnableOffsetScale);
    createParam(NDPluginProcessAutoOffsetScaleString,   asynParamInt32,     &NDPluginProcessAutoOffsetScale);
    createParam(NDPluginProcessScaleString,             asynParamFloat64,   &NDPluginProcessScale);
    createParam(NDPluginProcessOffsetString,            asynParamFloat64,   &NDPluginProcessOffset);

    /* Frame filtering */
    createParam(NDPluginProcessEnableFilterString,      asynParamInt32,     &NDPluginProcessEnableFilter);
    createParam(NDPluginProcessResetFilterString,       asynParamInt32,     &NDPluginProcessResetFilter);
    createParam(NDPluginProcessAutoResetFilterString,   asynParamInt32,     &NDPluginProcessAutoResetFilter);
    createParam(NDPluginProcessFilterCallbacksString,   asynParamInt32,     &NDPluginProcessFilterCallbacks);
    createParam(NDPluginProcessNumFilterString,         asynParamInt32,     &NDPluginProcessNumFilter);
    createParam(NDPluginProcessNumFilteredString,       asynParamInt32,     &NDPluginProcessNumFiltered);
    createParam(NDPluginProcessOOffsetString,           asynParamFloat64,   &NDPluginProcessOOffset);
    createParam(NDPluginProcessOScaleString,            asynParamFloat64,   &NDPluginProcessOScale);
    createParam(NDPluginProcessOC1String,               asynParamFloat64,   &NDPluginProcessOC1);
    createParam(NDPluginProcessOC2String,               asynParamFloat64,   &NDPluginProcessOC2);
    createParam(NDPluginProcessOC3String,               asynParamFloat64,   &NDPluginProcessOC3);
    createParam(NDPluginProcessOC4String,               asynParamFloat64,   &NDPluginProcessOC4);
    createParam(NDPluginProcessFOffsetString,           asynParamFloat64,   &NDPluginProcessFOffset);
    createParam(NDPluginProcessFScaleString,            asynParamFloat64,   &NDPluginProcessFScale);
    createParam(NDPluginProcessFC1String,               asynParamFloat64,   &NDPluginProcessFC1);
    createParam(NDPluginProcessFC2String,               asynParamFloat64,   &NDPluginProcessFC2);
    createParam(NDPluginProcessFC3String,               asynParamFloat64,   &NDPluginProcessFC3);
    createParam(NDPluginProcessFC4String,               asynParamFloat64,   &NDPluginProcessFC4);
    createParam(NDPluginProcessROffsetString,           asynParamFloat64,   &NDPluginProcessROffset);
    createParam(NDPluginProcessRC1String,               asynParamFloat64,   &NDPluginProcessRC1);
    createParam(NDPluginProcessRC2String,               asynParamFloat64,   &NDPluginProcessRC2);

    /* Output data type */
    createParam(NDPluginProcessDataTypeString,          asynParamInt32,     &NDPluginProcessDataType);

    this->pBackground = NULL;
    this->pFlatField  = NULL;
    this->pFlatFieldMult = NULL;
    this->flatFieldMultScale = 0.;
    this->pFilter     = NULL;
    setIntegerParam(NDPluginProcessValidBackground, 0);
    setIntegerParam(NDPluginProcessValidFlatField, 0);
    setIntegerParam(NDPluginProcessAutoOffsetScale, 0);

    /* Set the plugin type string */
    setStringParam(NDPluginDriverPluginType, "NDPluginProcess");

    // Enable ArrayCallbacks.
    // This plugin currently ignores this setting and always does callbacks, so make the setting reflect the behavior
    setIntegerParam(NDArrayCallbacks, 1);

    /* Try to connect to the array port */
    connectToArrayPort();
}

/** Configuration command */
extern "C" int NDProcessConfigure(const char *portName, int queueSize, int blockingCallbacks,
                                 const char *NDArrayPort, int NDArrayAddr,
                                 int maxBuffers, size_t maxMemory,
                                 int priority, int stackSize)
{
    NDPluginProcess *pPlugin = new NDPluginProcess(portName, queueSize, blockingCallbacks, NDArrayPort, NDArrayAddr,
                                                   maxBuffers, maxMemory, priority, stackSize);
    return pPlugin->start();
}

/* EPICS iocsh shell commands */
static const iocshArg initArg0 = { "portName",iocshArgString};
static const iocshArg initArg1 = { "frame queue size",iocshArgInt};
static const iocshArg initArg2 = { "blocking callbacks",iocshArgInt};
static const iocshArg initArg3 = { "NDArrayPort",iocshArgString};
static const iocshArg initArg4 = { "NDArrayAddr",iocshArgInt};
static const iocshArg initArg5 = { "maxBuffers",iocshArgInt};
static const iocshArg initArg6 = { "maxMemory",iocshArgInt};
static const iocshArg initArg7 = { "priority",iocshArgInt};
static const iocshArg initArg8 = { "stackSize",iocshArgInt};
static const iocshArg * const initArgs[] = {&initArg0,
                                            &initArg1,
                                            &initArg2,
                                            &initArg3,
                                            &initArg4,
                                            &initArg5,
                                            &initArg6,
                                            &initArg7,
                                            &initArg8};
static const iocshFuncDef initFuncDef = {"NDProcessConfigure",9,initArgs};
static void initCallFunc(const iocshArgBuf *args)
{
    NDProcessConfigure(args[0].sval, args[1].ival, args[2].ival,
                       args[3].sval, args[4].ival, args[5].ival,
                       args[6].ival, args[7].ival, args[8].ival);
}

extern "C" void NDProcessRegister(void)
{
    iocshRegister(&initFuncDef,initCallFunc);
}

extern "C" {
epicsExportRegistrar(NDProcessRegister);
}
