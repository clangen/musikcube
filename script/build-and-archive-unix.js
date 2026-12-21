/* Build, audit, and package the standalone Unix application. */
const { spawnSync } = require('child_process');
const {
  copyFileSync, cpSync, existsSync, lstatSync, mkdirSync, mkdtempSync, readFileSync, readdirSync,
  realpathSync, renameSync, rmSync, symlinkSync, unlinkSync, writeFileSync,
} = require('fs');
const { join, resolve } = require('path');
const archiveVersion = require('./archive-version');
const stageMacRuntime = require('./stage-macos-runtime');
const {
  buildArchiveConfiguration, compilerNames, configureRpiArchive, configureZigArchive, takeOption,
} = require('./unix-build-config');

const source = realpathSync(join(__dirname, '..'));
const root = join(source, '..');

function run(program, args, env, capture = false, cwd = source) {
  const result = spawnSync(program, args, {
    cwd,
    env,
    encoding: 'utf8',
    stdio: capture ? ['ignore', 'pipe', 'inherit'] : 'inherit',
  });
  if (result.error) throw result.error;
  if (result.status !== 0) throw new Error(`${program} failed (${result.signal || result.status})`);
  return capture ? result.stdout : undefined;
}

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

function buildApp(config, vendor, clean, tests) {
  const { env, buildDirectory } = config;
  if (clean) {
    console.log('Cleaning the application build');
    if (buildDirectory === source) {
      if (existsSync(join(buildDirectory, 'CMakeCache.txt'))) {
        run('cmake', ['--build', buildDirectory, '--target', 'clean'], env);
      }
      rmSync(join(buildDirectory, 'bin'), { recursive: true, force: true });
    } else {
      rmSync(buildDirectory, { recursive: true, force: true });
      mkdirSync(buildDirectory, { recursive: true });
    }
  } else {
    console.log('Reusing the application build');
  }

  mkdirSync(buildDirectory, { recursive: true });
  run('bash', [join(__dirname, 'stage-vendor-libraries.sh'), vendor], env, false, buildDirectory);
  const args = [
    ...config.cmake,
    '-DCMAKE_BUILD_TYPE=Release',
    '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
    '-DBUILD_STANDALONE=true',
    '-DBUILD_TESTING=' + (tests ? 'ON' : 'OFF'),
    '-DENABLE_PCH=true',
    ...config.packageCmake,
  ];
  if (buildDirectory !== source) {
    args.push('-DMUSIKCUBE_VENDOR_ROOT=' + vendor, '-DMUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY=' + join(buildDirectory, 'bin'));
  }
  run('cmake', [...args, '-S', source, '-B', buildDirectory], env);
  const build = ['--build', buildDirectory, '--parallel', config.jobs.slice(2)];
  run('cmake', build, env);

  run('sh', [join(__dirname, 'patch-rpath.sh'), buildDirectory], env, false, buildDirectory);
  if (tests) {
    run('cmake', [...build, '--target', 'musikcube_tests'], env);
    run('ctest', ['--test-dir', buildDirectory, '-C', 'Release', '--no-tests=error',
      process.env.GITHUB_ACTIONS === 'true' ? '--verbose' : '--output-on-failure'], env);
  }
}

function stageArchive(config, output) {
  const { extension, strip, stripArguments } = config;
  const bin = join(config.buildDirectory, 'bin');
  const files = ['musikcube', 'musikcubed', 'libmusikcore' + extension];
  const lib = config.codesign ? [] : readdirSync(join(bin, 'lib'))
    .filter((file) => lstatSync(join(bin, 'lib', file)).isFile())
    .map((file) => join('lib', file));
  const plugins = readFileSync(join(config.buildDirectory, 'CMakeFiles', 'runtime-plugins-Release.txt'), 'utf8')
    .split(/\r?\n/).filter(Boolean);

  rmSync(output, { recursive: true, force: true });
  for (const directory of ['lib', 'plugins', 'locales', 'themes', 'share/terminfo']) {
    mkdirSync(join(output, directory), { recursive: true });
  }
  for (const directory of ['locales', 'themes']) {
    for (const file of readdirSync(join(bin, directory)).filter((file) => file.endsWith('.json'))) {
      files.push(join(directory, file));
    }
  }
  for (const file of [...files, ...lib, ...plugins]) {
    copyFileSync(join(bin, file), join(output, file));
  }
  const presets = join(bin, 'plugins/projectM');
  if (plugins.includes('plugins/libprojectm' + extension) && existsSync(presets)) {
    cpSync(presets, join(output, 'plugins/projectM'), { recursive: true });
  }
  run('cp', ['-Rp', join(bin, 'share/terminfo') + '/.', join(output, 'share/terminfo')], config.env);

  const binaries = config.codesign
    ? stageMacRuntime(config.buildDirectory, output, (program, args) => run(program, args, config.env, true))
    : [...files.slice(0, 3), ...lib, ...plugins].map((file) => join(output, file));

  console.log('Stripping staged binaries');
  run(strip, [...stripArguments, ...binaries], config.env);
  if (config.codesign) {
    console.log('Signing staged binaries');
    for (const file of binaries) run('codesign', ['--force', '--sign=-', file], config.env);
  }
}

