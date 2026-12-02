/* Run with Node.js on Linux or macOS. */
const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const { closeSync, mkdtempSync, openSync, readdirSync, readFileSync, rmSync } = require('node:fs');
const { tmpdir } = require('node:os');
const { join } = require('node:path');

const script = join(__dirname, '../../script/build-vendor-libraries.js');
const cwd = mkdtempSync(join(tmpdir(), 'musikcube-vendor-'));

const logPath = join(cwd, 'stderr');
const log = openSync(logPath, 'w');

try {
  const result = spawnSync(process.execPath, [script, '--compiler=default'], {
    cwd,
    env: { ...process.env, PATH: cwd },
    stdio: ['ignore', 'ignore', log],
  });

  assert.ifError(result.error);
  assert.equal(result.status, 1);
  const stderr = readFileSync(logPath, 'utf8');
  assert.match(stderr, /pkg-config.*vendored codecs/);
  assert.match(stderr, /cmake.*on PATH/);
  if (['x64', 'ia32'].includes(process.arch)) {
    assert.match(stderr, /nasm on PATH/);
  }
  if (process.platform === 'linux') {
    assert.match(stderr, /patchelf.*on PATH/);
    assert.match(stderr, /Wayland scanner needs a host cc on PATH/);
  }
  assert.deepEqual(readdirSync(cwd), ['stderr']);
} finally {
  closeSync(log);
  rmSync(cwd, { recursive: true, force: true });
}
