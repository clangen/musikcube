> **HERE BE DRAGONS.** The contents of this directory were largely generated
> with the assistance of AI to demonstrate and test musikcube's C API.

The egui desktop player uses the [Rust bindings](../../../bindings/rust) on Windows, Linux and macOS.

Install Rust, libclang and the [Windows](../../../doc/build-windows.md) or
[Unix](../../../doc/build-standalone-unix.md) build dependencies. Build the native players first, then run this command
from the repository root.

```sh
node script/build-egui.js
```

Launch `bin/release/musikcube-egui` on Linux or macOS, or
`bin\release\musikcube-egui.exe` on Windows. For a native Debug build,
use `node script/build-egui.js --debug` and launch the player in `bin/debug/`.
See the [player guide](../../../doc/egui.md) for controls, tests and packaging.
