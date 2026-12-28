// Build and stage the Unix dependencies used by build-and-archive-unix.js.
const {
  mkdirSync,
  mkdtempSync,
  readlinkSync,
  readdirSync,
  rmSync,
  symlinkSync,
  unlinkSync,
  writeFileSync,
} = require('fs');
const { dirname, isAbsolute, join, relative, resolve } = require('path');
const { checkUnixVendor } = require('./doctor');
const { versionedLibraries } = require('./relink-dynamic-libraries');
const {
  ask, buildConfiguration, compilerNames, glibcVersion, resolveZigSysroot,
  stageRpiCompiler, stageZigCompiler, takeOption,
} = require('./unix-build-config');

const ffmpeg = require('./vendor-packages/unix/ffmpeg');
const debianPluginDependencies = require('./vendor-packages/unix/debian-plugin-dependencies');
const zlibRecipe = require('./vendor-packages/unix/zlib');
const staticSysrootRecipes = [
  require('./vendor-packages/unix/ncurses'),
  require('./vendor-packages/unix/libev'),
];
const commonRecipes = [
  /* curl links against the OpenSSL built in this tree. */
  require('./vendor-packages/unix/openssl'),
  require('./vendor-packages/unix/curl'),
  require('./vendor-packages/unix/libopenmpt'),
  require('./vendor-packages/unix/libmicrohttpd'),
  require('./vendor-packages/unix/lame'),
  require('./vendor-packages/unix/taglib'),
  require('./vendor-packages/unix/gme'),
];

const mac = process.platform === 'darwin';
const projectm = require('./vendor-packages/unix/projectm');
commonRecipes.push(projectm);
const buildDirectory = process.cwd();
const { cleanLibraries, download, resolvePackages, extractPackages, installDirectory, run, scratch } =
  require('./vendor-packages/unix/build-tools')(buildDirectory);

function configureStaticDependencies(config, out, sysroot) {
  const { env } = config;

  /* Build zlib against the same glibc baseline as its consumers. */
  const zlib = join(out, '..', '..', 'static-zlib');
  const destination = config.staticSysroot;
  Object.assign(config, {
    stageSysroot: sysroot ? () => stageZigSysroot(sysroot, destination) : () => {},
    stagePluginDependencies: sysroot ? undefined : (work) => {
      debianPluginDependencies.stage({ destination, download, run, work, target: config.rpi?.manifest });
      debianPluginDependencies.stage({ destination, download, run, work,
        target: config.rpi ? 'projectm-armhf' : 'projectm-amd64' });
      /* Wayland's pkg-config metadata requires target libffi, even for shared linking. */
      const ffiTarget = config.rpi?.arch === 'armv6' ? 'projectm-libffi-raspbian-armhf'
        : config.rpi ? 'projectm-libffi-armhf' : 'projectm-libffi-amd64';
      debianPluginDependencies.stage({ destination, download, run, work, target: ffiTarget });
      relocateSysrootLinks(destination);
    },
    sourceSysroot: sysroot ? undefined : destination,
    prerequisites: [zlibRecipe, ...staticSysrootRecipes],
    auditDirectories: sysroot ? [] : [join(destination, 'usr/lib')],
    zlib,
    curl: ['--with-zlib=' + zlib],
    /* FFmpeg selects its compiler and archiver through configure flags. */
    ffmpeg: [
      '--cc=' + env.CC,
      '--cxx=' + env.CXX,
      '--ld=' + env.CC,
      '--ar=' + env.AR,
      '--ranlib=' + env.RANLIB,
    ],
    cmake: [
      '-DCMAKE_AR=' + env.AR,
      '-DCMAKE_RANLIB=' + env.RANLIB,
      '-DZLIB_ROOT=' + zlib,
      '-DZLIB_USE_STATIC_LIBS=ON',
    ],
    makefileEnv: {
      ...env,
      CPPFLAGS: [env.CPPFLAGS, '-I' + join(zlib, 'include')].filter(Boolean).join(' '),
      LDFLAGS: [env.LDFLAGS, '-L' + join(zlib, 'lib')].filter(Boolean).join(' '),
      PKG_CONFIG_PATH: '',
      PKG_CONFIG_LIBDIR: join(zlib, 'lib', 'pkgconfig'),
      PKG_CONFIG_SYSROOT_DIR: '',
    },
  });
}

