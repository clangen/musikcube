const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const fs = require('node:fs');
const { join, resolve } = require('node:path');
const test = require('node:test');

const repo = resolve(__dirname, '../..');

test('Android builds stage only the APK selected by Gradle for the requested variant', t => {
  fs.mkdirSync(join(repo, 'build'), { recursive: true });
  const root = fs.mkdtempSync(join(repo, 'build', 'android build '));
  t.after(() => fs.rmSync(root, { recursive: true, force: true, maxRetries: 3 }));
  const project = join(root, 'src/musikdroid');
  const script = join(root, 'script/build-android.js');
  fs.mkdirSync(join(root, 'script/shared'), { recursive: true });
  fs.copyFileSync(join(repo, 'script/build-android.js'), script);
  fs.cpSync(join(repo, 'script/android'), join(root, 'script/android'), { recursive: true });
  fs.copyFileSync(join(repo, 'script/shared/root.js'), join(root, 'script/shared/root.js'));
  fs.writeFileSync(
    join(root, 'script/shared/run.js'),
    'module.exports = (command, args, options) => console.log(options.cwd, args.at(-1));\n',
  );
  function build(...args) {
    return spawnSync(process.execPath, [script, ...args], { encoding: 'utf8' });
  }

  assert.equal(build('invalid').status, 1);
  assert.equal(build('debug', 'release').status, 1);
  assert.equal(build('--help').status, 0);
  for (const variant of ['release', 'debug']) {
    const output = join(project, 'app/build/outputs/apk', variant);
    fs.mkdirSync(output, { recursive: true });
    fs.writeFileSync(join(output, 'old.apk'), 'old');
    fs.writeFileSync(join(output, 'selected.apk'), variant);
    fs.writeFileSync(
      join(output, 'output-metadata.json'),
      JSON.stringify({
        elements: [{ type: 'SINGLE', outputFile: 'selected.apk' }],
      }),
    );
    const result = variant === 'release' ? build() : build('debug');
    assert.equal(result.status, 0, result.stderr);
    assert.ok(result.stdout.includes(project));
    assert.match(
      result.stdout,
      variant === 'release' ? /:app:assembleRelease/ : /:app:assembleDebug/,
    );
    assert.equal(fs.readFileSync(join(root, 'bin', variant, 'musikdroid.apk'), 'utf8'), variant);
  }
});

