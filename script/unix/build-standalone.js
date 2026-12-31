/* share the toolchain and runtime staging between local builds and distribution. */
const { existsSync, mkdirSync, realpathSync, rmSync } = require('node:fs');
const { join, resolve } = require('node:path');
const run = require('../shared/run');
const { stageRuntime } = require('./runtime');
const { buildArchiveConfiguration } = require('../shared/build-config');

const source = realpathSync(require('../shared/root'));
const root = join(source, '..');

function buildApp(config, vendor, { clean, tests, type, targets }) {
  const { env, buildDirectory } = config;

  if (clean) {
    console.log('Cleaning the application build');
    rmSync(buildDirectory, { recursive: true, force: true });
  } else {
    console.log('Reusing the application build');
  }

  mkdirSync(buildDirectory, { recursive: true });
  const execute = (command, args, options) => run(command, args, { env, ...options });
  const args = [
    ...config.cmake,
    '-DCMAKE_BUILD_TYPE=' + type,
    '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
    '-DBUILD_STANDALONE=true',
    '-DBUILD_TESTING=' + (tests ? 'ON' : 'OFF'),
    '-DENABLE_PCH=true',
    ...config.packageCmake,
    ...(config.appCmake ?? []),
    '-DMUSIKCUBE_VENDOR_ROOT=' + vendor,
    '-DMUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY=' + config.runtime,
  ];

  execute('cmake', [...args, '-S', source, '-B', buildDirectory]);
  const build = ['--build', buildDirectory, '--config', type, '--parallel', config.jobs.slice(2)];

  if (targets.length) {
    build.push('--target', ...targets);
  }

  execute('cmake', build);

  config.files = stageRuntime({ ...config, vendor, type, targets }, execute);

  if (tests) {
    execute('cmake', [...build, '--target', 'musikcube_tests']);
    execute('ctest', [
      '--test-dir',
      buildDirectory,
      '-C',
      type,
      '--no-tests=error',
      process.env.GITHUB_ACTIONS === 'true' ? '--verbose' : '--output-on-failure',
    ]);
  }
}

module.exports = async function buildStandalone({
  compiler,
  clean,
  tests,
  sysroot,
  distribution = false,
  type = 'Release',
  targets = [],
}) {
  const config = buildArchiveConfiguration(root, compiler);
  const directory = join(source, 'build', 'standalone', config.variant);

  if (distribution) {
    config.buildDirectory = config.crossCompile ? directory : join(source, 'build', 'distribution');
    config.runtime = join(config.buildDirectory, 'bin', 'release');
  } else {
    config.buildDirectory = join(directory, type.toLowerCase());
    config.runtime = join(source, 'bin', 'standalone', type.toLowerCase());
    config.packageCmake = [];
  }

  if (tests && config.crossCompile) {
    throw new Error('--tests requires a build executable on the host architecture.');
  }

  if (sysroot && !config.resolveSysroot) {
    throw new Error('--sysroot is supported for native Linux builds.');
  }

  const vendor = join(root, 'vendor-' + config.variant);
  if (!existsSync(join(vendor, 'bin/lib'))) {
    throw new Error(
      `Vendor libraries missing from ${vendor}. Run build-vendor-libraries.js first.`,
    );
  }

  await config.prepareArchive?.(config, { root, vendor, sysroot: sysroot && resolve(sysroot) });
  mkdirSync(config.env.TMPDIR, { recursive: true });

  buildApp(config, vendor, { clean, tests, type, targets });

  return config;
};
