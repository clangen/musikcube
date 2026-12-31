const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const { join, resolve } = require('node:path');
const test = require('node:test');

const root = resolve(__dirname, '../..');

for (const [platform, compiler, host] of [
  ['windows', 'msvc', 'win32'],
  ['macos', 'default', 'darwin'],
  ['linux', 'rpi-armv8', 'linux'],
]) {
  const skip = process.platform !== host;
  test(
    `${platform} vendor cache ignores packaging edits and tracks recipe changes`,
    { skip },
    t => {
      fs.mkdirSync(join(root, 'build'), { recursive: true });
      const cwd = fs.mkdtempSync(join(root, 'build/test-vendor-key-'));
      t.after(() => fs.rmSync(cwd, { recursive: true, force: true }));
      const workflow = `.github/workflows/${platform}-4.0.yml`;
      for (const path of ['script', '.cmake', workflow]) {
        fs.cpSync(join(root, path), join(cwd, path), { recursive: true });
      }

      function key() {
        const output = execFileSync(
          process.execPath,
          ['script/ci/vendor-cache-key.js', platform, compiler],
          {
            cwd,
            encoding: 'utf8',
          },
        );
        return output.match(/^key=(.+)$/m)[1];
      }

      const original = key();
      fs.appendFileSync(
        join(cwd, workflow),
        '\n      - run: node script/ci/stamp-artifacts.js ' + platform + '\n',
      );
      assert.equal(key(), original);

      const other = host === 'win32' ? 'unix' : 'windows';
      fs.appendFileSync(join(cwd, 'script/vendor-packages', other, 'projectm.js'), '\n');
      assert.equal(key(), original);

      const otherPlatform = platform === 'linux' ? 'macos' : 'linux';
      fs.appendFileSync(join(cwd, 'script', otherPlatform, 'build-config.js'), '\n');
      assert.equal(key(), original);

      fs.appendFileSync(join(cwd, 'script', platform, 'build-config.js'), '\n');
      const configured = key();
      assert.notEqual(configured, original);

      fs.appendFileSync(join(cwd, 'script/vendor-packages/shared/projectm.js'), '\n');
      const shared = key();
      assert.notEqual(shared, configured);

      const manifest = join(cwd, 'script/vendor-packages/manifest.json');
      const data = JSON.parse(fs.readFileSync(manifest, 'utf8'));
      data.toolchains.egui.rust.version = '0.0.1';
      fs.writeFileSync(manifest, JSON.stringify(data, null, 2));
      assert.equal(key(), shared);

      data.archives.ogg.version = '0.0.1';
      fs.writeFileSync(manifest, JSON.stringify(data, null, 2));
      const updated = key();
      assert.notEqual(updated, shared);

      const recipe = host === 'win32' ? 'windows/lame/CMakeLists.txt' : 'unix/zlib.js';
      fs.appendFileSync(join(cwd, 'script/vendor-packages', recipe), '\n');
      assert.notEqual(key(), updated);
    },
  );
}
