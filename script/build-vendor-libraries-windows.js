const run = require('./run');
const {
  copyFileSync, cpSync, existsSync, mkdirSync, mkdtempSync,
  readFileSync, readdirSync, realpathSync, renameSync, rmSync, unlinkSync,
} = require('node:fs');
const { delimiter, dirname, extname, join, resolve } = require('node:path');
const { parseArgs } = require('node:util');
const retryDownload = require('./retry-download');
const { source } = require('./vendor-packages/sources');
const createBuild = require('./vendor-packages/windows/build');

const script = __dirname;
const support = join(script, 'vendor-packages', 'windows');
const vendor = join(script, '..', 'vendor');
const work = join(vendor, '.build');
const portableMsysRoot = join(work, source('msys2').directory, 'msys64');

const ffmpegOptions = [
  ...require('./vendor-packages/ffmpeg-options'),
  '--disable-static',
  '--disable-pthreads',
  '--enable-decoder=pcm_zork',
];

const sharedLibraries = {
  curl: [['libcurl', 'libcurl', 'libcurl_imp', 'curl']],
  openssl: [['openssl', 'libssl', 'ssl'], ['openssl', 'libcrypto', 'crypto']],
};

function runBatch(command, options) {
  // Use a fixed command line. The path to the batch file is supplied as cwd.
  return run(process.env.ComSpec ?? 'cmd.exe', ['/d', '/c', command], {
    ...options, windowsVerbatimArguments: true,
  });
}

function findVisualStudio() {
  const vswhere = join(process.env['ProgramFiles(x86)'], 'Microsoft Visual Studio', 'Installer', 'vswhere.exe');

  const root = run(vswhere, [
    '-latest', '-products', '*', '-requires',
    'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath',
  ], { capture: true }).trim();

  if (!root) throw new Error('Visual Studio x64 C++ Build Tools are required.');

  const auxiliary = join(root, 'VC', 'Auxiliary', 'Build');
  const version = readFileSync(join(auxiliary, 'Microsoft.VCToolsVersion.default.txt'), 'utf8').trim();
  const native = join(root, 'VC', 'Tools', 'MSVC', version, 'bin', 'Hostx64', 'x64');
  const cmake = join(root, 'Common7', 'IDE', 'CommonExtensions', 'Microsoft', 'CMake', 'CMake', 'bin');

  const ninja = join(cmake, '..', '..', 'Ninja');
  return { version, auxiliary, native, cmake, ninja, dumpbin: join(native, 'dumpbin.exe') };
}

function loadMsvcEnvironment(tools) {
  const output = runBatch('call vcvars64.bat >nul && set', { cwd: tools.auxiliary, capture: true });

  const entries = output.split(/\r?\n/).flatMap(line => {
    const separator = line.indexOf('=');
    return separator > 0 ? [[line.slice(0, separator).toUpperCase(), line.slice(separator + 1)]] : [];
  });

  const env = Object.fromEntries(entries);
  env.PATH = [tools.cmake, tools.ninja, env.PATH].join(delimiter);
  delete env.CMAKE_TOOLCHAIN_FILE;
  delete env.CMAKE_PREFIX_PATH;
  return env;
}

function download(url, path) {
  retryDownload(() => run(join(process.env.SystemRoot, 'System32', 'curl.exe'), [
    '--fail', '--silent', '--show-error', '--location', '--output', path, url,
  ]));
}

const ffmpegTools = {
  make: 'usr/bin/make.exe',
  pkgconf: 'usr/bin/pkg-config.exe',
  diffutils: 'usr/bin/diff.exe',
  nasm: 'usr/bin/nasm.exe',
};
const yasmPackage = 'mingw-w64-ucrt-x86_64-yasm';

function missingMsysTools(root, packages) {
  return ['usr/bin/bash.exe', ...Object.values(packages)]
    .filter(tool => !existsSync(join(root, tool)));
}

function provisionMsys2(root, portable, builder, packages) {
  const missing = missingMsysTools(root, packages);

  if (!missing.length) return;
  if (!portable) throw new Error('MSYS2 tools missing under ' + root + ': ' + missing.join(', '));

  const bash = join(root, 'usr', 'bin', 'bash.exe');
  if (!existsSync(bash)) {
    const archive = builder.archive('msys2');
    const extraction = mkdtempSync(join(work, 'msys2-extract-'));
    run(join(process.env.SystemRoot, 'System32', 'tar.exe'), ['-xf', archive, '-C', extraction]);

    if (!existsSync(join(extraction, 'msys64', 'usr', 'bin', 'bash.exe'))) {
      throw new Error('Unexpected layout in ' + archive);
    }
    renameSync(extraction, dirname(root));
  }

  run(bash, ['--login', '-c', [
    "trap 'gpgconf --homedir /etc/pacman.d/gnupg --kill all' EXIT",
    'pacman -Sy --noconfirm --needed msys2-keyring && ' +
      'pacman -S --noconfirm --needed ' + Object.keys(packages).join(' '),
  ].join('; ')], {
    env: { ...process.env, MSYSTEM: 'MSYS', CHERE_INVOKING: '1', MSYS2_PATH_TYPE: 'minimal' },
  });

  const stillMissing = missingMsysTools(root, packages);
  if (stillMissing.length) throw new Error('Portable MSYS2 is missing ' + stillMissing.join(', '));
}

