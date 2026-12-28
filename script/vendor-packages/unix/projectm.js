const { cpSync, mkdirSync, readFileSync, rmSync, writeFileSync } = require('node:fs');
const { join } = require('node:path');
const buildCmake = require('./build-with-cmake');
const sanitizePresets = require('./sanitize-projectm-presets');

exports.packages = require('../sources').packages(
  'projectm', 'projectm_eval', 'sdl', 'projectm_imgui', 'projectm_presets',
  ...(process.platform === 'darwin' ? [] : ['projectm_wayland_scanner']),
);
const presetsRevision = exports.packages.projectm_presets.version;

/* keep the engine static inside the optional plugin/helper. playback does not
need SDL audio, and the app supplies its own preset selection controls. */
const configureOptions = [
  '-DCMAKE_BUILD_TYPE=Release',
  '-DBUILD_SHARED_LIBS=OFF',
  '-DBUILD_TESTING=OFF',
  '-DENABLE_PLAYLIST=OFF',
  '-DENABLE_SYSTEM_PROJECTM_EVAL=OFF',
  '-DCMAKE_POSITION_INDEPENDENT_CODE=ON',
  '-DOPENGL_GL_PREFERENCE=LEGACY',
];

/* these patches come from https://github.com/johnneerdael/ProjectM-Android.
apply them to fresh vendor sources in this order: transition/shader state, float
parsing, translation cache, shapes. 0003 omits a change already present in
projectM 4.1.8. */
const patches = [
  'projectm-4.1.8-0002-render-target-resize-program-cache-shader-state.patch',
  'projectm-4.1.8-0003-hlslparser-classic-locale.patch',
  'projectm-4.1.8-0005-cache-translated-preset-shaders.patch',
  'projectm-4.1.8-custom-shapes.patch',
  'projectm-4.1.8-animate-outgoing-snapshot.patch',
];

exports.patches = patches;

/* compile Dear ImGui with the plugin so its C++ ABI stays inside that binary. */
const imguiFiles = [
  'imgui.cpp',
  'imgui_draw.cpp',
  'imgui_tables.cpp',
  'imgui_widgets.cpp',
  'imgui.h',
  'imgui_internal.h',
  'imconfig.h',
  'imstb_rectpack.h',
  'imstb_textedit.h',
  'imstb_truetype.h',
  'LICENSE.txt',
  'backends/imgui_impl_opengl3.cpp',
  'backends/imgui_impl_opengl3.h',
  'backends/imgui_impl_opengl3_loader.h',
  'backends/imgui_impl_sdl2.cpp',
  'backends/imgui_impl_sdl2.h',
];

const sdlOptions = [
  '-DCMAKE_BUILD_TYPE=Release',
  '-DSDL_SHARED=OFF',
  '-DSDL_STATIC=ON',
  '-DSDL_STATIC_PIC=ON',
  '-DSDL_TEST=OFF',
  '-DSDL_AUDIO=OFF',
  '-DSDL_JOYSTICK=OFF',
  '-DSDL_HAPTIC=OFF',
  '-DSDL_SENSOR=OFF',
  '-DSDL_VULKAN=OFF',
  '-DSDL_WAYLAND_LIBDECOR=OFF',
];

