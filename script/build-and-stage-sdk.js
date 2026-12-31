/* Build and stage the SDK and its runtime plugins for the host platform. */
const run = require('./shared/run');
const buildOptions = require('./shared/build-options');
const { name: platform, sdkConfiguration } = require('./shared/build-config');
const archiveVersion = require('./shared/archive-version');
const {
  cpSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  openSync,
  closeSync,
  readdirSync,
  rmSync,
  writeFileSync,
} = require('node:fs');
const { dirname, join, resolve, relative, isAbsolute } = require('node:path');

const root = require('./shared/root');

/* stage both components before changing any files in the caller's SDK. */
async function buildSdk(build, stage, clean) {
  const { runtime, env, cmake, targets, jobs, finish, log } = await sdkConfiguration(build);
  const fd = log && openSync(log, 'w');
  if (log) {
    console.log('Build and audit log: ' + log);
  }

  const execute = (command, args, options) => run(command, args, { env, log: fd, ...options });

  try {
    if (clean) {
      if (existsSync(join(build, 'CMakeCache.txt'))) {
        execute('cmake', ['--build', build, '--config', 'Release', '--target', 'clean']);
      }
      rmSync(runtime, { recursive: true, force: true });
    }

    execute('cmake', [
      ...cmake,
      '-S',
      root,
      '-B',
      build,
      '-DBUILD_TESTING=OFF',
      '-DMUSIKCUBE_BUILD_NATIVE_APP=OFF',
      '-DMUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY=' + runtime,
    ]);
    execute('cmake', [
      '--build',
      build,
      '--config',
      'Release',
      '--parallel',
      jobs,
      '--target',
      ...targets,
    ]);
    finish?.(execute);

    for (const component of ['musikcoreSDK', 'musikcorePlugins']) {
      execute('cmake', [
        '--install',
        build,
        '--config',
        'Release',
        '--prefix',
        stage,
        '--component',
        component,
      ]);
    }
  } finally {
    if (log) {
      closeSync(fd);
    }
  }
}

async function main() {
  const {
    help,
    output: directory,
    clean,
  } = buildOptions('Usage: node script/build-and-stage-sdk.js [--output=<directory>] [--clean]', {
    output: { type: 'string' },
  });
  if (help) {
    return;
  }
  if (!platform) {
    throw new Error(`Unsupported platform: ${process.platform}`);
  }

  const output = directory ? resolve(directory) : join(root, 'build', 'sdk');
  const rootFromOutput = relative(output, root);
  if (!rootFromOutput || (!rootFromOutput.startsWith('..') && !isAbsolute(rootFromOutput))) {
    throw new Error('SDK output cannot be the source directory or one of its parents.');
  }
  if (
    existsSync(output) &&
    readdirSync(output).length &&
    !existsSync(join(output, 'include', 'musikcore', 'musikcore.h')) &&
    !existsSync(join(output, 'build-info.json'))
  ) {
    throw new Error(`Refusing to replace an unrecognized SDK directory: ${output}`);
  }
  const build = join(root, 'build', `sdk-${platform}`);
  mkdirSync(build, { recursive: true });
  const stage = mkdtempSync(join(build, 'stage-'));
  try {
    const version = archiveVersion();
    console.log('Building standalone Release musikcore and plugins...');
    await buildSdk(build, stage, clean);

    const manifest = {
      version,
      sourceCommit: run('git', ['rev-parse', 'HEAD'], { capture: true }).trim(),
      sourceModified: !!run('git', ['status', '--porcelain'], { capture: true }).trim(),
      platform: process.platform,
      architecture: process.arch,
      configuration: 'Release',
    };
    writeFileSync(join(stage, 'build-info.json'), `${JSON.stringify(manifest, null, 2)}\n`);

    /* Replace only SDK-owned paths so removed plugins and DLLs cannot linger. */
    const paths = [
      'bin',
      'include/musikcore',
      'lib/musikcore.lib',
      'lib/cmake/musikcore',
      'share/musikcube',
      'build-info.json',
    ];
    mkdirSync(output, { recursive: true });
    for (const path of paths) {
      const destination = join(output, path);
      rmSync(destination, { recursive: true, force: true });
      const source = join(stage, path);
      if (existsSync(source)) {
        mkdirSync(dirname(destination), { recursive: true });
        cpSync(source, destination, { recursive: true, verbatimSymlinks: true });
      }
    }
    console.log(`SDK ${version} staged at ${output}`);
  } finally {
    rmSync(stage, { recursive: true, force: true });
  }
}

main().catch(error => {
  console.error(error.message);
  process.exitCode = 1;
});
