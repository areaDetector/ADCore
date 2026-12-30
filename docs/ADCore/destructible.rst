Destructible drivers
====================

Since asyn R4-45, subclasses of ``asynPortDriver`` can declare themselves as
destructible. This makes asyn call ``asynPortDriver::shutdownPortDriver()`` on
IOC shutdown, after which, the driver is deleted. This means that on recent
versions of asyn, destructors are run, whereas on older versions, they are not.
Performing shutdown correctly is important so that the driver disconnects from
the device properly, releasing device resources and allowing clean reconnection.

Here are the guidelines for making a destructible driver.

NDArray pool cleanup
--------------------

Driver shutdown must stop acquisition and join producer threads before calling
the base ``shutdownPortDriver()``. Call the immediate base implementation, for
example ``ADDriver::shutdownPortDriver()`` from a detector driver, rather than
skipping directly to ``asynPortDriver``. The intermediate NDArray base performs
essential cleanup even though ``ADDriver`` inherits its implementation.
The base stops new allocations from the driver's pool and releases its cached
``pArrays``. Plugin shutdown also
disconnects input callbacks, drops queued arrays, stops the sorting thread,
and releases its retained input array and sorted arrays.

The base destructor waits up to one second for arrays to return. Exit callbacks
run serially, so a longer or unlimited wait could block a later PVA callback
that owns the remaining arrays. If references remain after this wait, the pool
detaches from the driver and frees its currently available arrays. Each later
final array release frees that array; the last one also deletes the pool.
The array data and pool remain valid until their owners release them. Owners
must still return their references; references never released cannot be reclaimed.

The Stats and PVA IOC configuration commands opt into destructible-driver
support on asyn R4-45 and newer. PVA shutdown stops its callbacks before removing
its published database record and releasing its own record reference. A client
which still holds an image value may return its array after driver destruction;
the deferred pool lifetime supports this case. The legacy C++ constructors keep
their original non-destructible default for compatibility with subclasses.

Producer subclasses must release any private NDArray caches as well as stopping
their workers; the base only knows about ``pArrays``. Plugins sharing a producer's
pool must also handle failed allocations if processing overlaps pool shutdown.
``NDArrayPool::alloc()`` returns NULL after ``stopAllocations()`` as well as on
memory exhaustion. Check every allocation result before using the array. This
check complements stopping and joining producers; it does not make continued
access to a driver during or after its destruction safe.

Process, CircularBuff and TimeSeries release their private NDArray caches after
joining input callbacks. Gather disconnects each configured input while its
per-input state still exists. AttrPlot joins its exposure worker. File plugins
close an open file and release captured arrays while their format-specific
methods are still available; HDF5 also stops its flush worker. PVXS removes its
published PV and releases its image value on explicit shutdown.

These cleanup methods do not opt every plugin into automatic IOC destruction.
The IOC configuration flags still determine which objects asyn deletes. A new
destructible subclass must stop its own workers and release its private caches
before its base destructors run. Shutdown calls on an individual object must be
serialized and must begin with its driver mutex unlocked. A bounded pool wait
is not a global exit deadline: waits from several pools can accumulate, and
joining an unresponsive callback can still block shutdown.

In-process asyn clients should disconnect before their driver is deleted.
Stop file-control writes and other in-process client operations before teardown;
the shutdown methods do not serialize arbitrary client calls with deletion.
Supporting a SyncIO client that disconnects later also requires an asyn-side
check that its cached ``drvPvt`` still belongs to a live registered interface
before attempting the disconnect.
The ADCore pool lifetime changes alone cannot make a cached asyn driver pointer
safe. Remote PVA image snapshots have a different lifetime: their NDArray
reference keeps the detached pool alive until they release it.

The public ``NDArray::pDriver`` pointer does not retain a driver. Code returning
late arrays must use ``NDArray::release()`` rather than dereferencing this
pointer. It is retained for source compatibility, is not cleared on outstanding
arrays when the driver is deleted, and can therefore dangle. Even a non-NULL
value does not prove that the driver is alive. Array queue accounting uses the
pool's synchronized methods instead of this pointer.
A custom frame allocator must keep any SDK or allocator context needed
by its free function alive until the last frame is returned.

Shutdown discards queued frames. Applications requiring complete file output
must stop acquisition and wait for downstream processing and writing to finish
before exiting. Rebuild all dependent drivers, plugins, tests, and IOCs after
these changes, including relinking their executables. The ``asynNDArrayDriver``
and other base-class layouts have changed; source-compatible constructors do
not preserve binary compatibility.

The standalone ``ndarray-all-plugin-shutdown-test`` exercises the compiled
plugin types with live, stopped and deleted sources, disabled callbacks, and
pending queues. Run its matrix in separate processes with
``python ADApp/pluginTests/run-plugin-shutdown-tests.py bin/<arch>/ndarray-all-plugin-shutdown-test``.
File modes additionally check retained capture buffers and selected streaming
formats, an in-flight queued callback during stream shutdown, and repeated
shutdown after explicit stream closure. These tests use malloc-backed synthetic
images; they do not validate hardware allocator lifetimes or arbitrary external
subclasses.

