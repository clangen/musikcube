const { createHash } = require('node:crypto');
const { closeSync, copyFileSync, cpSync, existsSync, mkdirSync, mkdtempSync, openSync, readFileSync,
  renameSync, writeFileSync } = require('node:fs');
const { join } = require('node:path');
const run = require('../../run');
const { source: input, verifyArchive } = require('../sources');
const sanitizePresets = require('../unix/sanitize-projectm-presets');
const { patches } = require('../unix/projectm');

const cmakeOptions = [
  '-G', 'Ninja', '-DCMAKE_POLICY_VERSION_MINIMUM=3.5',
  '-DCMAKE_POLICY_DEFAULT_CMP0091=NEW', '-DCMAKE_POLICY_DEFAULT_CMP0141=NEW',
  '-DBUILD_SHARED_LIBS=OFF', '-DBUILD_TESTING=OFF',
];
const recipes = {
  ogg: ['-DINSTALL_DOCS=OFF'],
  vorbis: [],
  opus: ['-DOPUS_STATIC_RUNTIME=ON', '-DOPUS_INSTALL_PKG_CONFIG_MODULE=ON'],
  zlib: ['-DZLIB_BUILD_TESTING=OFF', '-DZLIB_BUILD_SHARED=OFF', '-DZLIB_BUILD_STATIC=ON'],
  /* keep the debug runtime but silence GME's stdout diagnostics over the TUI. */
  gme: ['-DGME_BUILD_EXAMPLES=OFF', '-DGME_ENABLE_UBSAN=OFF', '-DCMAKE_REQUIRE_FIND_PACKAGE_ZLIB=ON',
    '-UCMAKE_CXX_FLAGS', '-DCMAKE_CXX_FLAGS_INIT=/DNDEBUG'],
  taglib: ['-DENABLE_STATIC_RUNTIME=ON', '-DBUILD_BINDINGS=OFF', '-DCMAKE_REQUIRE_FIND_PACKAGE_ZLIB=ON'],
  mpg123: ['-DUSE_MODULES=OFF', '-DBUILD_PROGRAMS=OFF'],
  projectm_eval: ['-DBUILD_NS_EEL_SHIM=ON', '-DCMAKE_DISABLE_FIND_PACKAGE_BISON=ON',
    '-DCMAKE_DISABLE_FIND_PACKAGE_FLEX=ON'],
  /* FindGLEW selects the static archive but leaves the header in DLL import mode.
  refresh the initial flags in existing projectM build trees as well. */
  projectm: ['-DENABLE_PLAYLIST=OFF', '-DENABLE_SYSTEM_PROJECTM_EVAL=ON', '-DGLEW_USE_STATIC_LIBS=ON',
    '-UCMAKE_CXX_FLAGS', '-DCMAKE_CXX_FLAGS_INIT=/DGLEW_STATIC'],
  sdl: ['-DSDL_SHARED=OFF', '-DSDL_STATIC=ON', '-DSDL_TEST=OFF', '-DSDL_FORCE_STATIC_VCRT=ON'],
  curl: ['-DBUILD_SHARED_LIBS=ON', '-DBUILD_CURL_EXE=OFF', '-DCURL_STATIC_CRT=ON',
    '-DCURL_USE_SCHANNEL=ON', '-DCURL_USE_OPENSSL=OFF', '-DCURL_USE_LIBPSL=OFF',
    '-DCURL_BROTLI=OFF', '-DCURL_ZSTD=OFF', '-DUSE_NGHTTP2=OFF', '-DCURL_USE_LIBSSH2=OFF'],
};

