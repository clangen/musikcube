const { readFileSync, writeFileSync } = require('fs');
const { join } = require('path');

const ffmpeg = 'ffmpeg-8.0.3';
const ogg = 'libogg-1.3.6';
const vorbis = 'libvorbis-1.3.7';
const opus = 'opus-1.6.1';

exports.packages = {
  ffmpeg: [
    ffmpeg,
    ffmpeg + '.tar.bz2',
    `https://ffmpeg.org/releases/${ffmpeg}.tar.bz2`
  ],
  ogg: [
    ogg,
    ogg + '.tar.gz',
    `https://downloads.xiph.org/releases/ogg/${ogg}.tar.gz`
  ],
  vorbis: [
    vorbis,
    vorbis + '.tar.gz',
    `https://downloads.xiph.org/releases/vorbis/${vorbis}.tar.gz`
  ],
  opus: [
    opus,
    opus + '.tar.gz',
    `https://downloads.xiph.org/releases/opus/${opus}.tar.gz`
  ],
};

const ffmpegOptions = [
  ...require('../ffmpeg-options'),
  '--pkg-config-flags=--static',
  '--enable-rpath',
  '--disable-autodetect',
  '--enable-pthreads',
  '--enable-pic',
  '--disable-libxcb',
  '--disable-libxcb-shm',
  '--disable-libxcb-xfixes',
  '--disable-libxcb-shape',
  '--disable-sdl2',
  '--disable-securetransport',
  '--disable-vaapi',
  '--disable-xlib',
];

const staticCodecOptions = ['--disable-shared', '--enable-static', '--with-pic'];

const codecBuilds = (prefix) => [
  ['ogg', [], ''],
  /* Vorbis enables fast math by default, which can introduce glibc vector-math calls. */
  ['vorbis', ['--with-ogg=' + prefix], ' -fno-fast-math'],
  ['opus', ['--disable-doc', '--disable-extra-programs'], ''],
];

exports.patchVorbisConfigure = function(source) {
  /* libvorbis replaces the caller's CFLAGS on Darwin and adds this obsolete
   * linker option. It was accepted by older Apple linkers, but was removed
   * from the linker shipped with current Command Line Tools. */
  const configure = join(source, 'configure');
  const script = readFileSync(configure, 'utf8');
  const fixed = script.replaceAll(' -force_cpusubtype_ALL', '');
  if (fixed !== script) {
    writeFileSync(configure, fixed);
  }
};

exports.build = function({ sources, out, config, run }) {
  const { env, jobs } = config;
  const codecPrefix = join(out, '..', '..', 'ffmpeg-codecs');
  const codecLib = join(codecPrefix, 'lib');

  /* Restrict codec discovery to the static build, including when cross-compiling. */
  const codecEnv = {
    ...env,
    PKG_CONFIG_PATH: '',
    PKG_CONFIG_LIBDIR: join(codecLib, 'pkgconfig'),
    PKG_CONFIG_SYSROOT_DIR: '',
  };

  /* Build the codec archives before configuring FFmpeg. */
  config.vorbisConfigure?.(sources.vorbis);
  for (const [name, options, cflags] of codecBuilds(codecPrefix)) {
    console.log('Building static ' + name);
    const extra = name === 'opus' ? config.opus ?? [] : [];
    const build = { cwd: sources[name], env: { ...codecEnv, CFLAGS: env.CFLAGS + cflags } };
    run('./configure', [
      '--prefix=' + codecPrefix,
      '--libdir=' + codecLib,
      ...staticCodecOptions,
      ...options,
      ...extra,
      ...config.configure
    ], build);
    run('make', [jobs], build);
    run('make', ['install'], build);
  }

  console.log('Building FFmpeg');
  /* Zig's old glibc stubs can expose sysctl even when the headers omit it. */
  const configurePath = join(sources.ffmpeg, 'configure');
  const configureScript = readFileSync(configurePath, 'utf8');
  const fixedConfigure = configureScript.replace(
    /^check_func +sysctl$/m,
    'check_func_headers sys/sysctl.h sysctl'
  );
  if (fixedConfigure !== configureScript) writeFileSync(configurePath, fixedConfigure);

  const ffmpegEnv = {
    ...codecEnv,
    LDFLAGS: [env.LDFLAGS, '-lm'].filter(Boolean).join(' '),
  };
  const build = { cwd: sources.ffmpeg, env: ffmpegEnv };
  run('./configure', [
    '--prefix=' + out,
    '--pkg-config=' + env.PKG_CONFIG,
    '--extra-ldflags=-L' + codecLib,
    ...ffmpegOptions,
    ...config.ffmpeg
  ], build);
  run('make', [jobs], build);
  run('make', ['install'], build);
};
