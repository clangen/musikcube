/* the desktop SDK uses the release toolchain and runtime of the host app. */
const { existsSync, mkdirSync, realpathSync } = require('node:fs');
const { dirname, join } = require('node:path');
const source = require('./root');

module.exports = async function sdkBuildConfiguration(build) {
  if (process.platform === 'win32') {
    return {
      runtime: join(build, 'runtime'),
      cmake: ['--preset', 'windows-x64-msvc'],
      targets: ['musikcore', 'musikcube_runtime'],
      jobs: '6',
    };
  }

  const { buildArchiveConfiguration, configureZigArchive } = require('../unix/build-config');
  const { linuxRuntime, runtimeFiles, stageMacRuntime } = require('../unix/runtime');
  const root = dirname(source);
  const config = buildArchiveConfiguration(root);
  const runtime = join(build, 'bin');
  const { env, cmake } = config;
  const profile = { env, cmake, runtime, targets: ['musikcube', 'musikcubed'], jobs: '8' };
  cmake.push('-DCMAKE_BUILD_TYPE=Release', '-DBUILD_STANDALONE=true');

  if (config.codesign) {
    profile.log = join(build, 'sdk-stage.log');
    profile.finish = run => {
      const files = runtimeFiles(build, config.extension);
      for (const file of stageMacRuntime(build, runtime, files, run)) {
        run('codesign', ['--force', '--sign=-', file]);
      }
      run(process.execPath, [join(__dirname, '../unix/scan-standalone.js'), runtime]);
    };
  } else {
    if (process.arch !== 'x64') {
      throw new Error('The Linux SDK build requires x86-64.');
    }

    /* avoid linking the SDK against a different vendor tree from the app. */
    const vendor = join(root, 'vendor-' + config.variant);
    const link = join(source, 'vendor');
    if (!existsSync(vendor) || !existsSync(link) || realpathSync(link) !== realpathSync(vendor)) {
      throw new Error(`The musikcube vendor link must point to ${vendor}. Build the Zig vendors first.`);
    }
    await configureZigArchive(config, { root, vendor });
    cmake.push('-DMUSIKCUBE_VENDOR_ROOT=' + vendor);
    Object.assign(profile, linuxRuntime(runtime, vendor));
  }

  mkdirSync(env.TMPDIR, { recursive: true });
  return profile;
};
