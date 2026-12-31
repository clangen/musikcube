/* iOS SDK builds use the Unix build environment and an Xcode toolchain per slice. */
const repo = require('../shared/root');
const { execFileSync } = require('node:child_process');
const { createHash } = require('node:crypto');
const { release } = require('node:os');
const { dirname, join } = require('node:path');
const unix = require('../unix/build-config');

const { symlinks, versionedLibraries } = require('../shared/apple-libraries');

/* build in dependency order. the cache hashes the exact recipe files loaded here. */
const packages = ['openssl', 'curl', 'ffmpeg'];
const recipeFiles = packages.map(name => require.resolve('../vendor-packages/unix/' + name));
const recipes = recipeFiles.map(file => require(file));

/* share the desktop ABI filenames. iOS uses stable framework names without
the version number or the FFmpeg build suffix. */
const frameworks = [
  'libcrypto',
  'libssl',
  'libcurl',
  'libavcodec',
  'libavformat',
  'libavutil',
  'libswresample',
];
const libraries = frameworks.map(name => {
  const [file, alias] = symlinks.find(([, alias]) => alias.split(/[.-]/)[0] === name);
  return { name, file, alias };
});

/* Xcode, Mach-O, Info.plist and OpenSSL each spell the platform differently.
keep those names together so the rest of the build can use a single profile. */
const iosProfiles = {
  iphoneos: {
    slice: 'ios-arm64',
    platform: 'IOS',
    bundlePlatform: 'iPhoneOS',
    suffix: '',
    openssl: 'ios64-xcrun',
  },
  iphonesimulator: {
    slice: 'ios-arm64-simulator',
    platform: 'IOSSIMULATOR',
    bundlePlatform: 'iPhoneSimulator',
    suffix: '-simulator',
    openssl: 'iossimulator-arm64-xcrun',
  },
};
const iosSDKs = Object.keys(iosProfiles);