async function configureZig(config, out, sysroot) {
  await stageZigCompiler(config, buildDirectory);
  configureStaticDependencies(config, out, sysroot);
  config.openmpt = ['CONFIG=clang', 'CC=' + config.env.CC, 'CXX=' + config.env.CXX,
    'LD=' + config.env.CXX, 'AR=' + config.env.AR];
}

async function configureRpi(config, out) {
  await stageRpiCompiler(config, buildDirectory);
  const { env, toolchain } = config;
  /* keep the newer compiler runtime private to each shared library. */
  env.CXXFLAGS += ' -static-libstdc++ -fvisibility-inlines-hidden';
  env.LDFLAGS = [env.LDFLAGS, '-Wl,--exclude-libs,libstdc++.a:libatomic.a'].filter(Boolean).join(' ');
  configureStaticDependencies(config, out);
  config.openssl = ['-l' + config.rpi.atomic, 'linux-generic32'];
  config.configure = ['--build=x86_64-pc-linux-gnu', '--host=arm-linux-gnueabihf'];
  config.ffmpeg.push('--arch=arm', '--target-os=linux', '--enable-cross-compile',
    '--strip=' + config.env.STRIP);
  /* opus uses rounding intrinsics missing from GCC's 32-bit ARM headers. */
  config.opus = ['--disable-intrinsics'];
  if (config.arch === 'armv6') {
    /* FFmpeg enables runtime-dispatched ARMv6T2 assembly on Linux. The Pi's ARM1176 supports ARMv6 and VFPv2. */
    config.ffmpeg.push('--disable-armv6t2', '--disable-neon', '--disable-vfpv3');
    config.opus.push('--disable-asm');
  }
  config.cmake.push('--toolchain', toolchain.cmake);
  config.openmpt = ['CONFIG=gcc', 'CC=' + env.CC, 'CXX=' + env.CXX, 'LD=' + env.CXX, 'AR=' + env.AR,
    'LDFLAGS=' + [config.makefileEnv.LDFLAGS, '-static-libstdc++'].filter(Boolean).join(' ')];
}

function configureX86(config) {
  config.openssl = ['linux-x86'];
  config.env.CFLAGS += ' -I/usr/include/i386-linux-gnu/';
  config.env.CXXFLAGS += ' -I/usr/include/i386-linux-gnu/';
}

const vendorConfigurations = new Map([
  ['zig', configureZig],
  ['rpi-armv6', configureRpi],
  ['rpi-armv8', configureRpi],
  ['x86', configureX86],
]);

async function configuration(out, compiler, sysroot, pkgConfig) {
  /* configure and make builds need NDEBUG separately from optimization.
  optimization also keeps Zig from enabling UBSan at -O0. */
  const config = buildConfiguration(compiler, buildDirectory, {
    CFLAGS: '-fPIC -O2 -DNDEBUG',
    CXXFLAGS: '-fPIC -O2 -DNDEBUG -std=c++17',
  });
  const { arch, env } = config;
  env.PKG_CONFIG = pkgConfig;
  Object.assign(config, {
    prerequisites: staticSysrootRecipes,
    staticSysroot: join(out, '..', 'sysroot'),
    auditDirectories: [],
    stageSysroot: () => {},
    configure: [],
    curl: [],
    ffmpeg: [],
    vorbisConfigure: mac ? ffmpeg.patchVorbisConfigure : undefined,
    versionedLibraries: mac ? versionedLibraries : [],
    openmpt: [],
    openssl: [mac ? `darwin64-${arch}-cc` : `linux-${arch}`],
    makefileEnv: env,
  });

  await vendorConfigurations.get(compiler)?.(config, out, sysroot);
  /* apply this after cross-compilers have selected their CMake toolchain. */
  config.cmake.push('-DCMAKE_BUILD_TYPE=Release');
  return config;
}

