const { spawnSync } = require('node:child_process');
const { copyFileSync, existsSync, mkdirSync, readFileSync } = require('node:fs');
const { basename, dirname, join } = require('node:path');
const root = require('./shared/root');
const run = require('./shared/run');

const project = join(root, 'src/musikdroid');

function windowsEnvironment() {
  const env = { ...process.env };
  const where = name => spawnSync('where.exe', [name], { encoding: 'utf8' }).stdout?.split(/\r?\n/)[0];
  if (!env.JAVA_HOME && !where('java.exe')) {
    const studio = spawnSync('reg.exe', ['query', 'HKLM\\Software\\Android Studio', '/v', 'Path'],
      { encoding: 'utf8' }).stdout?.match(/REG_SZ\s+(.+)/)?.[1].trim();
    if (studio && existsSync(join(studio, 'jbr/bin/java.exe'))) {
      env.JAVA_HOME = join(studio, 'jbr');
    }
  }
  if (!env.ANDROID_HOME && !env.ANDROID_SDK_ROOT && !existsSync(join(project, 'local.properties'))) {
    const adb = where('adb.exe');
    if (adb && basename(dirname(adb)).toLowerCase() === 'platform-tools') {
      env.ANDROID_HOME = dirname(dirname(adb));
    }
  }
  return env;
}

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

  const task = configuration === 'debug' ? ':app:assembleDebug' : ':app:assembleRelease';
  if (process.platform === 'win32') {
    run('cmd.exe', ['/d', '/c', 'gradlew.bat', task], { cwd: project, env: windowsEnvironment() });
  } else {
    run('./gradlew', [task], { cwd: project });
  }

  /* Gradle's metadata identifies this build even if older signed APKs are present. */
  const output = join(project, 'app/build/outputs/apk', configuration);
  const metadata = JSON.parse(readFileSync(join(output, 'output-metadata.json'), 'utf8'));
  const apk = metadata.elements.find(element => element.type === 'SINGLE')?.outputFile;
  if (!apk || basename(apk) !== apk || !apk.endsWith('.apk')) {
    throw new Error('Expected a single APK in ' + output);
  }

  const directory = join(root, 'bin', configuration);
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
