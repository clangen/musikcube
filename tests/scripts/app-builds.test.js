/* run the real build commands against a small CMake project without downloading vendors. */
const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const { join, resolve } = require('node:path');
const test = require('node:test');

const repo = resolve(__dirname, '../..');

function fixture(t) {
  fs.mkdirSync(join(repo, 'build'), { recursive: true });
  const root = fs.mkdtempSync(join(repo, 'build', 'app profiles '));
  t.after(() => fs.rmSync(root, { recursive: true, force: true, maxRetries: 3 }));

  return root;
}

test('regular and distribution builds can alternate without replacing each other', t => {
  const root = fixture(t);
  const source = join(root, 'checkout');
  fs.cpSync(join(repo, 'script'), join(source, 'script'), { recursive: true });
  fs.copyFileSync(join(repo, '.cmake/RuntimeOutput.cmake'), join(source, 'RuntimeOutput.cmake'));
  fs.mkdirSync(join(root, 'vendor-probe/bin/lib'), { recursive: true });
  fs.mkdirSync(join(source, 'vendor'));

  fs.writeFileSync(
    join(source, 'script/shared/build-config.js'),
    `
    exports.apps = { tui: 'musikcube' };
    exports.buildArchiveConfiguration = root => ({
      ...require('../unix/build-config').buildConfiguration('default', root),
      variant: 'probe', packageCmake: [],
    });
  `,
  );
  fs.writeFileSync(join(source, 'script/unix/runtime.js'), 'exports.stageRuntime = () => [];');
  fs.writeFileSync(
    join(source, 'CMakeLists.txt'),
    `
    cmake_minimum_required(VERSION 3.21)
    project(probe NONE)
    set(WIN32 FALSE)
    include(RuntimeOutput.cmake)
    if(BUILD_STANDALONE AND NOT IS_DIRECTORY "\${MUSIKCUBE_VENDOR_ROOT}/bin/lib")
      message(FATAL_ERROR "missing vendor root")
    endif()
    set(marker "\${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}/player")
    file(WRITE "\${CMAKE_BINARY_DIR}/mode" "\${BUILD_STANDALONE}")
    add_custom_command(OUTPUT "\${marker}"
      COMMAND "\${CMAKE_COMMAND}" -E copy "\${CMAKE_BINARY_DIR}/mode" "\${marker}")
    add_custom_target(musikcube ALL DEPENDS "\${marker}")
  `,
  );

  function build(command) {
    execFileSync(process.execPath, ['-e', command], {
      cwd: source,
      env: { ...process.env, CMAKE_GENERATOR: 'Ninja' },
      stdio: 'pipe',
    });
  }

  const regular = "require('./script/unix/build').build({app: 'tui', configuration: 'release'})";
  const distribution = "require('./script/unix/build-standalone')({distribution: true})";

  for (const command of [regular, distribution, regular, distribution]) {
    build(command);
    assert.equal(fs.readFileSync(join(source, 'bin/release/player'), 'utf8'), 'false');
  }

  assert.equal(
    fs.readFileSync(join(source, 'build/distribution/bin/release/player'), 'utf8'),
    'true',
  );
  assert.ok(!fs.existsSync(join(source, 'CMakeCache.txt')));
});

