> **HERE BE DRAGONS.** The contents of this directory were largely generated
> with the assistance of AI to demonstrate and test musikcube's C API.

The macOS player uses AppKit and the public musikcore C++ SDK.

After [building the dependencies](../../../doc/build-standalone-unix.md#compile-third-party-dependencies),
run these commands from the repository root.

```sh
node script/build-and-stage-sdk.js
node script/build-appkit.js
open build/appkit/bin/musikcube.app
```
