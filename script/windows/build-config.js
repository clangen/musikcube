const { readFileSync } = require('node:fs');
const { delimiter, join, resolve } = require('node:path');
const root = require('../shared/root');
const run = require('../shared/run');
const { source } = require('../vendor-packages/sources');

const apps = {
  tui: ['musikcube', 'musikcube-cmd'],
  winapi: ['musikcube-winapi'],
  egui: ['musikcube-egui'],
};

const directory = join(root, 'build', 'windows-x64');
const preset = 'windows-x64-msvc';
const buildPresets = { release: 'windows-release', debug: 'windows-debug' };
const vendor = join(root, 'vendor');
const work = join(vendor, '.build');
const portableMsysRoot = join(work, source('msys2').directory, 'msys64');

const ffmpegOptions = [
  ...require('../vendor-packages/shared/ffmpeg-options'),
  '--disable-static',
  '--disable-pthreads',
  '--enable-decoder=pcm_zork',
];

const ffmpegTools = {
  make: 'usr/bin/make.exe',
  pkgconf: 'usr/bin/pkg-config.exe',
  diffutils: 'usr/bin/diff.exe',
  nasm: 'usr/bin/nasm.exe',
};
const yasmPackage = 'mingw-w64-ucrt-x86_64-yasm';

function buildConfiguration(configuration, app = 'all') {
  return {
    directory,
    preset: buildPresets[configuration],
    targets: app === 'all' ? Object.values(apps).flat() : apps[app],
  };
}

function runBatch(command, options) {
  /* use a fixed command line with the batch directory supplied as cwd. */
  return run(process.env.ComSpec ?? 'cmd.exe', ['/d', '/c', command], {
    ...options,
    windowsVerbatimArguments: true,
  });
}

function findVisualStudio() {
  const vswhere = join(
    process.env['ProgramFiles(x86)'],
    'Microsoft Visual Studio',
    'Installer',
    'vswhere.exe',
  );

  const root = run(
    vswhere,
    [
      '-latest',
      '-products',
      '*',
      '-requires',
      'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
      '-property',
      'installationPath',
    ],
    { capture: true },
  ).trim();

  if (!root) {
    throw new Error('Visual Studio x64 C++ Build Tools are required.');
  }

  const auxiliary = join(root, 'VC', 'Auxiliary', 'Build');
  const version = readFileSync(
    join(auxiliary, 'Microsoft.VCToolsVersion.default.txt'),
    'utf8',
  ).trim();
  const native = join(root, 'VC', 'Tools', 'MSVC', version, 'bin', 'Hostx64', 'x64');
  const cmake = join(
    root,
    'Common7',
    'IDE',
    'CommonExtensions',
    'Microsoft',
    'CMake',
    'CMake',
    'bin',
  );

  const ninja = join(cmake, '..', '..', 'Ninja');
  return { version, auxiliary, native, cmake, ninja, dumpbin: join(native, 'dumpbin.exe') };
}

function loadMsvcEnvironment(tools) {
  const output = runBatch('call vcvars64.bat >nul && set', { cwd: tools.auxiliary, capture: true });

  const entries = output.split(/\r?\n/).flatMap(line => {
    const separator = line.indexOf('=');
    return separator > 0
      ? [[line.slice(0, separator).toUpperCase(), line.slice(separator + 1)]]
      : [];
  });

  const env = Object.fromEntries(entries);
  env.PATH = [tools.cmake, tools.ninja, env.PATH].join(delimiter);
  delete env.CMAKE_TOOLCHAIN_FILE;
  delete env.CMAKE_PREFIX_PATH;
  return env;
}

function vendorConfiguration(values) {
  const library = values.library.toLowerCase();
  if (!['all', 'static', 'ffmpeg', 'curl', 'openssl', 'lame', 'libopenmpt'].includes(library)) {
    throw new Error('Unknown library: ' + values.library);
  }

  const tools = findVisualStudio();
  if (values['audit-directory']) {
    return { tools };
  }

  const needsFfmpeg = library === 'all' || library === 'ffmpeg';
  const reuse = needsFfmpeg && values['ffmpeg-install'] ? resolve(values['ffmpeg-install']) : null;
  const portable = !values['msys-root'];
  const root = portable ? portableMsysRoot : resolve(values['msys-root']);

  /* mpg123 needs Yasm even when reusing FFmpeg. MSYS2 ships it in
  the UCRT64 repository, outside the MSYS tools used by FFmpeg. */
  const packages = needsFfmpeg && !reuse ? { ...ffmpegTools } : {};
  if (library === 'all' || library === 'libopenmpt') {
    packages[yasmPackage] = 'ucrt64/bin/yasm.exe';
  }
  const msys = Object.keys(packages).length ? { root, portable, packages } : undefined;
  const env = loadMsvcEnvironment(tools);
  const yasm = packages[yasmPackage] && join(root, packages[yasmPackage]);
  return { library, tools, env, needsFfmpeg, reuse, msys, yasm };
}

function sdkConfiguration(build) {
  return {
    runtime: join(build, 'runtime'),
    cmake: ['--preset', preset],
    targets: ['musikcore', 'musikcube_runtime'],
    jobs: '6',
  };
}

module.exports = {
  name: 'windows',
  apps,
  modes: [],
  directory,
  preset,
  vendor,
  work,
  ffmpegOptions,
  findVisualStudio,
  buildConfiguration,
  vendorConfiguration,
  sdkConfiguration,
};
