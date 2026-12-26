> **HERE BE DRAGONS.** The contents of this directory were largely generated
> with the assistance of AI to demonstrate and test musikcube's C API.

The egui desktop player uses the [Rust bindings](../../../bindings/rust) on Windows, Linux and macOS.

Install Rust, libclang and the [Windows](../../../doc/build-windows.md) or
[Unix](../../../doc/build-standalone-unix.md) build dependencies. From the repository root, run

```sh
node script/build-and-stage-sdk.js
node script/build-egui.js --stage-only --stage-bin
```

Launch `bin/musikcube-egui` on Linux or macOS, or `bin\Release\musikcube-egui.exe` on Windows.
See the [player guide](../../../doc/egui.md) for controls, tests and packaging.