function buildFfmpeg(builder, msys, tools, env) {
  for (const name of ['ogg', 'vorbis', 'opus']) {
    builder.cmake(name, 'Release');
  }
  const installed = builder.prefix('Release');
  const source = builder.source('ffmpeg');
  console.log('Building FFmpeg');
  const build = mkdtempSync(join(work, 'ffmpeg-stage-'));
  const install = join(build, 'install');
  mkdirSync(install);

  const bin = join(msys, 'usr', 'bin');
  builder.execute('ffmpeg', join(bin, 'bash.exe'), [
    join(support, 'build-ffmpeg.sh'), source, install, installed, build, tools.native,
    ...ffmpegOptions,
  ], { env: { ...env, PATH: bin + delimiter + env.PATH } });

  return install;
}

function mkdir(path) {
  mkdirSync(path, { recursive: true });
  return path;
}

function stageShared(stage, dumpbin, prefix, [group, name, ...aliases]) {
  const candidates = [name, ...aliases].flatMap(candidate =>
    ['lib', 'bin'].map(directory => join(prefix, directory, candidate + '.lib')));
  const library = candidates.find(existsSync);
  if (!library) throw new Error('Missing import library for ' + name + ' under ' + prefix);

  const output = run(dumpbin, ['/headers', library], { capture: true });
  const dlls = [...new Set([...output.matchAll(/DLL name\s*:\s*(\S+\.dll)/gi)].map(match => match[1]))];
  if (dlls.length !== 1) throw new Error('Expected one DLL in ' + library);

  copyFileSync(join(prefix, 'bin', dlls[0]), join(mkdir(join(stage.dll, group)), dlls[0]));
  copyFileSync(library, join(stage.lib, name + '.lib'));
}

function stageBundle(builder, ffmpeg, library, dumpbin) {
  const dir = mkdtempSync(join(work, 'stage-'));
  const stage = {
    headers: mkdir(join(dir, 'include')),
    lib: mkdir(join(dir, 'win64', 'lib')),
    dll: mkdir(join(dir, 'win64', 'dll')),
  };

  if (library !== 'ffmpeg') {
    builder.buildLibraries(library, stage);
    for (const spec of sharedLibraries[library] ?? []) {
      stageShared(stage, dumpbin, builder.prefix('Release'), spec);
    }
  }
  if (ffmpeg) {
    for (const name of ['avcodec', 'avformat', 'avutil', 'swresample']) {
      stageShared(stage, dumpbin, ffmpeg, ['ffmpeg', name + '-musikcube', name]);
    }
    cpSync(join(ffmpeg, 'include'), stage.headers, { recursive: true });
  }
  return stage;
}

function binariesIn(directory) {
  return readdirSync(directory, { withFileTypes: true }).flatMap(entry => {
    const path = join(directory, entry.name);
    if (entry.isDirectory()) return binariesIn(path);
    return entry.isFile() && ['.dll', '.exe'].includes(extname(entry.name).toLowerCase()) ? [path] : [];
  });
}

function auditImports(dumpbin, directory) {
  const binaries = binariesIn(directory);
  if (!binaries.length) throw new Error('No Windows binaries in ' + directory);

  const failures = [];
  const forbidden = /^\s*((?:msys-|cyg|libgcc|libstdc\+\+|libwinpthread|libssp|libunwind|libc\+\+|vcruntime|msvcp|msvcr\d|concrt|ucrtbase|api-ms-win-crt)[\w+.-]*\.dll)\s*$/gim;
  for (const binary of binaries) {
    if (!/8664 machine/.test(run(dumpbin, ['/headers', binary], { capture: true }))) {
      failures.push(binary + ': expected x64');
    }
    const imports = run(dumpbin, ['/dependents', binary], { capture: true });
    for (const match of imports.matchAll(forbidden)) failures.push(binary + ': ' + match[1]);
  }

  if (failures.length) throw new Error('Bundle failed its architecture or runtime check:\n' + failures.join('\n'));
  console.log('Checked ' + binaries.length + ' x64 binaries in ' + directory + '.');
}

function publishBundle(stage) {
  cpSync(stage.headers, join(vendor, 'include'), { recursive: true });
  cpSync(stage.lib, join(vendor, 'win64', 'lib'), { recursive: true });
  if (stage.presets) {
    const target = join(vendor, 'share', 'projectM');
    rmSync(target, { recursive: true, force: true });
    cpSync(stage.presets, target, { recursive: true });
  }

  for (const group of readdirSync(stage.dll)) {
    const source = join(stage.dll, group);
    const target = join(vendor, 'win64', 'dll', group);
    cpSync(source, target, { recursive: true });

    const expected = new Set(readdirSync(source).map(name => name.toLowerCase()));
    for (const entry of readdirSync(target, { withFileTypes: true })) {
      if (entry.isFile() && /\.dll$/i.test(entry.name) && !expected.has(entry.name.toLowerCase())) {
        unlinkSync(join(target, entry.name));
      }
    }
  }

  console.log('Windows vendor libraries staged under ' + vendor + '.');
}

