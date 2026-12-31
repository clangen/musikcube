const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const { copyFileSync, mkdirSync, mkdtempSync, rmSync } = require('node:fs');
const { join, resolve } = require('node:path');
const { test } = require('node:test');
const { prepareForRelocation, symlinks } = require('../../script/shared/apple-libraries');
const { source } = require('../../script/vendor-packages/sources');

test('macOS staging uses the full release versions installed by GME and TagLib', () => {
  const targets = new Map(symlinks.map(([file, alias]) => [alias, file]));
  assert.equal(targets.get('libgme.dylib'), `libgme.${source('gme', 'darwin').version}.dylib`);
  assert.equal(targets.get('libtag.dylib'), `libtag.${source('taglib', 'darwin').version}.dylib`);
});

test(
  'macOS relinks the first dependency of the OpenSSL 4 provider without engines',
  {
    skip: process.platform !== 'darwin',
  },
  t => {
    const build = resolve(__dirname, '../../build');
    mkdirSync(build, { recursive: true });

    const directory = mkdtempSync(join(build, 'relink bundle-'));
    t.after(() => rmSync(directory, { recursive: true, force: true }));

    /* a bundle has no install name of its own. its first entry from
  `otool -L` is already a dependency. */
    const library = join(directory, 'libcrypto.4.dylib');
    mkdirSync(join(directory, 'ossl-modules'));
    const bundle = join(directory, 'ossl-modules/legacy.dylib');
    execFileSync('clang', ['-dynamiclib', '-x', 'c', '-', '-o', library], {
      input: 'int value(void) { return 42; }',
    });
    execFileSync('clang', ['-bundle', '-x', 'c', '-', '-x', 'none', library, '-o', bundle], {
      input: 'extern int value(void); int read_value(void) { return value(); }',
    });

    function firstDependency() {
      const output = execFileSync('otool', ['-L', bundle], { encoding: 'utf8' });
      return output.split('\n')[1].trim().split(' (compatibility')[0];
    }

    assert.equal(firstDependency(), library);
    /* exercise the default auxiliary file list, including TagLib's C library. */
    copyFileSync(library, join(directory, `libtag_c.${source('taglib', 'darwin').version}.dylib`));
    prepareForRelocation(directory, ['libcrypto.4.dylib']);
    assert.equal(firstDependency(), '@rpath/libcrypto.4.dylib');
    execFileSync('codesign', ['--verify', bundle]);
  },
);
