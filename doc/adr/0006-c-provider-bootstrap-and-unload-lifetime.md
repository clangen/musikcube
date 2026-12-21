# ADR-0006. Loading and unloading native plugins

**Status** Accepted

**The engine loads plugins for one session and keeps their code in memory
until every caller has finished.** The plugin interface uses C and has its
own version, independent of the application API.

For example, a worker may still be running a plugin callback after the app
closes a window. Unloading the plugin at that point would remove the code
the worker is executing.

## Before loading a file

Check whether the user disabled its filename. Opening a native library can
run constructors before the engine can read the plugin's name or ID.
Skipping only the initialization call would still let a faulty constructor
crash the app at startup.

Show the skipped filename so the user can re-enable it next session. Caching
the descriptor would risk showing stale information after a file replacement.
The preference covers that filename only. The operating system can still load
the same code through another name or as a dependency.

## Before making a plugin available

1. **Check compatibility.** The host and plugin exchange C function tables.
   A plugin that also calls the application API declares the minimum version
   it needs. The host checks both versions and compares the address of
   `mc_abi_version()`. Two copies of the same release could otherwise
   exchange handles despite having separate state.
2. **Initialize once.** Version checks create no lasting state. Once
   initialization begins, the plugin makes its session state available for
   cleanup before doing work that can fail. The host copies error messages
   while the plugin is still loaded.
3. **Publish all capabilities together.** No caller can use a partially
   initialized plugin. If initialization fails, the host still calls shutdown
   exactly once.

Plugins that use only host services need no link to the application library.
A second table duplicating the entire application API would add another
interface to maintain. Supporting the old C++ SDK alongside C would duplicate
discovery and cleanup and retain compiler dependencies.

The compatibility check depends on plugins declaring what they use. It
cannot detect undeclared imports or prevent the operating system from
rejecting a missing symbol before the plugin starts.

## At shutdown

After [dispatch and worker shutdown](0002-dispatch-cancellation-and-shutdown.md),
the engine destroys the plugin's instances. Only then can the owner thread
shut down the plugin and unload its code. Keeping a factory table does
nothing to extend its life.

Unloading individual plugins during a session would require tracking every
outstanding use and could deadlock if cleanup needed the waiting thread.
Keeping everything until process exit would break repeated use in one process.

A lifecycle call from the wrong thread leaves the session unchanged. If cleanup fails
or a nested shutdown could unload running code, report the failure and
terminate before releasing more resources. Native plugins are trusted code.
A timeout cannot make a stuck plugin safe to unload.

See [plugin discovery and lifecycle](../design/musikcore-c-abi-design.md#plugin-descriptor-and-lifecycle).
