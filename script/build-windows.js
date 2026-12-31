const { existsSync } = require('node:fs');
const { join } = require('node:path');
const root = require('./shared/root');
const run = require('./shared/run');
const { buildConfiguration } = require('./windows/build-config');

function build({ app, configuration }) {
  const { directory, preset, targets } = buildConfiguration(configuration, app);
  const hasSolution = ['musikcube.slnx', 'musikcube.sln'].some(
    name => existsSync(join(directory, name)) && existsSync(join(root, name)),
  );
  if (!hasSolution || !existsSync(join(directory, 'CMakeCache.txt'))) {
    run(process.execPath, ['script/windows/generate-solution.js']);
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
