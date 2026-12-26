> **HERE BE DRAGONS.** The contents of this directory were largely generated
> with the assistance of AI to demonstrate and test musikcube's C API.

The Windows player uses WTL and the public musikcore C++ SDK.

Install ATL and [build the Windows dependencies](../../../doc/build-windows.md).
Then run these commands from the repository root.

```powershell
node script/build-and-stage-sdk.js
cmake -S src/musikcube/winapi -B build/winapi -A x64
cmake --build build/winapi --config Release
.\build\winapi\Release\musikcube-wtl.exe
```
