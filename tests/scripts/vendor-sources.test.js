const assert = require('node:assert/strict');
const fs = require('node:fs');
const { join, resolve } = require('node:path');
const test = require('node:test');
const { archives } = require('../../script/vendor-packages/manifest.json');
const { source } = require('../../script/vendor-packages/sources');
const vendorTools = require('../../script/vendor-packages/unix/build-tools');

test('vendor archives have unambiguous cache names and pinned downloads', () => {
  const files = new Map();
  for (const platform of ['darwin', 'linux', 'win32']) {
    for (const name of Object.keys(archives)) {
      const { url, file, directory, sha256, version } = source(name, platform);
      assert.ok(version, name);
      assert.equal(new URL(url).protocol, 'https:');
      assert.match(sha256, /^[0-9a-f]{64}$/);
      assert.doesNotMatch(file, /[\\/]/);
      assert.doesNotMatch([file, directory, url].join(' '), /undefined|[{}]/);
      if (files.has(file)) {
        assert.equal(files.get(file), sha256, file + ' has conflicting checksums');
      }
      files.set(file, sha256);
    }
  }
});

test('Unix builds reject corrupt cached sources before extraction', t => {
  const root = resolve(__dirname, '../../build');
  fs.mkdirSync(root, { recursive: true });
  const work = fs.mkdtempSync(join(root, 'vendor-sources-'));
  t.after(() => fs.rmSync(work, { recursive: true, force: true }));
  const recipe = require('../../script/vendor-packages/unix/zlib');
  fs.writeFileSync(join(work, recipe.packages.zlib.file), 'corrupted archive');
  const tools = vendorTools(work, [work]);
  assert.throws(() => tools.resolvePackages([recipe]), /SHA-256 mismatch/);
});
