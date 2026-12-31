const { availableParallelism } = require('node:os');
const { join } = require('node:path');
const root = require('../shared/root');
const run = require('../shared/run');

const { apps } = require('../shared/build-config');

function build({ app, configuration, mode }) {
  const type = configuration === 'debug' ? 'Debug' : 'Release';
  const targets = app === 'all' ? [] : [apps[app]];
  if (mode === 'standalone') {
    return require('./build-standalone')({ type, targets });
  }

  const directory = join(root, 'build', configuration === 'debug' ? 'debug' : 'native');
  const options = ['-DCMAKE_BUILD_TYPE=' + type, '-DBUILD_STANDALONE=false', '-DBUILD_TESTING=OFF'];
  if (apps.appkit && (app === 'all' || app === 'appkit')) {
    options.push('-DMUSIKCUBE_BUILD_NATIVE_APP=ON');
  }
  if (apps.egui && (app === 'all' || app === 'egui')) {
    options.push('-DMUSIKCUBE_BUILD_EGUI=ON');
  }
  run('cmake', ['-S', root, '-B', directory, ...options]);
  const jobs = process.env.CMAKE_BUILD_PARALLEL_LEVEL || String(availableParallelism());
  const args = ['--build', directory, '--config', type, '--parallel', jobs];
  if (targets.length) {
    args.push('--target', ...targets);
  }
  run('cmake', args);
}

module.exports = { build };