function printConfiguration(config) {
  const { env, makefileEnv, prerequisites, ...options } = config;
  /* Report build settings without dumping unrelated inherited variables. */
  const tools = ['CC', 'CXX', 'CPP', 'LD', 'AR', 'RANLIB', 'NM', 'STRIP', 'PKG_CONFIG'];
  const flags = ['CFLAGS', 'CXXFLAGS', 'CPPFLAGS', 'LDFLAGS', 'LIBS', 'ARFLAGS'];
  const variables = [
    'CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'LIBRARY_PATH', 'LD_LIBRARY_PATH',
    'PKG_CONFIG_PATH', 'PKG_CONFIG_LIBDIR', 'PKG_CONFIG_SYSROOT_DIR',
    'CMAKE_TOOLCHAIN_FILE', 'CMAKE_PREFIX_PATH', 'PATH', 'TMPDIR',
  ];
  const environment = Object.fromEntries([
    ...tools.map((name) => [name, env[name] ?? '(build system default)']),
    ...flags.map((name) => [name, env[name] ?? '']),
    ...variables.filter((name) => env[name] !== undefined).map((name) => [name, env[name]]),
  ]);
  const makefileEnvironmentOverrides = Object.fromEntries(
    Object.entries(makefileEnv).filter(([name, value]) => value !== env[name])
  );

  console.log('Build configuration');
  console.log(JSON.stringify({
    environment,
    makefileEnvironmentOverrides,
    ...options,
    prerequisitePackages: prerequisites.flatMap((recipe) => Object.keys(recipe.packages)),
  }, null, 2));
}

function stageZigSysroot(source, destination) {
  console.log('Staging Zig sysroot from ' + source);
  mkdirSync(destination);
  run('cp', ['-Rp', source + '/.', destination]);
  relocateSysrootLinks(destination);
}

function relocateSysrootLinks(destination) {
  /* Keep absolute package symlinks inside the staged sysroot. */
  function relocateLinks(directory) {
    for (const entry of readdirSync(directory, { withFileTypes: true })) {
      const path = join(directory, entry.name);
      if (entry.isDirectory()) {
        relocateLinks(path);
      } else if (entry.isSymbolicLink()) {
        const target = readlinkSync(path);
        if (isAbsolute(target)) {
          unlinkSync(path);
          symlinkSync(relative(dirname(path), join(destination, resolve(target))), path);
        }
      }
    }
  }
  relocateLinks(destination);
}

function configureProjectm(config) {
  const { staticSysroot } = config;
  if (config.rpi) {
    return {
      ...config,
      cmake: [...config.cmake, '--toolchain', join(__dirname, '../.cmake/RaspberryPiToolchain.cmake'),
        '-DMUSIKCUBE_XTOOLS_FILE=' + config.toolchain.cmake,
        '-DMUSIKCUBE_DEPENDENCY_ROOT=' + staticSysroot,
        '-DCMAKE_EXE_LINKER_FLAGS=-Wl,-rpath-link,' +
          join(staticSysroot, 'usr/lib/arm-linux-gnueabihf')],
    };
  }
  if (config.compiler !== 'zig') {
    return config;
  }

  const usr = join(staticSysroot, 'usr');
  const lib = join(usr, 'lib');
  const multiarchLib = join(lib, 'x86_64-linux-gnu');
  return {
    ...config,
    env: {
      ...config.env,
      PKG_CONFIG_PATH: '',
      PKG_CONFIG_LIBDIR: [join(multiarchLib, 'pkgconfig'), join(lib, 'pkgconfig'),
        join(usr, 'share/pkgconfig')].join(':'),
      PKG_CONFIG_SYSROOT_DIR: staticSysroot,
    },
    cmake: [...config.cmake,
      '-DCMAKE_FIND_ROOT_PATH=' + staticSysroot,
      '-DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER',
      '-DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY',
      '-DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY',
      '-DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY',
      '-DCMAKE_LIBRARY_PATH=' + [multiarchLib, lib].join(';'),
      '-DCMAKE_INCLUDE_PATH=' + [join(usr, 'include/x86_64-linux-gnu'), join(usr, 'include')].join(';')],
  };
}

