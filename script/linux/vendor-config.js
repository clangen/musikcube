const { mkdirSync, readdirSync, readlinkSync, symlinkSync, unlinkSync } = require('node:fs');
const { dirname, isAbsolute, join, relative, resolve } = require('node:path');
const repo = require('../shared/root');
const unix = require('../unix/build-config');
const { source } = require('../vendor-packages/sources');
const debianPluginDependencies = require('../vendor-packages/unix/debian-plugin-dependencies');
const zlibRecipe = require('../vendor-packages/unix/zlib');

function configureStaticDependencies(config, { out, sysroot, download, run }) {
  const { env } = config;

  /* build zlib against the same glibc baseline as its consumers. */
  const zlib = join(out, '..', '..', 'static-zlib');
  const destination = config.staticSysroot;
  Object.assign(config, {
    stageSysroot: sysroot ? () => stageZigSysroot(sysroot, destination, run) : undefined,
    stagePluginDependencies: sysroot
      ? undefined
      : work => {
          debianPluginDependencies.stage({
            destination,
            download,
            run,
            work,
            target: config.rpi?.manifest,
          });
          debianPluginDependencies.stage({
            destination,
            download,
            run,
            work,
            target: config.rpi ? 'projectm-armhf' : 'projectm-amd64',
          });
          /* Wayland's pkg-config metadata requires target libffi, even for shared linking. */
          const ffiTarget =
            config.rpi?.arch === 'armv6'
              ? 'projectm-libffi-raspbian-armhf'
              : config.rpi
                ? 'projectm-libffi-armhf'
                : 'projectm-libffi-amd64';
          debianPluginDependencies.stage({ destination, download, run, work, target: ffiTarget });
          relocateSysrootLinks(destination);
        },
    sourceSysroot: sysroot ? undefined : destination,
    prerequisites: [zlibRecipe, ...config.prerequisites],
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

function configureZig(config, options) {
  configureStaticDependencies(config, options);
  config.openmpt = [
    'CONFIG=clang',
    'CC=' + config.env.CC,
    'CXX=' + config.env.CXX,
    'LD=' + config.env.CXX,
    'AR=' + config.env.AR,
  ];
}

function configureRpi(config, options) {
  const { env, toolchain } = config;
  /* keep the newer compiler runtime private to each shared library. */
  env.CXXFLAGS += ' -static-libstdc++ -fvisibility-inlines-hidden';
  env.LDFLAGS = [env.LDFLAGS, '-Wl,--exclude-libs,libstdc++.a:libatomic.a']
    .filter(Boolean)
    .join(' ');
  configureStaticDependencies(config, options);
  config.openssl = ['-l' + config.rpi.atomic, 'linux-generic32'];
  config.configure = ['--build=x86_64-pc-linux-gnu', '--host=arm-linux-gnueabihf'];
  config.ffmpeg.push(
    '--arch=arm',
    '--target-os=linux',
    '--enable-cross-compile',
    '--strip=' + config.env.STRIP,
  );
  /* opus uses rounding intrinsics missing from GCC's 32-bit ARM headers. */
  config.opus = ['--disable-intrinsics'];
  if (config.arch === 'armv6') {
    /* FFmpeg enables runtime-dispatched ARMv6T2 assembly on Linux. The Pi's ARM1176 supports ARMv6 and VFPv2. */
    config.ffmpeg.push('--disable-armv6t2', '--disable-neon', '--disable-vfpv3');
    config.opus.push('--disable-asm');
  }
  config.cmake.push('--toolchain', toolchain.cmake);
  config.openmpt = [
    'CONFIG=gcc',
    'CC=' + env.CC,
    'CXX=' + env.CXX,
    'LD=' + env.CXX,
    'AR=' + env.AR,
    'LDFLAGS=' + [config.makefileEnv.LDFLAGS, '-static-libstdc++'].filter(Boolean).join(' '),
  ];
}

function configureX86(config) {
  config.openssl = ['linux-x86'];
  config.env.CFLAGS += ' -I/usr/include/i386-linux-gnu/';
  config.env.CXXFLAGS += ' -I/usr/include/i386-linux-gnu/';
}

function stageZigSysroot(source, destination, run) {
  console.log('Staging Zig sysroot from ' + source);
  mkdirSync(destination);
  run('cp', ['-Rp', source + '/.', destination]);
  relocateSysrootLinks(destination);
}

function relocateSysrootLinks(destination) {
  /* keep absolute package symlinks inside the staged sysroot. */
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
      cmake: [
        ...config.cmake,
        '--toolchain',
        join(repo, '.cmake/RaspberryPiToolchain.cmake'),
        '-DMUSIKCUBE_XTOOLS_FILE=' + config.toolchain.cmake,
        '-DMUSIKCUBE_DEPENDENCY_ROOT=' + staticSysroot,
        '-DCMAKE_EXE_LINKER_FLAGS=-Wl,-rpath-link,' +
          join(staticSysroot, 'usr/lib/arm-linux-gnueabihf'),
      ],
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
      PKG_CONFIG_LIBDIR: [
        join(multiarchLib, 'pkgconfig'),
        join(lib, 'pkgconfig'),
        join(usr, 'share/pkgconfig'),
      ].join(':'),
      PKG_CONFIG_SYSROOT_DIR: staticSysroot,
    },
    cmake: [
      ...config.cmake,
      '-DCMAKE_FIND_ROOT_PATH=' + staticSysroot,
      '-DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER',
      '-DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY',
      '-DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY',
      '-DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY',
      '-DCMAKE_LIBRARY_PATH=' + [multiarchLib, lib].join(';'),
      '-DCMAKE_INCLUDE_PATH=' +
        [join(usr, 'include/x86_64-linux-gnu'), join(usr, 'include')].join(';'),
    ],
  };
}

async function vendorConfiguration(config, options) {
  const { root, out, pkgConfig } = options;
  unix.configureVendors(config, out, pkgConfig);
  config.openssl = ['linux-' + config.arch];
  config.openmpt = [];
  config.patchNcursesLinkerFlags = true;
  config.waylandScanner = source('projectm_wayland_scanner');
  config.configureProjectm = configureProjectm;
  await config.stageCompiler?.(config, root);
  config.configureVendors?.(config, options);
}

module.exports = { vendorConfiguration, configureZig, configureRpi, configureX86 };
