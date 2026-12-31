/* package device and simulator frameworks with their own SDK and dependency prefix. */
const run = require('./shared/run');
const { execFileSync } = require('node:child_process');
const {
  copyFileSync,
  mkdirSync,
  mkdtempSync,
  readdirSync,
  readFileSync,
  rmSync,
  writeFileSync,
} = require('node:fs');
const { join } = require('node:path');
const { buildConfiguration, iosSDKs } = require('./ios/build-config');
const { relinkLibrary } = require('./shared/apple-libraries');
const { prepare } = require('./ios/build-vendor-libraries');

const repo = require('./shared/root');
const root = join(repo, 'build', 'ios');
const { installDirectory } = require('./vendor-packages/unix/build-tools')(root);
const core = 'musikcore_native';

function inspect(command, ...args) {
  return execFileSync('xcrun', [command, ...args], { encoding: 'utf8' });
}

function installName(name) {
  return '@rpath/' + name + '.framework/' + name;
}

/* inspect the binaries from the completed XCFramework. both slices are arm64,
so an architecture check alone cannot detect a device and simulator mix-up. */
function verify(
  name,
  staged,
  { arch, coreEnv, deployment, libraries, platform, slice, target, variant },
) {
  const directory = join(staged, slice);
  const framework = join(directory, name + '.framework');
  const binary = join(framework, name);

  inspect('codesign', '--verify', framework);

  if (
    inspect(
      'plutil',
      '-extract',
      'CFBundleExecutable',
      'raw',
      join(framework, 'Info.plist'),
    ).trim() !== name
  ) {
    throw new Error('Wrong framework executable in ' + framework);
  }

  const version = inspect('vtool', '-show-build', binary);
  if (
    inspect('lipo', '-archs', binary).trim() !== arch ||
    !version.includes('platform ' + platform + '\n') ||
    !version.includes('minos ' + deployment + '\n')
  ) {
    throw new Error('Unexpected platform or deployment target for ' + binary + '\n' + version);
  }

  /* app frameworks resolve each other through @rpath. only Apple libraries
  can retain absolute paths after staging. */
  const [id, ...dependencies] = inspect('otool', '-L', binary)
    .trim()
    .split('\n')
    .slice(1)
    .map(line => line.trim().split(' (')[0]);
  if (id !== installName(name)) {
    throw new Error('Unexpected install name for ' + binary + ': ' + id);
  }

  const allowed = new Set(libraries.map(library => installName(library.name)));
  for (const path of dependencies) {
    if (
      !allowed.has(path) &&
      !path.startsWith('/System/Library/') &&
      !path.startsWith('/usr/lib/')
    ) {
      throw new Error('Unexpected dependency in ' + binary + ': ' + path);
    }
  }

  /* vendor libraries retain their upstream APIs. only musikcore and the
  plugins have repository-owned export lists. */
  if (allowed.has(id)) {
    console.log('Verified ' + name + ' for ' + variant);
    return;
  }

  const expected =
    name === core
      ? readFileSync(join(repo, 'src/musikcore/api-impl/exports.txt'), 'utf8').trim().split(/\s+/)
      : ['mc_plugin_get_api'];
  const symbols = inspect('nm', '-gUj', binary)
    .trim()
    .split('\n')
    .map(symbol => symbol.slice(1));
  if (expected.sort().join('\n') !== symbols.sort().join('\n')) {
    throw new Error('Unexpected public symbols in ' + binary);
  }

  /* compile an actual module import to catch missing or stale public headers. */
  if (name === core) {
    execFileSync(
      coreEnv.CC,
      [
        '-target',
        target,
        '-isysroot',
        coreEnv.SDKROOT,
        '-F',
        directory,
        '-fmodules',
        '-fmodules-cache-path=' + join(staged, '../..', 'modules'),
        '-fsyntax-only',
        '-Werror',
        '-x',
        'objective-c',
        '-',
      ],
      {
        env: coreEnv,
        input: '@import ' + name + ';\nunsigned check(void) { return mc_abi_version(); }\n',
        stdio: ['pipe', 'inherit', 'inherit'],
      },
    );
  }

  console.log(
    `Verified ${name} for ${variant} ${arch}, iOS ${deployment}, exports=${symbols.length}`,
  );
}

function stageFramework(name, source, output, binary, resolveDependency) {
  mkdirSync(output, { recursive: true });
  copyFileSync(join(source, 'Info.plist'), join(output, 'Info.plist'));
  copyFileSync(binary, join(output, name));

  if (name === core) {
    stageHeaders(output);
  }

  /* relinking signs the whole framework. adding headers afterwards invalidates it. */
  relinkLibrary(join(output, name), installName(name), resolveDependency);
}

