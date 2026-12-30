/** NDArray.h
 *
 * N-dimensional array definition
 *
 *
 * Mark Rivers
 * University of Chicago
 * May 10, 2008
 *
 */

#ifndef NDArray_H
#define NDArray_H

#include <set>

#include <epicsMutex.h>
#include <epicsEvent.h>
#include <epicsTime.h>
#include <ellLib.h>

#include "NDAttribute.h"
#include "NDAttributeList.h"
#include "NDCodec.h"

/** The maximum number of dimensions in an NDArray */
#define ND_ARRAY_MAX_DIMS 10

typedef void *(*MallocFunc_t)(size_t size);
typedef void (*FreeFunc_t)(void *ptr);
extern MallocFunc_t defaultFrameMalloc;
extern FreeFunc_t defaultFrameFree;

/** Enumeration of color modes for NDArray attribute "colorMode" */
typedef enum
{
    NDColorModeMono,    /**< Monochromatic image */
    NDColorModeBayer,   /**< Bayer pattern image, 1 value per pixel but with color filter on detector */
    NDColorModeRGB1,    /**< RGB image with pixel color interleave, data array is [3, NX, NY] */
    NDColorModeRGB2,    /**< RGB image with row color interleave, data array is [NX, 3, NY]  */
    NDColorModeRGB3,    /**< RGB image with plane color interleave, data array is [NX, NY, 3]  */
    NDColorModeYUV444,  /**< YUV image, 3 bytes encodes 1 RGB pixel */
    NDColorModeYUV422,  /**< YUV image, 4 bytes encodes 2 RGB pixel */
    NDColorModeYUV411   /**< YUV image, 6 bytes encodes 4 RGB pixels */
} NDColorMode_t;

/** Enumeration of Bayer patterns for NDArray attribute "bayerPattern".
  * This value is only meaningful if colorMode is NDColorModeBayer.
  * This value is needed because the Bayer pattern will change when reading out a
  * subset of the chip, for example if the X or Y offset values are not even numbers */
typedef enum
{
    NDBayerRGGB        = 0,    /**< First line RGRG, second line GBGB... */
    NDBayerGBRG        = 1,    /**< First line GBGB, second line RGRG... */
    NDBayerGRBG        = 2,    /**< First line GRGR, second line BGBG... */
    NDBayerBGGR        = 3     /**< First line BGBG, second line GRGR... */
} NDBayerPattern_t;

/** Structure defining a dimension of an NDArray */
typedef struct NDDimension {
    size_t size;    /**< The number of elements in this dimension of the array */
    size_t offset;  /**< The offset relative to the origin of the original data source (detector, for example).
                      * If a selected region of the detector is being read, then this value may be > 0.
                      * The offset value is specified in unbinned pixels, and in the default orientation, not reversed.
                      * The offset value is cumulative, so if a plugin such as NDPluginROI further selects
                      * a subregion, the offset is relative to the first element in the detector, and not
                      * to the first element of the region passed to NDPluginROI. */
    int binning;    /**< The binning (pixel summation, 1=no binning) relative to original data source (detector, for example)
                      * The offset value is cumulative, so if a plugin such as NDPluginROI performs binning,
                      * the binning is expressed relative to the pixels in the detector and not to the possibly
                      * binned pixels passed to NDPluginROI.*/
    int reverse;    /**< The orientation (0=normal, 1=reversed) relative to the original data source (detector, for example)
                      * This value is cumulative, so if a plugin such as NDPluginROI reverses the data, the value must
                      * reflect the orientation relative to the original detector, and not to the possibly
                      * reversed data passed to NDPluginROI. */
} NDDimension_t;

/** Structure returned by NDArray::getInfo */
typedef struct NDArrayInfo {
    size_t nElements;       /**< The total number of elements in the array */
    int bytesPerElement;    /**< The number of bytes per element in the array */
    size_t totalBytes;      /**< The total number of bytes required to hold the array;
                              *  this may be less than NDArray::dataSize. */
                            /**< The following are mostly useful for color images (RGB1, RGB2, RGB3) */
    NDColorMode_t colorMode; /**< The color mode */
    int xDim;               /**< The array index which is the X dimension */
    int yDim;               /**< The array index which is the Y dimension */
    int colorDim;           /**< The array index which is the color dimension */
    size_t xSize;           /**< The X size of the array */
    size_t ySize;           /**< The Y size of the array */
    size_t colorSize;       /**< The color size of the array */
    size_t xStride;         /**< The number of array elements between X values */
    size_t yStride;         /**< The number of array elements between Y values */
    size_t colorStride;     /**< The number of array elements between color values */
} NDArrayInfo_t;

/** N-dimensional array class; each array has a set of dimensions, a data type, pointer to data, and optional attributes.
  * An NDArray also has a uniqueId and timeStamp that to identify it. NDArray objects can be allocated
  * by an NDArrayPool object, which maintains a free list of NDArrays for efficient memory management. */
