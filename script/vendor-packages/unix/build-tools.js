/* keep desktop and iOS builds on the same download, extraction and logging path. */
const { spawnSync } = require('child_process');
const {
  closeSync,
  copyFileSync,
  existsSync,
  fstatSync,
  mkdirSync,
  mkdtempSync,
  openSync,
  readdirSync,
  readSync,
  realpathSync,
  renameSync,
  rmSync,
  symlinkSync,
} = require('fs');
const { basename, join } = require('path');
const { verifyArchive } = require('../sources');
const retryDownload = require('../../shared/retry-download');

function cleanLibraries(lib, versionedLibraries) {
  /* the desktop visualizer still needs its two static libraries at link time. */
  for (const file of readdirSync(lib)) {
    if (
      (file.endsWith('.a') && !['libprojectM-4.a', 'libSDL2.a'].includes(file)) ||
      file.endsWith('.la')
    ) {
      rmSync(join(lib, file));
    }
  }

  /* keep the ABI version in the filename used by release staging. */
  for (const [versioned, alias] of versionedLibraries) {
    const dylib = join(lib, versioned);
    const installed = realpathSync(dylib);

    if (installed !== dylib && basename(installed) !== versioned) {
      renameSync(installed, dylib);
    }

    rmSync(join(lib, alias));
    symlinkSync(versioned, join(lib, alias));
  }
}

module.exports = function vendorBuildTools(buildDirectory, fallbackArchives = []) {
  const cache = join(buildDirectory, '.vendor-cache', 'downloads');
  const scratch = join(buildDirectory, '.vendor-cache', 'tmp');
  const verbose = process.argv.includes('--verbose', 2);

  /* large vendor builds can exceed the child process pipe buffer. keep quiet
  output on disk and print the tail of the failing command for diagnostics. */
  function run(program, args, { capture = false, ...options } = {}) {
    const logDir = !capture && !verbose ? mkdtempSync(join(scratch, 'build-log-')) : null;
    let log;

    try {
      if (logDir) {
        log = openSync(join(logDir, 'output'), 'w+');
      }

      const stdio = capture
        ? ['ignore', 'pipe', 'inherit']
        : logDir
          ? ['inherit', log, log]
          : 'inherit';
      const result = spawnSync(program, args, {
        encoding: 'utf8',
        stdio,
        env: { ...process.env, TMPDIR: scratch },
        ...options,
      });

      if (result.error) {
        throw result.error;
      }

      if (result.status !== 0) {
        if (logDir) {
          const size = fstatSync(log).size;
          const tail = Buffer.alloc(Math.min(size, 64 * 1024));
          const bytesRead = readSync(log, tail, 0, tail.length, size - tail.length);
          if (bytesRead) {
            console.error(tail.toString('utf8', 0, bytesRead).trimEnd());
          }
        }

        throw new Error(`${program} ${args.join(' ')} failed (${result.signal || result.status})`);
      }

      return capture ? result.stdout.trim() : undefined;
    } finally {
      if (log !== undefined) {
        closeSync(log);
      }
      if (logDir) {
        rmSync(logDir, { recursive: true, force: true });
      }
    }
  }

  function download(url, file, sha256) {
    const archive = join(cache, file);
    for (const folder of [cache, ...fallbackArchives]) {
      const path = join(folder, file);
      if (existsSync(path)) {
        verifyArchive(path, sha256);
        return path;
      }
    }

    console.log('Downloading ' + file);
    mkdirSync(cache, { recursive: true });

    /* publish a completed download in one rename. concurrent SDK builds
    must never try to extract a partially downloaded archive. */
    const temp = mkdtempSync(join(cache, 'download-'));
    const pending = join(temp, file);

    try {
      retryDownload(() => run('wget', ['--tries=1', '-O', pending, url]));
      verifyArchive(pending, sha256);
      renameSync(pending, archive);
    } finally {
      rmSync(temp, { recursive: true, force: true });
    }

    return archive;
  }

  function resolvePackages(recipes) {
    const packages = Object.assign({}, ...recipes.map(recipe => recipe.packages));
    return Object.entries(packages).map(([name, { directory, file, url, sha256 }]) => {
      const archive = download(url, file, sha256);
      return { name, directory, file, archive };
    });
  }

  function extractPackages(work, packages) {
    const sources = {};

    for (const { name, directory, file, archive } of packages) {
      console.log('Extracting ' + file);
      copyFileSync(archive, join(work, file));
      run('tar', [file.endsWith('.bz2') ? '-xjf' : '-xzf', file], { cwd: work });
      sources[name] = join(work, directory);
    }

    return sources;
  }

  /* callers always remove the work directory. keep the backup beside it so
  even a failed rollback leaves the previous installation recoverable. */
  function installDirectory(vendor, destination, work) {
    const previous = work + '.previous';
    const replacing = existsSync(destination);

    if (replacing) {
      renameSync(destination, previous);
    }

    try {
      renameSync(vendor, destination);
    } catch (error) {
      if (replacing) {
        try {
          renameSync(previous, destination);
        } catch (restore) {
          throw new Error(
            error.message +
              '\nRestore failed. Previous installation retained at ' +
              previous +
              '\n' +
              restore.message,
          );
        }
      }
      throw error;
    }

    if (replacing) {
      rmSync(previous, { recursive: true, force: true });
    }
  }

  return {
    cleanLibraries,
    download,
    resolvePackages,
    extractPackages,
    installDirectory,
    run,
    scratch,
  };
};
