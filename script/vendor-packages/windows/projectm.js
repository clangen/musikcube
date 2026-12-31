const { cpSync, readFileSync } = require('node:fs');
const { join } = require('node:path');
const { patchFiles, stagePresets } = require('../shared/projectm');

exports.options = {
  projectm_eval: [
    '-DBUILD_NS_EEL_SHIM=ON',
    '-DCMAKE_DISABLE_FIND_PACKAGE_BISON=ON',
    '-DCMAKE_DISABLE_FIND_PACKAGE_FLEX=ON',
  ],
  /* FindGLEW selects the static archive but leaves the header in DLL import mode.
  refresh the initial flags in existing projectM build trees as well. */
  projectm: [
    '-DENABLE_PLAYLIST=OFF',
    '-DENABLE_SYSTEM_PROJECTM_EVAL=ON',
    '-DGLEW_USE_STATIC_LIBS=ON',
    '-UCMAKE_CXX_FLAGS',
    '-DCMAKE_CXX_FLAGS_INIT=/DGLEW_STATIC',
  ],
  sdl: ['-DSDL_SHARED=OFF', '-DSDL_STATIC=ON', '-DSDL_TEST=OFF', '-DSDL_FORCE_STATIC_VCRT=ON'],
};

exports.patch = function (directory, { root, env, execute }) {
  /* keep git from finding the enclosing musikcube checkout and silently
  skipping every patch. normalize CRLF checkouts to the upstream tarball. */
  for (const patch of patchFiles) {
    const contents = readFileSync(patch, 'utf8').replaceAll('\r\n', '\n');
    execute('patch', 'git.exe', ['apply', '--no-index', '--whitespace=nowarn', '-'], {
      cwd: directory,
      input: contents,
      env: { ...env, GIT_CEILING_DIRECTORIES: root },
    });
  }
  const header = join(directory, 'src/api/include/projectM-4/render_opengl.h');
  if (!readFileSync(header, 'utf8').includes('PROJECTM_HAS_FROZEN_OUTGOING_TRANSITION')) {
    throw new Error('Missing projectM transition patch in ' + header);
  }
};

exports.build = function (config, cmake, stageLib) {
  for (const name of ['glew', 'projectm_eval', 'projectm', 'sdl']) {
    cmake(name, config);
  }
  const debug = config === 'Debug';
  stageLib('projectM-4', debug ? 'libprojectM-4d' : 'libprojectM-4');
  stageLib('projectM-eval', 'projectM_eval');
  stageLib('projectM-eel', 'projectM_ns-eel2');
  stageLib('glew32', 'glew32s');
  stageLib('SDL2', debug ? 'SDL2-staticd' : 'SDL2-static');
};

exports.stage = function (source, stage, stageHeaders) {
  stageHeaders('GL', 'projectM-4', 'projectm-eval', 'SDL2');
  cpSync(source('projectm_imgui'), join(stage.headers, 'projectm-imgui'), { recursive: true });
  stage.presets = join(stage.headers, '..', 'projectM');
  stagePresets(source('projectm_presets'), stage.presets);
};
