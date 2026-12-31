/* Build, audit, and package the standalone Unix application. */
const run = require('../shared/run');
const {
  copyFileSync, cpSync, existsSync, lstatSync, mkdirSync, mkdtempSync, readFileSync, readdirSync,
  realpathSync, renameSync, rmSync, writeFileSync,
} = require('fs');
const { join } = require('path');
const archiveVersion = require('../shared/archive-version');
const { runtimeFiles, stageMacRuntime } = require('./runtime');
const { compilerNames } = require('./build-config');
const buildStandalone = require('./build-standalone');
const source = realpathSync(require('../shared/root'));

function stageArchive(config, output) {
  const { extension, strip, stripArguments } = config;
  const bin = config.runtime;
  const files = runtimeFiles(config.buildDirectory, extension);
  if (config.generatePackages) {
    for (const name of readdirSync(join(bin, 'lib'))) {
      if (lstatSync(join(bin, 'lib', name)).isFile()) {
        files.push(join('lib', name));
      }
    }
  }

  rmSync(output, { recursive: true, force: true });
  for (const directory of ['lib', 'plugins', 'locales', 'themes']) {
    mkdirSync(join(output, directory), { recursive: true });
  }
  for (const file of files) {
    copyFileSync(join(bin, file), join(output, file));
  }

  copyFileSync(join(source, 'LICENSE.txt'), join(output, 'LICENSE.txt'));

  /* keep assets separate from the binaries passed to the strip tool. */
  for (const directory of ['locales', 'themes']) {
    for (const name of readdirSync(join(bin, directory))) {
      if (name.endsWith('.json')) {
        copyFileSync(join(bin, directory, name), join(output, directory, name));
      }
    }
  }
  const presets = join(bin, 'plugins/projectM');
  if (files.includes('plugins/libprojectm' + extension) && existsSync(presets)) {
    cpSync(presets, join(output, 'plugins/projectM'), { recursive: true });
  }
  cpSync(join(bin, 'share/terminfo'), join(output, 'share/terminfo'), { recursive: true, verbatimSymlinks: true });

  const binaries = config.codesign
    ? stageMacRuntime(config.buildDirectory, output, files, run)
    : files.map(file => join(output, file));

  console.log('Stripping staged binaries');
  run(strip, [...stripArguments, ...binaries], { env: config.env });
  if (config.codesign) {
    console.log('Signing staged binaries');
    for (const file of binaries) {
      run('codesign', ['--force', '--sign=-', file], { env: config.env });
    }
  }
}

function packageAppKit(destination, runtime, config, version) {
  const { env, osArch, buildDirectory } = config;
  const app = join(destination, 'musikcube.app');
  const contents = join(app, 'Contents');
  const plist = join(contents, 'Info.plist');

  /* install the player with bundle-relative library paths and add the terminal distribution. */
  rmSync(app, { recursive: true, force: true });
  run('cmake', ['--install', buildDirectory, '--config', 'Release', '--component', 'appkit', '--prefix', destination,
    '--strip'], { env, capture: true });
  cpSync(runtime, join(contents, 'Resources/musikcore'), { recursive: true, verbatimSymlinks: true });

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
  scanArchive(app, config);
  const image = join(destination, `musikcube-appkit_${version}_${osArch}.dmg`);
  run(process.execPath, [join(__dirname, '../macos/create-appkit-dmg.js'), app, image], { env });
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
      '-D', 'CPACK_RPM_SPEC_MORE_DEFINE=%global _tmppath ' + staging], { env });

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
  run(process.execPath, [join(__dirname, 'scan-standalone.js'), output, ...audit], { env });
}

exports.usage = '[--tests] [--compiler=<name>] [--sysroot <path>]\n' +
  `Linux compiler profiles: ${compilerNames.join(', ')}. Default uses Zig on Linux and the system compiler on macOS.`;
exports.options = {
  compiler: { type: 'string' },
  sysroot: { type: 'string' },
  tests: { type: 'boolean' },
};

exports.build = async function build(options) {
  const { version, 'skip-archive': skipArchive } = options;
  const config = await buildStandalone({ ...options, distribution: true });
  if (skipArchive) {
    console.log('Build complete; skipping archives.');
    return;
  }

  /* Scan the staged archive before creating release files. */
  const outName = `musikcube_${version}_${config.osArch}`;
  const destination = join(source, 'dist', version);
  const output = join(destination, outName);
  stageArchive(config, output);
  scanArchive(output, config);

  run('tar', ['-cjf', output + '.tar.bz2', '-C', destination, outName], { env: config.env });
  const packageApp = config.generatePackages ? createPackages : packageAppKit;
  packageApp(destination, output, config, version);
  console.log('Standalone archives written to ' + destination);
};