function packageCarbon(destination, runtime, config, version, clean) {
  const { env, osArch } = config;
  console.log('Building Carbon against the staged runtime');
  run('cmake', ['-DNODE=' + process.execPath, '-DRUNTIME=' + runtime, '-DOUTPUT=' + destination,
    '-DCLEAN=' + (clean ? 'ON' : 'OFF'), '-P', join(source, '.cmake/BuildMacCarbon.cmake')], env);
  const app = join(destination, 'musikcube-carbon.app');
  const plist = join(app, 'Contents/Info.plist');
  /* archive labels may include a suffix. keep the bundle version numeric. */
  const release = archiveVersion();
  for (const key of ['CFBundleVersion', 'CFBundleShortVersionString']) {
    run('plutil', ['-replace', key, '-string', release, plist], env);
  }
  run('codesign', ['--force', '--sign=-', app], env);
  run('codesign', ['--verify', '--deep', '--strict', app], env);
  scanArchive(app, config);
  const zip = join(destination, `musikcube-carbon_${version}_${osArch}.zip`);
  run('ditto', ['-c', '-k', '--keepParent', app, zip], env);
}

function createPackages(output, archive, { buildDirectory, env }) {
  const staging = mkdtempSync(join(output, '.cpack-'));
  try {
    /* keep CPack from rebuilding and replacing the patched binaries. */
    const config = readFileSync(join(buildDirectory, 'CPackConfig.cmake'), 'utf8');
    const stagedConfig = join(staging, 'CPackConfig.cmake');
    writeFileSync(stagedConfig, config.replace('Unix Makefiles', 'Ninja'));
    run('cpack', ['--config', stagedConfig, '-B', staging,
      '-D', 'CPACK_PRE_BUILD_SCRIPTS=' + join(source, '.cmake', 'StageStandalonePackage.cmake'),
      '-D', 'MUSIKCUBE_STAGED_ARCHIVE=' + archive,
      '-D', 'CPACK_RPM_SPEC_MORE_DEFINE=%global _tmppath ' + staging], env);

    const packages = readdirSync(staging).filter((file) => /\.(deb|rpm)$/.test(file));
    for (const extension of ['.deb', '.rpm']) {
      if (!packages.some((file) => file.endsWith(extension))) {
        throw new Error(`CPack did not generate a ${extension} package.`);
      }
    }
    for (const file of packages) renameSync(join(staging, file), join(output, file));
  } finally {
    rmSync(staging, { recursive: true, force: true });
  }
}

function scanArchive(output, { audit, env }) {
  console.log('Scanning standalone dependencies');
  run(process.execPath, [join(__dirname, 'scan-standalone.js'), output, ...audit], env);
}

function configureRpi(config) {
  config.prepare = (vendor) => configureRpiArchive(config, { root, vendor, run });
  config.buildDirectory = join(source, 'build', 'standalone', config.variant);
}

const archiveConfigurations = new Map([
  ['zig', (config) => Object.assign(config, {
    acceptsSysroot: true,
    prepare: (vendor, sysroot) => configureZigArchive(config, { root, vendor, sysroot, run }),
  })],
  ['rpi-armv6', configureRpi],
  ['rpi-armv8', configureRpi],
]);

function configuration(compiler) {
  const config = buildArchiveConfiguration(root, compiler);
  Object.assign(config, {
    buildDirectory: source,
    scan: scanArchive,
    package: config.generatePackages ? createPackages : packageCarbon,
  });
  archiveConfigurations.get(config.compiler)?.(config);
  return config;
}

async function main() {
  const args = process.argv.slice(2);
  if (args.includes('--help') || args.includes('-h')) {
    console.log('Usage: node script/build-and-archive.js [--version=<version>] [--clean] [--skip-archive] [--tests] [--compiler=<name>] [--sysroot <path>]\n' +
      'The default archive version comes from version.h.\n' +
      `Linux compiler profiles: ${compilerNames.join(', ')}. Default uses Zig on Linux and the system compiler on macOS.`);
    return;
  }
  const compiler = takeOption(args, '--compiler');
  const sysrootOption = takeOption(args, '--sysroot');
  const versionOverride = takeOption(args, '--version');
  const takeFlag = (name) => {
    const index = args.indexOf(name);
    if (index === -1) return false;
    args.splice(index, 1);
    if (args.includes(name)) throw new Error(name + ' can only be specified once.');
    return true;
  };
  const clean = takeFlag('--clean');
  const skipArchive = takeFlag('--skip-archive');
  const tests = takeFlag('--tests');
  if (args.length) throw new Error('Unknown archive build argument: ' + args[0]);
  const version = archiveVersion(versionOverride);

  const config = configuration(compiler);
  if (tests && (config.compiler === 'rpi-armv6' || config.compiler === 'rpi-armv8' || config.compiler === 'x86')) {
    throw new Error('--tests requires a build executable on the host architecture.');
  }
  const sysroot = sysrootOption ? resolve(sysrootOption) : undefined;
  if (sysroot && !config.acceptsSysroot) throw new Error('--sysroot is supported for native Linux builds.');
  const vendor = join(root, 'vendor-' + config.variant);
  if (!existsSync(join(vendor, 'bin/lib'))) {
    throw new Error(`Vendor libraries missing from ${vendor}. Run build-vendor-libraries.js first.`);
  }

  /* Verify the vendor build before changing the checkout's vendor link. */
  await config.prepare?.(vendor, sysroot);
  mkdirSync(config.env.TMPDIR, { recursive: true });

  if (config.buildDirectory === source) linkVendor(vendor);
  buildApp(config, vendor, clean, tests);
  if (skipArchive) {
    console.log('Build complete; skipping archives.');
    return;
  }

  /* Scan the staged archive before creating release files. */
  const outName = `musikcube_${version}_${config.osArch}`;
  const destination = join(source, 'dist', version);
  const output = join(destination, outName);
  stageArchive(config, output);
  config.scan(output, config);

  run('tar', ['-cjf', output + '.tar.bz2', '-C', destination, outName], config.env);
  config.package(destination, output, config, version, clean);
  console.log('Standalone archives written to ' + destination);
}

main().catch((error) => {
  console.error(error.message);
  process.exitCode = 1;
});
