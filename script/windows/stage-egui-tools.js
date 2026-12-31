/* install only the Windows x64 components needed by Cargo and bindgen. */
const { existsSync, mkdirSync, mkdtempSync, renameSync, rmSync } = require('node:fs');
const { basename, join } = require('node:path');
const root = require('../shared/root');
const run = require('../shared/run');
const retryDownload = require('../shared/retry-download');
const { verifyArchive } = require('../vendor-packages/sources');

const tooling = join(root, 'build', 'tooling');
const system = join(process.env.SystemRoot, 'System32');
const { egui } = require('../vendor-packages/manifest.json').toolchains;

function extract(work, url, sha256, args = []) {
  const file = join(work, url.split('/').pop());
  console.log('Downloading ' + basename(file));
  retryDownload(() => run(join(system, 'curl.exe'), ['-fsSL', '--output', file, url]));
  verifyArchive(file, sha256);
  run(join(system, 'tar.exe'), ['-xf', file, '-C', join(work, 'install'), ...args]);
}

function rust(work) {
  const { target, version, archiveBase, checksums } = egui.rust;

  /* each Rust archive wraps its install tree in two component directories. */
  for (const [name, checksum] of Object.entries(checksums)) {
    const archive = `${name}-${version}-${target}`;
    const component = name === 'rust-std' ? name + '-' + target : name;
    extract(work, `${archiveBase}/${archive}.tar.xz`, checksum, [
      '--strip-components',
      '2',
      archive + '/' + component,
    ]);
  }
}

function libclang(work) {
  const { version, url, sha256 } = egui.libclang;
  extract(work, url.replaceAll('{version}', version), sha256);
}

module.exports = function stage(missing) {
  mkdirSync(tooling, { recursive: true });

  for (const [name, install] of Object.entries({ rust, libclang })) {
    if (!missing.includes(name)) {
      continue;
    }

    const destination = join(tooling, name);
    if (existsSync(destination)) {
      throw new Error('Check the existing installation in ' + destination);
    }

    const work = mkdtempSync(join(tooling, name + '-'));

    try {
      const pending = join(work, 'install');
      mkdirSync(pending);
      install(work);
      renameSync(pending, destination);
    } finally {
      rmSync(work, { recursive: true, force: true });
    }
  }
};
