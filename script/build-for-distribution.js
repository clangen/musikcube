/* select the host's release options before starting the build. */
const buildOptions = require('./shared/build-options');
const archiveVersion = require('./shared/archive-version');
const windows = process.platform === 'win32';
const platform = windows
  ? require('./windows/build-for-distribution')
  : require('./unix/build-for-distribution');

async function main() {
  const usage =
    'Usage: node script/build-for-distribution.js [--version=<version>] [--clean] [--skip-archive] ' +
    platform.usage +
    '\nThe default archive version comes from version.h.';
  const options = buildOptions(usage, {
    version: { type: 'string' },
    'skip-archive': { type: 'boolean' },
    ...platform.options,
  });
  if (!options.help) {
    await platform.build({ ...options, version: archiveVersion(options.version) });
  }
}

main().catch(error => {
  console.error(error.message);
  process.exitCode = 1;
});