class ADCORE_API NDArray {
public:
    /* Methods */
    NDArray();
    NDArray(int ndims, size_t *dims, NDDataType_t dataType, size_t dataSize, void *pData);
    virtual ~NDArray();
    int          initDimension   (NDDimension_t *pDimension, size_t size);
    static int   computeArrayInfo(int ndims, size_t *dims, NDDataType_t dataType, NDArrayInfo *pInfo);
    int          getInfo         (NDArrayInfo_t *pInfo);
    int          reserve();
    int          release();
    int          getReferenceCount() const {return referenceCount;}
    int          report(FILE *fp, int details);
    friend class NDArrayPool;

private:
    ELLNODE      node;              /**< This must come first because ELLNODE must have the same address as NDArray object */
    int          referenceCount;    /**< Reference count for this NDArray=number of clients who are using it */

public:
    class NDArrayPool *pNDArrayPool;  /**< The NDArrayPool object that created this array */
    class asynNDArrayDriver *pDriver; /**< Non-owning pointer to the creating driver; may dangle after driver
                                      * destruction even while this array is retained. Use reserve()/release()
                                      * for array lifetime; do not dereference without ensuring driver lifetime. */
    int           uniqueId;     /**< A number that must be unique for all NDArrays produced by a driver after is has started */
    double        timeStamp;    /**< The time stamp in seconds for this array; seconds since EPICS epoch (00:00:00 UTC, January 1, 1990)
                                  * is recommended, but some drivers may use a different start time.*/
    epicsTimeStamp epicsTS;     /**< The epicsTimeStamp; this is set with pasynManager->updateTimeStamp(),
                                  * and can come from a user-defined timestamp source. */
    int           ndims;        /**< The number of dimensions in this array; minimum=1. */
    NDDimension_t dims[ND_ARRAY_MAX_DIMS]; /**< Array of dimension sizes for this array; first ndims values are meaningful. */
    NDDataType_t  dataType;     /**< Data type for this array. */
    size_t        dataSize;     /**< Data size for this array; actual amount of memory allocated for *pData, may be more than
                                  * required to hold the array*/
    void          *pData;       /**< Pointer to the array data.
                                  * The data is assumed to be stored in the order of dims[0] changing fastest, and
                                  * dims[ndims-1] changing slowest. */
    NDAttributeList *pAttributeList;  /**< Linked list of attributes */
    NDCodec_t codec;            /**< Definition of codec used to compress the data. */
    size_t compressedSize;      /**< Size of the compressed data. Should be equal to dataSize if pData is uncompressed. */
};

// This class defines the object that is contained in the std::multilist for sorting NDArrays in the freeList_.
// It defines the < operator to use the NDArray::dataSize field as the sort key

// We would like to hide this class definition in NDArrayPool.cpp and just forward reference it here.
// That works on Visual Studio, and on gcc if instantiating plugins as heap variables with "new", but fails on gcc
// if instantiating plugins as automatic variables.
//class sortedListElement;

class freeListElement {
    public:
        freeListElement(NDArray *pArray, size_t dataSize) {
          pArray_ = pArray;
          dataSize_ = dataSize;}
        friend bool operator<(const freeListElement& lhs, const freeListElement& rhs) {
            return (lhs.dataSize_ < rhs.dataSize_);
        }
        NDArray *pArray_;
        size_t dataSize_;
    private:
        freeListElement(); // Default constructor is private so objects cannot be constructed without arguments
};

/** The NDArrayPool class manages a free list (pool) of NDArray objects.
  * Drivers allocate NDArray objects from the pool, and pass these objects to plugins.
  * Plugins increase the reference count on the object when they place the object on
  * their queue, and decrease the reference count when they are done processing the
  * array. When the reference count reaches 0 again the NDArray object is placed back
  * on the free list. This mechanism minimizes the copying of array data in plugins.
  */
class ADCORE_API NDArrayPool {
public:
    NDArrayPool  (class asynNDArrayDriver *pDriver, size_t maxMemory);
    virtual ~NDArrayPool();
    NDArray*     alloc(int ndims, size_t *dims, NDDataType_t dataType, size_t dataSize, void *pData);
    NDArray*     copy(NDArray *pIn, NDArray *pOut, bool copyData, bool copyDimensions=true, bool copyDataType=true);

    int          reserve(NDArray *pArray);
    int          release(NDArray *pArray);
    int          convert(NDArray *pIn,
                         NDArray **ppOut,
                         NDDataType_t dataTypeOut,
                         NDDimension_t *outDims);
    int          convert(NDArray *pIn,
                         NDArray **ppOut,
                         NDDataType_t dataTypeOut);
    int          report(FILE  *fp, int details);
    int          getNumBuffers();
    size_t       getMaxMemory();
    size_t       getMemorySize();
    int          getNumFree();
    void         emptyFreeList();
    void         stopAllocations();
    bool         waitForAllArrays(double timeout);
    void         releaseDriver();
    void         incrementQueuedArrayCount();
    void         decrementQueuedArrayCount();
    static void  setDefaultFrameMemoryFunctions(MallocFunc_t newMalloc,
                                                FreeFunc_t newFree);
    virtual void* frameMalloc(size_t size);
    virtual void frameFree(void *ptr);

protected:
    /** The following methods should be implemented by a pool class
      * that manages objects derived from the NDArray class.
      */
    virtual NDArray* createArray();
    virtual void onAllocateArray(NDArray *pArray);
    virtual void onReserveArray(NDArray *pArray);
    virtual void onReleaseArray(NDArray *pArray);

private:
    void emptyFreeListLocked();
    std::multiset<freeListElement> freeList_;
    epicsMutexId listLock_;      /**< Mutex to protect the free list */
    epicsEventId arraysReturnedEvent_;
    int          numBuffers_;
    bool         stopping_;
    bool         driverReleased_;
    size_t       maxMemory_;     /**< Maximum bytes of memory this object is allowed to allocate; -1=unlimited */
    size_t       memorySize_;    /**< Number of bytes of memory this object has currently allocated */
    class asynNDArrayDriver *pDriver_; /**< The asynNDArrayDriver that created this object */
};

#endif
