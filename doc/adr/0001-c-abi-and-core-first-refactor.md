# ADR-0001. A C interface for apps and plugins

**Status** Accepted · 2026-11-20

**Keep the engine in C++ and use C for the interfaces that apps and plugins
share with it.** This gives separately compiled programs a common set of rules
for calling each other. Those rules form the application binary interface (ABI).

For example, a Rust app can call musikcore without using the C++ compiler
and standard library that built the engine.

## What crosses the boundary?

Apps call functions for tasks such as searching a library.
They receive handles to objects whose internals stay private. The library
that creates an object also provides the function to release it. This keeps
one module from freeing memory allocated by another.

C callers and language bindings share the same rules for errors, callbacks,
[record layouts](0011-abi-layout-and-event-payloads.md) and ownership. The
C++ wrapper lives entirely in headers and calls that same public API.

## Why migrate the app first?

An app calls musikcore. For a plugin, the direction reverses and musikcore
calls the plugin. Changing both interfaces together would multiply the work
before we knew whether either interface served a real caller.

Use musikcube and musikcubed to prove the application API first. Both use
the production engine through the public interface. A shortcut into private
C++ code could hide an operation that every other frontend needs.

## Why the alternatives fell short

- **Export C++ classes.** Even a function with a C name can return a C++
  object whose layout depends on the compiler and standard library.
- **Extend the old C wrappers.** They exposed the internal object model,
  lacked asynchronous queries and left ownership and threading inconsistent.
- **Require a separate server.** Every embedded app would have to deploy a
  service and exchange messages just to call the engine.
- **Rewrite the engine in C.** That adds risk without helping callers.

## What this costs

Compile consumers separately and check their imports. Source conventions
alone cannot catch accidental dependencies on private symbols. Verify each
platform's loader and calling conventions independently.

The experimental ABI uses version negotiation without a separate fingerprint.
Until the ABI is frozen, rebuild consumers and libraries together even when
the version number stays the same.

See the [architecture](../design/musikcore-c-abi-hld.md) and
[migration plan](../design/musikcore-c-abi-lld.md#active-next-steps).
