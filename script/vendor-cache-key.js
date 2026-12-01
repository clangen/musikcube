const { execFileSync } = require('node:child_process');
const { createHash } = require('node:crypto');
const { readFileSync, readdirSync } = require('node:fs');
const { dirname, join } = require('node:path');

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
    '.github/workflows/linux-4.0.yml',
    '.cmake/RaspberryPiToolchain.cmake',
    '.cmake/ZigLinuxToolchain.cmake',
    'script/prepare-ubuntu-ci.js',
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
  profile.inputFiles.push('.github/workflows/macos-4.0.yml');
  return profile;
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
      'script/vendor-packages/unix/sanitize-projectm-presets.js',
      ...filesIn(source, 'script/vendor-packages/unix/patches')
        .filter(path => path.split('/').pop().startsWith('projectm-4.1.8-')),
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

function cacheOutputs(source, profile) {
  const inputs = [
    'script/vendor-cache-key.js',
    ...profile.inputFiles,
    ...profile.inputDirectories.flatMap(directory => filesIn(source, directory)),
  ];
  const hash = createHash('sha256');
  for (const path of inputs.sort()) {
    const contents = createHash('sha256').update(readFileSync(join(source, path))).digest('hex');
    hash.update(JSON.stringify([path, contents]) + '\n');
  }

  const key = ['vendor', ...profile.keyParts, hash.digest('hex')].join('-');
  const paths = profile.outputPaths.map(path => join(profile.outputRoot, path));
  return ['key=' + key, 'paths<<EOF', ...paths, 'EOF'].join('\n');
}

const profiles = new Map([['linux', linuxProfile], ['macos', macosProfile], ['windows', windowsProfile]]);
const [platform, compiler, ...buildOptions] = process.argv.slice(2);
const makeProfile = profiles.get(platform);
if (!makeProfile) {
  throw new Error('Usage: node script/vendor-cache-key.js <linux|macos|windows> <compiler>');
}
const source = dirname(__dirname);
console.log(cacheOutputs(source, makeProfile(source, compiler, ...buildOptions)));
