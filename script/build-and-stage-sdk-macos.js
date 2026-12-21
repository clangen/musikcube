/* build and stage this checkout's SDK for external consumers.
keep compiler selection in musikcube's shared profile and dependencies beside
its runtime so the Rust app does not need Homebrew libraries at launch. */
const { spawnSync } = require('child_process');
const { appendFileSync, existsSync, mkdirSync, rmSync, writeFileSync } = require('fs');
const { dirname, join, resolve } = require('path');
const stageMacRuntime = require('./stage-macos-runtime');

if (process.platform !== 'darwin') {
  throw new Error('This staging entry point is for native macOS. See README.md for Linux.');
}

const source = resolve(__dirname, '..');
const build = resolve(process.env.MUSIKCORE_SDK_BUILD || join(source, 'build/sdk-macos'));
const runtime = join(build, 'bin');
const sdk = resolve(process.env.MUSIKCORE_SDK_OUTPUT || join(source, 'build/sdk'));
const log = join(build, 'sdk-stage.log');
const { buildArchiveConfiguration } = require(join(source, 'script/unix-build-config'));
const config = buildArchiveConfiguration(dirname(source));
mkdirSync(dirname(log), { recursive: true });
mkdirSync(config.env.TMPDIR, { recursive: true });
writeFileSync(log, '');

/* retain complete build diagnostics while keeping successful staging quiet. */
function run(program, args) {
  const result = spawnSync(program, args, {
    cwd: source, env: config.env, encoding: 'utf8', maxBuffer: 64 * 1024 * 1024,
  });
  appendFileSync(log, `${program} ${args.join(' ')}\n${result.stdout || ''}${result.stderr || ''}`);
  if (result.error || result.status !== 0) {
    throw new Error(`${program} failed: ${result.error || result.stderr}\nSee ${log}`);
  }
  return result.stdout;
}

console.log('Building standalone Release musikcore and plugins...');
if (process.env.MUSIKCORE_SDK_CLEAN === '1') {
  if (existsSync(join(build, 'CMakeCache.txt'))) {
    run('cmake', ['--build', build, '--target', 'clean']);
  }
  rmSync(runtime, { recursive: true, force: true });
}
run('cmake', ['-S', source, '-B', build, ...config.cmake,
  '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_STANDALONE=true', '-DBUILD_TESTING=OFF',
  `-DMUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY=${runtime}`]);
run('cmake', ['--build', build, '--parallel', '8', '--target', 'musikcube', 'musikcubed']);

for (const file of stageMacRuntime(build, runtime, run)) {
  run('codesign', ['--force', '--sign=-', file]);
}

console.log('Auditing runtime dependencies and installing SDK...');
run(process.execPath, [join(source, 'script/scan-standalone.js'), runtime]);
for (const component of ['musikcoreSDK', 'musikcorePlugins']) {
  run('cmake', ['--install', build, '--prefix', sdk, '--component', component]);
}
console.log(`SDK staged at ${sdk}\nBuild/audit log: ${log}`);
