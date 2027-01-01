/* exercise platform-independent packaging decisions on the current host.
loader, signing, and archive integration still need native platform checks. */
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const test = require('node:test');
const { execFileSync, spawnSync } = require('node:child_process');
const {
  platformPlan,
  findRuntime,
  localBuild,
  copyRuntime,
  stageWindowsRuntime,
  stagePlayer,
  parseOptions,
} = require('../../../script/build-egui');
const { auditLinuxRuntime } = require('../../../script/linux/audit-egui');
const { build, project } = require('./paths');

/* temporary SDK layouts contain marker files rather than native code. */
function fixture(t) {
  fs.mkdirSync(path.join(build, 'distribution-tests'), { recursive: true });
  const root = fs.mkdtempSync(path.join(build, 'distribution-tests', 'fixture-'));
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));
  return root;
}

test('platform plans select native names and archive formats', () => {
  /* Windows imports and archives have different filenames from Unix. */
  assert.equal(platformPlan('darwin').library, 'libmusikcore.dylib');
  assert.equal(platformPlan('linux').library, 'libmusikcore.so');
  assert.equal(platformPlan('win32').executable, 'musikcube-egui.exe');
  assert.equal(platformPlan('win32').archive, '.zip');
  assert.throws(() => platformPlan('unknown'), /Unsupported/);
});

test('CMake discovers a private Rust toolchain outside PATH', t => {
  const root = fixture(t);
  const bin = path.join(root, 'build/tooling/cargo/bin');
  fs.mkdirSync(bin, { recursive: true });
  fs.mkdirSync(path.join(root, 'build/tooling/rustup'));
  if (process.platform === 'win32') {
    const clang = path.join(root, 'build/tooling/libclang/runtimes/win-x64/native');
    fs.mkdirSync(clang, { recursive: true });
    fs.writeFileSync(path.join(clang, 'libclang.dll'), '');
  }

  /* Node supports the same --version probe. keep Unix executables beside
  their runtime libraries, including Homebrew's libnode. */
  for (const name of ['cargo', 'rustc']) {
    if (process.platform === 'win32') {
      fs.copyFileSync(process.execPath, path.join(bin, name + '.exe'));
    } else {
      fs.symlinkSync(process.execPath, path.join(bin, name));
    }
  }
  fs.writeFileSync(
    path.join(root, 'CMakeLists.txt'),
    `
        cmake_minimum_required(VERSION 3.21)
        project(probe NONE)
        set(CMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH OFF)
        set(CMAKE_FIND_USE_CMAKE_SYSTEM_PATH OFF)
        set(MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY "${root.replaceAll('\\', '/')}/runtime")
        add_library(musikcore SHARED IMPORTED)
        set_target_properties(musikcore PROPERTIES IMPORTED_LOCATION "/lib/core" IMPORTED_IMPLIB "/lib/core.lib")
        add_custom_target(${process.platform === 'win32' ? 'musikcube_runtime' : 'musikcube_assets'})
        add_subdirectory("${project.replaceAll('\\', '/')}" egui)
        if(NOT TARGET musikcube-egui)
            message(FATAL_ERROR "Missing egui target")
        endif()
    `,
  );
  execFileSync('cmake', ['-S', '.', '-B', 'out'], {
    cwd: root,
    env: { ...process.env, CARGO_HOME: path.join(root, 'empty') },
  });
});

