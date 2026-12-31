const { copyFileSync, mkdirSync, readFileSync } = require('node:fs');
const { basename, join } = require('node:path');
const { buildConfiguration } = require('./android/build-config');
const run = require('./shared/run');

function main(args) {
  const usage = 'Usage: node script/build-android.js [release|debug]';
  const [configuration = 'release'] = args;
  if (args.length === 1 && ['--help', '-h'].includes(configuration)) {
    console.log(usage);
    return;
  }
  if (args.length > 1 || !['release', 'debug'].includes(configuration)) {
    throw new Error(usage);
  }

  const {
    command,
    args: gradleArgs,
    cwd,
    env,
    output,
    directory,
  } = buildConfiguration(configuration);
  run(command, gradleArgs, { cwd, env });

  /* Gradle's metadata identifies this build even if older signed APKs are present. */
  const metadata = JSON.parse(readFileSync(join(output, 'output-metadata.json'), 'utf8'));
  const apk = metadata.elements.find(element => element.type === 'SINGLE')?.outputFile;
  if (!apk || basename(apk) !== apk || !apk.endsWith('.apk')) {
    throw new Error('Expected a single APK in ' + output);
  }

  mkdirSync(directory, { recursive: true });
  const destination = join(directory, 'musikdroid.apk');
  copyFileSync(join(output, apk), destination);
  console.log('Staged ' + destination + (apk.endsWith('-unsigned.apk') ? ' (unsigned)' : ''));
}

try {
  main(process.argv.slice(2));
} catch (error) {
  console.error(error.message);
  process.exitCode = error.status ?? 1;
}
