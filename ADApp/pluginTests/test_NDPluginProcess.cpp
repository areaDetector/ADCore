/*
 * test_NDPluginProcess.cpp
 *
 *  Created on: 18 Dec 2026
 *      Author: Jakub Wlodek
 */

#include <stdio.h>

#include "boost/test/unit_test.hpp"

#include <NDPluginDriver.h>
#include <NDArray.h>
#include <asynDriver.h>

#include <vector>
#include <boost/shared_ptr.hpp>

#include "testingutilities.h"
#include "ProcessPluginWrapper.h"

namespace {

const size_t sizeX = 37, sizeY = 41;
const size_t nPixels = sizeX * sizeY;

struct ProcessPluginTestFixture
{
  boost::shared_ptr<asynNDArrayDriver> driver;
  boost::shared_ptr<ProcessPluginWrapper> proc;
  TestingPlugin *downstream;
  NDArrayPool *pool;

  ProcessPluginTestFixture()
  {
    std::string simport("simProc"), testport("Proc");
    uniqueAsynPortName(simport);
    uniqueAsynPortName(testport);

    driver = boost::shared_ptr<asynNDArrayDriver>(new asynNDArrayDriver(simport.c_str(), 1, 0, 0,
                                                    asynGenericPointerMask, asynGenericPointerMask,
                                                    0, 0, 0, 0));
    pool = driver->pNDArrayPool;
    proc = boost::shared_ptr<ProcessPluginWrapper>(new ProcessPluginWrapper(testport, simport));
    downstream = new TestingPlugin(testport.c_str(), 0);
    proc->start();
    proc->write(NDPluginDriverEnableCallbacksString, 1);
    proc->write(NDPluginDriverBlockingCallbacksString, 1);
    initParams();
  }

  ~ProcessPluginTestFixture()
  {
    proc.reset();
    driver.reset();
  }

  /* Outside an IOC no records initialize these parameters, so give every one a defined value
   * to keep the results independent of the plugin implementation. */
  void initParams()
  {
    const char *intParams[] = {
      NDPluginProcessEnableBackgroundString, NDPluginProcessEnableFlatFieldString,
      NDPluginProcessEnableOffsetScaleString, NDPluginProcessAutoOffsetScaleString,
      NDPluginProcessEnableLowClipString, NDPluginProcessEnableHighClipString,
      NDPluginProcessEnableFilterString, NDPluginProcessResetFilterString,
      NDPluginProcessAutoResetFilterString, NDPluginProcessFilterCallbacksString,
    };
    const char *doubleParams[] = {
      NDPluginProcessOffsetString, NDPluginProcessLowClipThreshString,
      NDPluginProcessLowClipValueString, NDPluginProcessHighClipThreshString,
      NDPluginProcessHighClipValueString,
      NDPluginProcessOOffsetString, NDPluginProcessOC1String, NDPluginProcessOC2String,
      NDPluginProcessOC3String, NDPluginProcessOC4String,
      NDPluginProcessFOffsetString, NDPluginProcessFC1String, NDPluginProcessFC2String,
      NDPluginProcessFC3String, NDPluginProcessFC4String,
      NDPluginProcessROffsetString, NDPluginProcessRC1String, NDPluginProcessRC2String,
    };
    for (size_t i=0; i<sizeof(intParams)/sizeof(intParams[0]); i++) proc->write(intParams[i], 0);
    for (size_t i=0; i<sizeof(doubleParams)/sizeof(doubleParams[0]); i++) proc->write(doubleParams[i], 0.0);
    proc->write(NDPluginProcessDataTypeString, -1);
    proc->write(NDPluginProcessScaleString, 1.0);
    proc->write(NDPluginProcessScaleFlatFieldString, 255.0);
    proc->write(NDPluginProcessOScaleString, 1.0);
    proc->write(NDPluginProcessFScaleString, 1.0);
    proc->write(NDPluginProcessNumFilterString, 1);
  }

