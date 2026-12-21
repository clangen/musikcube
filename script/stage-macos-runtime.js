/* collect and relocate the runtime shared by the macOS SDK and standalone applications. */
const { chmodSync, copyFileSync, existsSync, lstatSync, mkdirSync, readdirSync, readFileSync, rmSync } = require('node:fs');
const { basename, dirname, isAbsolute, join } = require('node:path');

/* enumerate real runtime files; symlink aliases are not separate dylib images. */
function libraries(directory) {
  return readdirSync(directory).filter(name => name.endsWith('.dylib') && lstatSync(join(directory, name)).isFile())
    .map(name => join(directory, name));
}

module.exports = function stageMacRuntime(build, runtime, run) {
  const source = join(__dirname, '..');
  const dependencies = join(runtime, 'lib');
  rmSync(dependencies, { recursive: true, force: true });
  mkdirSync(dependencies, { recursive: true });
  const binaries = [join(runtime, 'musikcube'), join(runtime, 'musikcubed'),
    join(runtime, 'libmusikcore.dylib'), ...libraries(join(runtime, 'plugins'))];
  const projectmHelper = join(runtime, 'plugins/musikcube-projectm');
  if (existsSync(projectmHelper)) binaries.push(projectmHelper);
  const cache = readFileSync(join(build, 'CMakeCache.txt'), 'utf8');
  const portaudio = cache.match(/^LIBPORTAUDIO:FILEPATH=(.+)$/m)?.[1];

  /* stage the actual dependency closure, avoiding unused vendor libraries and
  symlink aliases that are not needed by this runtime. */
  for (let index = 0; index < binaries.length; ++index) {
    const file = binaries[index];
    const needed = run('otool', ['-L', file]).split('\n').slice(1)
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
      binaries.push(destination);
    }
  }

  /* remove build-machine search paths before signing and auditing the runtime. */
  for (const file of binaries) {
    if (dirname(file) === dependencies) {
      run('install_name_tool', ['-id', `@rpath/${basename(file)}`, file]);
    }
    const commands = run('otool', ['-l', file]);
    const rpaths = [...commands.matchAll(/cmd LC_RPATH\s+cmdsize \d+\s+path (.*?) \(offset \d+\)/g)].map(match => match[1]);
    const desired = dirname(file) === dependencies ? ['@loader_path']
      : dirname(file) === join(runtime, 'plugins') ? ['@loader_path', '@loader_path/../lib', '@loader_path/..']
      : ['@loader_path', '@loader_path/lib'];
    for (const path of new Set(rpaths)) {
      if (!desired.includes(path)) {
        run('install_name_tool', ['-delete_rpath', path, file]);
      }
    }
    for (const path of desired) {
      if (!rpaths.includes(path)) {
        run('install_name_tool', ['-add_rpath', path, file]);
      }
    }
  }
  return binaries;
};
