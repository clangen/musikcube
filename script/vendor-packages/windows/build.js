const { createHash } = require('node:crypto');
const {
  closeSync,
  copyFileSync,
  cpSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  openSync,
  readFileSync,
  renameSync,
} = require('node:fs');
const { join } = require('node:path');
const run = require('../../shared/run');
const { source: input, verifyArchive } = require('../sources');
const { patchFiles } = require('../shared/projectm');
const projectm = require('./projectm');
const buildOpenSSL = require('./openssl');
const buildMicrohttpd = require('./libmicrohttpd');

const cmakeOptions = [
  '-G',
  'Ninja',
  '-DCMAKE_POLICY_VERSION_MINIMUM=3.5',
  '-DCMAKE_POLICY_DEFAULT_CMP0091=NEW',
  '-DCMAKE_POLICY_DEFAULT_CMP0141=NEW',
  '-DBUILD_SHARED_LIBS=OFF',
  '-DBUILD_TESTING=OFF',
];
const recipes = {
  ogg: ['-DINSTALL_DOCS=OFF'],
  vorbis: [],
  opus: ['-DOPUS_STATIC_RUNTIME=ON', '-DOPUS_INSTALL_PKG_CONFIG_MODULE=ON'],
  zlib: ['-DZLIB_BUILD_TESTING=OFF', '-DZLIB_BUILD_SHARED=OFF', '-DZLIB_BUILD_STATIC=ON'],
  /* keep the debug runtime but silence GME's stdout diagnostics over the TUI. */
  gme: [
    '-DGME_BUILD_EXAMPLES=OFF',
    '-DGME_ENABLE_UBSAN=OFF',
    '-DCMAKE_REQUIRE_FIND_PACKAGE_ZLIB=ON',
    '-UCMAKE_CXX_FLAGS',
    '-DCMAKE_CXX_FLAGS_INIT=/DNDEBUG',
  ],
  taglib: [
    '-DENABLE_STATIC_RUNTIME=ON',
    '-DBUILD_BINDINGS=OFF',
    '-DCMAKE_REQUIRE_FIND_PACKAGE_ZLIB=ON',
  ],
  mpg123: ['-DUSE_MODULES=OFF', '-DBUILD_PROGRAMS=OFF'],
  ...projectm.options,
  curl: require('./curl'),
};

module.exports = function createBuild({
  work,
  env,
  download,
  omitDebugInfo,
  verbose,
  version,
  yasm,
}) {
  const downloads = join(work, 'downloads');
  /* a changed source or patch needs a fresh CMake cache and install tree. */
  const digest = createHash('sha256')
    .update(version)
    .update(JSON.stringify(require('../manifest.json').archives));
  for (const path of patchFiles) {
    digest.update(readFileSync(path));
  }
  const root = join(
    work,
    'msvc-' + digest.digest('hex').slice(0, 12) + (omitDebugInfo ? '-stripped' : ''),
  );
  mkdirSync(downloads, { recursive: true });
  mkdirSync(root, { recursive: true });

  function execute(name, command, args, options = {}) {
    if (verbose) {
      return run(command, args, {
        env,
        stdio: [options.input ? 'pipe' : 'ignore', 'inherit', 'inherit'],
        ...options,
      });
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
      execute('extract-' + name, join(env.SYSTEMROOT, 'System32', 'tar.exe'), [
        '-xf',
        archive(name),
        '-C',
        temp,
        ...options,
      ]);
      if (name === 'projectm') {
        projectm.patch(temp, { root, env, execute });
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
    const options = [
      ...cmakeOptions,
      '-DCMAKE_BUILD_TYPE=' + config,
      '-DCMAKE_INSTALL_PREFIX=' + out,
      '-DCMAKE_PREFIX_PATH=' + out,
      '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded' + (debug ? 'Debug' : ''),
      '-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=' + (omitDebugInfo ? '' : 'Embedded'),
      ...(recipes[name] ?? []),
    ];
    if (name === 'mpg123') {
      directory = join(src, 'ports', 'cmake');
      options.push('-DYASM_ASSEMBLER:FILEPATH=' + yasm);
    }
    if (['libopenmpt', 'lame', 'glew'].includes(name)) {
      directory = join(__dirname, name);
      options.push('-DUPSTREAM:PATH=' + src);
    }
    if (name === 'gme' || name === 'taglib' || name === 'curl') {
      options.push(
        '-DZLIB_LIBRARY:FILEPATH=' + join(out, 'lib', debug ? 'libzsd.lib' : 'libzs.lib'),
        '-DZLIB_INCLUDE_DIR:PATH=' + join(out, 'include'),
      );
    }
    console.log('Building ' + name + ' (' + config + ')');
    execute(key + '-configure', 'cmake.exe', ['-S', directory, '-B', build, ...options]);
    execute(key, 'cmake.exe', ['--build', build, '--target', 'install', '--parallel']);
    built.add(key);
  }

  function buildLibraries(library, stage) {
    const includes = name => library === 'all' || library === name;
    /* the install prefix can contain headers from earlier, unrelated builds. */
    function stageHeaders(...names) {
      for (const name of names) {
        cpSync(join(prefix('Release'), 'include', name), join(stage.headers, name), {
          recursive: true,
        });
      }
    }
    if (library === 'curl') {
      cmake('zlib', 'Release');
      cmake('curl', 'Release');
      stageHeaders('curl');
    } else if (library === 'openssl') {
      buildOpenSSL({ root, env, source, prefix, execute });
      stageHeaders('openssl');
    } else {
      for (const config of ['Release', 'Debug']) {
        const debug = config === 'Debug';
        const suffix = debug ? 'D' : '';
        function stageLib(name, input = name) {
          const path = join(prefix(config), 'lib', input + '.lib');
          /* libmicrohttpd's static project embeds Winsock's import archive. */
          if (
            name !== 'libmicrohttpd' &&
            readFileSync(path).includes(Buffer.from('__IMPORT_DESCRIPTOR_'))
          ) {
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
          buildMicrohttpd(config, { source, prefix, execute });
          cmake('gme', config);
          cmake('taglib', config);
          stageLib('libmicrohttpd');
          stageLib('gme');
          stageLib('tag');
          projectm.build(config, cmake, stageLib);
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
        stageHeaders('gme', 'microhttpd.h', 'taglib', 'utf8cpp');
        projectm.stage(source, stage, stageHeaders);
      }
    }
  }

  return { archive, source, prefix, cmake, execute, buildLibraries };
};
