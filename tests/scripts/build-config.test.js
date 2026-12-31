const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const { join } = require('node:path');
const test = require('node:test');

const linux = require('../../script/linux/build-config');
const macos = require('../../script/macos/build-config');
const windows = require('../../script/windows/build-config');
const projectm = require('../../script/vendor-packages/unix/projectm');

const root = join(__dirname, '../../build');
const out = join(root, 'vendor/bin');

test('desktop commands use the host profile and expose its supported apps', () => {
  const platform = require('../../script/shared/build-config');
  const host = { win32: windows, linux, darwin: macos }[process.platform];
  if (host) {
    assert.equal(platform, host);
  }
  assert.deepEqual(Object.keys(windows.apps), ['tui', 'winapi', 'egui']);
  assert.deepEqual(Object.keys(linux.apps), ['tui', 'egui', 'daemon']);
  assert.deepEqual(Object.keys(macos.apps), ['tui', 'appkit', 'egui', 'daemon']);
  assert.deepEqual(windows.buildConfiguration('release').targets, ['musikcube-apps']);
  assert.deepEqual(windows.buildConfiguration('debug', 'egui').targets, ['musikcube-egui']);
  assert.deepEqual(windows.sdkConfiguration(root).cmake, ['--preset', windows.preset]);
});

test('Linux and macOS select independent native recipes and tools', async () => {
  const native = linux.buildConfiguration('default', root);
  const apple = macos.buildConfiguration('default', root);
  for (const [platform, config] of [
    [linux, native],
    [macos, apple],
  ]) {
    await platform.vendorConfiguration(config, { root, out, pkgConfig: 'pkgconf' });
    assert.equal(config.env.PKG_CONFIG, 'pkgconf');
    assert.equal(config.makefileEnv, config.env);
    assert.match(config.env.CXXFLAGS, /-std=c\+\+17/);
  }
  assert.deepEqual(native.openssl, ['linux-' + native.arch]);
  assert.deepEqual(apple.openssl, ['darwin64-' + apple.arch + '-cc']);
  assert.ok(projectm(native).packages.projectm_wayland_scanner);
  assert.ok(!projectm(apple).packages.projectm_wayland_scanner);
  assert.equal(apple.patchCocoaSwap, true);
  assert.equal(typeof apple.prepareForRelocation, 'function');
  assert.equal(native.prepareForRelocation, undefined);
  assert.throws(() => macos.buildConfiguration('zig', root), /default/);
  assert.throws(() => linux.buildConfiguration('msvc', root), /Unknown compiler/);
});

test('standalone builds select the native macOS compiler and the Linux Zig baseline', () => {
  const apple = macos.buildArchiveConfiguration(root);
  assert.equal(apple.compiler, 'default');
  assert.equal(apple.osArch, 'macos_' + apple.arch);
  assert.equal(apple.extension, '.dylib');
  assert.deepEqual(apple.stripArguments, ['-x']);
  assert.equal(apple.codesign, true);
  assert.ok(apple.appCmake.includes('-DMUSIKCUBE_SANITIZERS=none'));

  if (process.arch === 'x64') {
    const zig = linux.buildArchiveConfiguration(root);
    assert.equal(zig.compiler, 'zig');
    assert.equal(zig.variant, zig.arch + '-zig-glibc2.28');
    assert.deepEqual(zig.audit, ['--glibc-max', '2.28', '--target', 'x86_64']);
    assert.equal(zig.extension, '.so');
    assert.ok(zig.packageCmake.includes('-DGENERATE_LINUX_PACKAGES=ON'));
    assert.equal(typeof zig.prepareArchive, 'function');
  } else {
    assert.throws(() => linux.buildArchiveConfiguration(root), /x86-64/);
  }
});

test('Pi compiler profiles keep their vendor, FFmpeg and package targets aligned', async () => {
  for (const arch of ['armv6', 'armv8']) {
    const compiler = 'rpi-' + arch;
    const profile = linux.buildArchiveConfiguration(root, compiler);
    assert.equal(profile.variant, compiler);
    assert.equal(profile.osArch, 'linux_rpi_' + arch);
    assert.equal(profile.crossCompile, true);
    assert.ok(profile.packageCmake.includes('-DPACKAGE_ARCHITECTURE=armhf'));
    assert.equal(
      profile.packageCmake.some(arg => arg.includes('libatomic1')),
      arch === 'armv6',
    );

    /* exercise the vendor recipe choices without fetching a cross compiler. */
    const config = linux.buildConfiguration(compiler, root);
    config.stageCompiler = () => {
      config.toolchain = { cmake: 'toolchain.cmake' };
      Object.assign(config.env, {
        CC: 'gcc',
        CXX: 'g++',
        AR: 'ar',
        RANLIB: 'ranlib',
        STRIP: 'strip',
      });
    };
    await linux.vendorConfiguration(config, { root, out, pkgConfig: 'pkg-config' });
    assert.ok(config.ffmpeg.includes('--enable-cross-compile'));
    assert.equal(config.ffmpeg.includes('--disable-armv6t2'), arch === 'armv6');
    assert.ok(
      config.configureProjectm(config).cmake.includes('-DMUSIKCUBE_XTOOLS_FILE=toolchain.cmake'),
    );
  }
});

test('Unix vendor profiles can size builds on Node 16 without availableParallelism', () => {
  const jobs = execFileSync(
    process.execPath,
    [
      '-e',
      `
      const os = require('node:os');
      os.availableParallelism = undefined;
      os.cpus = () => [{}, {}];
      const { buildConfiguration } = require('./script/unix/build-config');
      console.log(buildConfiguration('default', 'build').jobs);
    `,
    ],
    { cwd: join(__dirname, '../..'), encoding: 'utf8' },
  );

  assert.equal(jobs.trim(), '-j2');
});