  template <typename T>
  NDArray *makeArray(NDDataType_t dataType, const std::vector<double>& values)
  {
    size_t dims[2] = {sizeX, sizeY};
    NDArray *pArray = pool->alloc(2, dims, dataType, 0, NULL);
    T *pData = (T *)pArray->pData;
    for (size_t i=0; i<nPixels; i++) pData[i] = (T)values[i];
    return pArray;
  }

  void process(NDArray *pArray)
  {
    proc->lock();
    proc->processCallbacks(pArray);
    proc->unlock();
  }

  /* Pass a frame through with no processing, then save the plugin output as background or flat field */
  void saveFrame(NDArray *pArray, const char *saveParam)
  {
    process(pArray);
    proc->write(saveParam, 1);
  }
};

// Generate a random pattern for testing, with the given seed and modulus.
std::vector<double> pattern(unsigned seed, unsigned modulus)
{
  std::vector<double> v(nPixels);
  for (size_t i=0; i<nPixels; i++) v[i] = (double)(((i + seed) * 7919u) % modulus);
  return v;
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(ProcessPluginTests, ProcessPluginTestFixture)

BOOST_AUTO_TEST_CASE(test_AllOperationsMatchReference)
{
  std::vector<double> bg = pattern(1, 300);
  std::vector<double> ff = pattern(2, 2000);
  for (size_t i=0; i<nPixels; i+=5) ff[i] = 0;   // zero flat-field pixels must pass through unscaled
  std::vector<double> in = pattern(3, 60000);

  NDArray *pBg = makeArray<epicsUInt16>(NDUInt16, bg);
  NDArray *pFf = makeArray<epicsUInt16>(NDUInt16, ff);
  NDArray *pIn = makeArray<epicsUInt16>(NDUInt16, in);
  // Load the background and flat field through the plugin, the same way a user would
  saveFrame(pBg, NDPluginProcessSaveBackgroundString);
  saveFrame(pFf, NDPluginProcessSaveFlatFieldString);
  BOOST_REQUIRE_EQUAL(proc->readInt(NDPluginProcessValidBackgroundString), 1);
  BOOST_REQUIRE_EQUAL(proc->readInt(NDPluginProcessValidFlatFieldString), 1);

  const double scaleFF = 1000, offset = 3, scale = 0.75;
  const double lowThresh = 10, lowValue = 1, highThresh = 40000, highValue = 50000;
  proc->write(NDPluginProcessEnableBackgroundString, 1);
  proc->write(NDPluginProcessEnableFlatFieldString, 1);
  proc->write(NDPluginProcessScaleFlatFieldString, scaleFF);
  proc->write(NDPluginProcessEnableOffsetScaleString, 1);
  proc->write(NDPluginProcessOffsetString, offset);
  proc->write(NDPluginProcessScaleString, scale);
  proc->write(NDPluginProcessEnableLowClipString, 1);
  proc->write(NDPluginProcessLowClipThreshString, lowThresh);
  proc->write(NDPluginProcessLowClipValueString, lowValue);
  proc->write(NDPluginProcessEnableHighClipString, 1);
  proc->write(NDPluginProcessHighClipThreshString, highThresh);
  proc->write(NDPluginProcessHighClipValueString, highValue);

  // Build the expected output array.
  std::vector<double> expected(nPixels);
  for (size_t i=0; i<nPixels; i++) {
    double v = in[i] - bg[i];
    if (ff[i] != 0.) v *= scaleFF / ff[i];
    v = (v + offset) * scale;
    if (v > highThresh) v = highValue;
    if (v < lowThresh) v = lowValue;
    expected[i] = v;
  }

  // Check all output types + Automatic
  const int outTypes[] = {-1, NDFloat32, NDFloat64, NDInt32};
  for (size_t t=0; t<sizeof(outTypes)/sizeof(outTypes[0]); t++) {
    proc->write(NDPluginProcessDataTypeString, outTypes[t]);
    process(pIn);
    NDArray *pOut = downstream->arrays.back();
    BOOST_REQUIRE_EQUAL(pOut->ndims, 2);
    BOOST_REQUIRE_EQUAL(pOut->dims[0].size, sizeX);
    BOOST_REQUIRE_EQUAL(pOut->dims[1].size, sizeY);
    BOOST_REQUIRE_EQUAL(pOut->uniqueId, pIn->uniqueId);
    for (size_t i=0; i<nPixels; i++) {
      switch (pOut->dataType) {
        case NDUInt16:  BOOST_REQUIRE_EQUAL(((epicsUInt16 *)pOut->pData)[i],  (epicsUInt16)expected[i]); break;
        case NDFloat32: BOOST_REQUIRE_EQUAL(((epicsFloat32 *)pOut->pData)[i], (epicsFloat32)expected[i]); break;
        case NDFloat64: BOOST_REQUIRE_EQUAL(((epicsFloat64 *)pOut->pData)[i], expected[i]); break;
        case NDInt32:   BOOST_REQUIRE_EQUAL(((epicsInt32 *)pOut->pData)[i],   (epicsInt32)expected[i]); break;
        default: BOOST_FAIL("unexpected output data type");
      }
    }
  }

  // Changing the flat field scale must take effect on the next frame
  proc->write(NDPluginProcessDataTypeString, (int)NDFloat64);
  proc->write(NDPluginProcessEnableOffsetScaleString, 0);
  proc->write(NDPluginProcessEnableLowClipString, 0);
  proc->write(NDPluginProcessEnableHighClipString, 0);
  proc->write(NDPluginProcessScaleFlatFieldString, 2.0);
  process(pIn);
  epicsFloat64 *pData = (epicsFloat64 *)downstream->arrays.back()->pData;
  for (size_t i=0; i<nPixels; i++) {
    double v = in[i] - bg[i];
    if (ff[i] != 0.) v *= 2.0 / ff[i];
    BOOST_REQUIRE_EQUAL(pData[i], v);
  }

  pBg->release();
  pFf->release();
  pIn->release();
}

BOOST_AUTO_TEST_CASE(test_RecursiveFilterMatchesReference)
{
  const int numFilter = 3;
  const double oOffset = 0.5, oc1 = 1, oc2 = -1, oc3 = 0, oc4 = 1;
  const double fOffset = 0,   fc1 = 1, fc2 = -1, fc3 = 0, fc4 = 1;
  const double rOffset = 0, rc1 = 0, rc2 = 1;

  proc->write(NDPluginProcessDataTypeString, (int)NDFloat64);
  proc->write(NDPluginProcessEnableFilterString, 1);
  proc->write(NDPluginProcessNumFilterString, numFilter);
  proc->write(NDPluginProcessAutoResetFilterString, 1);
  proc->write(NDPluginProcessFilterCallbacksString, 0);
  proc->write(NDPluginProcessOScaleString, 1.0);
  proc->write(NDPluginProcessOOffsetString, oOffset);
  proc->write(NDPluginProcessOC1String, oc1);
  proc->write(NDPluginProcessOC2String, oc2);
  proc->write(NDPluginProcessOC3String, oc3);
  proc->write(NDPluginProcessOC4String, oc4);
  proc->write(NDPluginProcessFScaleString, 1.0);
  proc->write(NDPluginProcessFOffsetString, fOffset);
  proc->write(NDPluginProcessFC1String, fc1);
  proc->write(NDPluginProcessFC2String, fc2);
  proc->write(NDPluginProcessFC3String, fc3);
  proc->write(NDPluginProcessFC4String, fc4);
  proc->write(NDPluginProcessROffsetString, rOffset);
  proc->write(NDPluginProcessRC1String, rc1);
  proc->write(NDPluginProcessRC2String, rc2);

  std::vector<double> filter;
  int numFiltered = 0;
  for (unsigned frame=0; frame<2*numFilter+1; frame++) {
    std::vector<double> in = pattern(frame, 1000);
    bool reset = false;
    if (filter.empty()) { filter = in; reset = true; }
    if (numFiltered >= numFilter) reset = true;
    if (reset) {
      for (size_t i=0; i<nPixels; i++) filter[i] = rOffset + rc2*in[i];
      numFiltered = 0;
    }
    if (numFiltered < numFilter) numFiltered++;
    double O1 = oc1 + oc2/numFiltered, O2 = oc3 + oc4/numFiltered;
    double F1 = fc1 + fc2/numFiltered, F2 = fc3 + fc4/numFiltered;
    std::vector<double> expected(nPixels);
    for (size_t i=0; i<nPixels; i++) {
      double newData = oOffset;
      if (O1) newData += O1*filter[i];
      if (O2) newData += O2*in[i];
      double newFilter = fOffset;
      if (F1) newFilter += F1*filter[i];
      if (F2) newFilter += F2*in[i];
      expected[i] = newData;
      filter[i] = newFilter;
    }

    NDArray *pIn = makeArray<epicsUInt16>(NDUInt16, in);
    process(pIn);
    pIn->release();
    BOOST_REQUIRE_EQUAL(proc->readInt(NDPluginProcessNumFilteredString), numFiltered);
    epicsFloat64 *pData = (epicsFloat64 *)downstream->arrays.back()->pData;
    for (size_t i=0; i<nPixels; i++) BOOST_REQUIRE_EQUAL(pData[i], expected[i]);
  }
}

BOOST_AUTO_TEST_CASE(test_FilterCallbacksOnlyOutputsCompleteFilter)
{
  // Check that only the complete filter triggers output when FilterCallbacks="Array N only"
  const int numFilter = 4;
  proc->write(NDPluginProcessEnableFilterString, 1);
  proc->write(NDPluginProcessNumFilterString, numFilter);
  proc->write(NDPluginProcessAutoResetFilterString, 1);
  proc->write(NDPluginProcessFilterCallbacksString, 1);
  proc->write(NDPluginProcessFScaleString, 1.0);
  proc->write(NDPluginProcessFC1String, 1.0);
  proc->write(NDPluginProcessRC2String, 1.0);

  size_t before = downstream->arrays.size();
  for (int frame=0; frame<2*numFilter; frame++) {
    NDArray *pIn = makeArray<epicsUInt16>(NDUInt16, pattern(frame, 1000));
    process(pIn);
    pIn->release();
  }
  BOOST_CHECK_EQUAL(downstream->arrays.size() - before, 2u);
}

BOOST_AUTO_TEST_CASE(test_AutoOffsetScale)
{
  // UInt8 input spanning 20..220, so the plugin should pick offset=-20 and scale=255/200
  std::vector<double> in = pattern(5, 200);
  in[0] = 20;
  in[nPixels-1] = 220;
  for (size_t i=1; i<nPixels-1; i++) in[i] = 20 + in[i];
  NDArray *pIn = makeArray<epicsUInt8>(NDUInt8, in);

  proc->write(NDPluginProcessAutoOffsetScaleString, 1);
  process(pIn);
  pIn->release();

  BOOST_CHECK_EQUAL(proc->readDouble(NDPluginProcessOffsetString), -20.0);
  BOOST_CHECK_CLOSE(proc->readDouble(NDPluginProcessScaleString), 255.0/200.0, 1e-12);
  BOOST_CHECK_EQUAL(proc->readInt(NDPluginProcessEnableOffsetScaleString), 1);
  BOOST_CHECK_EQUAL(proc->readInt(NDPluginProcessAutoOffsetScaleString), 0);
}

BOOST_AUTO_TEST_SUITE_END()
