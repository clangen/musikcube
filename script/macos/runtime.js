const { chmodSync, copyFileSync, existsSync, lstatSync, readFileSync } = require('node:fs');
const { basename, dirname, isAbsolute, join } = require('node:path');
const { parseLoadCommands } = require('../shared/apple-libraries');

function systemLibrary(path) {
  return path.startsWith('/System/') || path.startsWith('/usr/lib/');
}

exports.stageLibraries = function stageLibraries({ buildDirectory, runtime, vendor, files }, run) {
  const cache = readFileSync(join(buildDirectory, 'CMakeCache.txt'), 'utf8');
  const portaudio = cache.match(/^LIBPORTAUDIO:FILEPATH=(.+)$/m)?.[1];
  const binaries = new Map(files.map(file => [basename(file), join(runtime, file)]));

  /* visit each newly copied dependency as well, including libraries used only by plugins. */
  for (const binary of binaries.values()) {
    const { needed } = parseLoadCommands(run('otool', ['-l', binary], { capture: true }));
    for (const library of needed) {
      const leaf = basename(library);
      if (systemLibrary(library) || binaries.has(leaf)) {
        continue;
      }
      let original = isAbsolute(library) ? library : join(vendor, 'bin/lib', leaf);
      if (!existsSync(original) && portaudio && leaf.startsWith('libportaudio.')) {
        original = portaudio;
      }
      if (!existsSync(original)) {
        throw new Error(`Cannot stage dependency ${library} of ${binary}`);
      }
      const destination = join(runtime, 'lib', leaf);
      copyFileSync(original, destination);
      chmodSync(destination, 0o755);
      binaries.set(leaf, destination);
    }
  }
};

const searchPaths = {
  '.': ['@loader_path', '@loader_path/lib'],
  lib: ['@loader_path'],
  plugins: ['@loader_path', '@loader_path/..', '@loader_path/../lib'],
};

exports.fixupRuntime = function fixupRuntime(runtime, files, run) {
  for (const file of files) {
    const binary = join(runtime, file);
    if (lstatSync(binary).isSymbolicLink()) {
      continue;
    }
    const { ids, needed, rpaths } = parseLoadCommands(run('otool', ['-l', binary], { capture: true }));
    const edits = [];
    const id = '@rpath/' + basename(file);
    if (ids.some(name => name !== id)) {
      edits.push('-id', id);
    }
    for (const library of needed) {
      if (isAbsolute(library) && !systemLibrary(library)) {
        edits.push('-change', library, '@rpath/' + basename(library));
      }
    }
    for (const path of rpaths) {
      if (isAbsolute(path)) {
        edits.push('-delete_rpath', path);
      }
    }
    for (const path of searchPaths[dirname(file)]) {
      if (!rpaths.includes(path)) {
        edits.push('-add_rpath', path);
      }
    }
    if (edits.length) {
      run('install_name_tool', [...edits, binary]);
    }
    run('codesign', ['--force', '--sign=-', binary]);
  }
};