Queue-count worker event cleanup
--------------------------------

The queue-count worker originally used a wake event, ``queuedArrayEvent_``,
introduced on November 2, 2018 by Mark Rivers in
`403ace59 <https://github.com/areaDetector/ADCore/commit/403ace59>`_,
"Added thread to process queued array counter." A completion event,
``queuedArrayUpdateDone_``, was introduced on December 3, 2018 by Bruno Martins
in `ce97d6cb <https://github.com/areaDetector/ADCore/commit/ce97d6cb>`_,
"Fix race condition on asynNDArrayDriver's destructor," merged through
`PR #358 <https://github.com/areaDetector/ADCore/pull/358>`_. Both events were
present in R3-4; corresponding event destruction was missing. This is a
longstanding cleanup defect, not a regression introduced by PR #619.

NDArray base shutdown now stops the queue-count worker and waits for its
``run()`` method to return using an owned ``epicsThread`` and its ``exitWait()``
method. A final completion event signal alone would not establish that the
worker had returned from the signal operation. The completion event is no longer
allocated. The wake event remains valid after explicit shutdown for queue
accounting by still-attached pools. The destructor destroys it only after the
worker has finished and the pool has detached. Repeated shutdown, shutdown
followed by deletion, direct deletion, and late release of retained NDArrays
remain supported under the serialized lifecycle contract above.

The EPICS C++ thread wrapper provides the required synchronization on Base 3.15
as well as Base 7; this does not require the newer C thread-join API. Validation
ran locally on Linux with Base 7.0.10.1-DEV and asyn revision ``243bd0f7``.
The Base 3.15 wrapper was source-reviewed; Base 3.15 and Windows runtime
validation and remote CI remain outstanding.

Measured validation results
~~~~~~~~~~~~~~~~~~~~~~~~~~~

On the tested Linux build, each of the two original events occupied 96 bytes,
representing 192 leaked bytes per driver instance. These sizes are measurements
for this platform, not portable event-size guarantees.

* The independent minimal ADDriver baseline reproduced 4,992 leaked bytes in
  52 events across 26 drivers. After the fix, the 302-driver stress run reported
  zero lost ADCore queue-worker events and no memory-use errors.
* The rebuilt ADTimePix3 test passed all 22 lifecycle checks under Valgrind.
  Its event losses disappeared: 1,056 definitely lost bytes plus 96 possibly
  lost bytes were removed. This was a hardware-free lifecycle test, not a
  detector acquisition test.
* The existing 110 unit tests, 184 plugin lifecycle scenarios, and seven
  standalone shutdown scenarios passed. The new minimal test also gates an
  active queue-count update to verify that shutdown waits for the worker.

The optional ``check-driver-shutdown-valgrind.py`` checker rejects definitely,
indirectly, or possibly lost ADCore driver events and all non-leak memory-use
errors, regardless of their owning component. Other components' leak records
remain visible and are summarized separately. No suppressions are used; a
checker pass is a targeted result, not a claim that the entire process is
leak-free. See ``ADApp/pluginTests/README.md`` for commands. Symbolized stacks
with sufficient call depth are required to attribute event allocations.

Separate findings and follow-up
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The following findings remain outside the queue-worker event fix:

* **EPICS watchdog / asyn port threads:** The ADTimePix3 run reports 192
  definitely lost bytes in four watchdog allocations reached through asyn
  ``portThread``. A plain-asyn reproduction, without ADCore, produces the same
  result. asyn port shutdown leaves its process-lifetime port threads running
  and registered with taskwd; EPICS watchdog exit cleanup frees its free list,
  not the active registrations. Running EPICS exit hooks alone did not remove
  the finding. This is a separate lifetime/exit-cleanup issue, not evidence of
  remaining ADCore queue-worker event leaks.
* **Thread-local storage:** The ADTimePix3 run reports 2,816 possibly lost bytes
  in eight allocations from ``allocate_dtv``/``_dl_allocate_tls``. Their stacks
  include two process-lifetime asyn timer queues, an asyn port thread, an asyn
  callback thread, three queue-worker creation paths, and a test monitor thread.
  A creation stack alone does not prove that a thread is still running or that
  application memory is leaked. In the minimal test, an extra TLS record
  disappeared with ``GLIBC_TUNABLES=glibc.pthread.stack_cache_size=0`` and was
  absent from the 302-driver stress run. This supports allocator caching for
  that record; it does not establish every TLS record as harmless. Compare
  allocation growth across repeated driver creation/destruction and distinguish
  it from process-lifetime threads before assigning leak ownership.