/* stage only the current application API. incremental build trees can retain retired headers. */
function stageHeaders(output) {
  /* the Swift module owns the name musikcore. the native framework's
  headers must resolve sibling includes through its own module name. */
  const api = join(repo, 'include', 'musikcore');
  mkdirSync(join(output, 'Headers'));
  mkdirSync(join(output, 'Modules'));

  for (const header of readdirSync(api)) {
    if (header.endsWith('.h') && header !== 'plugin.h') {
      const contents = readFileSync(join(api, header), 'utf8');
      writeFileSync(
        join(output, 'Headers', header),
        contents.replaceAll('<musikcore/', '<' + core + '/'),
      );
    }
  }

  writeFileSync(
    join(output, 'Modules/module.modulemap'),
    'framework module ' + core + ' { umbrella header "musikcore.h" export * }\n',
  );
}

function build(config, temporary, skip) {
  const { coreEnv, cmake, libraries, toolchain, variant } = config;
  const prefix = prepare(config, skip);

  /* CMake discards cross-compilation settings if a cached compiler changes. */
  const directory = join(root, variant, 'core-' + toolchain);
  const vendors = new Map(libraries.map(({ name, file }) => [name, join(prefix, 'lib', file)]));

  run(
    'cmake',
    [
      '-S',
      repo,
      '-B',
      directory,
      ...cmake,
      '-DBUILD_TESTING=OFF',
      '-DMUSIKCORE_IOS_LIBRARIES=' + Array.from(vendors.keys()).join(';'),
      '-DMUSIKCORE_IOS_VENDOR=' + prefix,
      '-DMUSIKCORE_IOS_PLATFORM=' + config.bundlePlatform,
    ],
    { env: coreEnv },
  );

  run('cmake', ['--build', directory, '--target', 'ios_sdk', '--parallel', config.jobs.slice(2)], {
    env: coreEnv,
  });

  const plugins = readFileSync(join(directory, 'plugins.txt'), 'utf8').trim().split(/\s+/);
  const names = [core, ...plugins, ...vendors.keys()];

  /* the vendor recipes can record either the ABI filename or the unversioned
  linker alias. both must resolve to the same embedded framework. */
  const paths = new Map();
  for (const { name, file, alias } of libraries) {
    paths.set('@rpath/' + file, installName(name));
    paths.set('@rpath/' + alias, installName(name));
  }

  /* edit staged copies only. the incremental build still links against dylibs. */
  for (const name of names) {
    const framework = name + '.framework';
    const source = join(directory, 'frameworks', framework);
    const binary = vendors.get(name) ?? join(source, name);
    stageFramework(name, source, join(temporary, variant, framework), binary, path =>
      paths.get(path),
    );
  }

  return names;
}

function main() {
  const args = process.argv.slice(2);
  if (args.some(arg => !['--verbose', '--skip-vendor'].includes(arg))) {
    throw new Error('Usage: node script/build-ios.js [--verbose] [--skip-vendor]');
  }

  const profiles = iosSDKs.map(sdk => buildConfiguration(sdk, root));
  mkdirSync(root, { recursive: true });
  const output = join(root, 'sdk');
  const temporary = mkdtempSync(join(root, 'package-'));

  try {
    const sets = profiles.map(config => build(config, temporary, args.includes('--skip-vendor')));
    if (sets.some(names => names.join() !== sets[0].join())) {
      throw new Error('Device and Simulator plugin sets differ');
    }

    /* assemble and verify all pairs before replacing a previously usable SDK. */
    const staged = join(temporary, 'sdk');
    mkdirSync(staged);
    copyFileSync(join(repo, 'LICENSE.txt'), join(staged, 'LICENSE.txt'));

    for (const name of sets[0]) {
      const frameworks = profiles.flatMap(({ variant }) => [
        '-framework',
        join(temporary, variant, name + '.framework'),
      ]);
      const destination = join(staged, name + '.xcframework');
      run('xcodebuild', ['-create-xcframework', ...frameworks, '-output', destination]);

      for (const profile of profiles) {
        verify(name, destination, profile);
      }
    }

    installDirectory(staged, output, temporary);
    console.log('SDK: ' + output);
  } finally {
    rmSync(temporary, { recursive: true, force: true });
  }
}

try {
  main();
} catch (error) {
  console.error(error.message);
  process.exitCode = 1;
}
