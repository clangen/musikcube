const { existsSync, readFileSync } = require('node:fs');
const { join } = require('node:path');
const root = require('./shared/root');
const run = require('./shared/run');
const { buildConfiguration } = require('./windows/build-config');

function build({ app, configuration }) {
  const { directory, preset, targets } = buildConfiguration(configuration, app);
  const solution = () =>
    ['musikcube.slnx', 'musikcube.sln'].find(
      name => existsSync(join(directory, name)) && existsSync(join(root, name)),
    );

  if (
    !solution() ||
    !existsSync(join(directory, 'CMakeCache.txt')) ||
    !existsSync(join(directory, 'musikcube-apps.vcxproj'))
  ) {
    run(process.execPath, ['script/windows/generate-solution.js']);
  }

  if (app === 'egui' || app === 'winapi') {
    const file = solution();
    if (file && !readFileSync(join(directory, file), 'utf8').includes(targets[0] + '.vcxproj')) {
      const setup =
        app === 'egui'
          ? 'Check Rust and Cargo and enable MUSIKCUBE_BUILD_EGUI.'
          : 'Enable MUSIKCUBE_BUILD_NATIVE_APP.';

      throw new Error(`${app} is missing from ${file}. ${setup} Regenerate the solution.`);
    }
  }

  run('cmake', ['--build', '--preset', preset, '--parallel', '--target', ...targets]);
}

module.exports = { build };

if (require.main === module) {
  const configuration = process.argv[2] ?? 'release';
  if (process.argv.length > 3 || !['release', 'debug'].includes(configuration)) {
    console.error('Usage: node script/build-windows.js [release|debug]');
    process.exit(1);
  }
  try {
    build({ app: 'all', configuration });
  } catch (error) {
    console.error(error.message);
    process.exitCode = error.status ?? 1;
  }
}
