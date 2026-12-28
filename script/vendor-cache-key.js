/* GitHub Actions runs this script to get the cache key and paths for built
vendor libraries. each platform lists the toolchain, recipes and build files
that can change those libraries. this file is itself an input, so changes to
the cache rules invalidate previous builds.

keep workflow files out of the key so packaging edits can reuse the libraries.
include any new vendor build options in the platform profile explicitly.

the iOS build also uses the same key locally. it checks the source archives
and installed files separately before reusing each SDK's libraries. */
const { execFileSync } = require('node:child_process');
const { createHash } = require('node:crypto');
const { readFileSync, readdirSync, lstatSync, readlinkSync } = require('node:fs');
const { dirname, join, relative } = require('node:path');

function unixProfile(source, compiler) {
  const { buildConfiguration } = require('./unix-build-config');
  const root = dirname(source);
  const config = buildConfiguration(compiler, root);
  return {
    keyParts: [process.env.ImageOS || process.platform, process.arch, config.variant],
    inputFiles: [
      'script/build-vendor-libraries.js',
      'script/build-vendor-libraries-unix.js',
      'script/install-crosscompile-toolkits.js',
      'script/relink-dynamic-libraries.js',
      'script/scan-standalone.js',
      'script/stage-zig-toolchain.js',
      'script/unix-build-config.js',
      'script/zig-shared-finalizers.c',
    ],
    inputDirectories: ['script/vendor-packages/unix'],
    outputRoot: join(root, 'vendor-' + config.variant),
    // Keep package discovery metadata, linker symlinks, and the runtime
    // data used by projectM and ncurses alongside the headers and binaries.
    outputPaths: [
      'bin/include',
      'bin/lib',
      'bin/bin',
      'bin/share/projectM',
      'sysroot/usr/include',
      'sysroot/usr/lib',
      'sysroot/usr/bin',
      'sysroot/usr/share/pkgconfig',
      'sysroot/usr/share/terminfo',
      `.config-${config.arch}-${config.marker}`,
    ],
  };
}

function linuxProfile(source, compiler) {
  if (!['zig', 'rpi-armv6', 'rpi-armv8'].includes(compiler)) {
    throw new Error('Expected a Linux CI compiler (zig, rpi-armv6, or rpi-armv8).');
  }
  const profile = unixProfile(source, compiler);
  profile.inputFiles.push(
    '.cmake/RaspberryPiToolchain.cmake',
    '.cmake/ZigLinuxToolchain.cmake',
  );
  profile.outputPaths.push('sysroot/lib');
  return profile;
}

function macosProfile(source, compiler) {
  if (process.platform !== 'darwin' || compiler !== 'default') {
    throw new Error('The macOS profile requires macOS and the default compiler.');
  }
  const profile = unixProfile(source, compiler);
  const xcode = execFileSync('xcodebuild', ['-version'], { encoding: 'utf8' });
  profile.keyParts.push('xcode-' + xcode.trim().replace(/[^\w.-]+/g, '-'));
  return profile;
}

function iosProfile(source, config) {
  return {
    keyParts: [process.env.ImageOS || process.platform, config.arch, config.variant, config.toolchain],
    inputFiles: [
      'script/build-vendor-libraries-ios.js',
      'script/ios-build-config.js',
      'script/relink-dynamic-libraries.js',
      'script/scan-standalone.js',
      'script/unix-build-config.js',
      'script/vendor-packages/unix/build-tools.js',
      ...config.recipeFiles.map(path => relative(source, path)),
    ],
    inputDirectories: [],
    outputRoot: join(source, 'build', 'ios', config.variant, 'vendor'),
    outputPaths: ['include', 'lib', '.build-key'],
  };
}

function windowsProfile(source, compiler, ...buildOptions) {
  if (process.platform !== 'win32' || process.arch !== 'x64' || compiler !== 'msvc') {
    throw new Error('The Windows profile requires x64 Windows and the msvc compiler.');
  }
  const { findVisualStudio } = require('./build-vendor-libraries-windows');
  const { version } = findVisualStudio();
  return {
    keyParts: [process.env.ImageOS || process.platform, 'x64', 'msvc-' + version, ...buildOptions],
    inputFiles: [
      'script/build-vendor-libraries.js',
      'script/build-vendor-libraries-windows.js',
      'script/vendor-packages/unix/projectm.js',
      'script/vendor-packages/unix/sanitize-projectm-presets.js',
      ...require('./vendor-packages/unix/projectm').patches.map(name => 'script/vendor-packages/unix/patches/' + name),
    ],
    inputDirectories: ['script/vendor-packages/windows'],
    outputRoot: join(source, 'vendor'),
    outputPaths: ['include', 'win64/lib', 'win64/dll', 'share/projectM'],
  };
}

function filesIn(source, directory) {
  return readdirSync(join(source, directory), { withFileTypes: true }).flatMap(entry => {
    const path = directory + '/' + entry.name;
    return entry.isDirectory() ? filesIn(source, path) : [path];
  });
}

function digestFiles(source, inputs) {
  const hash = createHash('sha256');
  for (const path of inputs.sort()) {
    const file = join(source, path);
    const link = lstatSync(file).isSymbolicLink() ? readlinkSync(file) : null;
    const contents = createHash('sha256').update(readFileSync(file)).digest('hex');
    hash.update(JSON.stringify([path, link, contents]) + '\n');
  }
  return hash.digest('hex');
}

function cacheKey(source, profile) {
  const inputs = [
    'script/vendor-cache-key.js',
    'script/run.js',
    'script/vendor-packages/ffmpeg-options.js',
    'script/vendor-packages/manifest.json',
    'script/vendor-packages/sources.js',
    ...profile.inputFiles,
    ...profile.inputDirectories.flatMap(directory => filesIn(source, directory)),
  ];

  return ['vendor', ...profile.keyParts, digestFiles(source, inputs)].join('-');
}

function cacheOutputs(source, profile) {
  const key = cacheKey(source, profile);
  const paths = profile.outputPaths.map(path => join(profile.outputRoot, path));
  return ['key=' + key, 'paths<<EOF', ...paths, 'EOF'].join('\n');
}

module.exports = { cacheKey, digestFiles, filesIn, iosProfile };

if (require.main === module) {
  const profiles = new Map([
    ['linux', linuxProfile],
    ['macos', macosProfile],
    ['windows', windowsProfile],
    ['ios', (source, sdk) => {
      const { iosBuildConfiguration } = require('./ios-build-config');
      return iosProfile(source, iosBuildConfiguration(sdk, join(source, 'build', 'ios')));
    }],
  ]);

  const [platform, compiler, ...buildOptions] = process.argv.slice(2);
  const makeProfile = profiles.get(platform);
  if (!makeProfile) {
    throw new Error('Usage: node script/vendor-cache-key.js <linux|macos|windows|ios> <compiler-or-sdk>');
  }
  const source = dirname(__dirname);
  console.log(cacheOutputs(source, makeProfile(source, compiler, ...buildOptions)));
}
