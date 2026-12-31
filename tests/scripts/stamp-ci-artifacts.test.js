const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const { join, matchesGlob, resolve } = require('node:path');
const test = require('node:test');

const root = resolve(__dirname, '../..');
const version = require('../../script/shared/archive-version')();
const commit = execFileSync('git', ['rev-parse', '--short=7', 'HEAD'], {
  cwd: root,
  encoding: 'utf8',
}).trim();

function checkDownloads(t, platform, directory, names) {
  fs.mkdirSync(join(root, 'build'), { recursive: true });
  const cwd = fs.mkdtempSync(join(root, 'build/test-ci-artifacts-'));
  t.after(() => fs.rmSync(cwd, { recursive: true, force: true }));
  for (const file of [
    'script/ci/stamp-artifacts.js',
    'script/shared/archive-version.js',
    'script/shared/root.js',
    'src/musikcore/common/version.h',
  ]) {
    fs.cpSync(join(root, file), join(cwd, file));
  }
  const output = join(cwd, directory);
  fs.mkdirSync(output, { recursive: true });
  for (const [input, , extension = '.zip'] of names) {
    fs.writeFileSync(join(output, input + extension), input);
  }
  for (let pass = 0; pass < 2; ++pass) {
    execFileSync(process.execPath, ['script/ci/stamp-artifacts.js', platform], { cwd });
  }

  const files = fs.readdirSync(output);
  const expected = names.map(([, stem, extension = '.zip']) => stem + '-' + commit + extension);
  assert.deepEqual(files.sort(), expected.sort());
  const workflow = fs.readFileSync(join(root, '.github/workflows', platform + '-4.0.yml'), 'utf8');
  const arm = files.some(file => file.includes('_linux_rpi_'));
  const paths = workflow
    .split(/^ +- name: /m)
    .filter(
      step => step.includes('uses: actions/upload-artifact@') && step.includes('archive: false'),
    )
    .filter(step => !arm || !step.includes("if: matrix.target == 'x64'"))
    .map(step => step.match(/^ +path: (\S+)/m)[1]);
  for (const pattern of paths) {
    assert.equal(
      files.filter(file => matchesGlob(join(directory, file), pattern)).length,
      1,
      pattern,
    );
  }
  for (const [input, stem, extension = '.zip'] of names) {
    const file = stem + '-' + commit + extension;
    assert.equal(
      paths.filter(pattern => matchesGlob(join(directory, file), pattern)).length,
      1,
      file,
    );
    assert.equal(fs.readFileSync(join(output, file), 'utf8'), input);
  }
}

for (const arch of ['x86_64', 'rpi_armv6', 'rpi_armv8']) {
  test(`Linux ${arch} uploads separate archives with egui only on x64`, t => {
    const terminal = `musikcube_${version}_linux_${arch}`;
    const names = ['.tar.bz2', '.deb', '.rpm'].map(extension => [terminal, terminal, extension]);
    if (arch === 'x86_64') {
      names.push([
        'musikcube-egui-0.1.0-linux-x64',
        `musikcube_${version}_linux_egui_x86_64`,
        '.tar.gz',
      ]);
    }
    checkDownloads(t, 'linux', join('dist', version), names);
  });
}

test('macOS uploads the terminal ZIP and combined AppKit DMG', t => {
  const terminal = `musikcube_${version}_macos_arm64`;
  checkDownloads(t, 'macos', join('dist', version), [
    [terminal, terminal],
    [`musikcube-appkit_${version}_macos_arm64`, `musikcube_${version}_macos_appkit_arm64`, '.dmg'],
  ]);
});

test('Windows uploads one download per variant including the combined WinAPI package', t => {
  const apps = ['egui', 'winapi'];
  checkDownloads(t, 'windows', 'build/windows-archives', [
    ['musikcube-tui-windows-x64', `musikcube_${version}_windows_x64`],
    ...apps.map(app => [`musikcube-${app}-windows-x64`, `musikcube_${version}_windows_${app}_x64`]),
  ]);
});
