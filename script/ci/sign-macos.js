/* run the local release signer with credentials from the GitHub environment.
the temporary keychain lives only for this signing step. */
const { spawnSync } = require('node:child_process');
const { randomBytes } = require('node:crypto');
const { mkdtempSync, rmSync, unlinkSync, writeFileSync } = require('node:fs');
const { join } = require('node:path');
const archiveVersion = require('../shared/archive-version');

function takeSetting(name) {
  const value = process.env[name];
  if (!value) {
    throw new Error('Missing signing setting: ' + name);
  }
  delete process.env[name];
  return value;
}

/* some arguments contain passwords. report the operation without echoing its arguments. */
function run(program, args, stdout = 'inherit') {
  const result = spawnSync(program, args, {
    stdio: ['ignore', stdout, 'inherit'],
    encoding: 'utf8',
  });
  if (result.error || result.status !== 0) {
    const operation =
      program === 'security' || program === 'xcrun' ? program + ' ' + args[0] : program;
    throw new Error(
      operation + ' failed: ' + (result.error?.message || result.signal || 'exit ' + result.status),
    );
  }
  return result.stdout;
}

const certificate = takeSetting('P12_BASE64');
const certificatePassword = takeSetting('P12_PASSWORD');
const appleId = takeSetting('APPLE_ID');
const applePassword = takeSetting('APPLE_PASSWORD');
const team = takeSetting('TEAM_ID');
const version = archiveVersion();
const profile = 'musikcube-ci';
const password = randomBytes(32).toString('hex');
/* codesign also consults the user's keychain search list. preserve the runner's
existing keychains so certificate-chain lookup continues to work. */
const searchList = run('security', ['list-keychains', '-d', 'user'], 'pipe')
  .split('\n')
  .map(line => line.trim())
  .filter(Boolean)
  .map(line => JSON.parse(line));
process.umask(0o077);
const temp = mkdtempSync(join(process.env.RUNNER_TEMP, 'musikcube-signing.'));
const keychain = join(temp, 'signing.keychain-db');
const p12 = join(temp, 'identity.p12');

try {
  run('security', ['create-keychain', '-p', password, keychain]);
  try {
    run('security', ['list-keychains', '-d', 'user', '-s', keychain, ...searchList]);
    /* allow unattended signing for the duration of the CI job. */
    run('security', ['set-keychain-settings', '-lut', '10800', keychain]);
    run('security', ['unlock-keychain', '-p', password, keychain]);
    writeFileSync(p12, Buffer.from(certificate, 'base64'));
    run('security', [
      'import',
      p12,
      '-k',
      keychain,
      '-P',
      certificatePassword,
      '-T',
      '/usr/bin/codesign',
    ]);
    unlinkSync(p12);
    run(
      'security',
      ['set-key-partition-list', '-S', 'apple-tool:,apple:', '-s', '-k', password, keychain],
      'ignore',
    );

    /* the signer accepts a certificate fingerprint so similarly named identities cannot match. */
    const identities = run(
      'security',
      ['find-identity', '-v', '-p', 'codesigning', keychain],
      'pipe',
    );
    const matches = [
      ...identities.matchAll(
        /^\s*\d+\) ([\da-f]{40}) "Developer ID Application: [^"\n]+ \(([^()]+)\)"\s*$/gim,
      ),
    ].filter(match => match[2] === team);
    if (matches.length !== 1) {
      throw new Error('Expected one Developer ID Application identity for team ' + team);
    }

    run('xcrun', [
      'notarytool',
      'store-credentials',
      profile,
      '--keychain',
      keychain,
      '--apple-id',
      appleId,
      '--team-id',
      team,
      '--password',
      applePassword,
    ]);
    run(join(__dirname, '../macos/notarize.sh'), [version, matches[0][1], profile, keychain]);
  } finally {
    try {
      run('security', ['list-keychains', '-d', 'user', '-s', ...searchList]);
    } finally {
      run('security', ['delete-keychain', keychain]);
    }
  }
} finally {
  rmSync(temp, { recursive: true, force: true });
}
