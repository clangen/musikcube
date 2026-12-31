/* evaluate the production paths for each target system without a cross compiler. */
const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const { join, resolve } = require('node:path');
const test = require('node:test');

for (const system of ['Darwin', 'Linux', 'Windows']) {
  test(`native ${system} players and plugins share a lowercase configuration directory`, t => {
    const repo = resolve(__dirname, '../..');
    fs.mkdirSync(join(repo, 'build'), { recursive: true });
    const root = fs.mkdtempSync(join(repo, 'build/runtime-output-'));
    t.after(() => fs.rmSync(root, { recursive: true, force: true }));

    fs.copyFileSync(join(repo, '.cmake/RuntimeOutput.cmake'), join(root, 'RuntimeOutput.cmake'));
    fs.writeFileSync(
      join(root, 'CMakeLists.txt'),
      `
      cmake_minimum_required(VERSION 3.21)
      project(layout NONE)
      include(RuntimeOutput.cmake)
      file(GENERATE OUTPUT "\${CMAKE_BINARY_DIR}/paths-$<CONFIG>.txt"
        CONTENT "\${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}\\n\${MUSIKCUBE_PLUGIN_OUTPUT_DIRECTORY}")
    `,
    );

    const configure = (...args) =>
      execFileSync('cmake', [
        '-S',
        root,
        '-B',
        join(root, 'out'),
        '-G',
        'Ninja',
        '-DCMAKE_SYSTEM_NAME=' + system,
        ...args,
      ]);
    function check(config, expected) {
      const paths = fs
        .readFileSync(join(root, 'out', `paths-${config}.txt`), 'utf8')
        .split(/\r?\n/);
      assert.deepEqual(
        paths,
        [expected, join(expected, 'plugins')].map(p => p.replaceAll('\\', '/')),
      );
    }

    configure('-DCMAKE_BUILD_TYPE=');
    check('Release', join(root, 'bin/release'));
    configure('-DCMAKE_BUILD_TYPE=Debug');
    check('Debug', join(root, 'bin/debug'));
    configure('-DMUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY=' + join(root, 'private'));
    check('Debug', join(root, system === 'Windows' ? 'private/debug' : 'private'));
  });
}