test('Linux standalone executables link before the vendor libraries are staged', t => {
  if (process.platform !== 'linux') {
    return t.skip('requires the Linux GNU linker');
  }

  const source = fixture(t);
  const build = join(source, 'build');
  const vendor = join(source, 'vendor');

  /* the core needs shared libraries from both directories. the player links only the core. */
  for (const [name, path] of [
    ['codec', 'bin/lib'],
    ['compression', 'sysroot/usr/lib'],
  ]) {
    const directory = join(vendor, path);
    fs.mkdirSync(directory, { recursive: true });
    const library = 'libprobe-' + name + '.so';
    const flags = ['-x', 'c++', '-', '-shared', '-fPIC', '-Wl,-soname,' + library];
    execFileSync('g++', [...flags, '-o', join(directory, library)], {
      input: `int ${name}() { return 0; }`,
    });
  }

  fs.writeFileSync(join(source, 'main.cpp'), 'int api(); int main() { return api(); }');
  fs.writeFileSync(
    join(source, 'core.cpp'),
    'int codec(); int compression(); int api() { return codec() + compression(); }',
  );
  fs.writeFileSync(
    join(source, 'CMakeLists.txt'),
    `
    cmake_minimum_required(VERSION 3.21)
    project(probe LANGUAGES CXX)
    set(BUILD_STANDALONE ON)
    include("${repo}/.cmake/ConfigureStandalone.cmake")
    add_library(musikcore SHARED core.cpp)
    target_link_libraries(musikcore PRIVATE
      "${vendor}/bin/lib/libprobe-codec.so"
      "${vendor}/sysroot/usr/lib/libprobe-compression.so")
    foreach(player musikcube musikcubed)
      add_executable(\${player} main.cpp)
      target_link_libraries(\${player} PRIVATE musikcore)
    endforeach()
    include("${repo}/.cmake/ConfigureRpath.cmake")
  `,
  );

  execFileSync('cmake', ['-S', source, '-B', build, '-DCMAKE_CXX_COMPILER=g++']);
  execFileSync('cmake', ['--build', build]);

  for (const name of ['musikcube', 'musikcubed', 'libmusikcore.so']) {
    const dynamic = execFileSync('readelf', ['-d', join(build, name)], { encoding: 'utf8' });
    assert.ok(dynamic.includes('$ORIGIN:$ORIGIN/lib'));
    assert.ok(!dynamic.includes(vendor));
  }
});

test('macOS keeps external library paths only for regular builds', t => {
  const root = fixture(t);
  const source = join(root, 'src');
  const prefix = join(root, 'prefix').replaceAll('\\', '/');
  fs.mkdirSync(source);
  fs.copyFileSync(join(repo, '.cmake/ConfigureRpath.cmake'), join(source, 'ConfigureRpath.cmake'));
  fs.writeFileSync(join(source, 'main.c'), '');

  /* generate the Darwin link commands without invoking a compiler or an Apple SDK. */
  fs.writeFileSync(
    join(source, 'CMakeLists.txt'),
    `
    cmake_minimum_required(VERSION 3.21)
    set(CMAKE_C_COMPILER "\${CMAKE_COMMAND}")
    set(CMAKE_C_COMPILER_ID_RUN TRUE)
    set(CMAKE_C_COMPILER_ID AppleClang)
    set(CMAKE_C_COMPILER_VERSION 16.0)
    set(CMAKE_C_COMPILER_FORCED TRUE)
    project(probe C)
    add_executable(musikcube main.c)
    add_executable(musikcubed main.c)
    add_library(musikcore SHARED main.c)
    add_library(plugin SHARED main.c)
    set_property(GLOBAL APPEND PROPERTY MUSIKCUBE_RUNTIME_PLUGINS plugin)
    add_library(codec SHARED IMPORTED)
    set_target_properties(codec PROPERTIES IMPORTED_LOCATION "${prefix}/lib/libcodec.dylib"
      IMPORTED_SONAME "@rpath/libcodec.dylib")
    target_link_libraries(musikcore PRIVATE codec)
    target_link_libraries(plugin PRIVATE codec)
    include(ConfigureRpath.cmake)
  `,
  );

  for (const standalone of ['OFF', 'ON']) {
    const build = join(root, standalone);
    execFileSync('cmake', [
      '-S',
      source,
      '-B',
      build,
      '-G',
      'Ninja',
      '-DCMAKE_SYSTEM_NAME=Darwin',
      '-DCMAKE_OSX_SYSROOT=/',
      '-DBUILD_STANDALONE=' + standalone,
    ]);

    const commands = fs
      .readFileSync(join(build, 'build.ninja'), 'utf8')
      .split(/\r?\n/)
      .filter(line => line.includes('LINK_LIBRARIES') && line.includes('libcodec'));
    assert.equal(commands.length, 2);

    for (const command of commands) {
      assert.ok(command.includes('@loader_path'));
      assert.equal(
        command.replaceAll('"', '').includes('-rpath,' + prefix + '/lib'),
        standalone === 'OFF',
        command,
      );
    }
  }
});
