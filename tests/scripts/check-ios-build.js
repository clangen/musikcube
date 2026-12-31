/* run after building the SDK. exercise the real packaging CLI against disposable
copies of its inputs, without recompiling the engine or changing developer builds. */
const assert = require('node:assert/strict');
const { execFileSync, spawnSync } = require('node:child_process');
const fs = require('node:fs');
const { join, resolve } = require('node:path');
const { test } = require('node:test');
const { buildConfiguration, iosSDKs } = require('../../script/ios/build-config');
const vendorTools = require('../../script/vendor-packages/unix/build-tools');

const repo = resolve(__dirname, '../..');
const sdk = 'build/ios';
const name = 'musikcore_native';
const framework = name + '.framework';
const artifacts = join(repo, sdk, 'sdk');
const bundles = fs
  .readdirSync(artifacts)
  .filter(file => file.endsWith('.xcframework'))
  .map(file => file.replace(/\.xcframework$/, ''));
const plugins = bundles.filter(file => file.startsWith('musikcore_plugin_'));
const runtime = bundles.filter(file => !plugins.includes(file));

function copyFrameworks(slice, directory, targets = bundles) {
  for (const target of targets) {
    const bundle = target + '.framework';
    fs.cpSync(join(artifacts, target + '.xcframework', slice, bundle), join(directory, bundle), {
      recursive: true,
    });
  }
}

function fixture(t, prefix = 'test ios-') {
  const root = fs.mkdtempSync(join(repo, 'build', prefix));
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));

  /* preserve relative symlinks so damage to the copy cannot affect the checkout. */
  function copy(file) {
    fs.cpSync(join(repo, file), join(root, file), { recursive: true, verbatimSymlinks: true });
  }

  copy('script');
  copy('LICENSE.txt');
  copy('include/musikcore');
  copy('src/musikcore/api-impl/exports.txt');

  for (const platform of iosSDKs) {
    const { slice } = buildConfiguration(platform, root);
    copy(join(sdk, platform, 'vendor'));
    copyFrameworks(slice, join(root, sdk, platform, 'frameworks'));
  }

  /* run real CMake configuration and package the already compiled binaries. */
  fs.writeFileSync(
    join(root, 'CMakeLists.txt'),
    `
    cmake_minimum_required(VERSION 3.21)
    project(Probe C CXX)
    if(CMAKE_CXX_FLAGS MATCHES "HOST_ONLY" OR DEFINED ENV{CPATH})
      message(FATAL_ERROR "inherited desktop flags")
    endif()
    file(COPY "\${MUSIKCORE_IOS_VENDOR}/../frameworks" DESTINATION "\${CMAKE_BINARY_DIR}")
    file(WRITE "\${CMAKE_BINARY_DIR}/plugins.txt" "${plugins.join(' ')}")
    add_custom_target(ios_sdk)
  `,
  );

  return root;
}

function build(root, env = {}) {
  return spawnSync(process.execPath, ['script/build-ios.js', '--skip-vendor'], {
    cwd: root,
    encoding: 'utf8',
    env: { ...process.env, ...env },
  });
}

test('the local dependency cache uses the same keys as the CI entry point', () => {
  for (const platform of iosSDKs) {
    const output = execFileSync(
      process.execPath,
      ['script/ci/vendor-cache-key.js', 'ios', platform],
      {
        cwd: repo,
        encoding: 'utf8',
      },
    );

    const marker = join(repo, sdk, platform, 'vendor/.build-key');
    const [key] = fs.readFileSync(marker, 'utf8').split('\n');
    assert.equal(output.split('\n')[0], 'key=' + key);
    assert.ok(output.split('\n').includes(marker));
  }
});

test('the native framework signature covers its public headers and module map', () => {
  for (const platform of iosSDKs) {
    const { slice } = buildConfiguration(platform, repo);
    execFileSync('codesign', [
      '--verify',
      join(artifacts, name + '.xcframework', slice, framework),
    ]);
  }
});

test('both SDK slices share the same dynamic networking and codec libraries', () => {
  for (const platform of iosSDKs) {
    const { slice } = buildConfiguration(platform, repo);

    function links(target, ...dependencies) {
      const binary = join(artifacts, target + '.xcframework', slice, target + '.framework', target);
      const paths = execFileSync('otool', ['-L', binary], { encoding: 'utf8' })
        .trim()
        .split('\n')
        .slice(2)
        .map(line => line.trim().split(' (')[0]);
      for (const library of dependencies) {
        assert.ok(
          paths.includes('@rpath/' + library + '.framework/' + library),
          target + ' must link ' + library + ' for ' + platform,
        );
      }
    }

    links(name, 'libcurl', 'libssl', 'libcrypto');
    links('musikcore_plugin_httpdatastream', 'libcurl');
    links('libcurl', 'libssl', 'libcrypto');
    links('musikcore_plugin_ffmpegdecoder', 'libavcodec', 'libavformat', 'libswresample');
    links('libavcodec', 'libavutil');
  }
});

