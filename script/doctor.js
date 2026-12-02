const { spawnSync } = require('node:child_process');
const { existsSync } = require('node:fs');
const { join } = require('node:path');

function color(message, code, stream = process.stdout) {
  const force = process.env.FORCE_COLOR;
  const enabled = force === undefined ? stream.isTTY && process.env.NO_COLOR === undefined : force !== '0';
  return enabled ? `\x1b[${code}m${message}\x1b[0m` : message;
}

function probe(program, args = ['--version']) {
  const result = spawnSync(program, args, { encoding: 'utf8', timeout: 10000, windowsHide: true });
  return result.status === 0 ? (result.stdout.trim() || result.stderr.trim() || program) : null;
}

function checkUnixVendor(compiler = 'default') {
  const pkgConfig = ['pkg-config', 'pkgconf'].find(program => probe(program));
  const cmake = probe('cmake');
  const x86 = compiler === 'x86' || compiler === 'zig' ||
    (compiler === 'default' && ['ia32', 'x64'].includes(process.arch));
  const nasm = x86 && probe('nasm', ['-v']);
  const missing = [];
  if (x86 && !nasm) missing.push('FFmpeg needs nasm on PATH to assemble x86 code.');
  if (!pkgConfig) missing.push('FFmpeg needs pkg-config or pkgconf on PATH to find the vendored codecs.');
  if (!cmake) missing.push('The vendor build needs cmake on PATH to build CMake-based dependencies.');
  if (process.platform === 'linux') {
    if (!probe('patchelf')) missing.push('Linux standalone packaging needs patchelf on PATH.');
    if (!probe('cc')) {
      missing.push('The Wayland scanner needs a host cc on PATH.');
    } else if (!probe('cc', ['-fsyntax-only', '-include', 'expat.h', '-x', 'c', '/dev/null'])) {
      missing.push('The Wayland scanner needs host Expat development files (libexpat1-dev on Debian/Ubuntu).');
    }
  }
  return { pkgConfig, cmake, nasm, missing };
}

function main(args) {
  if (args.length === 1 && ['--help', '-h'].includes(args[0])) {
    console.log('Usage: node script/doctor.js\nCheck host tools and checkout prerequisites for building musikcube.');
    return;
  }
  if (args.length) throw new Error('Unknown doctor argument: ' + args[0]);
  if (!['win32', 'linux', 'darwin'].includes(process.platform)) {
    throw new Error('Unsupported build host: ' + process.platform);
  }

  const missing = [];
  const check = (label, version, hint) => {
    if (version) console.log(color(label + ': ' + version.split(/\r?\n/)[0], 32));
    else missing.push(hint ?? (label + ' is required on PATH.'));
  };
  console.log('musikcube build host: ' + process.platform + ' ' + process.arch);
  check('Node.js', process.version);
  check('Git', probe('git'));

  if (process.platform === 'win32') {
    const { findVisualStudio, portableMsysRoot } = require('./build-vendor-libraries-windows');
    check('NASM', probe(join(portableMsysRoot, 'usr', 'bin', 'nasm.exe'), ['-v']) || probe('nasm', ['-v']),
      'The Windows vendor build installs NASM in its portable MSYS2 environment. For a custom MSYS2, install nasm with pacman and add usr/bin to PATH for this check.');
    let tools;
    try {
      tools = findVisualStudio();
      check('MSVC x64', existsSync(join(tools.native, 'cl.exe')) && existsSync(tools.dumpbin)
        ? tools.version : null, 'Install the Visual Studio x64 C++ tools, including cl and dumpbin.');
    } catch (error) {
      missing.push('Visual Studio x64 C++ tools: ' + error.message);
    }
    const bundledCmake = tools && join(tools.cmake, 'cmake.exe');
    check('CMake', (bundledCmake && probe(bundledCmake)) || probe('cmake'),
      'Install CMake or the Visual Studio CMake tools.');
    if (process.env.SystemRoot) {
      for (const program of ['curl', 'tar']) {
        check(program, probe(join(process.env.SystemRoot, 'System32', program + '.exe')),
          'The Windows vendor build needs the system ' + program + '.exe.');
      }
    }
  } else {
    const vendor = checkUnixVendor();
    missing.push(...vendor.missing);
    if (vendor.pkgConfig) check(vendor.pkgConfig, probe(vendor.pkgConfig));
    if (vendor.nasm) check('NASM', vendor.nasm);
    if (vendor.cmake) check('CMake', vendor.cmake);
    if (process.platform === 'darwin') {
      check('Apple Clang', probe('xcrun', ['clang', '--version']),
        'Install and select Xcode or the Xcode Command Line Tools.');
    }
    for (const program of ['make', 'wget', 'tar', 'perl']) check(program, probe(program));
  }

  const submodules = ['src/3rdparty/asio/asio/include/asio.hpp'];
  if (process.platform === 'win32') submodules.push('src/3rdparty/asio-wintls/include/wintls.hpp');
  for (const path of submodules) {
    if (!existsSync(join(__dirname, '..', path))) {
      missing.push('Missing ' + path + '. Run git submodule update --init --recursive.');
    }
  }
  for (const program of ['ninja', 'ccache']) {
    const version = probe(program);
    if (version) check(program, version);
    else console.log(color(program + ': recommended, unavailable', 33));
  }

  if (missing.length) throw new Error(['Environment check failed.', ...missing.map(item => '- ' + item)].join('\n'));
  console.log('Environment check passed.');
}

module.exports = { checkUnixVendor };

if (require.main === module) {
  try {
    main(process.argv.slice(2));
  } catch (error) {
    console.error(color(error.message, 31, process.stderr));
    process.exitCode = 1;
  }
}