function buildConfiguration(sdk, root) {
  if (process.platform !== 'darwin' || !iosSDKs.includes(sdk)) {
    throw new Error('An iOS build requires Xcode on macOS and an iphoneos or iphonesimulator SDK.');
  }

  const config = unix.buildConfiguration('default', root);
  const { slice, platform, bundlePlatform, suffix, openssl } = iosProfiles[sdk];
  const deployment = '17.0';
  const target = 'arm64-apple-ios' + deployment + suffix;

  const jobs = process.env.CMAKE_BUILD_PARALLEL_LEVEL || config.jobs.slice(2);
  if (!/^[1-9][0-9]*$/.test(jobs)) {
    throw new Error('CMAKE_BUILD_PARALLEL_LEVEL must be a positive integer.');
  }

  /* a different Xcode installation needs its own CMake compiler cache. */
  const xcrun = (...args) =>
    execFileSync('xcrun', ['--sdk', sdk, ...args], { encoding: 'utf8' }).trim();
  const sdkRoot = xcrun('--show-sdk-path');
  const clang = xcrun('--find', 'clang');
  const clangxx = xcrun('--find', 'clang++');

  const toolchain = createHash('sha256')
    .update(JSON.stringify([clang, clangxx, sdkRoot, target, xcrun('xcodebuild', '-version')]))
    .digest('hex')
    .slice(0, 12);

  /* a desktop header or library can pass an arm64 configure probe while
  targeting the wrong OS. isolate CMake and the vendor configure scripts. */
  const coreEnv = { ...config.env };
  for (const key of [
    'CPATH',
    'C_INCLUDE_PATH',
    'CPLUS_INCLUDE_PATH',
    'LIBRARY_PATH',
    'MACOSX_DEPLOYMENT_TARGET',
    'IPHONEOS_DEPLOYMENT_TARGET',
    'CFLAGS',
    'CXXFLAGS',
    'LDFLAGS',
    'CPPFLAGS',
    'CPP',
    'LD',
    'CMAKE_TOOLCHAIN_FILE',
    'CMAKE_PREFIX_PATH',
    'CMAKE_GENERATOR',
    'CMAKE_C_COMPILER_LAUNCHER',
    'CMAKE_CXX_COMPILER_LAUNCHER',
    'CMAKE_C_LINKER_LAUNCHER',
    'CMAKE_CXX_LINKER_LAUNCHER',
  ]) {
    delete coreEnv[key];
  }

  Object.assign(coreEnv, {
    SDKROOT: sdkRoot,
    PATH: [dirname(clang), coreEnv.PATH].join(':'),
    CC: clang,
    CXX: clangxx,
    AR: 'ar',
    RANLIB: 'ranlib',
    PKG_CONFIG: 'pkg-config',
    PKG_CONFIG_PATH: '',
    PKG_CONFIG_LIBDIR: '',
    PKG_CONFIG_SYSROOT_DIR: '',
  });

  /* keep developer checkout paths out of the packaged binaries. */
  const mappedPaths = JSON.stringify('-ffile-prefix-map=' + repo + '=.');
  const flags = '-target ' + target;

  return {
    ...config,
    arch: 'arm64',
    variant: sdk,
    toolchain,
    jobs: '-j' + jobs,
    slice,
    platform,
    bundlePlatform,
    deployment,
    target,

    recipes,
    recipeFiles,
    libraries,
    versionedLibraries,

    /* CMake selects the target from the SDK and architecture. */
    coreEnv,
    cmake: [
      '-G',
      'Ninja',
      '-DCMAKE_SYSTEM_NAME=iOS',
      '-DCMAKE_OSX_SYSROOT=' + sdk,
      '-DCMAKE_OSX_ARCHITECTURES=arm64',
      '-DCMAKE_OSX_DEPLOYMENT_TARGET=' + deployment,
      '-DCMAKE_BUILD_TYPE=Release',
      '-DCMAKE_C_COMPILER=' + clang,
      '-DCMAKE_CXX_COMPILER=' + clangxx,
      '-DCMAKE_C_FLAGS=' + mappedPaths,
      '-DCMAKE_CXX_FLAGS=' + mappedPaths,
      '-DCMAKE_SHARED_LINKER_FLAGS=',
      '-DCMAKE_EXE_LINKER_FLAGS=',
    ],

    /* configure and make invoke the compiler directly. */
    env: {
      ...coreEnv,
      CC: 'clang ' + flags,
      CXX: 'clang++ ' + flags,
      CFLAGS: '-O2 -fPIC -DNDEBUG',
      CXXFLAGS: '-O2 -fPIC -DNDEBUG',
    },
    configure: ['--build=aarch64-apple-darwin' + release(), '--host=aarch64-apple-darwin'],

    /* OpenSSL's shared build normally also builds and installs static archives. */
    openssl: [openssl, 'shared', 'no-tests', 'no-apps', 'no-module', '--openssldir=/etc/ssl'],
    opensslMake: ['LIBS=', 'INSTALL_LIBS='],

    /* use the device's trust store so curl needs no bundled CA file. */
    curl: [
      '--disable-static',
      '--with-apple-sectrust',
      '--enable-ca-native',
      '--without-ca-bundle',
      '--without-ca-path',
      '--disable-file',
      '--disable-ipfs',
      '--disable-websockets',
    ],

    /* FFmpeg chooses its own assembler and linker during cross compilation. */
    vorbisConfigure: require('../vendor-packages/unix/ffmpeg').patchVorbisConfigure,
    ffmpeg: [
      '--arch=aarch64',
      '--target-os=darwin',
      '--enable-cross-compile',
      '--disable-static',
      '--disable-rpath',
      '--cc=clang ' + flags,
      '--cxx=clang++ ' + flags,
      '--ld=clang ' + flags,
      '--as=clang ' + flags,
    ],
  };
}

module.exports = { buildConfiguration, iosSDKs };
