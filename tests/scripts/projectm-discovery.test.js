const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const fs = require('node:fs');
const { dirname, join, resolve } = require('node:path');
const test = require('node:test');

test(
  'regular Unix builds discover staged projectM dependencies',
  { skip: process.platform === 'win32' },
  t => {
    const root = resolve(__dirname, '../..');
    fs.mkdirSync(join(root, 'build'), { recursive: true });
    const dir = fs.mkdtempSync(join(root, 'build/test-projectm-discovery-'));
    t.after(() => fs.rmSync(dir, { recursive: true, force: true }));

    /* exercise the real CMake probes without requiring a vendor build or a display. */
    const prefix = join(dir, 'vendor/bin');
    for (const file of [
      'include/projectM-4/projectM.h',
      'include/SDL2/SDL.h',
      'include/projectm-imgui/imgui.cpp',
      'lib/libprojectM-4.a',
      'lib/libSDL2.a',
      'share/projectM/README.md',
    ]) {
      fs.mkdirSync(dirname(join(prefix, file)), { recursive: true });
      fs.writeFileSync(join(prefix, file), '');
    }
    const sdl = join(prefix, 'lib/cmake/SDL2');
    fs.mkdirSync(sdl, { recursive: true });
    fs.writeFileSync(
      join(sdl, 'SDL2Config.cmake'),
      'add_library(SDL2::SDL2-static STATIC IMPORTED)\n',
    );

    fs.writeFileSync(
      join(dir, 'CMakeLists.txt'),
      `
    cmake_minimum_required(VERSION 3.21)
    project(discovery NONE)
    set(PROJECTM_OPENGL_LIBRARY GL)
    set(PROJECTM_X11_INCLUDE_DIR "/usr/include")
    include("${root}/src/plugins/projectm/UnixDependencies.cmake")
    if(EXPECT_SKIP)
      if(NOT projectm_unavailable)
        message(FATAL_ERROR "enabled projectM without presets")
      endif()
    elseif(projectm_unavailable OR NOT PROJECTM_SDL_INCLUDE_DIR STREQUAL "${prefix}/include")
      message(FATAL_ERROR "failed to discover staged projectM and SDL2")
    endif()
  `,
    );

    function configure(name, ...args) {
      const result = spawnSync('cmake', ['-S', dir, '-B', join(dir, name), ...args], {
        encoding: 'utf8',
      });
      assert.ifError(result.error);
      return result;
    }

    const fresh = configure('fresh');
    assert.equal(fresh.status, 0, fresh.stdout + fresh.stderr);
    const existing = configure(
      'existing',
      '-DPROJECTM_ARTIFACT_ROOT:PATH=/bin',
      '-DPROJECTM_SDL_INCLUDE_DIR:PATH=/opt/homebrew/include',
    );
    assert.equal(existing.status, 0, existing.stdout + existing.stderr);

    fs.unlinkSync(join(prefix, 'share/projectM/README.md'));
    const optional = configure('optional', '-DEXPECT_SKIP=ON');
    assert.equal(optional.status, 0, optional.stdout + optional.stderr);
    assert.match(optional.stdout, /missing PROJECTM_PRESETS_DIR/);
    const standalone = configure('standalone', '-DBUILD_STANDALONE=true');
    assert.notEqual(standalone.status, 0);
    assert.match(standalone.stderr, /missing PROJECTM_PRESETS_DIR/);
  },
);