exports.build = function(context) {
  console.log('Building projectM');

  const { sources, out, config, run } = context;
  const buildOptions = { env: config.env };

  /* fail here if a new projectM version no longer accepts a patch, rather than
  silently shipping a build with only some of the intended changes. */
  for (const patch of patches) {
    run('patch', ['--batch', '-p1', '-i', join(__dirname, 'patches', patch)], {
      cwd: sources.projectm,
      env: config.env,
    });
  }

  /* release archives omit this submodule; supply the pinned evaluator source. */
  const evalDirectory = join(sources.projectm, 'vendor/projectm-eval');
  rmSync(evalDirectory, { recursive: true, force: true });
  cpSync(sources.projectm_eval, evalDirectory, { recursive: true });

  const presets = join(out, 'share/projectM');
  rmSync(presets, { recursive: true, force: true });
  cpSync(join(sources.projectm_presets, 'resources/Milkdrop2/presets'), presets, { recursive: true });
  sanitizePresets(presets);
  writeFileSync(join(presets, 'README.md'),
    `Milkdrop2 presets from https://github.com/clangen/milkdrop2-musikcube, revision ${presetsRevision}.\n`);

  const imgui = join(out, 'include/projectm-imgui');
  mkdirSync(join(imgui, 'backends'), { recursive: true });

  for (const file of imguiFiles) {
    cpSync(join(sources.projectm_imgui, file), join(imgui, file));
  }

  /* keep fullscreen pointer coordinates in window points, matching the controls. */
  run('patch', [
    '--batch', '-p1', '-i',
    join(__dirname, 'patches/imgui-1.91.9b-fullscreen-mouse.patch'),
  ], { cwd: imgui, env: config.env });

  const sdlSource = sources.sdl;
  /* Cocoa can stop delivering vsync when a Mac locks. keep the visualizer
  responsive to audio and shutdown while its display link is suspended. */
  if (process.platform === 'darwin') {
    run('patch', ['--batch', '-p1', '-i', join(__dirname, 'patches/sdl2-2.30.11-cocoa-swap-timeout.patch')],
      { cwd: sdlSource, env: config.env });
  }
  const sdlBuild = join(sdlSource, 'build');
  mkdirSync(sdlBuild, { recursive: true });

  /* the protocol generator runs on the build machine, even when SDL targets
  another architecture. use the host compiler and host libraries for it. */
  const scannerOptions = [];
  if (process.platform !== 'darwin') {
    const scannerSource = join(sources.projectm_wayland_scanner, 'src');
    const scanner = join(sdlBuild, 'wayland-scanner');
    const { version } = exports.packages.projectm_wayland_scanner;
    const [major, minor, micro] = version.split('.');

    writeFileSync(join(sdlBuild, 'wayland-version.h'), [
      '#define WAYLAND_VERSION_MAJOR ' + major,
      '#define WAYLAND_VERSION_MINOR ' + minor,
      '#define WAYLAND_VERSION_MICRO ' + micro,
      '#define WAYLAND_VERSION "' + version + '"',
      '',
    ].join('\n'));

    run('cc', [
      '-std=gnu11',
      '-I' + sdlBuild,
      '-I' + scannerSource,
      join(scannerSource, 'scanner.c'),
      join(scannerSource, 'wayland-util.c'),
      '-lexpat',
      '-o', scanner,
    ], { env: process.env });

    scannerOptions.push('-DWAYLAND_SCANNER=' + scanner);
  }

  run('cmake', [
    ...config.cmake,
    '-S', sdlSource,
    '-B', sdlBuild,
    '-DCMAKE_INSTALL_PREFIX=' + out,
    ...scannerOptions,
    ...sdlOptions,
  ], buildOptions);

  /* SDL can silently disable a backend when headers are missing. require both
  Linux window systems so the packaged visualizer works on either desktop. */
  if (process.platform !== 'darwin') {
    const sdlConfig = readFileSync(join(sdlBuild, 'SDL_config.h.intermediate'), 'utf8');
    if (!sdlConfig.includes('#define SDL_VIDEO_DRIVER_X11 1') ||
        !sdlConfig.includes('#define SDL_VIDEO_DRIVER_WAYLAND 1')) {
      throw new Error('SDL must be built with both X11 and Wayland support');
    }

    /* discard generated protocols that may belong to an earlier configuration. */
    const protocols = join(sdlBuild, 'wayland-generated-protocols');
    rmSync(protocols, { recursive: true, force: true });
    mkdirSync(protocols, { recursive: true });
  }

  run('cmake', ['--build', sdlBuild, '--parallel', config.jobs.slice(2)], buildOptions);
  run('cmake', ['--install', sdlBuild], buildOptions);

  buildCmake(context, 'projectm', configureOptions);
};
