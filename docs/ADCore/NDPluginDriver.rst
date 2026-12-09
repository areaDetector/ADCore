NDPluginDriver
==============

NDPluginDriver inherits from
`asynNDArrayDriver <areaDetectorDoc.html#asynNDArrayDriver>`__.
NDPluginDriver is the class from which actual plugins are directly
derived. The EPICS database NDArrayBase.template provides access to each
of the parameters defined in asynNDArrayDriver, and the
`asynNDArrayDriver <areaDetectorDoc.html#asynNDArrayDriver>`__
documentation describes that database. The NDPluginDriver class handles
most of the details of processing NDArray callbacks from the driver.
Plugins derived from this class typically need to implement the
processCallbacks method, and one or more of the write(Int32, Float64,
Octet) methods. The `NDPluginDriver class
documentation <../areaDetectorDoxygenHTML/class_n_d_plugin_driver.html>`__ 
describes this class in detail.

NDPluginDriver defines parameters that all plugin drivers should
implement if possible. These parameters are defined by strings (drvInfo
strings in asyn) with an associated asyn interface, and access
(read-only or read-write). The EPICS database NDPluginBase.template
provides access to these standard plugin parameters, listed in the
following table.

.. cssclass:: table-bordered table-striped table-hover
.. flat-table::
  :header-rows: 2
  :widths: 5 5 60 10 10 10

  * -
    -
    - **Parameter Definitions in NDPluginDriver.h and EPICS Record Definitions in NDPluginBase.template**
  * - asyn interface
    - Access
    - Description
    - drvInfo string
    - EPICS record name
    - EPICS record type
  * -
    -
    - **Information about this plugin**
  * - asynOctet
    - r/o
    - A string describing the plugin type.
    - PLUGIN_TYPE
    - $(P)$(R)PluginType_RBV
    - stringin
  * - asynOctet
    - r/o
    - The EPICS device prefix $(P) of this plugin's records. Written once at iocInit;
      puts are rejected. Used to group plugins in the `Plugin inventory`_.
    - PLUGIN_DEVICE_PREFIX
    - $(P)$(R)DevicePrefix, $(P)$(R)DevicePrefix_RBV
    - stringout, stringin
  * - asynOctet
    - r/o
    - The EPICS record prefix $(P)$(R) of this plugin's records. Written once at iocInit;
      puts are rejected. Published for each plugin in the `Plugin inventory`_.
    - PLUGIN_PV_PREFIX
    - $(P)$(R)PvPrefix, $(P)$(R)PvPrefix_RBV
    - stringout, stringin
  * -
    -
    - **asyn NDArray driver doing callbacks to this plugin**
  * - asynOctet
    - r/w
    - asyn port name for NDArray driver that will make callbacks to this plugin. This
      port can be changed at run time, connecting the plugin to a different NDArray driver.
    - NDARRAY_PORT
    - $(P)$(R)NDArrayPort, (P)$(R)NDArrayPort_RBV
    - stringout, stringin
  * - asynInt32
    - r/w
    - asyn port address for NDArray driver that will make callbacks to this plugin. This
      address can be changed at run time, connecting the plugin to a different address
      in the NDArray driver.
    - NDARRAY_ADDR
    - $(P)$(R)NDArrayAddress, $(P)$(R)NDArrayAddress_RBV
    - longout, longin
  * -
    -
    - **Queue size and status**
  * - asynInt32
    - r/w
    - The total queue size for callbacks when BlockingCallbacks=0. This can be changed
      at run time to increase or decrease the size of the queue and thus the buffering
      in this plugin. This changes the memory requirements of the plugin. When the queue
      size is changed the plugin temporarily stops the callbacks from the input driver
      and waits for all NDArrays currently in the queue to process.
    - QUEUE_SIZE
    - $(P)$(R)QueueSize, $(P)$(R)QueueSize_RBV
    - longout, longin
  * - asynInt32
    - r/o
    - The number of free queue elements. This record goes into minor alarm when the queue
      is 75% full and major alarm when the queue is 100% full.
    - QUEUE_FREE
    - $(P)$(R)QueueFree
    - longin
  * - asynInt32
    - r/w
    - Writing 1 to this record releases all NDArrays waiting in the input queue without
      processing them. Arrays currently being processed are not affected. The dropped
      arrays are added to DroppedArrays.
    - CLEAR_QUEUE
    - $(P)$(R)ClearQueue
    - bo
  * - asynInt32
    - r/w
    - Controls what happens to NDArrays waiting in the input queue when EnableCallbacks
      is set to Disable. Disable (0, default) = the plugin continues to process them,
      Enable (1) = they are released without being processed, as with ClearQueue.
    - CLEAR_QUEUE_ON_DISABLE
    - $(P)$(R)ClearQueueOnDisable, $(P)$(R)ClearQueueOnDisable_RBV
    - bo, bi
  * - N/A
    - r/o
    - The number of used queue elements.
    - N/A
    - $(P)$(R)QueueUse
    - calc
  * -
    -
    - **Number of threads**
  * - asynInt32
    - r/o
    - The maximum number of threads that this plugin is allowed to use. This is defined
      when the plugin is created, and cannot be changed at run-time. Note that some plugins
      are not thread-safe for multiple threads running in the same plugin object, and
      these must force MaxThreads=1.
    - MAX_THREADS
    - $(P)$(R)MaxThreads_RBV
    - longin
  * - asynInt32
    - r/w
    - The number of threads to use for this plugin. The value must be between 1 and MaxThreads.
    - NUM_THREADS
    - $(P)$(R)NumThreads, $(P)$(R)NumThreads_RBV
    - longout, longin
  * - asynInt32
    - r/w
    - Selects whether the plugin outputs NDArrays in the order in which they arrive (Unsorted=0)
      or sorted by UniqueId (Sorted=1).
    - SORT_MODE
    - $(P)$(R)SortMode, $(P)$(R)SortMode_RBV
    - mbbo, mbbi
  * - asynFloat64
    - r/w
    - Sets the minimum time that the plugin will wait for preceeding arrays to arrive
      before outputting array N when SortMode=Sorted.
    - SORT_TIME
    - $(P)$(R)SortTime, $(P)$(R)SortTime_RBV
    - ao, ai
  * - asynInt32
    - r/w
    - The maximum allowed size of the std::multiset. This can be changed at run time to
      increase or decrease the size of the queue and thus the buffering in this plugin.
      This changes the memory requirements of the plugin.
    - SORT_SIZE
    - $(P)$(R)SortSize, $(P)$(R)SortSize_RBV
    - longout, longin
  * - asynInt32
    - r/o
    - The number of NDArrays remaining before the std::multiset will not be allowed to
      grow larger and the plugin may begin to drop output frames.
    - SORT_FREE
    - $(P)$(R)SortFree
    - longin
  * - asynInt32
    - r/w
    - The number of NDArrays that have been output in the "wrong" order. The definition
      of the wrong order for NDArray[N] is that NDArray[N].uniqueId=NDArray[N-1].uniqueId
      or NDArray[N].uniqueId=NDArray[N-1].uniqueId+1. The reason for the equality test
      is explained above.
    - DISORDERED_ARRAYS
    - $(P)$(R)DisorderedArrays, $(P)$(R)DisorderedArrays_RBV
    - longout, longin
  * - asynInt32
    - r/w
    - Counter that increments by 1 each time an NDArray callback occurs when SortMode=1
      and the std::multiset is full (SortFree=0), so the NDArray cannot be added to the
      std::multiset.
    - DROPPED_OUTPUT_ARRAYS
    - $(P)$(R)DroppedOutputArrays, $(P)$(R)DroppedOutputArrays_RBV
    - longout, longin
  * -
    -
    - **Callback enable, throttling, and statistics**
  * - asynInt32
    - r/w
    - Enable (1) or disable (0) callbacks from the driver to this plugin. If callbacks
      are disabled then the plugin will normally be idle and consume no CPU resources.
      When disabling the plugin it will continue to process any NDArrays that are already
      in the queue, unless ClearQueueOnDisable is set to Enable.
    - ENABLE_CALLBACKS
    - $(P)$(R)EnableCallbacks, $(P)$(R)EnableCallbacks_RBV
    - bo, bi
  * - asynInt32
    - r/w
    - 0 = callbacks from the driver do not block; the NDArray data is put on a queue and
      the callback processes in one of the plugin threads.
      , 1 = callbacks from the driver block; the callback processes in the driver callback
      thread.
    - BLOCKING_CALLBACKS
    - $(P)$(R)BlockingCallbacks, $(P)$(R)BlockingCallbacks_RBV
    - bo, bi
  * - asynInt32
    - r/w
    - NDPluginDriver maintains a pointer to the last NDArray that the plugin received.
      If the ProcessPlugin record is processed then the plugin runs again using this same
      NDArray. This can be used to change the plugin parameters and observe the effects
      on downstream plugins and image viewers without requiring the underlying detector
      to collect another NDArray. When the plugin is disabled the cached NDArray is released
      back to the NDArrayPool.
    - PROCESS_PLUGIN
    - $(P)$(R)ProcessPlugin
    - bo
  * - asynFloat64
    - r/o
    - The execution time when the plugin processes. This is useful for measuring the performance
      of the plugin
    - EXECUTION_TIME
    - $(P)$(R)ExecutionTime_RBV
    - ai
  * - asynFloat64
    - r/w
    - The minimum time in seconds between calls to processCallbacks. Any callbacks occuring
      before this minimum time has elapsed will be ignored. 0 means no minimum time, i.e.
      process all callbacks.
    - MIN_CALLBACK_TIME
    - $(P)$(R)MinCallbackTime, $(P)$(R)MinCallbackTime_RBV
    - ao, ai
  * - asynFloat64
    - r/w
    - The maximum data output rate in bytes/s. If the output rate would exceed this then
      the output array is dropped and DroppedOutputArrays is incremented. This can be
      useful, for example, to limit the network bandwidth from a plugin. For most plugins
      this logic is implemented in NDPluginDriver::endProcessCallbacks() when the plugin
      is finishing its operation and is doing callbacks to any downstream plugins. However,
      the NDPluginPva and NDPluginStdArrays plugins are treated differently because the
      output we generally want to throttle is not the NDArray passed to downstream plugins,
      but rather the size of the output for the pvaServer (NDPluginPva) or the size of
      the arrays passed back to device support for waveform records (NDPluginStdArrays).
      For these plugins the throttling logic is thus also implemented inside the plugin.
      If these plugins are throttled then they really do no useful work, and so ArrayCounter
      is not incremented. This makes the ArrayRate reflect the rate at which the plugin
      is actually doing useful work. For NDPluginStdArrays this is also important because
      clients (e.g. ImageJ) may monitor the ArrayCounter_RBV field to decide when to read
      the array and update the display.
    - MAX_BYTE_RATE
    - $(P)$(R)MaxByteRate, $(P)$(R)MaxByteRate_RBV
    - ao, ai
  * - asynInt32
    - r/w
    - Counter that increments by 1 each time an NDArray callback occurs when NDPluginDriverBlockingCallbacks=0
      and the plugin driver queue is full, so the callback cannot be processed.
    - DROPPED_ARRAYS
    - $(P)$(R)DroppedArrays, $(P)$(R)DroppedArrays_RBV
    - longout, longin
  * -
    -
    - **Debugging control**
  * - N/A
    - N/A
    - N/A
    - $(P)$(R)AsynIO
    - asyn

