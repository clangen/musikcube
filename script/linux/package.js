const run = require('../shared/run');
const { join } = require('node:path');
const {
  mkdtempSync,
  readFileSync,
  readdirSync,
  renameSync,
  rmSync,
  writeFileSync,
} = require('node:fs');
const source = require('../shared/root');

module.exports = function createPackages(output, archive, { buildDirectory, env }) {
  const staging = mkdtempSync(join(output, '.cpack-'));
  try {
    /* keep CPack from rebuilding and replacing the patched binaries. */
    const config = readFileSync(join(buildDirectory, 'CPackConfig.cmake'), 'utf8');
    const stagedConfig = join(staging, 'CPackConfig.cmake');
    writeFileSync(stagedConfig, config.replace('Unix Makefiles', 'Ninja'));
    run(
      'cpack',
      [
        '--config',
        stagedConfig,
        '-B',
        staging,
        '-D',
        'CPACK_PRE_BUILD_SCRIPTS=' + join(source, '.cmake', 'StageStandalonePackage.cmake'),
        '-D',
        'MUSIKCUBE_STAGED_ARCHIVE=' + archive,
        '-D',
        'CPACK_RPM_SPEC_MORE_DEFINE=%global _tmppath ' + staging,
      ],
      { env },
    );

    const packages = readdirSync(staging).filter(file => /\.(deb|rpm)$/.test(file));
    for (const extension of ['.deb', '.rpm']) {
      if (!packages.some(file => file.endsWith(extension))) {
        throw new Error(`CPack did not generate a ${extension} package.`);
      }
    }
    for (const file of packages) {
      renameSync(join(staging, file), join(output, file));
    }
  } finally {
    rmSync(staging, { recursive: true, force: true });
  }
};
