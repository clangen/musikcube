# Overview

By default when you build `musikcube` it's almost exclusively tied to your Linux distribution and version. If you try to copy the binaries compiled from `Ubuntu` to `Fedora`, for example, they probably won't work.

It turns out that building a single C++ app once that works across many Linux distributions and versions can be very challenging, especially when there are external dependencies involved. The difficulties have been documented and discussed countless times and include, but are not limited to:

1. Incompatible `GLIBC`/`GLIBCXX` versions
2. Incompatible versions of required dependencies
3. Incompatible locations of required dependencies (e.g. `/lib` vs `/usr/lib` vs `/usr/local/lib`)
4. Incompatible filenames for required depdencies (eg `libfoo.so.3` vs `libfoo.so`)
5. General unavailability of required dependencies (i.e. "dependency `foo` doesn't exist in `Ubuntu`'s `apt`")

In an ideal world we wouldn't have to worry about these problems, and `musikcube` would be available via all major Linux distribution package management systems. In practice, however, it's not. It can take tremendous time and effort to get packages accepted upstream by maintainers. For example, see the [DebianMentorsFaq](https://wiki.debian.org/DebianMentorsFaq).

So, for now, we've developed a process that allows us to compile "generic" binaries once per CPU architecture that should generally work across most modern Linux distributions without hassle. In short, we do the following:

1. Target glibc 2.28 for native Linux x86-64 builds. Zig supplies the glibc target and builds the dependency sysroot from source.
2. Include modern versions of fundamental dependencies (`openssl`, `curl`, `ffmpeg` and others), compiled from source, omitting any unused/extraneous functionality.
3. Make the runtime relocatable. [Relative library paths](#runtime-library-paths) let you move the entire `musikcube` directory without losing access to its bundled libraries.

The rest of this document will describe how we produce these builds, which are what we distribute on our [Github project page](https://github.com/clangen/musikcube/releases) for all releases.

Regular build instructions can be found on the [Github project page, here](https://github.com/clangen/musikcube/wiki/building), and have fewer weird prerequisites.

# Instructions

The [dependency manifest](../script/vendor-packages/manifest.json) supplies
the archive versions and SHA-256 checksums shared with Windows and iOS,
the sources staged by CMake, and the Linux linker packages for each target.
Update source pins there. Keep package-specific build steps and fixed
configure arguments in the [Unix recipes](../script/vendor-packages/unix/).

## Build profiles

The [desktop selector](../script/shared/build-config.js) loads the host's
profile. The app, vendor, SDK and distribution commands use it to select
targets, compiler settings and packaging tools. The mobile commands load
their target profiles directly, so an iOS build on a Mac uses the iOS SDK.

| Profile | Where to change settings |
| --- | --- |
| [Linux](../script/linux/build-config.js) | Zig, Raspberry Pi and x86 toolchains, ABI checks and package architectures. [Vendor settings](../script/linux/vendor-config.js) configure each compiler's sysroot and dependency flags. |
| [macOS](../script/macos/build-config.js) | System compiler, AppKit, Apple library names, signing and DMG packaging. |
| [Windows](../script/windows/build-config.js) | Visual Studio discovery, CMake presets, app targets and MSYS2 tools. |
| [iOS](../script/ios/build-config.js) | Xcode SDKs, deployment target, device and simulator slices. |
| [Android](../script/android/build-config.js) | Gradle wrapper, build variant, SDK discovery and APK paths. |

The [shared Unix settings](../script/unix/build-config.js) supply the build
environment, parallelism, common vendor flags and desktop SDK staging.
Keep target-specific choices in the profiles. For example, Linux selects
the Wayland scanner and macOS selects the Cocoa patch. The projectM recipe
applies those choices when building SDL.

When adding a file that changes vendor output, include it in the relevant
[CI cache inputs](../script/ci/vendor-cache-key.js). Runtime staging and
package creation run after the vendor build. See [Runtime library paths](#runtime-library-paths)
for the split between CMake and the platform scripts.

## Compiler requirements

Building musikcube 4.0 from source requires CMake 3.21 or newer and a C++20
compiler and standard library. Before downloading dependencies, CMake checks
for `std::source_location`, `std::jthread` and `std::ranges::find`.

For a native build, Debian 11 (Bullseye) ships [GCC 10](https://packages.debian.org/bullseye/g++)
and [CMake 3.18](https://packages.debian.org/bullseye/cmake). Both are too old.
[GCC's library support table](https://gcc.gnu.org/onlinedocs/libstdc++/manual/status.html)
lists 11.1 as the first libstdc++ release with `std::source_location`.
Debian 12 (Bookworm) ships [GCC 12](https://packages.debian.org/bookworm/g++).
If you have several toolchains installed, select a matching compiler pair in
a fresh build directory. For example, with GCC 12 installed, run these commands
from the checkout after installing the [native build dependencies](https://github.com/clangen/musikcube/wiki/building).

```sh
cmake -S . -B build/gcc12 -DCMAKE_C_COMPILER=gcc-12 -DCMAKE_CXX_COMPILER=g++-12
cmake --build build/gcc12 --parallel
```

The standalone Linux x86-64 build uses its own Zig toolchain. Follow the
[Zig vendor build instructions](#build-the-linux-x86-64-vendor-libraries-with-zig)
for that build.

### Build apps incrementally

Run `node script/build.js` to choose an app, build mode and configuration.
Press Enter to accept the defaults of `all`, `regular` and `release`.
Choose `tui` or `daemon` on Unix, `egui` on Linux or macOS, or `appkit` on
macOS. CMake also builds any apps required by the selected player.

The script saves your choices in the checkout's ignored `build-last.json`.
Run it again to repeat the build, or pass `--configure` to choose again.
You can also set the next build directly.

```sh
node script/build.js tui debug
node script/build.js all --regular
node script/build.js egui --standalone
```

Regular builds use system dependencies. Linux x86-64 and macOS also offer
standalone builds, which require the vendor libraries described below.
Standalone builds stage files in `bin/standalone/release/` or
`bin/standalone/debug/`. Standalone Debug builds on macOS disable sanitizers
because the runtime must work without Xcode's sanitizer libraries. Use a
regular Debug build for sanitizer checks.

Use `node script/build-for-distribution.js` to create release packages.
Native distribution builds use a separate CMake tree in `build/distribution/`
and stage their binaries in `build/distribution/bin/release/`. This keeps
incremental builds from picking up another build's binaries or bundled
libraries. The distribution and SDK commands pass the vendor directory
directly to CMake and leave any checkout-local `vendor` link alone.

### Runtime library paths

A standalone build must still work after the build directory disappears.
An absolute path can hide a missing library on the developer's machine or
load a different version from the one shipped. Each binary records the
names of its dependencies and a list of directories to search at runtime.
Changing a search path alone cannot fix a dependency recorded as an
absolute filename.

**CMake sets search paths for the binaries we build.**
[ConfigureRpath.cmake](../.cmake/ConfigureRpath.cmake) uses `$ORIGIN` on
Linux and `@loader_path` on macOS. Both refer to the directory containing
the binary that requests the library. For example, a plugin in `plugins/`
can find musikcore one directory up and its bundled dependencies in
`../lib/`, regardless of the process's working directory.

| Binary | Search directories relative to the binary | Set by |
|---|---|---|
| `musikcube`, `musikcubed`, musikcore | `.`, `lib/` | CMake at link time |
| Plugins and the macOS projectM helper | `.`, `../`, `../lib/` | CMake at link time |
| Bundled libraries in `lib/` | `.` | JavaScript during staging |

On Linux, standalone builds with GCC pass the vendor library directories to
GNU ld with `-rpath-link`. This lets the linker resolve the dependencies of
`libmusikcore.so` before staging, including on Raspberry Pi cross-builds.
The directories stay out of the runtime search path.

The native targets use the same paths in the build tree and after
`cmake --install`. Regular macOS builds also retain external library
directories for dependencies installed under custom prefixes.
Direct installs copy the binaries and any staged
libraries without running a separate patcher. AppKit's executable uses
[bundle-relative paths](../src/musikcube/appkit/CMakeLists.txt) to reach
the runtime inside `Contents/Resources/musikcore`. The [egui build](egui.md)
handles its own executable and package layout.

**JavaScript prepares and stages third-party libraries.**
Standalone and desktop SDK builds share [the staging code](../script/unix/runtime.js).
It reads CMake's list of enabled plugins, copies the required libraries
and terminfo, and changes search paths only on the copies in `lib/`.

- On [Linux](../script/linux/runtime.js), ELF dependencies typically use
  names such as `libssl.so.4`. Each shared object needs to find its own
  direct dependencies. The script uses `patchelf` to set the bundled
  libraries' search path to `$ORIGIN` when needed.
- On macOS, [`prepareForRelocation()`](../script/shared/apple-libraries.js)
  gives vendor dylibs install names such as `@rpath/libssl.4.dylib` before
  linking the app. During [staging](../script/macos/runtime.js), `otool`
  identifies dependencies. `install_name_tool` rewrites absolute references
  to bundled libraries, including references in native binaries. It also
  removes absolute search paths from the copied dylibs and adds
  `@loader_path`. Editing Mach-O load commands invalidates signatures,
  so staging signs the runtime and packaging signs it again after stripping.

**The [dependency audit](../script/unix/scan-standalone.js) checks the
staged runtime and the final distribution.** A bad native search path
should fail the build. Fix it in CMake instead of adding a staging
workaround. To inspect a plugin, use `readelf -d` on Linux or `otool -L`
and `otool -l` on macOS. To repeat the audit on a complete standalone
build, run the command for your platform.

```sh
# Linux x86-64
node script/unix/scan-standalone.js bin/standalone/release --target x86_64 --glibc-max 2.28
# macOS
node script/unix/scan-standalone.js bin/standalone/release
```

### Native CMake builds

Native builds stage the executables, shared library, plugins and resources in
`bin/release/` or `bin/debug/` under the checkout. A plain `cmake .` defaults to
Release with Makefiles or Ninja. To keep a separate Debug build, run

```sh
cmake -S . -B build/debug -DCMAKE_BUILD_TYPE=Debug
cmake --build build/debug --parallel
./bin/debug/musikcube
```

With a multi-configuration generator, select the configuration at build time
with `--config Release` or `--config Debug`. Unix SDK and test builds can set
`MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY` to an exact private staging directory.

On Linux and macOS, the default build includes [egui](egui.md#local-builds)
when `rustc --version` and `cargo --version` succeed during configuration.
Install libclang for the Rust bindings. Reconfigure after installing Rust,
or pass `-DMUSIKCUBE_BUILD_EGUI=OFF` to skip egui. The Linux x86-64 standalone
build links egui with Zig. Raspberry Pi cross-builds skip it.

### Custom dependency prefixes for native builds

If you installed dependencies outside the system paths, pass their installation
roots to CMake in a fresh build directory. Each root should contain `include/`
and `lib/` or `lib64/`. For separate installations, quote the semicolon-separated
list so the shell passes it as one argument.

```sh
deps="$HOME/Runtime/Deps"
cmake -S . -B build/native \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$deps/ffmpeg;$deps/libev;$deps/taglib;$deps/lame;$deps/libmicrohttpd"
cmake --build build/native --parallel
```

With the Unix environment variable `CMAKE_PREFIX_PATH`, separate roots with
colons instead. If you specify individual directories with `-DCMAKE_INCLUDE_PATH`
and `-DCMAKE_LIBRARY_PATH`, use semicolons for those lists too.

## Build host

Run `node script/doctor.js` to check the build host and checkout prerequisites.

Native Linux x86-64 builds can run on a current Linux host. Install Node.js, CMake, Make, Perl, Git, wget, pkg-config, tar with gzip, bzip2 and xz support, binutils, NASM, patchelf, and RPM packaging tools. The Wayland scanner also needs the host C compiler and Expat development files (`libexpat1-dev` on Debian and Ubuntu). The scanner runs during the SDL build and links to the host's Expat.

On Ubuntu 24.04, use the package list in the [Linux CI workflow](../.github/workflows/linux-4.0.yml) to install the host tools for the Zig vendor build and DEB/RPM packaging. Install Node.js separately if it is missing.

The projectM integration test loads `libGL.so.1` from the host's `libgl1` package, even on a headless machine. To run the optional PipeWire and PulseAudio integration tests, install `dbus-daemon`, `pipewire`, `pipewire-bin`, `pipewire-pulse`, `wireplumber`, and `pulseaudio-utils` before configuring CMake.

### Debian Buster setup for the legacy toolchain

It's probably easiest to just install a `docker` image and use that, but an install straight to physical hardware (or a virtual machine) will work just fine.

## Install dependencies

### From `apt-get`:

- `sudo apt update`
- `sudo apt dist-upgrade`
- `sudo apt install build-essential g++ gcc git libasound2-dev libev-dev libncurses-dev libpulse-dev libsndio-dev libssl-dev libsystemd-dev portaudio19-dev rpm wget pkg-config zlib1g-dev libdbus-1-dev libudev-dev libglib2.0-dev patchelf libstdc++6-i386-cross`

Use a current Node.js release where possible. On Buster, Node.js 16.20
can run the vendor build. The scripts use the logical CPU count when
Node.js lacks `os.availableParallelism()`.

### Compile from source:

Install the following from source, as the distro-provided packages are too old:

- `cmake` v3.27.4+
- `pipewire` v0.3.x (optional -- only if you want to use `pipewire`)
  - Note: `wireplumber`, a `pipewire` sub-project, requires a version of `glib-2.0` newer than what `Debian Buster` provides. That's fine because we just need the `pipewire` libraries. Just edit `meson_options.txt` and remove `'wireplumber'` from the `session-managers` option.

## Provision your build directory

Clone musikcube under a writable directory. The examples below run from the checkout.

- `git clone https://github.com/clangen/musikcube.git --recursive`
- `cd musikcube`

## Compile third-party dependencies

The vendor script builds third-party dependencies from source with only the features musikcube needs. FFmpeg links Ogg, Vorbis, and Opus statically.

- `node script/build-vendor-libraries.js`

On a Mac, press Enter for macOS or type `ios` to build [iOS dependencies](build-ios.md).
Pass `--macos` or `--ios` to skip the prompt. Noninteractive builds default to macOS.

On Linux, choose a compiler when prompted or pass `--compiler default` to use the native compiler.

Pass `--verbose` to stream build command output. By default, the script shows progress and prints recent command output on failure.

You can run the vendor script from any directory by adjusting the path to the script. Linux and macOS desktop builds always put `vendor-<variant>/` and `.vendor-cache/` beside the checkout. Relative `--sysroot` paths resolve from the directory where you run the command.

Before publishing the vendor directory, the builder checks the shared libraries for unexpected dependencies using `readelf` on Linux and `otool` on macOS. To rerun the check on an existing build, use `node script/unix/scan-standalone.js --vendor ../vendor-x86_64/bin/lib`.

### Build the Linux x86-64 vendor libraries with Zig

From the checkout, run `node script/build-vendor-libraries.js --compiler zig`. This targets glibc 2.28 and builds ncurses, panel, libev, and zlib from source into `../vendor-x86_64-zig-glibc2.28/sysroot`. The standalone app links the vendored curses and libev archives statically and bundles the terminfo database. Terminfo functions are part of `libncursesw.a`. Rebuild older Linux vendor directories that used a separate `libtinfo.a`. Pinned Debian packages provide the build inputs for ALSA, PipeWire, PortAudio, PulseAudio, sndio, and MPRIS. These plugins use the target system’s shared libraries at runtime. Use `--sysroot /path/to/sysroot` to stage a prepared sysroot with a different set of optional plugin dependencies.

The builder stages the pinned Zig release automatically. To stage it separately, run `node script/linux/stage-zig-toolchain.js ..` from the checkout. The script prints the directory containing the compiler wrappers. The toolchain, downloads, caches, and temporary files live in `../.vendor-cache`.

## Compile `musikcube`

The distribution script builds and [checks the relocatable runtime](#runtime-library-paths), includes themes and translations, and creates the Linux `.deb`, `.rpm` and `.tar.bz2` packages.

- `node script/build-for-distribution.js`
  - Archive names default to `MUSIKCUBE_VERSION` from `src/musikcore/common/version.h`. Pass `--version=x.y.z` to override it.
  - The build automatically finds the matching vendor directory beside the checkout.
  - Add `--clean` for a clean build or `--skip-archive` to build without packaging.

To clean the checkout without rebuilding, run `node script/clean.js`. On Unix this
removes `bin/`, `build/` and generated CMake files, including the iOS SDK under `build/ios/`.

After the script has completed you should have a set of "relocatable" binaries in `dist/x.y.z/` that will work on most Linux distributions released in 2018 or later.

### projectM visualizer

Standalone builds require projectM. Regular macOS and Linux builds also
enable it when the staged dependencies are available in `vendor/bin`.
For a vendor build elsewhere, run
`cmake -DPROJECTM_ARTIFACT_ROOT=/path/to/vendor-arm64/bin .` from the
checkout root, then run `make`. CMake lists missing dependencies when
it skips the plugin.

Each projectM build fetches the current `HEAD` of
[projectM-presets](https://github.com/clangen/projectM-presets) and adds its
`.milk` files to the bundled collection in `plugins/projectM`. The first build
needs network access. Offline rebuilds use the last checkout for that build
configuration and print a warning. The directory's `README.md` lists both revisions.

### Native Linux x86-64 standalone builds

From the checkout, run `node ./script/build-for-distribution.js`. The script automatically uses Zig and the sysroot staged in the Zig vendor directory. Use `--sysroot /path/to/sysroot` to override the staged copy. The script audits the Zig vendor libraries before building and checks the packaged ELF files against glibc 2.28.

To build and stage the SDK and runtime plugins for another application, run
`node ./script/build-and-stage-sdk.js --output=build/sdk`. Add `--clean` to
clean the SDK build before rebuilding it. The same command works on macOS and
Windows with their respective vendor prerequisites.

For 32-bit ARM standalone packages, see [Raspberry Pi cross-compilation](crosscompile-rpi.md).

### macOS standalone builds

The regular root build includes the terminal and
[AppKit](../src/musikcube/appkit/README.md) players. Run `cmake . && make`
and then `open bin/release/musikcube.app`. Keep the development bundle in its build directory so
it can share the terminal player's musikcore library and plugins.
Configure with `-DMUSIKCUBE_BUILD_NATIVE_APP=OFF` to omit AppKit.

Both Debug and Release builds display **musikcube-dev** and use
`com.musikcube.launcher.dev`. This includes local DMGs and SDK builds.
The UI test executables use `com.musikcube.launcher.test`. The release
signing script gives a temporary copy the **musikcube** name and
`com.musikcube.launcher` identifier before signing it with Developer ID.
These separate identities keep macOS from assigning the installed app's
Local Network permission to a development build.

When upgrading from `io.musikcube.launcher`, choose a player again and
allow Local Network access when prompted. The library and saved connections
stay in the same configuration directory. Rebuild or remove older development
bundles that still use the previous release identifier.

Run `node script/build-for-distribution.js` to package the terminal player and a
self-contained AppKit bundle. Creating the DMG requires macOS 14 or
later and Python 3.11 or later with pip (`brew install python`). The first
build downloads pinned Finder layout tools under `build/`. The app itself
doesn’t need Python.

The build writes two downloads under `dist/<version>/`.

| Download | Contents |
| --- | --- |
| `musikcube_<version>_macos_<arch>.tar.bz2` | Terminal player, daemon and runtime |
| `musikcube-appkit_<version>_macos_<arch>.dmg` | Both players, daemon and launcher in one `musikcube.app` |

To install the signed release, open the disk image and drag `musikcube.app`
onto the Applications shortcut. Eject the image and open musikcube from
Applications. Local images use the same filename, so open a development
build in place to avoid replacing the installed release.

Run `node tests/scripts/verify-appkit-dmg.js` to check the default image.
Pass a DMG path to check a different build. The verifier mounts the image
read-only, checks the installation shortcut and bundle, runs the launcher and
daemon tests, and ejects the image. Add `--release` to require a Developer ID
signature and a stapled notarization ticket on the image.

Edit [the installer artwork](../src/musikcube/appkit/resources/installer.svg)
to change the background. The packager fills in the version and Git revision
from the staged bundle and uses macOS `sips` to render both display scales.

To try the staged bundle directly, run `open dist/<version>/musikcube.app`.
It shares one copy of musikcore, the plugins and their dependencies between
the players. The chooser detects installed terminals and accepts a custom app
or executable. Hold Option while opening the app to clear the saved player
preference. The chooser then appears on every launch until you select
**Remember my preference** and open a player.

The launcher stays open until the terminal player loads its runtime. This
keeps the downloaded app available if macOS runs it from a temporary mount.
If a terminal never starts the player, click **Cancel** in the launcher to
choose another terminal.

For a custom terminal, use `-e {musikcube}` if it accepts `-e` followed by a
command. The launcher replaces `{musikcube}` with the bundled executable path
and its startup arguments, or appends them if you omit the placeholder.
Custom scripts must forward all arguments, for example with `exec "$@"` in
a shell script.

Use `--skip-archive` to build both players without packaging them.

To run the standalone AppKit SDK checks, use an unlocked macOS desktop and
run these commands from the repository root.

```sh
node script/build-and-stage-sdk.js
node script/build-appkit.js --sdk build/sdk
cmake --build build/appkit --target appkit-check
ctest --test-dir build/appkit --output-on-failure
```

The macOS standalone build also compiles ncurses and libev into the vendor sysroot, links them statically, and packages the matching terminfo database. Rebuild the vendor directory when upgrading from a build that used the Homebrew copies.

### Running all release builds on GitHub

Under **Actions → Build all platforms (4.0) → Run workflow**, select
`master` or `clangen/4.0.0`. The Linux, Windows, macOS, FreeBSD and Android
builds run in parallel. Each platform workflow can also be started individually.
The `macos-release` and `android-release` environments must allow the selected
branch before GitHub can run the signing jobs.
GitHub requires the manual workflow to be present on the default branch
before it appears in the Actions UI.

### Signing and notarizing the macOS CI archives

The manual **macOS 4.0 build** workflow on either branch smoke-tests the
packaged daemon, signs both releases with Developer ID, and submits them to Apple
using credentials from the `macos-release` environment.

In repository Settings → Environments,
create that environment and restrict its deployment branches to
`master` and `clangen/4.0.0`. Add the environment variable `APPLE_TEAM_ID` and the four
environment secrets below.

| Secret | Value |
| --- | --- |
| `MACOS_CERTIFICATE_P12_BASE64` | Base64 of a password-protected PKCS#12 export containing the Developer ID Application certificate and its private key |
| `MACOS_CERTIFICATE_PASSWORD` | Password chosen when exporting the identity |
| `APPLE_ID` | Apple Account email authorized for notarization on the signing team |
| `APPLE_APP_SPECIFIC_PASSWORD` | App-specific password generated for that Apple Account |

On the Mac that owns the private key, open Keychain Access → My Certificates,
select the **Developer ID Application** identity for the team, and export it as
a password-protected `.p12`. Keep it outside the checkout. Generate a new
app-specific password at [Apple Account](https://account.apple.com/) if needed.
With GitHub CLI authenticated, upload the certificate through stdin and enter
the other values at the hidden prompts:

```sh
repo=clangen/musikcube
base64 -i "/path/to/signing-identity.p12" | gh secret set MACOS_CERTIFICATE_P12_BASE64 --repo "$repo" --env macos-release
gh secret set MACOS_CERTIFICATE_PASSWORD --repo "$repo" --env macos-release
gh secret set APPLE_ID --repo "$repo" --env macos-release
gh secret set APPLE_APP_SPECIFIC_PASSWORD --repo "$repo" --env macos-release
gh variable set APPLE_TEAM_ID --repo "$repo" --env macos-release --body 635V3B9CTU
```

CI imports the identity into a temporary runner keychain and signs the staged
executables and libraries before signing the AppKit bundle. CI packages the
signed bundle in a compressed, read-only disk image and signs the image.
It submits the terminal ZIP and the DMG to Apple, staples the ticket to the
DMG, then mounts it to verify the bundle and test the launcher. The terminal
executables use Apple's online notarization ticket. GitHub publishes
`musikcube_<version>_macos_arm64-<commit>.zip` and
`musikcube_<version>_macos_appkit_arm64-<commit>.dmg`.

For a local release with an existing keychain identity and notarytool
profile, run `script/macos/notarize.sh <version> <identity> <profile>` after
building the archive.
