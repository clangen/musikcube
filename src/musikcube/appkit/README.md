> **HERE BE DRAGONS.** The contents of this directory were largely generated
> with the assistance of AI to demonstrate and test musikcube's C API.

The macOS player uses AppKit and the public musikcore C++ SDK.

The regular macOS build includes both players. From the repository root, run

```sh
cmake .
make
open bin/release/musikcube.app
```

The launcher offers the terminal player and the AppKit desktop player. Hold
Option while opening the app to clear a remembered choice. To start AppKit
directly, run `bin/release/musikcube.app/Contents/MacOS/musikcube`.

Debug builds put the app in `bin/debug/`. Keep each app beside its shared
library and plugins. To rebuild only
AppKit and its dependencies, run `cmake --build . --target musikcube-appkit`
or `node script/build-appkit.js`. See the [macOS packaging guide](../../../doc/build-standalone-unix.md#macos-standalone-builds)
for a self-contained app.

To test against an installed SDK separately, [build the dependencies](../../../doc/build-standalone-unix.md#compile-third-party-dependencies)
and run

```sh
node script/build-and-stage-sdk.js
node script/build-appkit.js --sdk build/sdk
open build/appkit/bin/musikcube.app
```
