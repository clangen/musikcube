# Building the musikcore iOS SDK

Run the build from the musikcube checkout on an Apple silicon Mac. Install
Xcode, select its developer directory, and install iOS platform support.
Use Node.js, CMake 3.21 or later, Ninja, Git, Make, Perl, pkg-config and
wget. The SDK build needs no signing identity or Simulator runtime.

```sh
xcrun --sdk iphoneos --show-sdk-path
xcrun --sdk iphonesimulator --show-sdk-path
node script/build-ios.js
```

The build writes eleven XCFrameworks to `build/ios/sdk/`. Each includes an ARM64
device slice and an ARM64 Simulator slice targeting iOS 17. The build assembles
fresh framework directories and verifies every packaged slice
before replacing the previous SDK. It checks the architecture, deployment target,
dynamic dependencies and public C symbols and compiles a module import.
Use `CMAKE_BUILD_PARALLEL_LEVEL` to limit build concurrency and `--verbose`
to see vendor output.

To build only the dependencies for both SDKs, run
`node script/build-vendor-libraries.js --ios`. For one SDK, append
`--sdk iphoneos` or `--sdk iphonesimulator`. You can also select iOS at
the target prompt on a Mac. [The iOS profiles](../script/ios/build-config.js)
select the target, toolchain, dependency recipes and packaging settings.
Each compiler and SDK combination uses its own CMake build directory.
The SDK shares the desktop [dependency manifest](../script/vendor-packages/manifest.json)
for FFmpeg, its codecs, curl and OpenSSL. Archive checksums are verified before extraction.

The vendor cache under `build/ios/` uses the same key as
`node script/ci/vendor-cache-key.js ios iphoneos` or
`node script/ci/vendor-cache-key.js ios iphonesimulator`. The local build also
checks the source archives, installed headers and libraries.
`node script/build-ios.js --skip-vendor` skips source archive
lookup and refuses to use missing, stale or damaged installations.

Run `node --test tests/scripts/check-ios-build.js` after building the SDK.
The tests use temporary copies to check compiler isolation, cache invalidation
and incremental packaging. To include the dynamic plugin discovery test,
set `MUSIKCORE_TEST_SIMULATOR` to the UDID of a booted ARM64 iPhone simulator.

## Streaming

For a native app, link `musikcore_native`. Embed and sign the core, the three
plugins and their seven shared libraries side by side in the app's
`Frameworks` directory. Use **Embed Frameworks** with **Code Sign On Copy**
for the plugins and dependencies. Keep them out of **Link Binary With Libraries**
so the app can launch without optional plugins. See Apple's
[framework embedding guide](https://developer.apple.com/library/archive/technotes/tn2435/_index.html)
for the iOS bundle layout.

- `musikcore_plugin_httpdatastream` reads HTTP streams.
- `musikcore_plugin_ffmpegdecoder` decodes the audio.
- `musikcore_plugin_coreaudioout` plays it through RemoteIO.

With the default plugin directory, discovery looks for the executables inside
`musikcore_plugin_*.framework` bundles. The usual plugin loader resolves each
`mc_plugin_get_api` entry point. Use the executable filename returned by
`mc_plugins_list()` to change enablement. Missing plugins leave their
capabilities unavailable.

The core and HTTP plugin share `libcurl`. The core and curl use the same
`libssl` and `libcrypto`. curl uses Apple SecTrust for certificate verification.
The decoder uses `libavcodec`, `libavformat`, `libavutil` and `libswresample`.
The Unix FFmpeg recipe links its private Ogg, Vorbis and Opus dependencies
statically. The SDK omits the embedded server and tag readers.

RemoteIO pulls from the same PCM ring as macOS. The output activates
the playback audio session when preparing for playback. The app manages audio session interruptions, route changes
and any background playback capabilities.

## Using the Swift binding

With a sibling musikcube-experimental checkout, build the Swift package and its
streaming client for both iOS targets.

```sh
node ../musikcube-experimental/swift/script/ios.js --sdk build/ios/sdk
```

Extract `../musikcube-experimental/build/swift-ios/musikcore.zip` and add the
extracted directory as a local package in Xcode. Select the `musikcore` product
and use `import musikcore`. Xcode embeds the sibling frameworks automatically.
The package passes `-dead_strip_dylibs` to the app linker on iOS so unused
frameworks stay out of the app's launch dependencies. This also affects any
other frameworks the app expects to load solely for their startup side effects.

The simulator streaming test also needs an installed iPhone Simulator
runtime and a macOS SDK with server plugins. Point the following command
at that desktop SDK. It creates a temporary simulator, starts a local server
with two silent tracks, verifies playback and automatic advancement, and
deletes the simulator.

```sh
node ../musikcube-experimental/swift/script/simulator.js --sdk ../musikcube-experimental/build/sdk
```

Check actual output, timing and gapless playback on a physical iPhone.