test('the selected Xcode profile isolates both core compilers from desktop settings', t => {
  const root = fixture(t, 'profile-');
  const result = build(root, {
    CMAKE_C_COMPILER_LAUNCHER: 'absent-launcher',
    CMAKE_CXX_LINKER_LAUNCHER: 'absent-linker',
    CC: 'missing-cc',
    CXX: 'missing-cxx',
    CXXFLAGS: '-DHOST_ONLY',
    CPATH: '/desktop',
  });
  assert.equal(result.status, 0, result.stderr);
});

test('an incremental package drops obsolete headers and rejects incomplete imports', t => {
  const root = fixture(t);
  const headers = join(root, sdk, 'iphoneos/frameworks', framework, 'Headers');
  fs.writeFileSync(join(headers, 'obsolete.h'), '');

  const result = build(root);
  assert.equal(result.status, 0, result.stderr);

  const { slice } = buildConfiguration('iphoneos', root);
  const installed = join(root, sdk, 'sdk', name + '.xcframework', slice, framework, 'Headers');
  assert.ok(!fs.existsSync(join(installed, 'obsolete.h')));

  /* removing a required header must fail even if Clang cached an earlier module. */
  fs.unlinkSync(join(root, 'include/musikcore/playback.h'));
  const broken = build(root);
  assert.notEqual(broken.status, 0);
  assert.match(broken.stderr, /playback\.h/);
  assert.ok(fs.existsSync(join(installed, 'playback.h')), 'previous SDK must survive failure');
});

test('a prepared prefix must contain the complete, unchanged dependency set', t => {
  const root = fixture(t);

  /* exercise a truncated library, a deleted header and a dangling linker alias. */
  for (const [file, damage] of [
    ['lib/libcurl.4.dylib', fs.truncateSync],
    ['include/openssl/crypto.h', fs.unlinkSync],
    ['lib/libssl.4.dylib', fs.unlinkSync],
  ]) {
    const path = join(root, sdk, 'iphoneos/vendor', file);
    const original = fs.readFileSync(path);
    damage(path);

    const result = build(root);
    assert.notEqual(result.status, 0, file);
    assert.match(result.stderr, /dependencies.*iphoneos/);
    fs.writeFileSync(path, original);
  }

  /* an absolute alias can resolve here and break as soon as the cache moves. */
  const lib = join(root, sdk, 'iphoneos/vendor/lib');
  const alias = join(lib, 'libcurl.dylib');
  fs.unlinkSync(alias);
  fs.symlinkSync(join(lib, 'libcurl.4.dylib'), alias);
  const result = build(root);
  assert.notEqual(result.status, 0);
  assert.match(result.stderr, /dependencies.*iphoneos/);
});

test('a changed source archive invalidates a warm cache without replacing good libraries', t => {
  const root = fixture(t);
  const { recipes } = buildConfiguration('iphoneos', root);
  const downloads = join(root, sdk, '.vendor-cache/downloads');
  fs.mkdirSync(downloads, { recursive: true });

  const { resolvePackages } = vendorTools(join(repo, sdk), [
    join(repo, 'vendor'),
    join(repo, '..', '.vendor-cache/downloads'),
  ]);
  const packages = resolvePackages(recipes);
  for (const { archive, file } of packages) {
    fs.copyFileSync(archive, join(downloads, file));
  }

  function prepare() {
    return spawnSync(
      process.execPath,
      ['script/build-vendor-libraries.js', '--ios', '--sdk', 'iphoneos'],
      {
        cwd: root,
        encoding: 'utf8',
      },
    );
  }

  const warm = prepare();
  assert.equal(warm.status, 0, warm.stderr);
  assert.match(warm.stdout, /Using cached dependencies/);

  /* a bad replacement should leave the last usable installation intact. */
  fs.writeFileSync(join(downloads, packages[0].file), 'invalid replacement archive');
  const result = prepare();
  assert.notEqual(result.status, 0);
  assert.match(result.stderr, /SHA-256 mismatch/);

  const cached = build(root);
  assert.equal(cached.status, 0, cached.stderr);
});

const device = process.env.MUSIKCORE_TEST_SIMULATOR;

test('dynamic plugin discovery and directory contract', { skip: !device }, t => {
  const root = fs.mkdtempSync(join(repo, 'build', 'test-ios-plugins-'));
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));

  const config = buildConfiguration('iphonesimulator', root);
  const directory = join(root, 'Frameworks');
  copyFrameworks(config.slice, directory, runtime);

  const binary = join(root, 'framework-plugins');
  execFileSync('xcrun', [
    '--sdk',
    config.variant,
    'clang',
    '-target',
    config.target,
    '-F',
    directory,
    '-framework',
    name,
    '-Xlinker',
    '-rpath',
    '-Xlinker',
    '@executable_path/Frameworks',
    join(repo, 'tests/integration/plugins/ios-frameworks.c'),
    '-o',
    binary,
  ]);

  function launch(...args) {
    execFileSync('xcrun', ['simctl', 'spawn', device, binary, ...args], {
      env: { ...process.env, SIMCTL_CHILD_XDG_CONFIG_HOME: root },
      timeout: 30000,
    });
  }

  /* the same executable must launch both with and without the optional plugins. */
  launch('--core-only');
  copyFrameworks(config.slice, directory, plugins);
  launch();
});
