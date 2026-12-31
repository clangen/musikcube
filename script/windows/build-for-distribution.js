/* Build the Windows release and optionally package the application and SDK. */
const run = require('../shared/run');
const { cpSync, existsSync, mkdirSync, rmSync } = require('node:fs');
const { join } = require('node:path');

exports.usage = '[--with-milkdrop]';
exports.options = { 'with-milkdrop': { type: 'boolean' } };

const milkdropFiles = [
  'plugins/milkdrop2.dll',
  'plugins/Milkdrop2',
  'D3DX9_43.dll',
  'D3DCompiler_43.dll',
];

const root = require('../shared/root');
const { buildConfiguration } = require('./build-config');
const { directory: build, preset } = buildConfiguration('release');
const source = join(root, 'bin', 'release');

function zip(stage, name) {
  const archive = join(stage, '..', `${name}.zip`);
  /* Recreating the ZIP prevents deleted files from surviving a repeat release. */
  rmSync(archive, { force: true });
  run('7z', ['a', '-tzip', archive, '.', '-mx=9'], { cwd: stage });
}

exports.build = function buildArchive({
  version,
  clean = false,
  'with-milkdrop': withMilkdrop,
  'skip-archive': skipArchive,
}) {
  const dist = join(root, 'dist', version);
  const milkdropSolution = join(root, '..', 'milkdrop2-musikcube', 'milkdrop2-musikcube.sln');
  if (withMilkdrop && !existsSync(milkdropSolution)) {
    throw new Error(`MilkDrop checkout not found: ${milkdropSolution}`);
  }
  run(process.execPath, [
    join(__dirname, 'generate-solution.js'),
    '-DMUSIKCUBE_BUILD_NATIVE_APP=ON',
  ]);
  if (clean) {
    run(process.execPath, ['script/clean.js']);
  }
  run('cmake', ['--build', '--preset', preset, '--parallel']);
  if (withMilkdrop) {
    run('MSBuild.exe', [
      milkdropSolution,
      ...(clean ? ['/t:Rebuild'] : []),
      '/restore',
      '/p:RestorePackagesConfig=true',
      '/m',
      '/nologo',
      '/verbosity:minimal',
      '/p:Configuration=Release',
      '/p:Platform=x64',
      '/p:PlatformToolset=v145',
    ]);
  }
  if (skipArchive) {
    console.log('Build complete; skipping archives.');
    return;
  }

  const appName = `musikcube_${version}_win64`;
  const winapiName = `musikcube_${version}_winapi_win64`;
  const app = join(dist, appName);
  const winapi = join(dist, winapiName);
  rmSync(app, { recursive: true, force: true });
  rmSync(winapi, { recursive: true, force: true });
  mkdirSync(app, { recursive: true });

  /* install into a clean directory so disabled plugins cannot leak into either archive. */
  const runtime = join(build, 'package-runtime');
  rmSync(runtime, { recursive: true, force: true });
  for (const component of ['musikcoreSDK', 'musikcorePlugins']) {
    run(
      'cmake',
      ['--install', build, '--config', 'Release', '--component', component, '--prefix', runtime],
      { capture: true },
    );
  }
  cpSync(join(runtime, 'bin'), app, { recursive: true });
  for (const file of ['musikcube.exe', 'musikcube-cmd.exe', 'resources/tui']) {
    cpSync(join(source, file), join(app, file), { recursive: true });
  }
  if (withMilkdrop) {
    for (const file of milkdropFiles) {
      cpSync(join(source, file), join(app, file), { recursive: true });
    }
  }
  cpSync(app, winapi, { recursive: true });
  cpSync(join(source, 'musikcube-winapi.exe'), join(winapi, 'musikcube-winapi.exe'));
  cpSync(join(source, 'resources/wtl'), join(winapi, 'resources/wtl'), { recursive: true });

  run(process.execPath, [join(__dirname, 'scan-standalone.js'), app, winapi]);
  for (const [variant, name] of [
    ['tui', appName],
    ['winapi', winapiName],
  ]) {
    zip(join(dist, name), name);
    run(process.execPath, [
      join(root, 'tests/scripts/check-windows-archive.js'),
      join(dist, `${name}.zip`),
      variant,
    ]);
  }

  const sdkName = `musikcore_sdk_${version}_win64`;
  const sdk = join(dist, sdkName);
  rmSync(sdk, { recursive: true, force: true });
  mkdirSync(sdk, { recursive: true });
  run('cmake', [
    '--install',
    build,
    '--config',
    'Release',
    '--component',
    'musikcoreSDK',
    '--prefix',
    sdk,
  ]);
  zip(sdk, sdkName);
};
