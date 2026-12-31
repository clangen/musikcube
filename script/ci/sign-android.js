#!/usr/bin/env node

const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');

/* updates must use the same signer as the published musikdroid 3.0.3 APK. */
const releaseFingerprint = 'b640660439788e55cf9c535214a2af26696ec0e9b7ba1947d0bdbc3672a456c7';

function main() {
  const { ANDROID_HOME, RUNNER_TEMP, KEYSTORE, STORE_PASSWORD, KEY_PASSWORD } = process.env;
  if (!ANDROID_HOME || !RUNNER_TEMP || !KEYSTORE || !STORE_PASSWORD) {
    throw new Error('ANDROID_HOME, RUNNER_TEMP, KEYSTORE and STORE_PASSWORD are required');
  }

  process.umask(0o077);
  const root = require('../shared/root');
  const releaseDir = path.join(root, 'src/musikdroid/app/build/outputs/apk/release');
  const metadata = JSON.parse(
    fs.readFileSync(path.join(releaseDir, 'output-metadata.json'), 'utf8'),
  );
  const release = metadata.elements.find(entry => entry.type === 'SINGLE');
  if (!release?.versionName) {
    throw new Error('missing single APK version in output-metadata.json');
  }

  const revision = execFileSync('git', ['rev-parse', '--short=9', 'HEAD'], {
    cwd: root,
    encoding: 'utf8',
  }).trim();
  const filename = `musikdroid-${release.versionName}-${revision}.apk`;
  const signer = path.join(ANDROID_HOME, 'build-tools', '36.0.0', 'apksigner');
  const temp = fs.mkdtempSync(path.join(RUNNER_TEMP, 'musikdroid-'));
  try {
    const store = path.join(temp, 'keystore');
    const signed = path.join(temp, filename);
    fs.writeFileSync(store, Buffer.from(KEYSTORE, 'base64'), { mode: 0o600 });
    execFileSync(
      signer,
      [
        'sign',
        '--ks',
        store,
        '--ks-key-alias',
        'autom8',
        '--ks-pass',
        'env:STORE_PASSWORD',
        '--key-pass',
        'env:KEY_PASSWORD',
        '--out',
        signed,
        path.join(releaseDir, 'app-release-unsigned.apk'),
      ],
      { stdio: 'inherit', env: { ...process.env, KEY_PASSWORD: KEY_PASSWORD || STORE_PASSWORD } },
    );

    const certificate = execFileSync(signer, ['verify', '--verbose', '--print-certs', signed], {
      encoding: 'utf8',
    });
    fs.writeFileSync(path.join(RUNNER_TEMP, 'musikdroid-certificate.txt'), certificate);
    if (
      !certificate
        .split(/\r?\n/)
        .includes(`Signer #1 certificate SHA-256 digest: ${releaseFingerprint}`)
    ) {
      throw new Error('signed APK does not match the musikdroid release certificate');
    }
    fs.copyFileSync(signed, path.join(releaseDir, filename));
    console.log(`Verified ${filename}`);
  } finally {
    fs.rmSync(temp, { recursive: true, force: true });
  }
}

try {
  main();
} catch (error) {
  console.error(error.message);
  process.exitCode = 1;
}