Sorting of output NDArrays
--------------------------
When using a plugin with multiple threads, or when the input plugin is NDPluginGather
it is likely that the NDArray output will be slightly out of order, i.e. NDArray::uniqueId
fields will not be monotonically increasing. This is because the threads are running
asynchronously and at slightly different speeds. As a consequence a file plugin
downstream of this plugin would write NDArrays to the file in the "wrong" order.
Plugins have an option to sort the NDArrays by uniqueId to attempt to output them
in the correct order. This sorting option is enabled by setting SortMode=Sorted,
and works using the following algorithm:

- An std::multiset object is created to store the NDArray output pointers as they
  are received in NDArrayDriver::endProcessCallbacks. This is the method that all derived
  classes must call to output NDArrays to downstream plugins. This std::multiset also
  stores the time at which each NDArray was received by the NDArrayDriver::endProcessCallbacks
  method. This multiset is automatically sorted by the uniqueId of each NDArray.

- A worker thread is created which processes at the time interval specified by SortTime.
  This thread outputs the next array (NDArray[N]) in the multiset if any of the following
  are true:

  - NDArray[N].uniqueId = NDArray[N-1].uniqueId. This allows for the case where multiple
    upstream plugins are processing the same NDArray. This may happen, for example,
    if NDPluginGather is being used and not all of its inputs are getting their NDArrays
    from from NDPluginScatter.

  - NDArray[N].uniqueId = NDArray[N-1].uniqueId + 1. This is the normal case.

  - NDArray[N] has been in the multiset for longer than SortTime. This will be the
    case if the next array that <i>should</i> have been output has not arrived, perhaps
    because it has been dropped by some upstream plugin and will never arrive. Increasing
    the SortTime will allow longer for out of order arrays to arrive, at the expense
    of more memory because the multiset will grow larger before outputting the arrays.

