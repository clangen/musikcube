const { createHash } = require('node:crypto');
const { readFileSync } = require('node:fs');
const { archives } = require('./manifest.json');

function source(name, platform = process.platform) {
  const entry = archives[name];
  const variant = entry[platform] ?? entry;
  const version = variant.version ?? entry.version;
  const expand = text => text.replaceAll('{version}', version);
  const url = expand(variant.url);
  return {
    version,
    directory: variant.directory && expand(variant.directory),
    file: variant.file ? expand(variant.file) : url.split('/').pop(),
    url,
    sha256: variant.sha256,
  };
}

function packages(...names) {
  return Object.fromEntries(names.map(name => [name, source(name)]));
}

function verifyArchive(path, expected) {
  if (createHash('sha256').update(readFileSync(path)).digest('hex') !== expected) {
    throw new Error('SHA-256 mismatch for ' + path);
  }
}

module.exports = { source, packages, verifyArchive };
