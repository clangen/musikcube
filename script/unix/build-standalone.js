/* share the toolchain and runtime staging between local builds and distribution. */
const { existsSync, lstatSync, mkdirSync, realpathSync, rmSync, symlinkSync, unlinkSync } = require('node:fs');
const { join, resolve } = require('node:path');
const run = require('../shared/run');
const { linuxRuntime, stageMacLibraries } = require('./runtime');
const { buildArchiveConfiguration, configureRpiArchive, configureZigArchive } = require('./build-config');

const source = realpathSync(require('../shared/root'));
const root = join(source, '..');

function linkVendor(vendor) {
  const link = join(source, 'vendor');
  try {
    if (!lstatSync(link).isSymbolicLink()) {
      throw new Error('Expected vendor to be a symlink. Move the existing path aside before packaging.');
    }
    unlinkSync(link);
  } catch (error) {
    if (error.code !== 'ENOENT') throw error;
  }
  symlinkSync(vendor, link);
}

function buildApp(config, vendor, { clean, tests, type, targets }) {
  const { env, buildDirectory } = config;
  if (clean) {
    console.log('Cleaning the application build');
    if (buildDirectory === source) {
      /* leave the other configurations intact. */
      for (const entry of ['musikcube', 'musikcubed', 'musikcube-egui', 'libmusikcore' + config.extension,
        'lib', 'plugins', 'locales', 'themes', 'share/terminfo']) {
        rmSync(join(config.runtime, entry), { recursive: true, force: true });
      }
    } else {
      rmSync(buildDirectory, { recursive: true, force: true });
    }
  } else {
    console.log('Reusing the application build');
  }

  mkdirSync(buildDirectory, { recursive: true });
  const execute = (command, args, options) => run(command, args, { env, ...options });
  config.prepare(execute);
  const args = [
    ...config.cmake,
    '-DCMAKE_BUILD_TYPE=' + type,
    '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
    '-DBUILD_STANDALONE=true',
    '-DBUILD_TESTING=' + (tests ? 'ON' : 'OFF'),
    '-DENABLE_PCH=true',
    ...config.packageCmake,
  ];
  if (buildDirectory === source) {
    args.push('-DMUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY=' + join(source, 'bin'));
  } else {
    args.push('-DMUSIKCUBE_VENDOR_ROOT=' + vendor, '-DMUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY=' + config.runtime);
  }
  execute('cmake', [...args, '-S', source, '-B', buildDirectory]);
  const build = ['--build', buildDirectory, '--config', type, '--parallel', config.jobs.slice(2)];
  if (targets.length) {
    build.push('--target', ...targets);
  }
  execute('cmake', clean ? [...build, '--clean-first'] : build);

  config.finish?.(execute);
  if (tests) {
    execute('cmake', [...build, '--target', 'musikcube_tests']);
    execute('ctest', ['--test-dir', buildDirectory, '-C', 'Release', '--no-tests=error',
      process.env.GITHUB_ACTIONS === 'true' ? '--verbose' : '--output-on-failure']);
  }
}

module.exports = async function buildStandalone({
  compiler, clean, tests, sysroot, distribution = false, type = 'Release', targets = [],
}) {
  const config = buildArchiveConfiguration(root, compiler);
  const directory = join(source, 'build', 'standalone', config.variant);
  if (distribution) {
    config.buildDirectory = config.rpi ? directory : source;
    config.runtime = join(config.buildDirectory, 'bin', 'release');
  } else {
    config.buildDirectory = join(directory, type.toLowerCase());
    config.runtime = join(source, 'bin', 'standalone', type.toLowerCase());
    config.packageCmake = [];
  }

  if (tests && (config.rpi || config.compiler === 'x86')) {
    throw new Error('--tests requires a build executable on the host architecture.');
  }
  if (sysroot && config.compiler !== 'zig') {
    throw new Error('--sysroot is supported for native Linux builds.');
  }

  const vendor = join(root, 'vendor-' + config.variant);
  if (!existsSync(join(vendor, 'bin/lib'))) {
    throw new Error(`Vendor libraries missing from ${vendor}. Run build-vendor-libraries.js first.`);
  }

  /* verify the vendor build before changing the checkout's vendor link. */
  if (config.rpi) {
    await configureRpiArchive(config, { root, vendor });
  } else if (config.compiler === 'zig') {
    await configureZigArchive(config, { root, vendor, sysroot: sysroot && resolve(sysroot) });
  }
  mkdirSync(config.env.TMPDIR, { recursive: true });

  if (config.generatePackages) {
    Object.assign(config, linuxRuntime(config.runtime, vendor));
  } else {
    config.packageCmake.push('-DMUSIKCUBE_BUILD_NATIVE_APP=ON');
    config.prepare = () => stageMacLibraries(config.runtime, vendor);
  }
  if (config.buildDirectory === source) {
    linkVendor(vendor);
  }
  buildApp(config, vendor, { clean, tests, type, targets });
  return config;
};
