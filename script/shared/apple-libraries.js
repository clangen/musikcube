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
const auxiliaryLibraries = [`libtag_c.${taglibVersion}.dylib`, 'ossl-modules/legacy.dylib'];

const libraries = symlinks.map(([file]) => file);
const versionedLibraries = symlinks.filter(([, alias]) => alias.endsWith('-musikcube.dylib'));

function parseLoadCommands(stdout) {
  const needed = [
    ...stdout.matchAll(
      /^\s*cmd LC_(?:LOAD|LOAD_WEAK|REEXPORT|LAZY_LOAD|LOAD_UPWARD)_DYLIB\s*\n\s*cmdsize \d+\s*\n\s*name (.+?) \(offset \d+\)/gm,
    ),
  ].map(([, name]) => name);
  const rpaths = [
    ...stdout.matchAll(/^\s*cmd LC_RPATH\s*\n\s*cmdsize \d+\s*\n\s*path (.+?) \(offset \d+\)/gm),
  ].map(([, path]) => path);
  const ids = [
    ...stdout.matchAll(/^\s*cmd LC_ID_DYLIB\s*\n\s*cmdsize \d+\s*\n\s*name (.+?) \(offset \d+\)/gm),
  ].map(([, name]) => name);
  /* universal binaries can list the same dependency in multiple slices. */
  return { needed: [...new Set(needed)], rpaths: [...new Set(rpaths)], ids: [...new Set(ids)] };
}

function relinkLibrary(file, id, resolve) {
  const output = execFileSync('otool', ['-l', file], { encoding: 'utf8' });
  const { needed, ids } = parseLoadCommands(output);
  const args = ids.some(name => name !== id) ? ['-id', id] : [];
  for (const dependency of needed) {
    const replacement = resolve(dependency);
    if (replacement && replacement !== dependency) {
      args.push('-change', dependency, replacement);
    }
  }

  /* updating the load commands invalidates the previous signature. */
  if (args.length) {
    execFileSync('install_name_tool', [...args, file]);
  }
  execFileSync('codesign', ['--force', '--sign', '-', file]);
}

function prepareForRelocation(directory, selected = libraries, auxiliary = auxiliaryLibraries) {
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

module.exports = {
  parseLoadCommands,
  relinkLibrary,
  prepareForRelocation,
  symlinks,
  versionedLibraries,
};