module.exports = function createBuild({ work, env, download, omitDebugInfo, verbose, version, yasm }) {
  const downloads = join(work, 'downloads');
  const patchFiles = patches.map(name => join(__dirname, '..', 'unix', 'patches', name));
  /* a changed source or patch needs a fresh CMake cache and install tree. */
  const digest = createHash('sha256').update(version).update(JSON.stringify(require('../manifest.json').archives));
  for (const path of patchFiles) {
    digest.update(readFileSync(path));
  }
  const root = join(work, 'msvc-' + digest.digest('hex').slice(0, 12) + (omitDebugInfo ? '-stripped' : ''));
  mkdirSync(downloads, { recursive: true });
  mkdirSync(root, { recursive: true });

  function execute(name, command, args, options = {}) {
    if (verbose) {
      return run(command, args, { env, stdio: [options.input ? 'pipe' : 'ignore', 'inherit', 'inherit'], ...options });
    }
    const log = join(root, name + '.log');
    const fd = openSync(log, 'w');
    try {
      run(command, args, { env, stdio: [options.input ? 'pipe' : 'ignore', fd, fd], ...options });
    } catch (error) {
      console.error(readFileSync(log, 'utf8').trim().split(/\r?\n/).slice(-30).join('\n'));
      throw new Error(error.message + '\nSee ' + log);
    } finally {
      closeSync(fd);
    }
  }

  function archive(name) {
    const { file, url, sha256 } = input(name);
    const path = join(downloads, file);
    const cached = existsSync(path);
    const pending = cached ? path : path + '.part';
    if (!cached) {
      download(url, pending);
    }
    verifyArchive(pending, sha256);
    if (!cached) {
      renameSync(pending, path);
    }
    return path;
  }

  function source(name) {
    const path = join(root, 'src-' + name);
    if (!existsSync(path)) {
      const temp = mkdtempSync(join(root, 'extract-'));
      const options = ['perl', 'jom'].includes(name) ? [] : ['--strip-components', '1'];
      if (name === 'sdl') {
        options.push('--exclude', '*/android-project-ant');
      }
      execute('extract-' + name, join(env.SYSTEMROOT, 'System32', 'tar.exe'),
        ['-xf', archive(name), '-C', temp, ...options]);
      if (name === 'projectm') {
        /* keep git from finding the enclosing musikcube checkout and silently
        skipping every patch. normalize CRLF checkouts to the upstream tarball. */
        for (const patch of patchFiles) {
          const contents = readFileSync(patch, 'utf8').replaceAll('\r\n', '\n');
          execute('patch', 'git.exe', ['apply', '--no-index', '--whitespace=nowarn', '-'], {
            cwd: temp, input: contents, env: { ...env, GIT_CEILING_DIRECTORIES: root },
          });
        }
        const header = join(temp, 'src/api/include/projectM-4/render_opengl.h');
        if (!readFileSync(header, 'utf8').includes('PROJECTM_HAS_FROZEN_OUTGOING_TRANSITION')) {
          throw new Error('Missing projectM transition patch in ' + header);
        }
      }
      renameSync(temp, path);
    }
    return path;
  }

  function prefix(config) {
    return join(root, config, 'install');
  }

  const built = new Set();
  function cmake(name, config) {
    const key = name + '-' + config;
    if (built.has(key)) {
      return;
    }
    const src = source(name);
    const build = join(root, config, name);
    const out = prefix(config);
    const debug = config === 'Debug';
    let directory = src;
    const options = [...cmakeOptions, '-DCMAKE_BUILD_TYPE=' + config, '-DCMAKE_INSTALL_PREFIX=' + out,
      '-DCMAKE_PREFIX_PATH=' + out, '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded' + (debug ? 'Debug' : ''),
      '-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=' + (omitDebugInfo ? '' : 'Embedded'),
      ...(recipes[name] ?? [])];
    if (name === 'mpg123') {
      directory = join(src, 'ports', 'cmake');
      options.push('-DYASM_ASSEMBLER:FILEPATH=' + yasm);
    }
    if (['libopenmpt', 'lame', 'glew'].includes(name)) {
      directory = join(__dirname, name);
      options.push('-DUPSTREAM:PATH=' + src);
    }
    if (name === 'gme' || name === 'taglib' || name === 'curl') {
      options.push('-DZLIB_LIBRARY:FILEPATH=' + join(out, 'lib', debug ? 'libzsd.lib' : 'libzs.lib'),
        '-DZLIB_INCLUDE_DIR:PATH=' + join(out, 'include'));
    }
    console.log('Building ' + name + ' (' + config + ')');
    execute(key + '-configure', 'cmake.exe', ['-S', directory, '-B', build, ...options]);
    execute(key, 'cmake.exe', ['--build', build, '--target', 'install', '--parallel']);
    built.add(key);
  }

  function openssl() {
    const out = prefix('Release');
    const cwd = join(root, 'Release', 'openssl');
    mkdirSync(cwd, { recursive: true });
    const perl = join(source('perl'), 'perl', 'bin');
    const jom = join(source('jom'), 'jom.exe');
    /* shared OpenSSL defaults to /MD. MSVC appends _CL_ after makefile flags. */
    const options = { cwd, env: { ...env, PATH: [perl, source('nasm'), env.PATH].join(';'), _CL_: '/MT /FS', LC_ALL: 'C' } };
    console.log('Building OpenSSL');
    execute('openssl-configure', 'perl.exe', [join(source('openssl'), 'Configure'),
      'VC-WIN64A', 'shared', 'no-tests', 'no-docs', 'no-apps', 'no-module',
      '--prefix=' + out, '--libdir=lib'], options);
    execute('openssl', jom, ['build_libs'], options);
    execute('openssl-install', 'nmake.exe', ['install_dev', 'install_runtime_libs'], options);
  }

  function microhttpd(config) {
    const cwd = join(source('libmicrohttpd'), 'w32', 'VS-Any-Version');
    console.log('Building libmicrohttpd (' + config + ')');
    execute('libmicrohttpd-' + config, 'msbuild.exe', [
      'libmicrohttpd.vcxproj', '/nologo', '/v:minimal', '/p:SolutionDir=' + cwd + '/',
      '/p:Platform=x64', '/p:Configuration=' + config + '-static', '/p:WholeProgramOptimization=false',
    ], { cwd });
    const out = join(cwd, 'Output', 'x64');
    const file = config === 'Debug' ? 'libmicrohttpd_d.lib' : 'libmicrohttpd.lib';
    copyFileSync(join(out, file), join(prefix(config), 'lib', 'libmicrohttpd.lib'));
    copyFileSync(join(out, 'microhttpd.h'), join(prefix(config), 'include', 'microhttpd.h'));
  }

  function buildLibraries(library, stage) {
    const includes = name => library === 'all' || library === name;
    /* the install prefix can contain headers from earlier, unrelated builds. */
    function stageHeaders(...names) {
      for (const name of names) {
        cpSync(join(prefix('Release'), 'include', name), join(stage.headers, name), { recursive: true });
      }
    }
    if (library === 'curl') {
      cmake('zlib', 'Release');
      cmake('curl', 'Release');
      stageHeaders('curl');
    } else if (library === 'openssl') {
      openssl();
      stageHeaders('openssl');
    } else {
      for (const config of ['Release', 'Debug']) {
        const debug = config === 'Debug';
        const suffix = debug ? 'D' : '';
        function stageLib(name, input = name) {
          const path = join(prefix(config), 'lib', input + '.lib');
          /* libmicrohttpd's static project embeds Winsock's import archive. */
          if (name !== 'libmicrohttpd' && readFileSync(path).includes(Buffer.from('__IMPORT_DESCRIPTOR_'))) {
            throw new Error('Expected a static archive, found an import library: ' + path);
          }
          copyFileSync(path, join(stage.lib, name + suffix + '.lib'));
        }
        if (includes('lame')) {
          cmake('lame', config);
          stageLib('libmp3lame');
        }
        if (includes('static') || includes('libopenmpt')) {
          cmake('zlib', config);
          stageLib('zlibstatic', debug ? 'libzsd' : 'libzs');
        }
        if (includes('libopenmpt')) {
          for (const name of ['ogg', 'vorbis', 'mpg123', 'libopenmpt']) {
            cmake(name, config);
          }
          stageLib('libopenmpt', 'openmpt');
          stageLib('mpg123', 'libmpg123');
          for (const name of ['ogg', 'vorbis', 'vorbisfile']) {
            stageLib(name);
          }
        }
        if (includes('static')) {
          microhttpd(config);
          for (const name of ['gme', 'taglib', 'glew', 'projectm_eval', 'projectm', 'sdl']) {
            cmake(name, config);
          }
          stageLib('libmicrohttpd');
          stageLib('gme');
          stageLib('tag');
          stageLib('projectM-4', debug ? 'libprojectM-4d' : 'libprojectM-4');
          stageLib('projectM-eval', 'projectM_eval');
          stageLib('projectM-eel', 'projectM_ns-eel2');
          stageLib('glew32', 'glew32s');
          stageLib('SDL2', debug ? 'SDL2-staticd' : 'SDL2-static');
        }
      }
      if (includes('lame')) {
        stageHeaders('lame');
      }
      if (includes('static') || includes('libopenmpt')) {
        stageHeaders('zlib.h', 'zconf.h');
      }
      if (includes('libopenmpt')) {
        stageHeaders('libopenmpt', 'ogg', 'vorbis', 'mpg123.h', 'fmt123.h', 'out123.h', 'syn123.h');
      }
      if (includes('static')) {
        stageHeaders('GL', 'gme', 'microhttpd.h', 'projectM-4', 'projectm-eval', 'SDL2', 'taglib', 'utf8cpp');
        cpSync(source('projectm_imgui'), join(stage.headers, 'projectm-imgui'), { recursive: true });
        stage.presets = join(stage.headers, '..', 'projectM');
        cpSync(join(source('projectm_presets'), 'resources', 'Milkdrop2', 'presets'),
          stage.presets, { recursive: true });
        sanitizePresets(stage.presets);
        writeFileSync(join(stage.presets, 'README.md'),
          'Milkdrop2 presets from https://github.com/clangen/milkdrop2-musikcube, revision ' + input('projectm_presets').version + '.\n');
      }
    }
  }

  return { archive, source, prefix, cmake, execute, buildLibraries };
};