test('CMake builds egui with the local runtime and skips unusable Rust tools', t => {
  if (['cmake', 'rustc', 'cargo'].some(tool => spawnSync(tool, ['--version']).status !== 0)) {
    t.skip('requires CMake, Rust and Cargo');
    return;
  }

  /* build a dependency-free crate through the real CMake target. a private
    runtime catches accidental writes to the checkout's shared bin directory. */
  const root = fixture(t);
  const windows = process.platform === 'win32';
  const runtime = path.join(root, 'private runtime').replaceAll('\\', '/');
  const executable = path.join(runtime, platformPlan(process.platform).executable);
  const link = windows ? runtime + '/import' : runtime;
  fs.writeFileSync(
    path.join(root, 'CMakeLists.txt'),
    `
        cmake_minimum_required(VERSION 3.21)
        project(player NONE)
        set(MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY "${runtime}")
        add_library(musikcore SHARED IMPORTED)
        set_target_properties(musikcore PROPERTIES
            IMPORTED_LOCATION "${runtime}/${platformPlan(process.platform).library}"
            IMPORTED_IMPLIB "${link}/musikcore.lib")
        add_custom_target(${windows ? 'musikcube_runtime' : 'musikcube_assets'}
            COMMAND "\${CMAKE_COMMAND}" -E make_directory "${runtime}" VERBATIM)
        add_subdirectory("${project.replaceAll('\\', '/')}" egui)
    `,
  );
  fs.writeFileSync(
    path.join(root, 'Cargo.toml'),
    `
        [workspace]
        [package]
        name = "musikcube-egui"
        version = "0.1.0"
        edition = "2024"
    `,
  );
  fs.mkdirSync(path.join(root, 'src'));
  fs.writeFileSync(
    path.join(root, 'src/main.rs'),
    'fn main() { print!("{} {} {}", cfg!(debug_assertions), env!("MUSIKCORE_RUNTIME_DIR"), env!("MUSIKCORE_LINK_DIR")); }',
  );
  execFileSync('cargo', ['generate-lockfile', '--offline'], { cwd: root });

  const cmake = (...args) => execFileSync('cmake', args, { cwd: root, stdio: 'pipe' });
  for (const config of ['Debug', 'Release']) {
    cmake('-S', '.', '-B', 'out', '-DCMAKE_BUILD_TYPE=' + config);
    cmake('--build', 'out', '--config', config);
    assert.equal(
      execFileSync(executable, { encoding: 'utf8' }),
      `${config === 'Debug'} ${runtime} ${link}`,
    );
    fs.unlinkSync(executable);
  }
  for (const [directory, option] of [
    ['disabled', '-DMUSIKCUBE_BUILD_EGUI=OFF'],
    ['no-rustc', '-DMUSIKCUBE_RUSTC=missing-rust-command'],
    ['no-cargo', '-DMUSIKCUBE_CARGO=missing-rust-command'],
  ]) {
    cmake('-S', '.', '-B', directory, option);
    cmake('--build', directory);
    assert.equal(fs.existsSync(executable), false);
  }
});

test('SDK discovery requires a matching core and plugin directory', t => {
  /* reject incomplete SDKs before compiling an application that cannot run. */
  const root = fixture(t);
  const runtime = path.join(root, 'share', 'musikcube');
  fs.mkdirSync(runtime, { recursive: true });
  fs.writeFileSync(path.join(runtime, 'libmusikcore.dylib'), 'native marker');
  assert.throws(() => findRuntime(root, platformPlan('darwin')), /plugins/);
  fs.mkdirSync(path.join(runtime, 'plugins'));
  assert.equal(findRuntime(root, platformPlan('darwin')), runtime);
});

test('the default build uses the shared runtime and keeps SDK packaging explicit', () => {
  assert.equal(parseOptions([], {}).local, true);
  assert.equal(parseOptions([], {}).configuration, 'Release');
  const archive = parseOptions(['--package-only', '--zig', '--output', 'dist'], {});
  assert.equal(archive.packageOnly, true);
  const root = path.resolve(__dirname, '../../..');
  assert.equal(archive.playerDirectory, path.join(root, 'build/distribution/bin/release'));
  assert.equal(
    parseOptions(['--package-only'], {}).playerDirectory,
    path.join(root, 'bin/release'),
  );
  assert.equal(archive.local, false);
  assert.throws(() => parseOptions(['--package-only', '--debug'], {}), /--debug/);
  assert.throws(
    () => parseOptions(['--package-only', '--stage-only', '--stage-bin'], {}),
    /overwrite/,
  );
  assert.equal(parseOptions(['--debug'], {}).configuration, 'Debug');
  assert.throws(() => parseOptions(['--debug', '--stage-only'], {}), /--debug/);
  assert.equal(parseOptions([], { MUSIKCORE_SDK: 'other' }).sdk, path.resolve('other'));
  for (const args of [['--sdk', 'other'], ['--output', 'dist'], ['--stage-only'], ['--zig']]) {
    assert.equal(parseOptions(args, {}).local, false);
  }
});

