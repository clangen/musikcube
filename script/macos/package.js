const run = require('../shared/run');
const { join } = require('node:path');
const { cpSync, rmSync } = require('node:fs');
const archiveVersion = require('../shared/archive-version');

module.exports = function packageAppKit(destination, runtime, config, version) {
  const { auditRuntime } = require('../unix/runtime');
  const { env, osArch, buildDirectory } = config;
  const app = join(destination, 'musikcube.app');
  const contents = join(app, 'Contents');
  const plist = join(contents, 'Info.plist');

  /* install the player with bundle-relative library paths and add the terminal distribution. */
  rmSync(app, { recursive: true, force: true });
  run(
    'cmake',
    [
      '--install',
      buildDirectory,
      '--config',
      'Release',
      '--component',
      'appkit',
      '--prefix',
      destination,
      '--strip',
    ],
    { env, capture: true },
  );
  cpSync(runtime, join(contents, 'Resources/musikcore'), {
    recursive: true,
    verbatimSymlinks: true,
  });

  /* archive labels may include a suffix. keep the bundle version numeric. */
  const release = archiveVersion();
  const commit = run('git', ['rev-parse', '--short=7', 'HEAD'], { capture: true }).trim();
  run('plutil', ['-replace', 'MusikcubeCommit', '-string', commit, plist], { env });
  for (const key of ['CFBundleVersion', 'CFBundleShortVersionString']) {
    run('plutil', ['-replace', key, '-string', release, plist], { env });
  }
  for (const binary of ['musikcube', 'musikcube-launcher']) {
    run('codesign', ['--force', '--sign=-', join(contents, 'MacOS', binary)], { env });
  }
  run('codesign', ['--force', '--sign=-', app], { env });
  run('codesign', ['--verify', '--deep', '--strict', app], { env });
  auditRuntime(app, config, run);
  const image = join(destination, `musikcube-appkit_${version}_${osArch}.dmg`);
  run(process.execPath, [join(__dirname, 'create-appkit-dmg.js'), app, image], { env });
};
