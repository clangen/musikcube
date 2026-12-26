const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const { join, matchesGlob, resolve } = require('node:path');
const test = require('node:test');

const root = resolve(__dirname, '../..');
const version = require('../../script/archive-version')();
const commit = execFileSync('git', ['rev-parse', '--short=7', 'HEAD'], { cwd: root, encoding: 'utf8' }).trim();

function checkDownloads(t, platform, directory, names) {
  fs.mkdirSync(join(root, 'build'), { recursive: true });
  const cwd = fs.mkdtempSync(join(root, 'build/test-ci-artifacts-'));
  t.after(() => fs.rmSync(cwd, { recursive: true, force: true }));
  for (const file of ['script/stamp-ci-artifacts.js', 'script/archive-version.js', 'src/musikcore/common/version.h']) {
    fs.cpSync(join(root, file), join(cwd, file));
  }
  const output = join(cwd, directory);
  fs.mkdirSync(output, { recursive: true });
  for (const [input] of names) {
    fs.writeFileSync(join(output, input + '.zip'), input);
  }
  for (let pass = 0; pass < 2; ++pass) {
    execFileSync(process.execPath, ['script/stamp-ci-artifacts.js', platform], { cwd });
  }

  const files = fs.readdirSync(output);
  const expected = names.map(([, stem]) => stem + '-' + commit + '.zip');
  assert.deepEqual(files.sort(), expected.sort());
  const workflow = fs.readFileSync(join(root, '.github/workflows', platform + '-4.0.yml'), 'utf8');
  const paths = [...workflow.matchAll(/^ +path: (\S+\.zip)$/gm)].map(match => match[1]);
  for (const pattern of paths) {
    assert.equal(files.filter(file => matchesGlob(join(directory, file), pattern)).length, 1, pattern);
  }
  for (const [input, stem] of names) {
    const file = stem + '-' + commit + '.zip';
    assert.equal(paths.filter(pattern => matchesGlob(join(directory, file), pattern)).length, 1, file);
    assert.equal(fs.readFileSync(join(output, file), 'utf8'), input);
  }
}

test('macOS uploads the terminal, AppKit and launcher separately', t => {
  const terminal = `musikcube_${version}_macos_arm64`;
  checkDownloads(t, 'macos', join('dist', version), [
    [terminal, terminal],
    [`musikcube-launcher_${version}_macos_arm64`, `musikcube_${version}_macos_launcher_arm64`],
    [`musikcube-appkit_${version}_macos_arm64`, `musikcube_${version}_macos_appkit_arm64`],
  ]);
});

test('Windows uploads each client and the combined package separately', t => {
  const apps = ['egui', 'ratatui', 'wtl', 'tui-wtl', 'dotnet'];
  checkDownloads(t, 'windows', 'build/windows-archives', [
    ['musikcube-tui-windows-x64', `musikcube_${version}_windows_x64`],
    ...apps.map(app => [`musikcube-${app}-windows-x64`, `musikcube_${version}_windows_${app}_x64`]),
  ]);
});
