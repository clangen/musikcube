/* Exercise the readelf audit through its CLI with a relocatable dependency. */
const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const {
  copyFileSync,
  mkdirSync,
  mkdtempSync,
  renameSync,
  rmSync,
  writeFileSync,
} = require('node:fs');
const { join } = require('node:path');

const { fixupRuntime } = require('../../script/linux/runtime');
const run = require('../../script/shared/run');
const [compiler, scanner, staging] = process.argv.slice(2);
mkdirSync(staging, { recursive: true });
const root = mkdtempSync(join(staging, 'elf-audit-'));
const lib = join(root, 'lib');
const plugins = join(root, 'plugins');
const source = join(root, 'main.c');
const dependency = 'libaudit-fixture.so.1';

function compile(...args) {
  const result = spawnSync(compiler, ['-O2', ...args], {
    encoding: 'utf8',
    env: { ...process.env, TMPDIR: root },
  });
  assert.equal(result.status, 0, result.stderr);
}

function audit(target, ...args) {
  return spawnSync(process.execPath, [scanner, root, '--target', target, ...args], {
    encoding: 'utf8',
  });
}

try {
  mkdirSync(lib);
  mkdirSync(plugins);
  writeFileSync(source, 'int fixture(void) { return 0; }\n');
  compile('-shared', '-fPIC', '-Wl,-soname,' + dependency, source, '-o', join(lib, dependency));
  copyFileSync(join(lib, dependency), join(root, 'libmusikcore.so'));
  copyFileSync(join(lib, dependency), join(plugins, 'libfixture.so'));

  writeFileSync(source, 'int fixture(void); int main(void) { return fixture(); }\n');
  compile(source, join(lib, dependency), '-Wl,-rpath,$ORIGIN/lib', '-o', join(root, 'musikcube'));
  copyFileSync(join(root, 'musikcube'), join(root, 'musikcubed'));

  /* staging must leave a broken plugin search path visible to the audit. */
  const packageRoot = join(root, 'patched', 'bin', 'release');
  mkdirSync(join(packageRoot, 'lib'), { recursive: true });
  mkdirSync(join(packageRoot, 'plugins'));
  copyFileSync(join(lib, dependency), join(packageRoot, 'lib', dependency));
  copyFileSync(join(root, 'musikcube'), join(packageRoot, 'musikcube'));
  copyFileSync(join(root, 'musikcubed'), join(packageRoot, 'musikcubed'));
  writeFileSync(source, 'int fixture(void) { return 0; }\n');
  compile(
    '-shared',
    '-fPIC',
    '-Wl,-soname,libmusikcore.so',
    source,
    '-o',
    join(packageRoot, 'libmusikcore.so'),
  );
  writeFileSync(source, 'int fixture(void); int server(void) { return fixture(); }\n');
  compile(
    '-shared',
    '-fPIC',
    source,
    join(packageRoot, 'libmusikcore.so'),
    '-o',
    join(packageRoot, 'plugins', 'libserver.so'),
  );
  const files = [
    'musikcube',
    'musikcubed',
    'libmusikcore.so',
    'plugins/libserver.so',
    'lib/' + dependency,
  ];
  fixupRuntime(packageRoot, files, (command, args, options) => {
    assert.equal(args.at(-1), join(packageRoot, 'lib', dependency));
    return run(command, args, options);
  });
  const stagedAudit = () =>
    spawnSync(process.execPath, [scanner, packageRoot, '--target', 'x86_64'], { encoding: 'utf8' });
  const brokenPlugin = stagedAudit();
  assert.equal(brokenPlugin.status, 1);
  assert.match(brokenPlugin.stderr, /libmusikcore\.so \(not found on packaged search paths\)/);
  assert.equal(
    run('patchelf', ['--print-rpath', join(packageRoot, 'lib', dependency)], {
      capture: true,
    }).trim(),
    '$ORIGIN',
  );

  compile(
    '-shared',
    '-fPIC',
    source,
    join(packageRoot, 'libmusikcore.so'),
    '-Wl,-rpath,$ORIGIN/..',
    '-o',
    join(packageRoot, 'plugins', 'libserver.so'),
  );
  fixupRuntime(packageRoot, files, (command, args, options) => {
    assert.ok(!args.includes('--set-rpath'), 'unchanged paths should not require patching');
    return run(command, args, options);
  });
  const patchedAudit = stagedAudit();
  assert.equal(patchedAudit.status, 0, patchedAudit.stderr);

  /* a partial build only needs its selected targets. a full archive must
  still fail the audit when a required executable is missing. */
  rmSync(join(packageRoot, 'musikcube'));
  const partial = spawnSync(
    process.execPath,
    [scanner, packageRoot, '--target', 'x86_64', '--files', ...files.slice(1)],
    { encoding: 'utf8' },
  );
  assert.equal(partial.status, 0, partial.stderr);
  assert.equal(spawnSync(process.execPath, [scanner, packageRoot, '--target', 'x86_64']).status, 1);

  const good = audit('x86_64');
  assert.equal(good.status, 0, good.stderr);
  const wrongTarget = audit('armv6');
  assert.equal(wrongTarget.status, 1);
  assert.match(wrongTarget.stderr, /wrong ELF architecture/);
  const oldGlibc = audit('x86_64', '--glibc-max', '2.0');
  assert.equal(oldGlibc.status, 1);
  assert.match(oldGlibc.stderr, /GLIBC_\d/);

  const alsa = join(root, 'libasound.so.2');
  const output = join(plugins, 'libalsaout.so');
  writeFileSync(source, 'int fixture(void) { return 0; }\n');
  compile('-shared', '-fPIC', '-Wl,-soname,libasound.so.2', source, '-o', alsa);
  writeFileSync(source, 'int fixture(void); int output(void) { return fixture(); }\n');
  compile('-shared', '-fPIC', source, alsa, '-o', output);
  rmSync(alsa);
  assert.equal(audit('x86_64').status, 0);
  renameSync(output, join(plugins, 'libunrelated.so'));
  const unexpectedHostDependency = audit('x86_64');
  assert.equal(unexpectedHostDependency.status, 1);
  assert.match(
    unexpectedHostDependency.stderr,
    /libasound\.so\.2 \(not found on packaged search paths\)/,
  );
  rmSync(join(plugins, 'libunrelated.so'));

  renameSync(join(lib, dependency), join(plugins, dependency));
  const wrongPath = audit('x86_64');
  assert.equal(wrongPath.status, 1);
  assert.match(wrongPath.stderr, /libaudit-fixture\.so\.1 \(not found on packaged search paths\)/);

  renameSync(join(plugins, dependency), join(lib, dependency));
  writeFileSync(source, 'int fixture(void); int main(void) { return fixture(); }\n');
  compile(source, join(lib, dependency), '-Wl,-rpath,' + lib, '-o', join(root, 'musikcube'));
  const absolutePath = audit('x86_64');
  assert.equal(absolutePath.status, 1);
  assert.match(absolutePath.stderr, /non-relocatable search path/);
  const hostAudit = spawnSync(process.execPath, [scanner, root, '--files', 'musikcube'], {
    encoding: 'utf8',
  });
  assert.equal(hostAudit.status, 1);
  assert.match(hostAudit.stderr, /non-relocatable search path/);
} finally {
  rmSync(root, { recursive: true, force: true });
}