When NDArrays are added to the multiset they have their reference count increased,
and so will still be consuming memory. The multiset is limited in size to SortSize.
If the multiset would grow larger than this because arrays are arriving faster than
they are being removed with the specified SortTime, then they will be dropped in
the same manner as when NDArrays are dropped from the normal input queue. In this
case DroppedOutputArrays will be incremented. Note that because NDArrays can be
stored in both the normal input queue and the multiset the total memory potentially
used by the plugin is determined by both QueueSize and SortSize.
If the plugin is receiving 500 NDArrays/s (2 ms period), and the maximum time the
plugin threads require to execute is 20 msec, then the minimum value of SortTime
should be 0.02 sec, and the minimum value of SortSize would be 10. It is a good
idea to add a safety margin to these values, so perhaps SortSize=50 and SortTime=0.04
sec.

Plugin inventory
----------------
When ADCore is built with WITH_PVA=YES or WITH_PVXS=YES, every plugin registers itself
in a process-wide inventory that is published over PVAccess when the IOC starts.
This lets clients discover which plugins an IOC contains, and the PV prefix of each,
without any knowledge of the IOC startup script.

The DevicePrefix and PvPrefix records in NDPluginBase.template pass $(P) and $(P)$(R)
to the plugin at iocInit. Plugins whose NDPluginBase.template records are not loaded
are not included in the inventory.