for (const platform of ['darwin', 'linux', 'win32']) {
  test(`local ${platform} builds link to the existing player runtime`, t => {
    const root = fixture(t);
    const plan = platformPlan(platform);
    const bin = path.join(root, 'bin/release');
    fs.mkdirSync(path.join(bin, 'plugins'), { recursive: true });
    assert.throws(() => localBuild(root, plan), /Build musikcube/);
    fs.writeFileSync(path.join(bin, plan.library), 'core');
    let link = bin;
    if (platform === 'win32') {
      assert.throws(() => localBuild(root, plan), /musikcore\.lib/);
      link = path.join(root, 'build/windows-x64/lib/Release');
      fs.mkdirSync(link, { recursive: true });
      fs.writeFileSync(path.join(link, 'musikcore.lib'), 'import');
    }
    assert.deepEqual(localBuild(root, plan), { runtime: bin, link });
    assert.throws(() => localBuild(root, plan, 'Debug'), /Build musikcube/);
    const debug = path.join(root, 'bin/debug');
    fs.renameSync(bin, debug);
    let debugLink = debug;
    if (platform === 'win32') {
      debugLink = path.join(root, 'build/windows-x64/lib/Debug');
      fs.renameSync(link, debugLink);
    }
    assert.deepEqual(localBuild(root, plan, 'Debug'), { runtime: debug, link: debugLink });
  });
}

test('runtime copy retains plugins and relative aliases without SDK headers', t => {
  /* relocation requires symlinks to retain their relative link targets. */
  const root = fixture(t);
  const source = path.join(root, 'runtime');
  const destination = path.join(root, 'package', 'musikcore');
  fs.mkdirSync(path.join(source, 'plugins'), { recursive: true });
  fs.writeFileSync(path.join(source, 'plugins', 'decoder'), 'plugin');
  fs.writeFileSync(path.join(source, 'libmusikcore.so.1'), 'core');
  if (os.platform() !== 'win32') {
    fs.symlinkSync('libmusikcore.so.1', path.join(source, 'libmusikcore.so'));
  }
  copyRuntime(source, destination);
  assert.equal(fs.readFileSync(path.join(destination, 'plugins', 'decoder'), 'utf8'), 'plugin');
  if (os.platform() !== 'win32') {
    assert.equal(fs.readlinkSync(path.join(destination, 'libmusikcore.so')), 'libmusikcore.so.1');
  }
});

test('Windows archive puts plugins beside the DLL the loader opens', t => {
  const root = fixture(t);
  const plan = platformPlan('win32');
  const sdk = path.join(root, 'sdk');
  const runtime = path.join(sdk, 'bin');
  const stage = path.join(root, 'package');
  fs.mkdirSync(path.join(runtime, 'plugins', 'presets'), { recursive: true });
  fs.mkdirSync(stage);
  fs.writeFileSync(path.join(runtime, plan.library), 'core');
  fs.writeFileSync(path.join(runtime, 'vendor.DLL'), 'dependency');
  fs.writeFileSync(path.join(runtime, 'unrelated.exe'), 'tool');
  fs.writeFileSync(path.join(runtime, 'plugins', 'visualizer.dll'), 'plugin');
  fs.writeFileSync(path.join(runtime, 'plugins', 'presets', 'example.txt'), 'resource');

  assert.equal(findRuntime(sdk, plan), runtime);
  stageWindowsRuntime(runtime, stage);
  assert.deepEqual(fs.readdirSync(stage).sort(), [plan.library, 'plugins', 'vendor.DLL'].sort());
  assert.equal(fs.readFileSync(path.join(stage, 'plugins', 'visualizer.dll'), 'utf8'), 'plugin');
  assert.equal(
    fs.readFileSync(path.join(stage, 'plugins', 'presets', 'example.txt'), 'utf8'),
    'resource',
  );
});

