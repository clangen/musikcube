const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const { join, resolve } = require('node:path');
const test = require('node:test');

const root = resolve(__dirname, '../..');

for (const [platform, compiler] of [['macos', 'default'], ['linux', 'rpi-armv8']]) {
  const skip = platform === 'macos' ? process.platform !== 'darwin' : process.platform === 'win32';
  test(`${platform} vendor cache ignores packaging edits and tracks recipe changes`, { skip }, t => {
    fs.mkdirSync(join(root, 'build'), { recursive: true });
    const cwd = fs.mkdtempSync(join(root, 'build/test-vendor-key-'));
    t.after(() => fs.rmSync(cwd, { recursive: true, force: true }));
    const workflow = `.github/workflows/${platform}-4.0.yml`;
    for (const path of ['script', '.cmake', workflow]) {
      fs.cpSync(join(root, path), join(cwd, path), { recursive: true });
    }

    function key() {
      const output = execFileSync(process.execPath, ['script/vendor-cache-key.js', platform, compiler], {
        cwd,
        encoding: 'utf8',
      });
      return output.match(/^key=(.+)$/m)[1];
    }

    const original = key();
    fs.appendFileSync(join(cwd, workflow), '\n      - run: node script/stamp-ci-artifacts.js ' + platform + '\n');
    assert.equal(key(), original);

    fs.appendFileSync(join(cwd, 'script/vendor-packages/unix/zlib.js'), '\n/* changed recipe */\n');
    assert.notEqual(key(), original);
  });
}
