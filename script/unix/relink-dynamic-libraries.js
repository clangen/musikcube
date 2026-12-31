/* normalize Apple library install names before the standalone audit. the iOS
package uses the same aliases to map dylibs to their final framework paths. */
const { execFileSync } = require('node:child_process');
const { existsSync, rmSync, symlinkSync } = require('node:fs');
const { basename, join } = require('node:path');
const { source } = require('../vendor-packages/sources');

/* GME and TagLib use the full release version in their installed filenames.
the other libraries below use ABI versions that can differ from the release. */
const gmeVersion = source('gme', 'darwin').version;
const taglibVersion = source('taglib', 'darwin').version;

const symlinks = [
  ['libavcodec-musikcube.63.dylib', 'libavcodec-musikcube.dylib'],
  ['libavformat-musikcube.63.dylib', 'libavformat-musikcube.dylib'],
  ['libavutil-musikcube.61.dylib', 'libavutil-musikcube.dylib'],
  ['libcrypto.4.dylib', 'libcrypto.dylib'],
  ['libcurl.4.dylib', 'libcurl.dylib'],
  ['libmicrohttpd.12.dylib', 'libmicrohttpd.dylib'],
  ['libmp3lame.0.dylib', 'libmp3lame.dylib'],
  ['libopenmpt.0.dylib', 'libopenmpt.dylib'],
  ['libssl.4.dylib', 'libssl.dylib'],
  ['libswresample-musikcube.7.dylib', 'libswresample-musikcube.dylib'],
  [`libtag.${taglibVersion}.dylib`, 'libtag.dylib'],
  [`libgme.${gmeVersion}.dylib`, 'libgme.dylib'],
];

/* the vendor audit also checks loadable modules outside the main library set. */
const auxiliaryLibraries = [
  `libtag_c.${taglibVersion}.dylib`,
  'ossl-modules/legacy.dylib',
];

const libraries = symlinks.map(([file]) => file);
const versionedLibraries = symlinks.filter(([, alias]) => alias.endsWith('-musikcube.dylib'));

function relinkLibrary(file, id, resolve) {
  const output = execFileSync('otool', ['-L', file], { encoding: 'utf8' });
  const args = ['-id', id];

  /* skip only the filename. a bundle lists its first dependency where a
  dylib lists its own ID. `-change` only affects dependencies, even if the
  old ID also matches one of the local names. */
  for (const line of output.trim().split('\n').slice(1)) {
    const dependency = line.trim().split(' (compatibility')[0];
    const replacement = resolve(dependency);
    if (replacement && replacement !== dependency) {
      args.push('-change', dependency, replacement);
    }
  }

  /* updating the load commands invalidates the previous signature. */
  execFileSync('install_name_tool', [...args, file]);
  execFileSync('codesign', ['--force', '--sign', '-', file]);
}

function relinkLibraries(directory, selected = libraries, auxiliary = auxiliaryLibraries) {
  const aliases = symlinks.filter(([file]) => selected.includes(file));
  const local = new Set(aliases.flat());

  /* a recipe can link against the real filename or its unversioned alias. */
  for (const name of [...selected, ...auxiliary]) {
    const file = join(directory, name);
    relinkLibrary(file, '@rpath/' + name, dependency => {
      const leaf = basename(dependency);
      if (local.has(leaf) || existsSync(join(directory, leaf))) {
        return '@rpath/' + leaf;
      }
    });
  }

  /* restore relative links so moving the vendor directory keeps them valid. */
  for (const [file, alias] of aliases) {
    const path = join(directory, alias);
    rmSync(path, { force: true });
    symlinkSync(file, path);
  }
}

module.exports = { relinkLibrary, relinkLibraries, symlinks, versionedLibraries };

if (require.main === module && process.platform === 'darwin') {
  if (!process.argv[2]) {
    throw new Error('Usage: node relink-dynamic-libraries.js <path>');
  }
  relinkLibraries(process.argv[2]);
}