* **Other allocation records:** PVA snapshot validation reports possible losses
  in asyn's interrupt-node allocator/free list and EPICS dbmf chunk allocator.
  Their interior-pointer/free-list ownership requires separate analysis; these
  records are reported without being attributed to queue-worker events.
* **HDF5 performance data:** The ``file-hdf5 stream-queued`` scenario reports an
  uninitialized-data write from ``NDFileHDF5::writePerformanceDataset()`` through
  HDF5. An isolated comparison using the original queue-worker implementation
  reproduces it. The stream count is incremented after the first frame is
  written, while ``firstFrame`` is initialized only when that count is one.
  This performance-timestamp initialization finding remains a separate ADCore
  follow-up; the Valgrind checker correctly fails that scenario.

The tested asyn revision ``243bd0f7`` addresses SyncIO disconnect after driver
deletion, not watchdog cleanup. A possible follow-up location is
`asyn PR #251 <https://github.com/epics-modules/asyn/pull/251>`_. No connection
between its SyncIO change and watchdog cleanup, or agreement to extend its
scope, has been established. Open a separate issue or PR for watchdog cleanup
unless that connection and scope are established with the maintainers.

File plugin subclasses
----------------------

An external ``NDPluginFile`` subclass must arrange for
``NDPluginFile::shutdownPortDriver()`` to run while its ``closeFile()`` override
and format-specific state still exist. The leaf destructor must call shutdown
before destroying this state, including when the plugin does not opt into
automatic IOC destruction. The base destructor cannot dispatch a pure virtual
``closeFile()`` back to a leaf class that has already been destroyed. For a
plugin with no extra workers, the destructor can be as simple as::

    MyFilePlugin::~MyFilePlugin()
    {
        shutdownPortDriver();
    }

A subclass with its own workers must also override shutdown, stop and join its
workers, then call ``NDPluginFile::shutdownPortDriver()``. Make this cleanup
idempotent because explicit shutdown may precede destruction.

The NDPluginFile base first disconnects and joins input callbacks and runs
NDArray base shutdown. It then closes the file and releases capture buffers.
HDF5 also joins its flush worker before closing file handles. The port mutex,
parameter library and format-specific state remain available at file close;
new pool allocations and cached ``pArrays`` do not. External ``closeFile()``
implementations must respect this ordering. File-open state is atomic because
file operations update it with the port mutex released; this does not replace
the requirement to quiesce client operations before teardown.

When backwards compatibility is not needed
------------------------------------------

If the driver only supports asyn R4-45 or newer, the recipe is as follows:

#. Pass the ``ASYN_DESTRUCTIBLE`` flag to the base constructor (i.e.,
   ``NDPluginDriver`` or ``ADDriver``).

#. Override ``shutdownPortDriver()`` and put there code that needs to be
   executed with the driver intact. This is a good place to stop threads, for
   example. ``shutdownPortDriver()`` is a virtual function, so don't forget to
   call the base implementation.

#. Implement the destructor. Do the cleanup as best you can. Note that
   ``shutdownPortDriver()`` will only be called when the IOC shuts down, so, if
   the driver could be used outside an IOC (e.g. in unit tests), you should call
   ``shutdownPortDriver()`` from the destructor. To determine if it has already
   been run, call ``shutdownNeeded()`` which will return ``false`` if the
   shutdown has already happened.

When you need backwards compatibility
-------------------------------------

If the driver needs to support older asyn versions, or if you are adding
destructability to a base class whose subclasses will not be upgraded at the
same time, the recipe is as follows:

#. The constructor should not add ``ASYN_DESTRUCTIBLE`` to the flags. Instead,
   it should accept flags as an argument, and ``ASYN_DESTRUCTIBLE`` should be
   put there by the iocsh command that instantiates the driver. This allows the
   driver to be subclassed when the derived class is not destructible. Use of
   ``ASYN_DESTRUCTIBLE`` needs to be gated with an ``#ifdef``.

#. Override ``shutdownPortDriver()`` and put there code that needs to run on IOC
   shutdown. ``shutdownPortDriver()`` is a virtual function, so don't forget to
   call the base implementation.

#. Implement the destructor. Note that newer versions of asyn will call it, but
   older versions **will not**. So, use it to release memory and such, but
   anything that needs to happen in order to disconnect from the device must go
   into ``shutdownPortDriver()``.

   Note that ``shutdownPortDriver()`` will only be called when the IOC shuts
   down, so, if the driver could be used outside an IOC (e.g. in unit tests),
   you should call ``shutdownPortDriver()`` from the destructor. To determine if
   it has already been run, you will need to set a variable in
   ``shutdownPortDriver()`` yourself because the ``shutdownNeeded()`` function is
   only available in newer asyn versions.

#. Add a wrapper function to the IOC exit hook using ``epicsAtExit()`` which
   calls ``shutdownPortDriver()`` on your driver. This must happen only if
   ``ASYN_DESTRUCTIBLE`` is not defined.
