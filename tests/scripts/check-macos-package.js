/* exercise the package scanner with real Mach-O load commands, including paths
containing spaces. no vendor rebuild or user runtime is needed. */
const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const fs = require('node:fs');
const { join, resolve } = require('node:path');
const { stageRuntime } = require('../../script/unix/runtime');
const { fixupRuntime } = require('../../script/macos/runtime');

const [parent, compiler] = process.argv.slice(2);
const source = resolve(__dirname, '../..');
fs.mkdirSync(parent, { recursive: true });
const root = fs.mkdtempSync(join(resolve(parent), 'macos package '));

/* keep tool failures distinct from the scanner rejections asserted below. */
function run(program, args) {
  const result = spawnSync(program, args, { encoding: 'utf8', timeout: 30000 });
  assert.ifError(result.error);
  assert.equal(result.status, 0, result.stdout + result.stderr);
  return result.stdout;
}

/* a matching diagnostic proves rejection came from the intended loader rule. */
function scan(expected, directory = root) {
  const result = spawnSync(
    process.execPath,
    [join(source, 'script/unix/scan-standalone.js'), directory],
    { encoding: 'utf8', timeout: 30000 },
  );
  assert.ifError(result.error);
  assert.equal(result.status, expected ? 1 : 0, result.stdout + result.stderr);
  if (expected) {
    assert.match(result.stdout + result.stderr, expected);
  }
}

