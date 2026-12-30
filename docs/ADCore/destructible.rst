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
(`asyn PR #251 <https://github.com/epics-modules/asyn/pull/251>`_).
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
before exiting. Rebuild dependent drivers/plugins and relink IOCs after these
changes because the C++ class layouts have changed.

The standalone ``ndarray-all-plugin-shutdown-test`` exercises the compiled
plugin types with live, stopped and deleted sources, disabled callbacks, and
pending queues. Run its matrix in separate processes with
``python ADApp/pluginTests/run-plugin-shutdown-tests.py bin/<arch>/ndarray-all-plugin-shutdown-test``.
File modes additionally check retained capture buffers and selected streaming
formats, an in-flight queued callback during stream shutdown, and repeated
shutdown after explicit stream closure. These tests use malloc-backed synthetic
images; they do not validate hardware allocator lifetimes or arbitrary external
subclasses.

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