for (const platform of ['win32', 'linux', 'darwin']) {
  test(`staging egui twice preserves the other ${platform} players`, t => {
    const root = fixture(t);
    const plan = platformPlan(platform);
    const windows = platform === 'win32';
    const stage = path.join(root, 'package');
    const runtime = windows ? stage : path.join(stage, 'musikcore');
    const bin = path.join(root, 'bin/release');
    fs.mkdirSync(path.join(runtime, 'plugins'), { recursive: true });
    fs.writeFileSync(path.join(runtime, plan.library), 'sdk');
    fs.writeFileSync(path.join(stage, plan.executable), 'egui');
    fs.writeFileSync(path.join(stage, 'Fluent-Icons-LICENSE.txt'), 'license');
    fs.writeFileSync(path.join(stage, 'README.txt'), 'package only');

    assert.equal(stagePlayer(root, stage, plan), bin);
    const library = path.join(bin, windows ? '' : 'musikcore', plan.library);
    assert.equal(fs.readFileSync(library, 'utf8'), 'sdk');
    const siblings = windows
      ? ['musikcube.exe', 'musikcube-winapi.exe', plan.library]
      : ['musikcube', 'musikcubed', plan.library];
    if (platform === 'darwin') siblings.push('musikcube-appkit');
    for (const file of siblings) fs.writeFileSync(path.join(bin, file), 'existing');
    fs.writeFileSync(path.join(stage, plan.executable), 'updated');
    stagePlayer(root, stage, plan);
    for (const file of siblings)
      assert.equal(fs.readFileSync(path.join(bin, file), 'utf8'), 'existing');
    assert.equal(fs.readFileSync(path.join(bin, plan.executable), 'utf8'), 'updated');
    assert.equal(fs.existsSync(path.join(bin, 'README.txt')), false);
    assert.equal(fs.existsSync(path.join(bin, 'Fluent-Icons-LICENSE.txt')), false);
  });
}

test('invalid options fail instead of silently selecting another SDK', () => {
  /* explicit paths can contain spaces and must remain structured arguments. */
  assert.equal(
    parseOptions(['--sdk', '/an SDK', '--output', '/an output']).sdk,
    path.resolve('/an SDK'),
  );
  assert.throws(() => parseOptions(['--sdk']), /Usage/);
  assert.throws(() => parseOptions(['--platform', 'linux']), /Usage/);
  assert.equal(parseOptions(['--max-glibc', '2.28']).maxGlibc, '2.28');
  assert.equal(parseOptions(['--zig', '--max-glibc', '2.28']).zig, true);
  assert.equal(parseOptions(['--stage-only']).stageOnly, true);
  assert.equal(parseOptions(['--stage-only', '--stage-bin']).stageBin, true);
  assert.throws(() => parseOptions(['--stage-bin']), /requires --stage-only/);
  assert.throws(() => parseOptions(['--max-glibc', 'latest']), /expects a version/);
});

test('Linux archive audit checks relative dependencies and the glibc ceiling', t => {
  if (
    process.platform !== 'linux' ||
    ['cc', 'patchelf', 'readelf', 'strip'].some(
      command => spawnSync(command, ['--version']).status !== 0,
    )
  ) {
    t.skip('requires Linux ELF build tools');
    return;
  }

  const root = fixture(t);
  const runtime = path.join(root, 'musikcore');
  const lib = path.join(runtime, 'lib');
  fs.mkdirSync(lib, { recursive: true });
  const source = path.join(root, 'fixture.c');
  const core = path.join(runtime, 'libmusikcore.so');
  const dependency = path.join(lib, 'libaudit.so.1');
  const executable = path.join(root, 'musikcube-egui');
  const run = (command, args, env) =>
    execFileSync(command, args, {
      encoding: 'utf8',
      env: { ...process.env, ...env, TMPDIR: root },
    });

  fs.writeFileSync(source, 'int value(void) { return 0; }\n');
  run('cc', ['-shared', '-fPIC', '-Wl,-soname,libaudit.so.1', source, '-o', dependency]);
  fs.writeFileSync(source, 'int value(void); int fixture(void) { return value(); }\n');
  run('cc', ['-shared', '-fPIC', '-Wl,-soname,libmusikcore.so', source, dependency, '-o', core]);
  fs.writeFileSync(source, 'int fixture(void); int main(void) { return fixture(); }\n');
  run('cc', [source, core, '-Wl,-rpath-link,' + lib, '-Wl,-rpath,' + root, '-o', executable]);

  const result = auditLinuxRuntime(root, executable, [core, dependency], undefined, run);
  assert.match(result.glibc, /^2\./);
  assert.equal(run('patchelf', ['--print-rpath', executable]).trim(), '$ORIGIN:$ORIGIN/musikcore');
  assert.throws(
    () => auditLinuxRuntime(root, executable, [core, dependency], '2.0', run),
    /above 2.0/,
  );
  fs.renameSync(dependency, path.join(root, 'libaudit.so.1'));
  assert.throws(
    () => auditLinuxRuntime(root, executable, [core], undefined, run),
    /unbundled library libaudit.so.1/,
  );
});
