/* stage Unix runtimes for the desktop SDK and standalone applications. */
const { chmodSync, copyFileSync, cpSync, existsSync, mkdirSync, readFileSync, rmSync } = require('node:fs');
const { basename, dirname, isAbsolute, join } = require('node:path');
const { symlinks } = require('./relink-dynamic-libraries');

/* use the same ELF staging steps in the SDK and standalone builds. */
exports.linuxRuntime = function linuxRuntime(runtime, vendor) {
  return {
    prepare: run => run('bash', [join(__dirname, '../linux/stage-vendor-libraries.sh'), vendor, runtime]),
    finish: run => run('sh', [join(__dirname, '../linux/patch-rpath.sh'), runtime]),
  };
};

/* CMake sets the executable search paths. populate them with the same
versioned dylibs that were relinked when the vendor tree was built. */
exports.stageMacLibraries = function stageMacLibraries(runtime, vendor) {
  const lib = join(runtime, 'lib');
  const terminfo = join(runtime, 'share/terminfo');
  rmSync(lib, { recursive: true, force: true });
  mkdirSync(lib, { recursive: true });
  for (const [file] of symlinks) {
    copyFileSync(join(vendor, 'bin/lib', file), join(lib, file));
  }

  rmSync(terminfo, { recursive: true, force: true });
  cpSync(join(vendor, 'sysroot/usr/share/terminfo'), terminfo, { recursive: true, verbatimSymlinks: true });
};

/* use CMake's production targets for both SDK and application packaging.
an incremental build can still contain plugins that are no longer enabled. */
exports.runtimeFiles = function runtimeFiles(build, extension) {
  const plugins = readFileSync(join(build, 'CMakeFiles/runtime-plugins-Release.txt'), 'utf8')
    .split(/\r?\n/).filter(Boolean);
  return ['musikcube', 'musikcubed', 'libmusikcore' + extension, ...plugins];
};

exports.stageMacRuntime = function stageMacRuntime(build, runtime, files, run) {
  const source = require('../shared/root');
  const dependencies = join(runtime, 'lib');
  rmSync(dependencies, { recursive: true, force: true });
  mkdirSync(dependencies, { recursive: true });
  const binaries = files.map(file => join(runtime, file));
  const cache = readFileSync(join(build, 'CMakeCache.txt'), 'utf8');
  const portaudio = cache.match(/^LIBPORTAUDIO:FILEPATH=(.+)$/m)?.[1];

  /* stage the actual dependency closure, avoiding unused vendor libraries and
  symlink aliases that are not needed by this runtime. */
  for (let index = 0; index < binaries.length; ++index) {
    const file = binaries[index];
    const needed = run('otool', ['-L', file], { capture: true }).split('\n').slice(1)
      .map(line => line.trim().split(' (compatibility version')[0]).filter(Boolean);
    for (const library of needed) {
      if (library.startsWith('/System/') || library.startsWith('/usr/lib/') ||
          basename(library) === basename(file)) {
        continue;
      }
      if (isAbsolute(library)) {
        run('install_name_tool', ['-change', library, `@rpath/${basename(library)}`, file]);
      }
      if (binaries.some(binary => basename(binary) === basename(library))) {
        continue;
      }
      let original = isAbsolute(library) ? library
        : join(source, 'vendor/bin/lib', basename(library));
      if (!existsSync(original) && portaudio && basename(library).startsWith('libportaudio.')) {
        original = portaudio;
      }
      if (!existsSync(original)) {
        throw new Error(`Cannot stage dependency ${library} of ${file}`);
      }
      const destination = join(dependencies, basename(library));
      copyFileSync(original, destination);
      chmodSync(destination, 0o755);
      run('install_name_tool', ['-id', `@rpath/${basename(destination)}`, destination]);
      binaries.push(destination);
    }
  }

  /* apply the same loader paths as a direct CMake installation. */
  run('cmake', ['-DMUSIKCORE_RUNTIME=' + runtime, '-P', join(source, '.cmake/FixupMachORpaths.cmake')]);
  return binaries;
};
