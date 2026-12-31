const { mkdirSync } = require('node:fs');
const { availableParallelism, machine } = require('node:os');
const { dirname, join } = require('node:path');
const source = require('../shared/root');

function buildConfiguration(compiler, root) {
  const arch = machine();
  const jobs = '-j' + availableParallelism();
  const env = { ...process.env, TMPDIR: join(root, '.vendor-cache', 'tmp') };
  return { compiler, arch, env, jobs, marker: '', variant: arch, audit: [], cmake: [] };
}

function configureVendors(config, out, pkgConfig) {
  const { env } = config;
  /* keep assertions off and avoid enabling Zig's UBSan at -O0. */
  env.CFLAGS = '-fPIC -O2 -DNDEBUG';
  env.CXXFLAGS = env.CFLAGS + ' -std=c++17';
  env.PKG_CONFIG = pkgConfig;
  Object.assign(config, {
    prerequisites: [
      require('../vendor-packages/unix/ncurses'),
      require('../vendor-packages/unix/libev'),
    ],
    staticSysroot: join(out, '..', 'sysroot'),
    auditDirectories: [],
    configure: [],
    curl: [],
    ffmpeg: [],
    versionedLibraries: [],
    makefileEnv: env,
  });
}

async function sdkConfiguration(build, buildArchiveConfiguration, prepareSdk) {
  const { stageRuntime } = require('./runtime');
  const root = dirname(source);
  const config = buildArchiveConfiguration(root);
  const runtime = join(build, 'bin');
  const { env, cmake } = config;
  const profile = { env, cmake, runtime, targets: ['musikcube', 'musikcubed'], jobs: '8' };
  cmake.push('-DCMAKE_BUILD_TYPE=Release', '-DBUILD_STANDALONE=true');

  const vendor = join(root, 'vendor-' + config.variant);
  await prepareSdk?.(config, { root, vendor });
  cmake.push('-DMUSIKCUBE_VENDOR_ROOT=' + vendor);
  profile.finish = run => stageRuntime({ ...config, buildDirectory: build, runtime, vendor }, run);

  mkdirSync(env.TMPDIR, { recursive: true });
  return profile;
}

module.exports = { buildConfiguration, configureVendors, sdkConfiguration };
