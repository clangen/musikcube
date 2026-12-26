const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const { mkdirSync, mkdtempSync, rmSync } = require('node:fs');
const { join, resolve } = require('node:path');
const { test } = require('node:test');
const { relinkLibraries } = require('../../script/relink-dynamic-libraries');

test('a Mach-O bundle can list a local dependency first', { skip: process.platform !== 'darwin' }, t => {
  const build = resolve(__dirname, '../../build');
  mkdirSync(build, { recursive: true });

  const directory = mkdtempSync(join(build, 'relink bundle-'));
  t.after(() => rmSync(directory, { recursive: true, force: true }));

  /* OpenSSL engines are bundles. unlike a dylib, a bundle has no install
  name of its own, so the first entry from `otool -L` is already a dependency. */
  const library = join(directory, 'libcrypto.3.dylib');
  const bundle = join(directory, 'engine.dylib');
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
  relinkLibraries(directory, ['libcrypto.3.dylib'], ['engine.dylib']);
  assert.equal(firstDependency(), '@rpath/libcrypto.3.dylib');
  execFileSync('codesign', ['--verify', bundle]);
});