test('build remembers complete host settings and only replaces them after a valid selection', t => {
  fs.mkdirSync(join(repo, 'build'), { recursive: true });
  const root = fs.mkdtempSync(join(repo, 'build', 'app build '));
  t.after(() => fs.rmSync(root, { recursive: true, force: true, maxRetries: 3 }));
  fs.cpSync(join(repo, 'script'), join(root, 'script'), { recursive: true });
  const settings = join(root, 'build-last.json');
  const script = join(root, 'script/build.js');
  const windows = process.platform === 'win32';
  const standalone =
    process.platform === 'darwin' || (process.platform === 'linux' && process.arch === 'x64');
  const answers = standalone ? 'tui\nregular\ndebug\n' : 'tui\ndebug\n';

  /* record commands without generating a solution or compiling the players. */
  fs.writeFileSync(
    join(root, 'script/shared/run.js'),
    'module.exports = (command, args) => console.log(command, ...args);\n',
  );
  function build(args = [], input = '', status = 0) {
    const result = spawnSync(process.execPath, [script, ...args], { input, encoding: 'utf8' });
    assert.equal(result.status, status, result.stderr);
    return result.stdout;
  }

  assert.match(build(['--help']), /--configure/);
  assert.ok(!fs.existsSync(settings));
  const first = build([], answers);
  assert.match(first, /App \(/);
  assert.match(first, windows ? /--target musikcube musikcube-cmd/ : /--target musikcube\s/);
  assert.match(first, windows ? /windows-debug/ : /--config Debug/);
  const saved = JSON.parse(fs.readFileSync(settings, 'utf8'));
  assert.deepEqual(saved, {
    platform: process.platform,
    app: 'tui',
    configuration: 'debug',
    ...(standalone && { mode: 'regular' }),
  });
  assert.doesNotMatch(build(), /App \(/);
  build(['--configure'], 'all\n', 1);
  build(['ios'], '', 1);
  assert.deepEqual(JSON.parse(fs.readFileSync(settings, 'utf8')), saved);

  for (const invalid of [
    '{',
    '{}',
    JSON.stringify({ ...saved, platform: 'other' }),
    JSON.stringify({ ...saved, app: 'ios' }),
    JSON.stringify({ ...saved, configuration: null }),
  ]) {
    fs.writeFileSync(settings, invalid);
    assert.match(build([], answers), /App \(/);
  }
  const all = build(['--configure'], '\n\n\n');
  assert.match(all, /Building all .*release/);

  if (windows) {
    assert.match(all, /--target musikcube-apps\s/);

    const directory = join(root, 'build/windows-x64');
    fs.mkdirSync(directory, { recursive: true });
    fs.writeFileSync(join(directory, 'CMakeCache.txt'), '');
    fs.writeFileSync(join(directory, 'musikcube-apps.vcxproj'), '');

    for (const folder of [root, directory]) {
      fs.writeFileSync(
        join(folder, 'musikcube.slnx'),
        '<Project Path="musikcube-winapi.vcxproj" />',
      );
    }

    const missing = spawnSync(process.execPath, [script, 'egui'], { encoding: 'utf8' });
    assert.equal(missing.status, 1);
    assert.match(missing.stderr, /Rust and Cargo/);
    assert.match(build(['all']), /--target musikcube-apps\s/);
  }

  assert.match(build(), /Building all .*release/);
  const selected = windows ? 'winapi' : 'daemon';
  assert.match(build([selected]), windows ? /--target musikcube-winapi/ : /--target musikcubed/);
  assert.equal(JSON.parse(fs.readFileSync(settings, 'utf8')).app, selected);

  if (standalone) {
    fs.writeFileSync(
      join(root, 'script/unix/build-standalone.js'),
      'module.exports = ({ type, targets }) => console.log(type, ...targets);\n',
    );
    fs.writeFileSync(settings, JSON.stringify({ ...saved, mode: undefined }));
    assert.match(build([], 'egui\nstandalone\ndebug\n'), /Build mode \(/);
    assert.match(build(), /Debug musikcube-egui/);
    assert.match(build(['daemon', '--standalone']), /Release musikcubed/);
    build(['all', '--regular', '--standalone'], '', 1);
  } else {
    build(['all', '--standalone'], '', 1);
  }
});

test('Windows builds offer local egui tools only when requested and missing', t => {
  fs.mkdirSync(join(repo, 'build'), { recursive: true });
  const root = fs.mkdtempSync(join(repo, 'build', 'egui tools '));
  t.after(() => fs.rmSync(root, { recursive: true, force: true, maxRetries: 3 }));

  const directory = join(root, 'build/windows-x64');
  const cache = join(directory, 'CMakeCache.txt');
  fs.cpSync(join(repo, 'script'), join(root, 'script'), { recursive: true });
  fs.mkdirSync(directory, { recursive: true });
  fs.writeFileSync(join(directory, 'musikcube-apps.vcxproj'), '');

  for (const folder of [root, directory]) {
    fs.writeFileSync(join(folder, 'musikcube.slnx'), '');
  }

  /* model solution generation and staging without running installers or a compiler. */
  fs.writeFileSync(
    join(root, 'script/shared/run.js'),
    `
    module.exports = (command, args) => {
      console.log(...args);
      if (args[0].endsWith('generate-solution.js') && require('node:fs').existsSync('installed')) {
        require('node:fs').writeFileSync('build/windows-x64/CMakeCache.txt', 'MUSIKCUBE_EGUI_MISSING:INTERNAL=');
      }
    };
  `,
  );
  fs.writeFileSync(
    join(root, 'script/windows/stage-egui-tools.js'),
    `
    module.exports = missing => require('node:fs').writeFileSync('installed', missing.join(','));
  `,
  );

  function build(app, input, tty = true) {
    const command = `
      process.stdin.isTTY = ${tty};
      require('./script/build-windows').build({app: process.argv[1], configuration: 'release'})
        .catch(error => { console.error(error.message); process.exitCode = 1; });
    `;

    return spawnSync(process.execPath, ['-e', command, app], {
      cwd: root,
      input,
      env: { ...process.env, CI: '' },
      encoding: 'utf8',
    });
  }

  fs.writeFileSync(cache, 'MUSIKCUBE_EGUI_MISSING:INTERNAL=rust;libclang\r\n');
  assert.doesNotMatch(build('tui', 'yes\n').stdout, /Install locally/);
  const declined = build('all', 'n\n');
  assert.equal(declined.status, 0, declined.stderr);
  assert.match(declined.stdout, /Install locally.*--build.*musikcube-apps/s);
  assert.match(declined.stderr, /Skipping egui.*Rust.*libclang/);
  assert.equal(build('egui', '\n').status, 1);
  const unattended = build('all', 'yes\n', false);
  assert.doesNotMatch(unattended.stdout, /Install locally/);
  assert.match(unattended.stderr, /Skipping egui/);
  assert.ok(!fs.existsSync(join(root, 'installed')));

  const accepted = build('all', 'yes\n');
  assert.equal(accepted.status, 0, accepted.stderr);
  assert.match(accepted.stdout, /Install locally.*generate-solution.*--build/s);
  assert.equal(fs.readFileSync(join(root, 'installed'), 'utf8'), 'rust,libclang');
  assert.doesNotMatch(build('all', '').stdout, /Install locally|generate-solution/);
});

test('clean affects the checkout containing the command and rejects extra arguments', t => {
  fs.mkdirSync(join(repo, 'build'), { recursive: true });
  const root = fs.mkdtempSync(join(repo, 'build', 'clean test '));
  t.after(() => fs.rmSync(root, { recursive: true, force: true, maxRetries: 3 }));
  const checkout = join(root, 'checkout');
  fs.cpSync(join(repo, 'script'), join(checkout, 'script'), { recursive: true });
  const outputs = ['bin/release', 'bin/debug', 'build/third-party'];
  for (const path of outputs) {
    fs.mkdirSync(join(checkout, path), { recursive: true });
  }
  fs.mkdirSync(join(root, 'bin/release'), { recursive: true });
  fs.mkdirSync(join(checkout, 'vendor'));

  function clean(...args) {
    return spawnSync(process.execPath, [join(checkout, 'script/clean.js'), ...args], {
      cwd: root,
      encoding: 'utf8',
    });
  }
  assert.equal(clean('--invalid').status, 1);
  assert.equal(clean('--help').status, 0);
  for (const path of outputs) {
    assert.ok(fs.existsSync(join(checkout, path)));
  }
  const result = clean();
  assert.equal(result.status, 0, result.stderr);
  for (const path of outputs) {
    assert.ok(!fs.existsSync(join(checkout, path)));
  }
  assert.ok(fs.existsSync(join(root, 'bin/release')));
  assert.ok(fs.existsSync(join(checkout, 'vendor')));
});

test('Unix vendor builds use the checkout parent from any working directory', t => {
  if (!['linux', 'darwin'].includes(process.platform)) {
    return t.skip('Unix desktop builds only');
  }

  fs.mkdirSync(join(repo, 'build'), { recursive: true });
  const root = fs.mkdtempSync(join(repo, 'build', 'vendor build '));
  t.after(() => fs.rmSync(root, { recursive: true, force: true, maxRetries: 3 }));

  const parent = join(root, 'projects');
  const checkout = join(parent, 'checkout');
  const script = join(checkout, 'script');
  const other = join(root, 'other');
  fs.mkdirSync(other);
  fs.cpSync(join(repo, 'script'), script, { recursive: true });

  /* capture the paths before any toolchain or package downloads. */
  fs.writeFileSync(
    join(script, 'doctor.js'),
    'exports.checkUnixVendor = () => ({ missing: [] });\n',
  );
  fs.appendFileSync(
    join(script, 'shared/build-config.js'),
    `
    module.exports.vendorConfiguration = (config, { root, out }) => {
      console.log(JSON.stringify({ root, out, tmp: config.env.TMPDIR }));
      throw new Error('stopped before downloads');
    };
    `,
  );

  for (const cwd of [checkout, parent, other]) {
    const result = spawnSync(
      process.execPath,
      [join(script, 'build-vendor-libraries.js'), '--compiler=default'],
      { cwd, encoding: 'utf8' },
    );
    assert.match(result.stderr, /stopped before downloads/);
    const paths = JSON.parse(result.stdout);
    assert.equal(paths.root, parent);
    assert.equal(paths.tmp, join(parent, '.vendor-cache', 'tmp'));
    assert.ok(paths.out.startsWith(join(parent, '.vendor-build-')));
  }
});

test('Apple vendor targets accept one selection and forward SDK options', () => {
  function vendor(...args) {
    return spawnSync(process.execPath, [join(repo, 'script/build-vendor-libraries.js'), ...args], {
      encoding: 'utf8',
    });
  }
  assert.match(vendor('--macos', '--ios').stderr, /Choose one/);
  if (process.platform === 'darwin') {
    assert.match(vendor('--help').stdout, /--macos.*--ios/);
    assert.match(vendor('--macos', '--help').stdout, /--compiler/);
    assert.match(vendor('--ios', '--help').stdout, /--sdk/);
    assert.match(vendor('--ios', '--sdk', 'invalid').stderr, /iphoneos or iphonesimulator/);
  } else {
    assert.match(vendor('--ios').stderr, /requires a Mac/);
    assert.match(vendor('--macos').stderr, /requires a Mac/);
  }
});
