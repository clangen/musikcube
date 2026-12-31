const repo = require('./root');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');

module.exports = function archiveVersion(override) {
  let version = override;
  if (version === undefined) {
    const header = join(repo, 'src/musikcore/common/version.h');
    const source = readFileSync(header, 'utf8');
    version = source.match(/^[\t ]*#[\t ]*define[\t ]+MUSIKCUBE_VERSION[\t ]+"([^"\r\n]+)"/m)?.[1];
    if (version === undefined) {
      throw new Error('Missing MUSIKCUBE_VERSION in ' + header);
    }
  }
  if (!/^[a-zA-Z0-9][a-zA-Z0-9._+-]*$/.test(version)) {
    throw new Error('Invalid archive version: ' + version);
  }
  return version;
};
