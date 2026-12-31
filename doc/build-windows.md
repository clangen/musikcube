# Building musikcube on Windows

Install Git, Node.js, and Visual Studio 2026 with the Desktop development with C++ workload, including the x64 compiler, C++ ATL for x64, C++ CMake tools for Windows (CMake and Ninja), and a Windows SDK. Keep the checkout path free of spaces for the FFmpeg build. The supported Visual Studio configurations are **Debug x64** and **Release x64**.

From the checkout root, run the vendor build once before building the solution.

```powershell
git clone https://github.com/clangen/musikcube.git
Set-Location musikcube
node .\script\build-vendor-libraries.js
```

Windows builds the vendor libraries from source with MSVC, CMake, Ninja and MSBuild.
The [Windows build profile](../script/windows/build-config.js) defines the
app targets, preset names, Visual Studio discovery and MSYS2 requirements.
See [Build profiles](build-standalone-unix.md#build-profiles) for other platforms.
The vendor script verifies downloaded archives against the
[shared dependency manifest](../script/vendor-packages/manifest.json).
It keeps the downloads, build directories, logs and portable tools under
`vendor/.build`. FFmpeg uses a local MSYS2 shell and MSVC.
The optional OpenSSL build uses local copies of Perl, NASM and Jom.

The first CMake configure also stages the manifest's CMake inputs, including
the PDCurses fork, under `build/third-party`. Both steps need network access
on a fresh checkout. Pass `--verbose` to the vendor script to stream build output.

Run `node script/doctor.js` to check the Windows build environment before building.
The vendor build installs NASM for FFmpeg and Yasm for mpg123 in portable MSYS2.
If supplying your own MSYS2 with `--msys-root`, run
`pacman -S --needed make pkgconf diffutils nasm mingw-w64-ucrt-x86_64-yasm`
in its MSYS shell. The build uses `ucrt64/bin/yasm.exe` directly.
The vendor script also accepts `--preflight` for vendor-specific checks and `--help` for its options.

Windows uses WinHTTP and Schannel by default. To build with the optional curl or OpenSSL backends, first run the vendor script with `--library curl` or `--library openssl`, then configure with `MUSIKCORE_USE_WINDOWS_HTTP_CLIENT=OFF` or `MUSIKCORE_USE_ASIO_WINTLS=OFF`, respectively.

Pass `--clean-work` to remove `vendor/.build/` after the script publishes the headers, libraries, and DLLs. This also removes cached downloads and portable build tools. A later vendor rebuild will download them again.

### Build apps incrementally

Run `node .\script\build.js` to choose `tui` (GDI and console), `winapi`,
`egui`, or `all`, then choose Release or Debug. Press Enter at both prompts
to build every configured player in Release. The `musikcube-apps` target
skips test executables and excludes optional players that CMake disabled.
The script generates the Visual Studio solution when needed.

The script saves your choices in the checkout's ignored `build-last.json`.
Run it again to repeat the build, or pass `--configure` to choose again.
You can also set the next build directly.

```powershell
node .\script\build.js tui debug
node .\script\build.js winapi
node .\script\build.js all
```

### Generate the Visual Studio solution with CMake

Use CMake 4.2 or later from an x64 Developer PowerShell for Visual Studio 2026. The `windows-x64-msvc` preset generates a Visual Studio 2026 solution with the v145 toolset.

If you previously configured with Visual Studio 2022, move `build/windows-x64` aside before generating the solution so CMake creates a fresh cache.

```powershell
node .\script\windows\generate-solution.js
cmake --build --preset windows-release
cmake --build --preset windows-debug
```

After building the vendor libraries, use this shortcut to build the same
configured apps and their dependencies incrementally. It runs the solution
generator automatically if the CMake cache, the `musikcube-apps` project
or either copy of the Visual Studio solution is missing.
Omit the argument or pass `release` for `bin\release`. Pass `debug` for `bin\debug`.

```powershell
node .\script\build-windows.js
node .\script\build-windows.js debug
```

Open the generated `musikcube.slnx` (or `musikcube.sln`, depending on your CMake version) at the checkout root to build and debug from Visual Studio. Rerun the generator after adding or removing a CMake target. The default build puts the terminal executables (`musikcube.exe` and `musikcube-cmd.exe`), the [WinAPI player](../src/musikcube/winapi/README.md) (`musikcube-winapi.exe`), plugins and runtime files in `bin\release` or `bin\debug`.

When you choose `all` or `egui`, the Windows build checks for a working Rust
compiler, Cargo and libclang. If any are missing, the command offers to install
the missing tools in `build\tooling`. Answer `y` to download them, regenerate
the solution and build `musikcube-egui.exe` alongside the other players.
The build uses the versions and SHA-256 checksums in
[`toolchains.egui`](../script/vendor-packages/manifest.json). It leaves the
system installation and `PATH` unchanged. The local compiler and standard
library live in `build\tooling\rust`, Cargo caches in `build\tooling\cargo`,
and libclang in `build\tooling\libclang`. A clean checkout can provision
them again.

Press Enter or answer `n` to decline. With `all`, the build warns and
continues with the native players. An egui-only build stops with a diagnostic.
Noninteractive and CI builds follow the same rules without prompting or
downloading tools. To disable egui explicitly and suppress the prompt, run
`node script/windows/generate-solution.js -DMUSIKCUBE_BUILD_EGUI=OFF`.
Use `ON` to enable detection again.

You can also supply the x64 MSVC Rust toolchain and LLVM yourself. CMake
checks `PATH` and `%CARGO_HOME%\bin` (default `%USERPROFILE%\.cargo\bin`).
Set `LIBCLANG_PATH` to the directory containing `libclang.dll` if LLVM
is outside the standard locations. The build rechecks missing tools on
the next run. For direct CMake builds, reconfigure after installing tools
and check the `[egui]` line for the selected compiler.

CMake fetches pinned WTL headers on first use or uses a checkout at `WTL_ROOT`.
To build just the terminal frontends without ATL or WTL, run
`node script/windows/generate-solution.js -DMUSIKCUBE_BUILD_NATIVE_APP=OFF -DMUSIKCUBE_BUILD_EGUI=OFF`.
Set either option back to `ON` to include that player again.

Launching the WinAPI player again brings the running window forward, including
when minimized or closed to the tray. The standalone URI player is independent.
For a separate test window, put `--allow-multiple-instances` first. This skips
activation in both directions. Set `APPDATA` for the test process separately
to isolate its library and settings.

```powershell
.\bin\release\musikcube-winapi.exe --allow-multiple-instances --library
```

To check startup and tray restoration, close the player and run
`./tests/ui/winapi/single-instance.ps1 -Player ./bin/release/musikcube-winapi.exe`
from an interactive Windows desktop with the notification area available.

With `MUSIKCUBE_WTL_TESTS=ON`, the default solution and preset builds can
include test executables. The WinAPI build also stages clang-format 23.1.8 in
`build/third-party`. Local and CI runs of `wtl-format` use that copy regardless
of which LLVM version is on `PATH`.

Use the following commands to build and run the tests explicitly.

```powershell
cmake --build --preset windows-release --target musikcube_tests
ctest --test-dir build/windows-x64 -C Release --output-on-failure
```

Before a release, run the output checks on a Windows machine with a default
playback device. CTest marks missing endpoints as skipped. Confirm that both
tests pass and check the verbose output for exclusive WASAPI support.

```powershell
ctest --test-dir build/windows-x64 -C Release -R '(directsound|wasapi)_output$' --verbose --no-tests=error
```

In the packaged player, switch outputs while playing, pause, seek and resume.
Confirm that playback continues on the selected device.

### Build with Ninja

From the same x64 Developer PowerShell, put `ninja` on `PATH`. CMake also uses `ccache` when it is available on `PATH`.

```powershell
cmake --preset windows-x64-ninja
cmake --build --preset windows-x64-ninja
```

The Windows CI test preset uses a separate Release build directory and uses precompiled headers and disables whole-program optimization.

```powershell
cmake --preset windows-tests-ninja
cmake --build --preset windows-tests-ninja
ctest --preset windows-tests-ninja
```

Windows and Unix use the same component CMake files. Add shared plugin sources and dependencies under `src/plugins/<plugin>/`. Windows dependency setup lives in `.cmake/BuildWindows.cmake` and runtime staging and SDK installation in `.cmake/WindowsRuntime.cmake`.

Repository C and C++ targets and vendor libraries use the multithreaded static MSVC runtime (`/MTd` for Debug and `/MT` for Release). The `musikcube.integration.windows_static_runtime` test audits the staged executables and DLLs for dynamic runtime imports.

The frontends import the C API from the same `musikcore.dll` in their configuration's runtime directory. The corresponding import library is `build/windows-x64/lib/<configuration>/musikcore.lib`.

To build and stage the SDK and runtime plugins for another application, run
`node script/build-and-stage-sdk.js --output=build/sdk`. The same command works
on Linux and macOS with their standalone vendor prerequisites. The destination
is refreshed with the current SDK so obsolete plugins and DLLs do not linger.
Add `--clean` to clean the SDK build before rebuilding it.

```powershell
node .\script\build-vendor-libraries.js --audit-directory .\bin\release
node .\script\build-vendor-libraries.js --audit-directory .\bin\debug
```

Both configurations use the same shared dependency DLLs. The static libraries used by plugins are built for the corresponding Release or Debug CRT.

The projectM visualizer and its presets are included in the Windows build. Its
OpenGL window requires a graphics driver that supports OpenGL 3.3.
Windows and Unix apply the same projectM patches. The manifest selects a
separate SDL2 release for Windows because the Unix build includes a
version-specific Cocoa patch.

Each projectM build fetches the current `HEAD` of
[projectM-presets](https://github.com/clangen/projectM-presets) and adds its
`.milk` files to the bundled collection in `plugins/projectM`. The first build
needs network access. Offline rebuilds use the last checkout for that build
configuration and print a warning. The directory's `README.md` lists both revisions.

The external MilkDrop2 plugin is optional. To build it from a neighboring
`milkdrop2-musikcube` checkout, pass `--with-milkdrop` to the distribution
script to build and include the plugin, its resources, and its legacy DirectX DLLs.

To update a dependency, edit its version and SHA-256 in
[the manifest](../script/vendor-packages/manifest.json). A platform override
can supply a different archive for the same version, as libopenmpt does.
Update each affected checksum. Keep build options and staging rules in
[the Windows recipes](../script/vendor-packages/windows/).

After changing dependency versions or build flags, rerun the vendor script, run `node script/clean.js` to clear the old build and staged DLLs, and rebuild. FFmpeg's codec and format options are in `script/vendor-packages/shared/ffmpeg-options.js`.

### Capture the GUI during resizing

In an interactive Windows desktop, open the GUI in a restored window large enough to shrink. Start the scenario from Windows PowerShell, then bring musikcube to the foreground during the three-second countdown.

```powershell
$cube = Get-Process musikcube
.\tests\ui\scenarios\windows-resize.ps1 -TargetProcessId $cube.Id
```

The scenario resizes the window and restores its original size. It checks that the client area shrinks and returns to its initial dimensions. PNG frames and a CSV with capture timestamps and dimensions are saved under `build/ui`. To record a manual border drag, invoke `tests/ui/support/capture-windows-window.ps1` with the same process ID, `-Frames 150`, and leave `-ShrinkPixels` at zero. The capture records visible desktop pixels, so keep the window unobstructed.

### Test the console frontend

```powershell
cmake --build --preset windows-release --target musikcube_ui_tests
ctest --test-dir build/windows-x64 -C Release -R windows_console --output-on-failure
```

The scenario runs `musikcube-cmd.exe` in a Windows pseudoconsole with a temporary profile and generated library. It checks that loaded tracks stay visible through repeated height changes and that the normal keyboard shortcut exits cleanly. On failure it retains the text screen, SVG, terminal transcript, and app logs under the build directory.

To compare two Windows Release builds, generate a local library once and pass its database to the benchmark. The benchmark copies the database for each run and uses null audio output so the comparison can run without an audio device.

```powershell
$build = 'build/windows-x64'
$baselineBin = 'C:\path\to\baseline\bin'
$library = node tests/scripts/seed-test-library.js --tracks 10000 --stereo --indexer bin/release/musikcube_seed_library.exe $build | Select-Object -Last 1
node tests/scripts/benchmark-windows.js "$build/tests/ui/bin/Release/musikcube_conpty_host.exe" $library $baselineBin bin/release "$build/performance/comparison"
```

The benchmark reports startup, search and filter latency, idle and playback CPU, and process memory. It writes raw samples to `results.json` in the specified output directory.

### Package a Windows release

The Windows workflow publishes three x64 downloads. Extract the entire ZIP
to keep the runtime, plugins and resources beside the executables.

| Download | Players |
| --- | --- |
| `musikcube_<version>_windows_x64-<commit>.zip` | Terminal player (`musikcube.exe` and `musikcube-cmd.exe`) |
| `musikcube_<version>_windows_winapi_x64-<commit>.zip` | Terminal player and `musikcube-winapi.exe` sharing one runtime |
| `musikcube_<version>_windows_egui_x64-<commit>.zip` | Rust egui desktop player |

The local release script creates `musikcube_<version>_win64.zip` for the
terminal player and `musikcube_<version>_winapi_win64.zip` for both players.
Both ZIPs use the same Release build of musikcore and its plugins.

For the optional MilkDrop visualizer, clone the plugin into `../milkdrop2-musikcube` next to the musikcube checkout. After building the vendor libraries, pass `--with-milkdrop` from the VS 2026 Developer PowerShell. The build restores MilkDrop's D3DX dependency and builds the plugin with the VS 2026 v145 toolset.

From the checkout root, run `node script/build-for-distribution.js --version=4.0.0` with CMake and 7-Zip on the PATH. The script builds Release x64 and packages dependencies for the configured HTTP and TLS backends. Add `--clean` for a clean build or `--skip-archive` to build without packaging. With the default Windows backends, the archives omit curl and OpenSSL DLLs. Both application ZIPs include projectM and its presets. MilkDrop2 and its legacy DirectX DLLs are excluded unless requested. The GDI visualizer remains available as a sample and is not packaged. A separate `musikcore_sdk_<version>_win64.zip` contains the C SDK, including `lib/musikcore.lib`, the headers and CMake package, and `musikcore.dll` in `bin/`. CMake consumers can set `CMAKE_PREFIX_PATH` to the extracted SDK directory and link `musikcore::musikcore`.

### ASIO output

Windows builds include `asioout.dll` by default using the Steinberg SDK headers
in `src/3rdparty/asio-sdk`. Playback requires a compatible ASIO driver installed
on the target machine. Select an ASIO device in musikcube to use its first two
output channels, or its only output channel for a mono stream. To exclude the
plugin, configure with `-DMUSIKCUBE_ENABLE_ASIO=OFF`.

The Windows archive script uses the cached CMake setting and includes the ASIO
license notices when enabled. When publishing the archive, offer its matching
corresponding source alongside it, including the SDK headers and build scripts.
