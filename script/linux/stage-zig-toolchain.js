/* Stage the pinned Zig toolchain and compiler wrappers under the build root. */
const run = require('../shared/run');
const { installToolchain } = require('./install-crosscompile-toolkits');
const { existsSync, mkdirSync, mkdtempSync, renameSync, rmSync, writeFileSync } = require('fs');
const { join, resolve } = require('path');

const { version, archiveBase, sha256 } = require('../vendor-packages/manifest.json').toolchains.zig;
/* Match Debian Buster's glibc ABI without using Buster as the build host. */
const glibcVersion = '2.28';
const target = `x86_64-linux-gnu.${glibcVersion}`;
const release = `zig-x86_64-linux-${version}`;

function quote(value) {
  return "'" + value.replace(/'/g, "'\\''") + "'";
}

async function stage(root) {
  const toolchain = await installToolchain(root, {
    url: `${archiveBase}/${version}/${release}.tar.xz`,
    checksum: sha256,
    directory: release,
    destination: release,
  });
  const zig = join(toolchain, 'zig');
  if (!existsSync(zig)) {
    throw new Error('Incomplete Zig installation: ' + zig);
  }

  const cache = join(root, '.vendor-cache');
  const tmp = join(cache, 'tmp');
  const globalCache = join(cache, 'zig-global');
  const localCache = join(cache, 'zig-local');
  const wrappers = join(toolchain, 'bin');
  const toolchainEnv = {
    TMPDIR: tmp,
    ZIG_GLOBAL_CACHE_DIR: globalCache,
    ZIG_LOCAL_CACHE_DIR: localCache,
  };
  const env = { ...process.env, ...toolchainEnv };

  for (const directory of [tmp, globalCache, localCache]) {
    mkdirSync(directory, { recursive: true });
  }

  /* zig does not supply the ELF DSO finalizer for shared-library links. */
  const finalizer = join(toolchain, 'shared-finalizers.o');
  const pendingFinalizer = mkdtempSync(join(tmp, 'finalizer-'));
  try {
    const object = join(pendingFinalizer, 'shared-finalizers.o');
    run(
      zig,
      [
        'cc',
        '-target',
        target,
        '-mcpu=baseline',
        '-fPIC',
        '-c',
        join(__dirname, 'zig-shared-finalizers.c'),
        '-o',
        object,
      ],
      { env },
    );
    renameSync(object, finalizer);
  } finally {
    rmSync(pendingFinalizer, { recursive: true, force: true });
  }

  /* Put the target and cache settings in the wrappers used by downstream builds. */
  mkdirSync(wrappers, { recursive: true });
  const commands = {
    cc: `cc -target ${target} -mcpu=baseline`,
    'c++': `c++ -target ${target} -mcpu=baseline`,
    ar: 'ar',
    ranlib: 'ar s',
  };
  for (const [name, args] of Object.entries(commands)) {
    const wrapper = [
      '#!/bin/sh',
      ...Object.entries(toolchainEnv).map(([key, value]) => `export ${key}=${quote(value)}`),
      ...(['cc', 'c++'].includes(name)
        ? [
            'shared=false',
            'compile_only=false',
            /* rustc adds -Wl,-O1 for optimized builds. Zig ignores that linker
               option and warns about it. Keep compiler -O flags intact. */
            'for arg do',
            '  shift',
            '  case "$arg" in',
            '    -Wl,-O1) continue ;;',
            '    -shared) shared=true ;;',
            '    -c|-E|-S) compile_only=true ;;',
            '  esac',
            '  set -- "$@" "$arg"',
            'done',
            `if $shared && ! $compile_only; then set -- "$@" ${quote(finalizer)}; fi`,
          ]
        : []),
      `exec ${quote(zig)} ${args} "$@"`,
      '',
    ].join('\n');
    const path = join(wrappers, name);
    const pending = mkdtempSync(join(tmp, 'wrapper-'));
    try {
      writeFileSync(join(pending, name), wrapper, { mode: 0o755 });
      renameSync(join(pending, name), path);
    } finally {
      rmSync(pending, { recursive: true, force: true });
    }
  }

  return { wrappers, target, environment: toolchainEnv };
}

module.exports = { glibcVersion, stage };

if (require.main === module) {
  const [root, ...extra] = process.argv.slice(2);
  if (!root || extra.length || root === '--help' || root === '-h') {
    console.log('Usage: node script/linux/stage-zig-toolchain.js <build-root>');
    console.log(`Stage Zig ${version} and print the wrapper directory for ${target}.`);
    process.exitCode = root === '--help' || root === '-h' ? 0 : 1;
  } else {
    stage(resolve(root))
      .then(({ wrappers }) => console.log(wrappers))
      .catch(error => {
        console.error(error.message);
        process.exitCode = 1;
      });
  }
}
