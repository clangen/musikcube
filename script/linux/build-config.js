const repo = require('../shared/root');
const { existsSync, readdirSync, realpathSync, statSync } = require('node:fs');
const { join } = require('node:path');
const run = require('../shared/run');
const { glibcVersion, stage } = require('./stage-zig-toolchain');
const xTools = require('./install-crosscompile-toolkits');

const unix = require('../unix/build-config');
const vendors = require('./vendor-config');
const { ask } = require('../shared/cli');

const apps = { tui: 'musikcube', egui: 'musikcube-egui', daemon: 'musikcubed' };
const modes = process.arch === 'x64' ? ['regular', 'standalone'] : [];
const archiveCompiler = 'zig';
const compilerNames = ['default', 'zig', 'rpi-armv6', 'rpi-armv8', 'x86'];
const zigStaticLibraries = ['libncursesw.a', 'libpanelw.a', 'libev.a'];
const raspberryPi = {
  'rpi-armv6': {
    arch: 'armv6',
    target: 'armv6-rpi-linux-gnueabihf',
    manifest: 'raspbian-armhf',
    /* the static libatomic pulls ARMv7 dispatch code into ARMv6 binaries. */
    atomic: 'atomic',
    debRuntime: ['libatomic1'],
    rpmRuntime: ['libatomic'],
  },
  'rpi-armv8': {
    arch: 'armv8',
    target: 'armv8-rpi3-linux-gnueabihf',
    manifest: 'debian-armhf',
    atomic: ':libatomic.a',
    debRuntime: [],
    rpmRuntime: [],
  },
};

function buildConfiguration(compiler, root) {
  if (!compilerNames.includes(compiler)) {
    throw new Error(`Unknown compiler "${compiler}". Choose from ${compilerNames.join(', ')}.`);
  }

  const config = unix.buildConfiguration(compiler, root);
  const { arch } = config;

  /* set the target, vendor directory name, and audit options together. */
  if (compiler === 'zig') {
    if (process.arch !== 'x64') {
      throw new Error('The Zig toolchain currently requires Linux x86-64.');
    }

    config.resolveSysroot = resolveZigSysroot;
    config.stageCompiler = stageZigCompiler;
    config.configureVendors = vendors.configureZig;
    config.prepareArchive = configureZigArchive;
    config.marker = `zig-glibc${glibcVersion}`;
    config.variant = arch + '-' + config.marker;
    config.audit = ['--glibc-max', glibcVersion, '--target', 'x86_64'];
  } else if (raspberryPi[compiler]) {
    config.marker = compiler;
    config.variant = compiler;
    config.stageCompiler = stageRpiCompiler;
    config.configureVendors = vendors.configureRpi;
    config.prepareArchive = configureRpiArchive;
    config.rpi = raspberryPi[compiler];
    config.arch = config.rpi.arch;
    config.audit = ['--glibc-max', xTools.glibcVersion, '--target', config.arch];
  } else if (compiler === 'x86') {
    config.configureVendors = vendors.configureX86;
    config.marker = 'x86';
    config.variant = 'x86';
  }

  return config;
}

async function selectCompiler() {
  return ask('Compiler (' + compilerNames.join(', ') + ') [default]: ', 'default');
}