One PVAccess channel is published for each device prefix, named $(P)Plugins_RBV.
The inventory is built once, when the IOC reaches the running state, so plugins
created after iocInit are not included. The IOC must run a PVAccess server, e.g.
startPVAServer when built with WITH_PVA, or the PVXS IOC server when built with WITH_PVXS.

The channel suffix can be changed with the following iocsh command, which must be
called before iocInit:

::

  NDPluginInventorySetPvSuffix("Plugins_RBV")

The published structure is keyed first by plugin type, and then by asyn port name.
Characters that are not valid in PVAccess field names (anything other than letters,
digits and underscore) are replaced with underscores in these keys. Each plugin is a
structure with the following fields:

- portName (string): the asyn port name of the plugin.
- pvPrefix (string): the plugin's record prefix $(P)$(R).
- children (structure): plugins nested under this plugin, keyed by plugin type and port
  name in the same way. Empty if the plugin has no children.

A plugin is nested under the plugin with the longest PV prefix that its own PV prefix
starts with, provided the match ends at a separator such as ``:``. For example
``13SIM1:Proc1:TIFF:`` is nested under ``13SIM1:Proc1:``, but ``13SIM1:ROI10:`` is not
nested under ``13SIM1:ROI1:``. Nesting is based only on PV names, not on which plugin
provides the NDArrays.

With PREFIX=13SIM1:, the plugins created by EXAMPLE_commonPlugins.cmd are published on
13SIM1:Plugins_RBV with the following structure. Note the TIFF plugin used by the processing
plugin, and the time series plugins used by the statistics and attribute plugins,
which are nested as children.

