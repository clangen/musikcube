> **HERE BE DRAGONS.** The contents of this directory were largely generated
> with the assistance of AI to demonstrate and test musikcube's C API.

The Windows player uses WTL and the public musikcore C++ SDK.

Install ATL and [build the Windows dependencies](../../../doc/build-windows.md).
The regular solution includes the WinAPI and terminal players. From the
repository root, run

```powershell
node script/windows/generate-solution.js
cmake --build --preset windows-release
.\bin\release\musikcube-winapi.exe
```

Add `--target musikcube-winapi` to the build command to build just the WinAPI
player and its dependencies.

To test against an installed SDK separately, run

```powershell
node script/build-and-stage-sdk.js
cmake -S src/musikcube/winapi -B build/winapi -A x64
cmake --build build/winapi --config Release
.\build\winapi\bin\release\musikcube-winapi.exe
```
