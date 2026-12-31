const { spawnSync } = require('node:child_process');
const { existsSync } = require('node:fs');
const { basename, dirname, join } = require('node:path');
const root = require('../shared/root');

const project = join(root, 'src/musikdroid');

function windowsEnvironment() {
  const env = { ...process.env };
  const where = name =>
    spawnSync('where.exe', [name], { encoding: 'utf8' }).stdout?.split(/\r?\n/)[0];
  if (!env.JAVA_HOME && !where('java.exe')) {
    const studio = spawnSync('reg.exe', ['query', 'HKLM\\Software\\Android Studio', '/v', 'Path'], {
      encoding: 'utf8',
    })
      .stdout?.match(/REG_SZ\s+(.+)/)?.[1]
      .trim();
    if (studio && existsSync(join(studio, 'jbr/bin/java.exe'))) {
      env.JAVA_HOME = join(studio, 'jbr');
    }
  }
  if (
    !env.ANDROID_HOME &&
    !env.ANDROID_SDK_ROOT &&
    !existsSync(join(project, 'local.properties'))
  ) {
    const adb = where('adb.exe');
    if (adb && basename(dirname(adb)).toLowerCase() === 'platform-tools') {
      env.ANDROID_HOME = dirname(dirname(adb));
    }
  }
  return env;
}

function buildConfiguration(configuration) {
  const task = configuration === 'debug' ? ':app:assembleDebug' : ':app:assembleRelease';
  const output = join(project, 'app/build/outputs/apk', configuration);
  const directory = join(root, 'bin', configuration);
  const windows = process.platform === 'win32';
  return {
    cwd: project,
    output,
    directory,
    command: windows ? 'cmd.exe' : './gradlew',
    args: windows ? ['/d', '/c', 'gradlew.bat', task] : [task],
    env: windows ? windowsEnvironment() : process.env,
  };
}

module.exports = { buildConfiguration };