::

  structure
      structure NDFileHDF5
          structure FileHDF1
              string portName FileHDF1
              string pvPrefix 13SIM1:HDF1:
              structure children
      structure NDFileJPEG
          structure FileJPEG1
              string portName FileJPEG1
              string pvPrefix 13SIM1:JPEG1:
              structure children
      structure NDFileNetCDF
          structure FileNetCDF1
              string portName FileNetCDF1
              string pvPrefix 13SIM1:netCDF1:
              structure children
      structure NDFileNexus
          structure FileNexus1
              string portName FileNexus1
              string pvPrefix 13SIM1:Nexus1:
              structure children
      structure NDFileTIFF
          structure FileTIFF1
              string portName FileTIFF1
              string pvPrefix 13SIM1:TIFF1:
              structure children
      structure NDPluginAttribute
          structure ATTR1
              string portName ATTR1
              string pvPrefix 13SIM1:Attr1:
              structure children
                  structure NDPluginTimeSeries
                      structure ATTR1_TS
                          string portName ATTR1_TS
                          string pvPrefix 13SIM1:Attr1:TS:
                          structure children
      structure NDPluginBadPixel
          structure BADPIX1
              string portName BADPIX1
              string pvPrefix 13SIM1:BadPix1:
              structure children
      structure NDPluginCircularBuff
          structure CB1
              string portName CB1
              string pvPrefix 13SIM1:CB1:
              structure children
      structure NDPluginCodec
          structure CODEC1
              string portName CODEC1
              string pvPrefix 13SIM1:Codec1:
              structure children
          structure CODEC2
              string portName CODEC2
              string pvPrefix 13SIM1:Codec2:
              structure children
      structure NDPluginColorConvert
          structure CC1
              string portName CC1
              string pvPrefix 13SIM1:CC1:
              structure children
          structure CC2
              string portName CC2
              string pvPrefix 13SIM1:CC2:
              structure children
      structure NDPluginFFT
          structure FFT1
              string portName FFT1
              string pvPrefix 13SIM1:FFT1:
              structure children
      structure NDPluginGather
          structure GATHER1
              string portName GATHER1
              string pvPrefix 13SIM1:Gather1:
              structure children
      structure NDPluginOverlay
          structure OVER1
              string portName OVER1
              string pvPrefix 13SIM1:Over1:
              structure children
      structure NDPluginProcess
          structure PROC1
              string portName PROC1
              string pvPrefix 13SIM1:Proc1:
              structure children
                  structure NDFileTIFF
                      structure PROC1TIFF
                          string portName PROC1TIFF
                          string pvPrefix 13SIM1:Proc1:TIFF:
                          structure children
      structure NDPluginPva
          structure PVA1
              string portName PVA1
              string pvPrefix 13SIM1:Pva1:
              structure children
      structure NDPluginROI
          structure ROI1
              string portName ROI1
              string pvPrefix 13SIM1:ROI1:
              structure children
          structure ROI2
              string portName ROI2
              string pvPrefix 13SIM1:ROI2:
              structure children
          structure ROI3
              string portName ROI3
              string pvPrefix 13SIM1:ROI3:
              structure children
          structure ROI4
              string portName ROI4
              string pvPrefix 13SIM1:ROI4:
              structure children
      structure NDPluginROIStat
          structure ROISTAT1
              string portName ROISTAT1
              string pvPrefix 13SIM1:ROIStat1:
              structure children
      structure NDPluginScatter
          structure SCATTER1
              string portName SCATTER1
              string pvPrefix 13SIM1:Scatter1:
              structure children
      structure NDPluginStats
          structure STATS1
              string portName STATS1
              string pvPrefix 13SIM1:Stats1:
              structure children
                  structure NDPluginTimeSeries
                      structure STATS1_TS
                          string portName STATS1_TS
                          string pvPrefix 13SIM1:Stats1:TS:
                          structure children
          structure STATS2
              string portName STATS2
              string pvPrefix 13SIM1:Stats2:
              structure children
                  structure NDPluginTimeSeries
                      structure STATS2_TS
                          string portName STATS2_TS
                          string pvPrefix 13SIM1:Stats2:TS:
                          structure children
          structure STATS3
              string portName STATS3
              string pvPrefix 13SIM1:Stats3:
              structure children
                  structure NDPluginTimeSeries
                      structure STATS3_TS
                          string portName STATS3_TS
                          string pvPrefix 13SIM1:Stats3:TS:
                          structure children
          structure STATS4
              string portName STATS4
              string pvPrefix 13SIM1:Stats4:
              structure children
                  structure NDPluginTimeSeries
                      structure STATS4_TS
                          string portName STATS4_TS
                          string pvPrefix 13SIM1:Stats4:TS:
                          structure children
          structure STATS5
              string portName STATS5
              string pvPrefix 13SIM1:Stats5:
              structure children
                  structure NDPluginTimeSeries
                      structure STATS5_TS
                          string portName STATS5_TS
                          string pvPrefix 13SIM1:Stats5:TS:
                          structure children
      structure NDPluginTransform
          structure TRANS1
              string portName TRANS1
              string pvPrefix 13SIM1:Trans1:
              structure children