function buildArchiveConfiguration(root, compiler = 'default') {
  const config = buildConfiguration(compiler === 'default' ? archiveCompiler : compiler, root);
  const arch = config.compiler === 'x86' ? 'x86' : config.arch;
  const platform = config.rpi ? 'linux_rpi' : 'linux';

  Object.assign(config, {
    osArch: platform + '_' + arch,
    extension: '.so',
    strip: 'strip',
    stripArguments: [],
    separateBuild: Boolean(config.rpi),
    crossCompile: Boolean(config.rpi) || compiler === 'x86',
    packageCmake: [],
  });

  if (config.compiler === 'x86') {
    config.env.MUSIKCUBE_RUNTIME_LIB_DIRS =
      config.env.MUSIKCUBE_RUNTIME_LIB_DIRS ||
      '/usr/lib/i386-linux-gnu:/lib/i386-linux-gnu:/usr/lib32:/lib32';
  }

  const debArch = config.rpi ? 'armhf' : arch === 'x86_64' ? 'amd64' : arch;
  config.packageCmake.push(
    '-DGENERATE_LINUX_PACKAGES=ON',
    '-DPACKAGE_ARCHITECTURE=' + debArch,
    '-DFRIENDLY_ARCHITECTURE_NAME=' + config.osArch,
    '-DCMAKE_INSTALL_PREFIX=/usr',
  );
  if (config.rpi) {
    const debRuntime = [`libc6 (>= ${xTools.glibcVersion})`, 'libgcc-s1', ...config.rpi.debRuntime];
    const rpmRuntime = [`glibc >= ${xTools.glibcVersion}`, 'libgcc', ...config.rpi.rpmRuntime];
    config.packageCmake.push(
      '-DCPACK_RPM_PACKAGE_ARCHITECTURE=' + arch + 'hl',
      '-DCPACK_DEBIAN_PACKAGE_DEPENDS=' + debRuntime.join(', '),
      '-DCPACK_RPM_PACKAGE_REQUIRES=' + rpmRuntime.join(', '),
    );
  }
  return config;
}

async function stageRpiCompiler(config, root) {
  config.toolchain = await xTools.stage(root, config.rpi.target);
  const { prefix } = config.toolchain;
  Object.assign(config.env, {
    CC: prefix + 'gcc',
    CXX: prefix + 'g++',
    AR: prefix + 'ar',
    RANLIB: prefix + 'ranlib',
    NM: prefix + 'nm',
    STRIP: prefix + 'strip',
    PKG_CONFIG_PATH: '',
    PKG_CONFIG_LIBDIR: '',
    PKG_CONFIG_SYSROOT_DIR: '',
  });
  delete config.env.LD;
}

async function configureRpiArchive(config, { root, vendor }) {
  const dependencies = join(vendor, 'sysroot');
  if (!existsSync(join(vendor, `.config-${config.arch}-${config.marker}`))) {
    throw new Error(
      `Expected a ${config.compiler} build marker in ${vendor}. Rebuild the vendors first.`,
    );
  }
  run(
    process.execPath,
    [
      join(__dirname, '../unix/scan-standalone.js'),
      '--vendor',
      join(vendor, 'bin/lib'),
      ...config.audit,
    ],
    { env: config.env },
  );
  await stageRpiCompiler(config, root);
  config.strip = config.env.STRIP;
  config.cmake.push(
    '--toolchain',
    join(repo, '.cmake', 'RaspberryPiToolchain.cmake'),
    '-DMUSIKCUBE_XTOOLS_FILE=' + config.toolchain.cmake,
    '-DMUSIKCUBE_DEPENDENCY_ROOT=' + dependencies,
    '-DMUSIKCUBE_ATOMIC_LIBRARY=-l' + config.rpi.atomic,
  );
  Object.assign(config.env, {
    MUSIKCUBE_RUNTIME_LIB_DIRS: join(dependencies, 'usr/lib'),
    MUSIKCUBE_REQUIRED_RUNTIME_LIBS: 'libz.so.1',
    MUSIKCUBE_OPTIONAL_RUNTIME_LIBS: '',
  });
}

async function stageZigCompiler(config, root) {
  console.log('Staging Zig toolchain');
  config.toolchain = await stage(root);
  /* give configure and make the same wrappers CMake uses. */
  const { wrappers } = config.toolchain;
  Object.assign(config.env, {
    CC: join(wrappers, 'cc'),
    CXX: join(wrappers, 'c++'),
    AR: join(wrappers, 'ar'),
    RANLIB: join(wrappers, 'ranlib'),
  });
  delete config.env.LD;
}

function resolveZigSysroot(path) {
  const include = join(path, 'usr/include');
  if (!existsSync(include) || !statSync(include).isDirectory()) {
    throw new Error(
      `Missing Zig sysroot at ${path}. Prepare glibc ${glibcVersion}-compatible dependencies or pass --sysroot.`,
    );
  }
  const sysroot = realpathSync(path);
  if (sysroot === '/') {
    throw new Error('Use a dependency sysroot instead of the host filesystem root.');
  }
  return sysroot;
}

