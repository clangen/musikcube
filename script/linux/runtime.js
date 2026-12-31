const { spawnSync } = require('node:child_process');
const { chmodSync, copyFileSync, existsSync, statSync } = require('node:fs');
const { basename, dirname, join } = require('node:path');

const vendorLibraries = [
  'libavcodec-musikcube.so.63', 'libavformat-musikcube.so.63', 'libavutil-musikcube.so.61',
  'libswresample-musikcube.so.7', 'libcrypto.so.4', 'libssl.so.4', 'libcurl.so.4',
  'libmp3lame.so.0', 'libmicrohttpd.so.12', 'libopenmpt.so.5', 'libgme.so.0', 'libtag.so.2',
];

function searchDirectories(env) {
  if (env.MUSIKCUBE_RUNTIME_LIB_DIRS) {
    return env.MUSIKCUBE_RUNTIME_LIB_DIRS.split(':').filter(Boolean);
  }
  const dirs = ['/usr/lib64', '/lib64', '/usr/lib', '/lib'];
  /* some host compilers don't support the optional multiarch query. */
  const result = spawnSync(env.CC || 'cc', ['-print-multiarch'], { env, encoding: 'utf8' });
  if (result.status === 0 && result.stdout.trim()) {
    const arch = result.stdout.trim();
    dirs.unshift('/usr/lib/' + arch, '/lib/' + arch);
  }
  return dirs;
}

exports.stageLibraries = function stageLibraries({ vendor, runtime, env }) {
  const libraries = new Map(vendorLibraries.map(name => [name, join(vendor, 'bin/lib', name)]));
  const required = new Set((env.MUSIKCUBE_REQUIRED_RUNTIME_LIBS || '').split(/\s+/).filter(Boolean));
  const optional = (env.MUSIKCUBE_OPTIONAL_RUNTIME_LIBS || '').split(/\s+/).filter(Boolean);
  if (required.size || optional.length) {
    const dirs = searchDirectories(env);
    for (const name of [...required, ...optional]) {
      if (basename(name) !== name) {
        throw new Error('Expected a runtime library filename: ' + name);
      }
      const directory = dirs.find(dir => existsSync(join(dir, name)));
      if (directory) {
        libraries.set(name, join(directory, name));
      } else if (required.has(name)) {
        throw new Error(`Missing required runtime library ${name} in ${dirs.join(', ')}`);
      }
    }
  }

  for (const [name, source] of libraries) {
    copyFileSync(source, join(runtime, 'lib', name));
  }
};

const searchPaths = {
  '.': '$ORIGIN:$ORIGIN/lib',
  lib: '$ORIGIN',
  plugins: '$ORIGIN:$ORIGIN/..:$ORIGIN/../lib',
};

exports.fixupRuntime = function fixupRuntime(runtime, files, run) {
  for (const file of files) {
    const binary = join(runtime, file);
    if (file !== 'musikcube' && file !== 'musikcubed') {
      const { mode } = statSync(binary);
      if (mode & 0o111) {
        chmodSync(binary, mode & 0o666);
      }
    }
    /* CMake already supplies these paths for most of our own targets. */
    const expected = searchPaths[dirname(file)];
    const current = run('patchelf', ['--print-rpath', binary], { capture: true }).trim();
    if (current !== expected && current !== expected + '/') {
      run('patchelf', ['--set-rpath', expected, binary]);
    }
  }
};