function cleanWorkDirectory() {
  const expected = join(realpathSync(join(script, '..')), 'vendor', '.build');
  const target = realpathSync(work);
  if (target !== expected) {
    throw new Error('Bundle published. Refusing to remove a redirected work directory: ' + target);
  }

  try {
    rmSync(target, { recursive: true, maxRetries: 3, retryDelay: 200 });
  } catch (error) {
    throw new Error('Bundle published, but cleanup failed: ' + error.message);
  }

  console.log('Removed build tools, downloads, and caches from ' + target + '.');
}

function main() {
  const { values } = parseArgs({
    options: {
      library: { type: 'string', default: 'all' },
      'msys-root': { type: 'string' },
      'ffmpeg-install': { type: 'string' },
      preflight: { type: 'boolean' },
      'audit-directory': { type: 'string' },
      'clean-work': { type: 'boolean' },
      'no-debug-info': { type: 'boolean' },
      verbose: { type: 'boolean' },
      help: { type: 'boolean', short: 'h' },
    },
  });

  if (values.help) {
    console.log([
      'Usage: node script/build-vendor-libraries.js [options]',
      '  --library <all|curl|openssl|lame|libopenmpt|ffmpeg|static>  (curl and openssl are optional)',
      '  --msys-root <path>       Use an existing MSYS2 installation',
      '  --ffmpeg-install <path>  Stage a completed FFmpeg installation',
      '  --preflight              Check tools without downloading or building',
      '  --audit-directory <path> Check an existing set of Windows binaries',
      '  --clean-work             Remove vendor/.build/ after publishing',
      '  --no-debug-info          Omit embedded debug information from static libraries',
      '  --verbose                Stream compiler and build tool output',
    ].join('\n'));
    return;
  }

  if (process.platform !== 'win32') throw new Error('This entry point builds Windows vendor libraries.');

  const library = values.library.toLowerCase();
  if (!['all', 'static', 'ffmpeg', 'curl', 'openssl', 'lame', 'libopenmpt'].includes(library)) {
    throw new Error('Unknown library: ' + values.library);
  }

  /* Audit and preflight can exit before provisioning build tools. */
  const tools = findVisualStudio();
  if (values['audit-directory']) {
    auditImports(tools.dumpbin, resolve(values['audit-directory']));
    return;
  }

  const needsFfmpeg = library === 'all' || library === 'ffmpeg';
  const reuse = needsFfmpeg && values['ffmpeg-install'] ? resolve(values['ffmpeg-install']) : null;
  const portable = !values['msys-root'];
  const msys = portable ? portableMsysRoot : resolve(values['msys-root']);

  /* mpg123 needs Yasm even when reusing FFmpeg. MSYS2 ships it in
  the UCRT64 repository, outside the MSYS tools used by FFmpeg. */
  const packages = needsFfmpeg && !reuse ? { ...ffmpegTools } : {};
  if (library === 'all' || library === 'libopenmpt') {
    packages[yasmPackage] = 'ucrt64/bin/yasm.exe';
  }
  const needsMsys = Object.keys(packages).length > 0;
  const env = loadMsvcEnvironment(tools);
  if (values.preflight) {
    console.log('Visual Studio x64 tools: ' + tools.native);
    for (const command of ['git.exe', 'cmake.exe', 'ninja.exe']) {
      console.log(command + ' ' + run(command, ['--version'], { env, capture: true }).split(/\r?\n/)[0]);
    }
    if (needsMsys) {
      const missing = missingMsysTools(msys, packages);
      if (missing.length && !portable) throw new Error('Missing MSYS2 tools: ' + missing.join(', '));
      console.log((missing.length ? 'MSYS2 will be provisioned under ' : 'MSYS2 build tools: ') + msys);
    }
    return;
  }

  const omitDebugInfo = values['no-debug-info'];
  const yasm = packages[yasmPackage] && join(msys, packages[yasmPackage]);
  const builder = createBuild({
    work, env, download, omitDebugInfo, verbose: values.verbose, version: tools.version, yasm,
  });

  if (needsMsys) {
    provisionMsys2(msys, portable, builder, packages);
  }
  if (yasm) {
    builder.execute('yasm-version', yasm, ['--version']);
  }

  const ffmpeg = needsFfmpeg ? reuse ?? buildFfmpeg(builder, msys, tools, env) : null;
  const stage = stageBundle(builder, ffmpeg, library, tools.dumpbin);
  if (binariesIn(stage.dll).length) auditImports(tools.dumpbin, stage.dll);
  publishBundle(stage);

  if (values['clean-work']) cleanWorkDirectory();
}

module.exports = { findVisualStudio, main };

if (require.main === module) {
  try {
    main();
  } catch (error) {
    console.error(error.message);
    process.exitCode = 1;
  }
}