async function configureZigArchive(config, { root, vendor, sysroot }) {
  sysroot = resolveZigSysroot(sysroot ?? join(vendor, 'sysroot'));

  if (!existsSync(join(vendor, `.config-${config.arch}-${config.marker}`))) {
    throw new Error(
      `Expected a Zig build marker in ${vendor}. Rebuild the vendors with --compiler zig.`,
    );
  }

  const { env } = config;
  console.log('Checking Zig vendor libraries in ' + vendor);
  run(
    process.execPath,
    [
      join(__dirname, '../unix/scan-standalone.js'),
      '--vendor',
      join(vendor, 'bin/lib'),
      ...config.audit,
    ],
    { env },
  );

  await stageZigCompiler(config, root);
  const zigClang = run(env.CC, ['--version'], { env, capture: true }).match(
    /clang version [0-9.]+/,
  )?.[0];
  if (!zigClang) {
    throw new Error('Could not identify the staged Zig compiler.');
  }

  /* the marker records the selected build. ELF metadata catches mixed compiler outputs. */
  function checkCompiler(directory) {
    for (const entry of readdirSync(directory, { withFileTypes: true })) {
      const path = join(directory, entry.name);
      if (entry.isDirectory()) {
        checkCompiler(path);
      } else if (entry.isFile() && /\.so(?:\.[0-9]+)*$/.test(entry.name)) {
        const info = run('readelf', ['-p', '.comment', path], {
          env: { ...env, LC_ALL: 'C' },
          capture: true,
        });
        if (!info.includes(zigClang) || !info.includes('Linker: LLD')) {
          throw new Error(
            `Unexpected compiler metadata in ${path}. Rebuild the vendors with --compiler zig.`,
          );
        }
      }
    }
  }
  checkCompiler(join(vendor, 'bin/lib'));

  for (const library of zigStaticLibraries) {
    const path = join(vendor, 'sysroot/usr/lib', library);
    if (!existsSync(path)) {
      throw new Error(`Missing ${path}. Rebuild the vendors with --compiler zig.`);
    }
    const info = run('readelf', ['-p', '.comment', path], {
      env: { ...env, LC_ALL: 'C' },
      capture: true,
    });
    const members = info.split(/^File: /m).slice(1);
    if (!members.length || members.some(member => !member.includes(zigClang))) {
      throw new Error(
        `Unexpected compiler metadata in ${path}. Rebuild the vendors with --compiler zig.`,
      );
    }
  }

  Object.assign(env, {
    MUSIKCUBE_RUNTIME_LIB_DIRS: [
      'usr/lib/x86_64-linux-gnu',
      'lib/x86_64-linux-gnu',
      'usr/lib',
      'lib',
    ]
      .map(directory => join(sysroot, directory))
      .join(':'),
    MUSIKCUBE_REQUIRED_RUNTIME_LIBS: 'libz.so.1',
    MUSIKCUBE_OPTIONAL_RUNTIME_LIBS: '',
  });
  config.cmake.push(
    '--toolchain',
    join(repo, '.cmake', 'ZigLinuxToolchain.cmake'),
    '-DMUSIKCUBE_DEPENDENCY_ROOT=' + sysroot,
    '-DMUSIKCUBE_ZIG_WRAPPERS=' + config.toolchain.wrappers,
  );
}

async function prepareSdk(config, { root, vendor }) {
  /* avoid linking the SDK against a different vendor tree from the app. */
  const link = join(repo, 'vendor');
  if (!existsSync(vendor) || !existsSync(link) || realpathSync(link) !== realpathSync(vendor)) {
    throw new Error(
      `The musikcube vendor link must point to ${vendor}. Build the Zig vendors first.`,
    );
  }
  await configureZigArchive(config, { root, vendor });
}

function sdkConfiguration(build) {
  return unix.sdkConfiguration(build, buildArchiveConfiguration, prepareSdk);
}

module.exports = {
  name: 'linux',
  apps,
  modes,
  compilerNames,
  selectCompiler,
  glibcVersion,
  buildConfiguration,
  buildArchiveConfiguration,
  sdkConfiguration,
  vendorConfiguration: vendors.vendorConfiguration,
  archiveCompiler,
  packageArchive: require('./package'),
  runtimeTools: require('./runtime'),
};
