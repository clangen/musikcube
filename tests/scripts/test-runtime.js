/* Shared runtime-staging helper for native integration fixtures. Stage the
   executable, runtime libraries, and required plugins into a private directory
   so tests do not discover unrelated plugins from the normal app installation. */

const { copyFileSync, existsSync, linkSync, mkdirSync, readdirSync, realpathSync } = require('fs');
const { basename, dirname, join } = require('path');

const linkUnavailable = new Set([
  'EACCES',
  'EMLINK',
  'ENOSYS',
  'ENOTSUP',
  'EOPNOTSUPP',
  'EPERM',
  'EXDEV',
]);

function stageImmutableFile(source, destination) {
  /* Unix fixtures only read these build outputs. Keep the original loader
     layout without copying hundreds of MiB of Debug symbols per test. */
  if (process.platform !== 'win32') {
    try {
      linkSync(realpathSync(source), destination);
      return;
    } catch (error) {
      if (!linkUnavailable.has(error.code)) throw error;
    }
  }
  copyFileSync(source, destination);
}

function isWindowsPluginDependency(name) {
  return /^(avcodec|avformat|avutil|swresample)-musikcube-\d+\.dll$/i.test(name);
}

function copyRuntimeLibraries(source, destination, stage = copyFileSync) {
  mkdirSync(destination, { recursive: true });
  for (const entry of readdirSync(source, { withFileTypes: true })) {
    if (!entry.isDirectory() && /\.(dll|dylib|so)(\.[\d.]+)?$/i.test(entry.name)) {
      stage(join(source, entry.name), join(destination, entry.name));
    }
  }
}

/* Stage an executable and its runtime libraries in an isolated root, using only the required test
   plugins. */
function stageTestRuntime(
  executable,
  root,
  { includeDefaultPlugins = true, expectAbort = false } = {},
) {
  const runtime = join(root, 'runtime');
  mkdirSync(join(runtime, 'plugins'), { recursive: true });

  const source = dirname(executable);
  const staged = join(runtime, basename(executable));
  stageImmutableFile(executable, staged);

  /* Preserve the loader paths used by the executable and its plugins. */
  copyRuntimeLibraries(source, runtime, stageImmutableFile);
  if (expectAbort && process.platform === 'win32' && process.env.MUSIKCORE_TEST_ABORT_RUNTIME) {
    copyFileSync(process.env.MUSIKCORE_TEST_ABORT_RUNTIME, join(runtime, 'musikcore.dll'));
  }
  const libraries = join(source, 'lib');
  if (existsSync(libraries)) {
    copyRuntimeLibraries(libraries, join(runtime, 'lib'), stageImmutableFile);
  }

  /* An allowlist prevents unrelated output/device plugins from affecting tests. */
  const plugins = join(source, 'plugins');
  for (const entry of existsSync(plugins) ? readdirSync(plugins, { withFileTypes: true }) : []) {
    const decoder = /^(lib)?(taglibreader|taglib_plugin|ffmpegdecoder)\.(dll|dylib|so)$/.test(
      entry.name,
    );
    if (
      !entry.isDirectory() &&
      (isWindowsPluginDependency(entry.name) || (includeDefaultPlugins && decoder))
    ) {
      /* Callers can replace these with explicit fixture plugins. */
      copyFileSync(join(source, 'plugins', entry.name), join(runtime, 'plugins', entry.name));
    }
  }

  return staged;
}

module.exports = { copyRuntimeLibraries, isWindowsPluginDependency, stageTestRuntime };