async function main() {
  const args = process.argv.slice(2).filter((arg) => arg !== '--verbose');

  if (args.includes('--help') || args.includes('-h')) {
    console.log('Usage: node script/build-vendor-libraries.js [--verbose] [--compiler=<name>] [--sysroot <path>]\n' +
      'Run from the standalone build directory.\n' +
      '  --verbose   Stream build command output\n' +
      `  --compiler  ${compilerNames.join(', ')}\n` +
      `              zig targets Linux x86-64 with glibc ${glibcVersion}\n` +
      '              Prompts when omitted, with default as the suggested choice.\n' +
      '  --sysroot   Use a prepared Zig sysroot instead of building one');
    return;
  }

  const selectedCompiler = takeOption(args, '--compiler');
  let sysroot = takeOption(args, '--sysroot');
  if (args.length) throw new Error('Unknown Unix vendor build argument: ' + args[0]);
  if (!mac && process.platform !== 'linux') throw new Error('Unix vendor builds require Linux or macOS.');

  /* Resolve the compiler profile before creating the work directory. */
  const compiler = selectedCompiler ?? await ask(`Compiler (${compilerNames.join(', ')}) [default]: `, 'default');
  if (sysroot && compiler !== 'zig') throw new Error('--sysroot requires --compiler zig.');
  if (sysroot) sysroot = resolveZigSysroot(sysroot);
  const { pkgConfig, missing } = checkUnixVendor(compiler);
  if (missing.length) throw new Error(['Vendor build prerequisite check failed.', ...missing].join('\n'));

  mkdirSync(scratch, { recursive: true });
  const work = mkdtempSync(join(buildDirectory, '.vendor-build-'));

  try {
    const vendor = join(work, 'vendor');
    const out = join(vendor, 'bin');
    const lib = join(out, 'lib');
    const config = await configuration(out, compiler, sysroot, pkgConfig);
    const destination = join(buildDirectory, 'vendor-' + config.variant);

    mkdirSync(vendor);
    writeFileSync(join(vendor, `.config-${config.arch}-${config.marker}`), '');

    console.log(`Building vendors for ${config.variant} (${config.jobs})`);
    printConfiguration(config);

    config.stageSysroot();

    const recipes = [ffmpeg, ...config.prerequisites, ...commonRecipes];
    const sources = extractPackages(vendor, resolvePackages(recipes));
    /* Build the static prerequisites before their consumers. */
    for (const recipe of recipes) {
      if (recipe !== projectm) recipe.build({ sources, out, config, run });
    }
    /* Normalize the runtime libraries before the dependency audit. */
    cleanLibraries(lib, config.versionedLibraries);
    run(process.execPath, [join(__dirname, 'relink-dynamic-libraries.js'), 'bin/lib'], { cwd: vendor });

    console.log('Checking vendor library dependencies');
    for (const directory of [lib, ...config.auditDirectories]) {
      run(process.execPath, [
        join(__dirname, 'scan-standalone.js'),
        '--vendor',
        directory,
        ...config.audit,
      ], { cwd: vendor });
    }

    /* These linker inputs are supplied by the host at runtime. */
    config.stagePluginDependencies?.(work);
    /* projectM needs the staged X11 and Wayland headers and pkg-config files. */
    projectm.build({ sources, out, config: configureProjectm(config), run });

    installDirectory(vendor, destination, work);

    console.log('Vendor libraries installed in ' + destination);
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
}

module.exports = { main };

if (require.main === module) {
  main().catch(error => {
    console.error(error.message);
    process.exitCode = 1;
  });
}
