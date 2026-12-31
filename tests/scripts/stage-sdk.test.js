/* exercise the public staging command with a small two-component CMake
project. the CLI should work from outside the checkout and preserve user files. */
const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const fs = require('node:fs');
const { join, resolve } = require('node:path');
const { test } = require('node:test');

test('SDK staging publishes both components only after successful installation', t => {
  const repo = resolve(__dirname, '../..');
  fs.mkdirSync(join(repo, 'build'), { recursive: true });
  const root = fs.mkdtempSync(join(repo, 'build', 'sdk test '));
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));
  const output = join(root, 'consumer sdk');
  const source = join(root, 'checkout');

  for (const path of ['script', 'src/musikcore/common/version.h']) {
    fs.cpSync(join(repo, path), join(source, path), { recursive: true });
  }
  fs.writeFileSync(
    join(source, 'script/shared/build-config.js'),
    `
    exports.name = 'test';
    exports.sdkConfiguration = build => ({
      runtime: build + '/bin', cmake: [], jobs: '1', targets: ['probe'],
    });
  `,
  );
  fs.writeFileSync(
    join(source, 'CMakeLists.txt'),
    `
    cmake_minimum_required(VERSION 3.21)
    project(Probe NONE)
    add_custom_target(probe)
    install(FILES core DESTINATION bin COMPONENT musikcoreSDK)
    install(FILES plugin DESTINATION bin/plugins COMPONENT musikcorePlugins)
  `,
  );

  function stage() {
    return spawnSync(
      process.execPath,
      [join(source, 'script/build-and-stage-sdk.js'), '--output=consumer sdk'],
      { cwd: root, encoding: 'utf8' },
    );
  }

  fs.mkdirSync(join(output, 'bin'), { recursive: true });
  fs.writeFileSync(join(output, 'build-info.json'), '{}');
  fs.writeFileSync(join(output, 'bin/obsolete'), 'old');
  fs.writeFileSync(join(output, 'notes'), 'keep');
  fs.writeFileSync(join(source, 'core'), 'new');

  assert.notEqual(stage().status, 0);
  assert.deepEqual(fs.readdirSync(join(output, 'bin')), ['obsolete']);

  fs.writeFileSync(join(source, 'plugin'), 'enabled');
  const result = stage();
  assert.equal(result.status, 0, result.stderr);
  assert.deepEqual(fs.readdirSync(join(output, 'bin')).sort(), ['core', 'plugins']);
  assert.equal(fs.readFileSync(join(output, 'bin/plugins/plugin'), 'utf8'), 'enabled');
  assert.equal(fs.readFileSync(join(output, 'notes'), 'utf8'), 'keep');
});
