/* verify a locally built image or the signed download before publishing it. */
const assert = require('node:assert/strict');
const {
  accessSync,
  constants,
  mkdirSync,
  mkdtempSync,
  readlinkSync,
  rmSync,
  statSync,
} = require('node:fs');
const { join, resolve } = require('node:path');
const { parseArgs } = require('node:util');
const archiveVersion = require('../../script/shared/archive-version');
const run = require('../../script/shared/run');
const { buildArchiveConfiguration } = require('../../script/macos/build-config');

const root = resolve(__dirname, '../..');

function defaultImage() {
  const version = archiveVersion();
  const { osArch } = buildArchiveConfiguration(resolve(root, '..'));
  return join(root, 'dist', version, `musikcube-appkit_${version}_${osArch}.dmg`);
}

function checkBundle(volume, workspace, release) {
  assert.equal(readlinkSync(join(volume, 'Applications')), '/Applications');
  for (const file of ['.DS_Store', '.background.tiff', '.VolumeIcon.icns']) {
    assert.ok(statSync(join(volume, file)).size > 0, 'Missing Finder resource ' + file);
  }
  const app = join(volume, 'musikcube.app');
  const contents = join(app, 'Contents');
  const runtime = join(contents, 'Resources/musikcore');
  const plist = key =>
    run('plutil', ['-extract', key, 'raw', join(contents, 'Info.plist')], { capture: true }).trim();
  const executable = plist('CFBundleExecutable');
  const revision = plist('MusikcubeCommit');
  assert.match(revision, /^[0-9a-f]{7,40}$/);
  assert.equal(executable, 'musikcube-launcher');
  accessSync(join(contents, 'MacOS', executable), constants.X_OK);
  accessSync(join(contents, 'MacOS/musikcube'), constants.X_OK);
  accessSync(join(runtime, 'musikcube'), constants.X_OK);
  assert.ok(
    statSync(join(runtime, 'share/terminfo')).isDirectory(),
    'Expected the terminfo directory',
  );
  assert.ok(
    statSync(join(contents, 'Resources/themes/dark/theme.json')).isFile(),
    'Expected the dark theme',
  );

  run('codesign', ['--verify', '--deep', '--strict', app]);
  run(process.execPath, [join(root, 'script/unix/scan-standalone.js'), app]);
  run(
    'python3',
    [join(__dirname, 'check-macos-launcher.py'), workspace, app, ...(release ? ['--release'] : [])],
    { timeout: 30000 },
  );
  const version = run(join(runtime, 'musikcubed'), ['--version'], { capture: true });
  assert.equal(
    version.trim(),
    `musikcubed version: ${plist('CFBundleShortVersionString')} #${revision}`,
  );
  assert.ok(statSync(join(runtime, 'LICENSE.txt')).size > 0, 'Missing project license');
}

function verify(image, release) {
  console.log('Verifying ' + image);
  run('hdiutil', ['verify', '-quiet', image]);
  if (release) {
    const developerId =
      '=anchor apple generic and certificate leaf[field.1.2.840.113635.100.6.1.13] exists';
    run('codesign', ['--verify', '--strict', '-R', developerId, image]);
    run('xcrun', ['stapler', 'validate', image]);
  }

  const build = join(root, 'build');
  mkdirSync(build, { recursive: true });
  const workspace = mkdtempSync(join(build, 'verify-dmg-'));
  const volume = join(workspace, 'volume');
  let mounted = false;
  try {
    run('hdiutil', ['attach', '-readonly', '-nobrowse', '-mountpoint', volume, image]);
    mounted = true;
    checkBundle(volume, workspace, release);
  } finally {
    if (mounted) {
      run('hdiutil', ['detach', volume]);
    }
    rmSync(workspace, { recursive: true, force: true });
  }
  console.log('AppKit DMG verified.');
}

const { values, positionals } = parseArgs({
  options: { release: { type: 'boolean' }, help: { type: 'boolean', short: 'h' } },
  allowPositionals: true,
});
if (values.help || positionals.length > 1) {
  console.log('Usage: node tests/scripts/verify-appkit-dmg.js [--release] [path/to/musikcube.dmg]');
  process.exitCode = values.help ? 0 : 1;
} else {
  verify(positionals.length ? resolve(positionals[0]) : defaultImage(), values.release);
}