let passed = false;
try {
  fs.mkdirSync(join(root, 'lib'));
  fs.mkdirSync(join(root, 'plugins'));
  const input = join(root, 'fixture.c');
  fs.writeFileSync(input, 'int main(void) { return 0; }\n');
  run(compiler, [input, '-Wl,-headerpad,0x1000', '-o', join(root, 'musikcube')]);
  fs.copyFileSync(join(root, 'musikcube'), join(root, 'musikcubed'));
  run(compiler, [
    input,
    '-dynamiclib',
    '-Wl,-headerpad_max_install_names',
    '-Wl,-install_name,@rpath/libmusikcore.dylib',
    '-o',
    join(root, 'libmusikcore.dylib'),
  ]);
  scan();

  /* an unused absolute fallback still violates relocatability. */
  const stale = join(root, 'old build directory');
  run('install_name_tool', ['-add_rpath', stale, join(root, 'libmusikcore.dylib')]);
  scan(/non-relocatable search path/);

  /* staging leaves native search paths intact so the audit can catch a bad link. */
  const files = ['musikcube', 'musikcubed', 'libmusikcore.dylib'];
  fixupRuntime(root, files, run);
  scan(/non-relocatable search path/);
  run('install_name_tool', ['-delete_rpath', stale, join(root, 'libmusikcore.dylib')]);
  fixupRuntime(root, files, (program, args) => {
    assert.notEqual(program, 'install_name_tool', 'a second pass should leave load commands alone');
    return run(program, args);
  });
  scan();
  run('codesign', ['--verify', join(root, 'libmusikcore.dylib')]);

  /* use a private vendor directory and a plugin with an absolute dependency.
  the second pass must find the same library by its rewritten install name. */
  const vendor = join(root, 'test vendor');
  const library = join(vendor, 'bin/lib/libfixture.dylib');
  const plugin = join(root, 'plugins/libfixture-plugin.dylib');
  fs.mkdirSync(join(vendor, 'bin/lib'), { recursive: true });
  fs.mkdirSync(join(vendor, 'sysroot/usr/share/terminfo'), { recursive: true });
  fs.mkdirSync(join(root, 'CMakeFiles'));
  fs.writeFileSync(join(root, 'CMakeCache.txt'), '');
  fs.writeFileSync(
    join(root, 'CMakeFiles/runtime-plugins-Debug.txt'),
    'plugins/libfixture-plugin.dylib\n',
  );
  fs.writeFileSync(input, 'int fixture(void) { return 3; }\n');
  run(compiler, [
    input,
    '-dynamiclib',
    '-Wl,-headerpad_max_install_names',
    '-Wl,-rpath,' + stale,
    '-o',
    library,
  ]);
  fs.writeFileSync(input, 'int fixture(void); int plugin(void) { return fixture(); }\n');
  run(compiler, [
    input,
    library,
    '-dynamiclib',
    '-Wl,-headerpad_max_install_names',
    '-Wl,-rpath,@loader_path/../lib',
    '-o',
    plugin,
  ]);
  const config = {
    vendor,
    runtime: root,
    buildDirectory: root,
    type: 'Debug',
    extension: '.dylib',
    audit: [],
  };
  for (let pass = 0; pass < 2; ++pass) {
    stageRuntime(config, run);
    assert.ok(run('otool', ['-L', plugin]).includes('@rpath/libfixture.dylib'));
    assert.ok(
      run('otool', ['-l', join(root, 'lib/libfixture.dylib')]).includes(
        'path @loader_path (offset ',
      ),
    );
    run('codesign', ['--verify', plugin]);
    run('codesign', ['--verify', join(root, 'lib/libfixture.dylib')]);
  }
  assert.ok(run('otool', ['-D', library]).includes(library));
  assert.ok(run('otool', ['-l', library]).includes(stale));
  fs.writeFileSync(input, 'int main(void) { return 0; }\n');

  /* AppKit loads the core from Resources, relative to the executable in MacOS. */
  const app = join(root, 'musikcube.app');
  const binary = join(app, 'Contents/MacOS/musikcube');
  const runtime = join(app, 'Contents/Resources/musikcore');
  fs.mkdirSync(join(app, 'Contents/MacOS'), { recursive: true });
  fs.mkdirSync(join(runtime, 'plugins'), { recursive: true });
  fs.mkdirSync(join(runtime, 'lib'));
  fs.copyFileSync(join(root, 'libmusikcore.dylib'), join(runtime, 'libmusikcore.dylib'));
  run(compiler, [
    input,
    join(runtime, 'libmusikcore.dylib'),
    '-Wl,-rpath,@executable_path/../Resources/musikcore',
    '-o',
    binary,
  ]);
  scan(undefined, app);
  /* the launcher shares the runtime, but both terminal programs resolve
  @executable_path beside the core instead of in Contents/MacOS. */
  fs.copyFileSync(join(root, 'musikcube'), join(app, 'Contents/MacOS/musikcube-launcher'));
  run(compiler, [
    input,
    join(runtime, 'libmusikcore.dylib'),
    '-Wl,-rpath,@executable_path',
    '-Wl,-headerpad_max_install_names',
    '-o',
    join(runtime, 'musikcube'),
  ]);
  fs.copyFileSync(join(runtime, 'musikcube'), join(runtime, 'musikcubed'));
  scan(undefined, app);
  run('install_name_tool', ['-add_rpath', stale, join(runtime, 'musikcubed')]);
  scan(/non-relocatable search path/, app);
  fs.unlinkSync(join(runtime, 'libmusikcore.dylib'));
  scan(/libmusikcore.dylib \(not found in package rpaths\)/, app);

  /* dependencies may be relative even when the library's own identity is stale. */
  run('install_name_tool', [
    '-id',
    join(root, 'old install/libmusikcore.dylib'),
    join(root, 'libmusikcore.dylib'),
  ]);
  scan(/non-relocatable install name/);
  run('install_name_tool', ['-id', '@rpath/libmusikcore.dylib', join(root, 'libmusikcore.dylib')]);

  /* relative spellings must not escape the extracted package either. */
  run('install_name_tool', [
    '-add_rpath',
    '@loader_path/../outside',
    join(root, 'libmusikcore.dylib'),
  ]);
  scan(/non-relocatable search path/);
  passed = true;
} finally {
  if (passed) {
    fs.rmSync(root, { recursive: true });
  } else {
    console.error(`Mach-O package fixture retained at ${root}`);
  }
}
