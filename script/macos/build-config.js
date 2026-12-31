const { join } = require('node:path');
const unix = require('../unix/build-config');
const apple = require('../shared/apple-libraries');

const apps = {
  tui: 'musikcube',
  appkit: 'musikcube-appkit',
  egui: 'musikcube-egui',
  daemon: 'musikcubed',
};
const compilerNames = ['default'];

function buildConfiguration(compiler, root) {
  if (compiler !== 'default') {
    throw new Error('macOS builds use --compiler=default.');
  }

  return unix.buildConfiguration(compiler, root);
}

function vendorConfiguration(config, { out, pkgConfig }) {
  unix.configureVendors(config, out, pkgConfig);
  config.openssl = ['darwin64-' + config.arch + '-cc'];
  config.vorbisConfigure = require('../vendor-packages/unix/ffmpeg').patchVorbisConfigure;
  config.versionedLibraries = apple.versionedLibraries;
  config.prepareForRelocation = apple.prepareForRelocation;
  config.patchCocoaSwap = true;
}

function buildArchiveConfiguration(root, compiler = 'default') {
  const config = buildConfiguration(compiler, root);

  return {
    ...config,
    osArch: 'macos_' + config.arch,
    extension: '.dylib',
    strip: 'strip',
    stripArguments: ['-x'],
    codesign: true,
    packageCmake: [],
    /* standalone runtimes must run without Xcode's sanitizer dylibs. */
    appCmake: ['-DMUSIKCUBE_BUILD_NATIVE_APP=ON', '-DMUSIKCUBE_SANITIZERS=none'],
  };
}

async function sdkConfiguration(build) {
  const profile = await unix.sdkConfiguration(build, buildArchiveConfiguration);
  profile.log = join(build, 'sdk-stage.log');

  return profile;
}

module.exports = {
  name: 'macos',
  apps,
  modes: ['regular', 'standalone'],
  compilerNames,
  buildConfiguration,
  vendorConfiguration,
  buildArchiveConfiguration,
  sdkConfiguration,
  archiveCompiler: 'system compiler',
  packageArchive: require('./package'),
  runtimeTools: require('./runtime'),
};
