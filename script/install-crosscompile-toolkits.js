/* install the pinned Linux compilers without modifying their sysroots. */
const run = require('./run');
const { createHash } = require('crypto');
const { chmodSync, createReadStream, existsSync, mkdirSync, mkdtempSync, renameSync, rmSync } = require('fs');
const { basename, dirname, join, resolve } = require('path');
const retryDownload = require('./retry-download');

const release = '1.1.0';
const gcc = '14';
const glibcVersion = '2.31';
const archiveBase = 'https://github.com/tttapa/docker-arm-cross-toolchain/releases/download';
const checksums = {
  'armv6-rpi-linux-gnueabihf': 'd09311dea9b01445c60f8e2a610e1dea8da03e41fd61976ef1850b2855b94b59',
  'armv8-rpi3-linux-gnueabihf': 'b61d880d1f989fdb40ea2eaec16161ada709832a7bdf3bd738f8c76596d4aac4',
};

/* both Zig and x-tools arrive as tar.xz archives. verify cached downloads
too, then publish the extracted directory in a single rename. */
async function installToolchain(root, { url, checksum, directory, destination }) {
  if (process.platform !== 'linux' || process.arch !== 'x64') {
    throw new Error('The pinned toolchains require a Linux x86-64 host.');
  }

  const cache = join(root, '.vendor-cache');
  const tools = join(cache, destination);
  if (existsSync(tools)) {
    return tools;
  }

  const tmp = join(cache, 'tmp');
  const archive = join(cache, 'downloads', basename(url));
  for (const path of [tmp, dirname(archive), dirname(tools)]) {
    mkdirSync(path, { recursive: true });
  }

  const pending = mkdtempSync(join(tmp, 'toolchain-'));
  const env = { ...process.env, TMPDIR: tmp };
  try {
    const file = existsSync(archive) ? archive : join(pending, basename(url));
    if (file !== archive) {
      retryDownload(() => run('wget', ['--tries=1', '-nv', '-O', file, url], { env }));
    }

    const hash = createHash('sha256');
    for await (const chunk of createReadStream(file)) {
      hash.update(chunk);
    }
    if (hash.digest('hex') !== checksum) {
      throw new Error('Toolchain archive checksum mismatch: ' + file);
    }
    if (file !== archive) {
      renameSync(file, archive);
    }

    run('tar', ['-xJf', archive, '-C', pending], { env });
    const extracted = join(pending, directory);
    chmodSync(extracted, 0o755);
    try {
      renameSync(extracted, tools);
    } catch (error) {
      /* another build may have installed the same toolchain first. */
      if (!['ENOTEMPTY', 'EEXIST'].includes(error.code) || !existsSync(tools)) {
        throw error;
      }
    }
    return tools;
  } finally {
    /* x-tools contains read-only directories. */
    run('chmod', ['-R', 'u+w', pending], { env });
    rmSync(pending, { recursive: true, force: true });
  }
}

async function stage(root, target) {
  if (!Object.hasOwn(checksums, target)) {
    throw new Error('Unknown x-tools target: ' + target);
  }

  const tools = await installToolchain(root, {
    url: `${archiveBase}/${release}/x-tools-${target}-gcc${gcc}.tar.xz`,
    checksum: checksums[target],
    directory: join('x-tools', target),
    destination: join('x-tools-' + release, target),
  });
  const prefix = join(tools, 'bin', target + '-');
  const sysroot = join(tools, target, 'sysroot');
  const cmake = join(tools, target + '.toolchain.cmake');

  for (const path of [prefix + 'gcc', prefix + 'g++', prefix + 'strip', cmake, sysroot]) {
    if (!existsSync(path)) throw new Error('Incomplete x-tools installation: ' + path);
  }
  return { prefix, sysroot, cmake };
}

module.exports = { installToolchain, stage, glibcVersion };

if (require.main === module) {
  const [root, target, ...extra] = process.argv.slice(2);
  if (!root || !target || extra.length) {
    console.error('Usage: node script/install-crosscompile-toolkits.js <build-root> <x-tools-target>');
    process.exitCode = 1;
  } else {
    stage(resolve(root), target).then(({ prefix }) => console.log(prefix)).catch((error) => {
      console.error(error.message);
      process.exitCode = 1;
    });
  }
}
