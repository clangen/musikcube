/* Build the Windows release and optionally package the application and SDK. */
const run = require('./run');
const { cpSync, existsSync, mkdirSync, rmSync } = require('node:fs');
const { join, resolve } = require('node:path');

exports.usage = '[--with-milkdrop]';
exports.options = { 'with-milkdrop': { type: 'boolean' } };

const milkdropFiles = [
  'plugins/milkdrop2.dll',
  'plugins/Milkdrop2',
  'D3DX9_43.dll',
  'D3DCompiler_43.dll',
];

const root = resolve(__dirname, '..');
const build = join(root, 'build', 'windows-x64');
const source = join(root, 'bin64', 'Release');

function zip(stage, name) {
  const archive = join(stage, '..', `${name}.zip`);
  /* Recreating the ZIP prevents deleted files from surviving a repeat release. */
  rmSync(archive, { force: true });
  run('7z', ['a', '-tzip', archive, '.', '-mx=9'], { cwd: stage });
}

exports.build = function buildArchive({ version, clean = false, 'with-milkdrop': withMilkdrop, 'skip-archive': skipArchive }) {
  const dist = join(root, 'dist', version);
  const milkdropSolution = join(root, '..', 'milkdrop2-musikcube', 'milkdrop2-musikcube.sln');
  if (withMilkdrop && !existsSync(milkdropSolution)) {
    throw new Error(`MilkDrop checkout not found: ${milkdropSolution}`);
  }
  run(process.execPath, [join(root, 'script', 'generate-windows-solution.js')]);
  if (clean) {
    run('cmd.exe', ['/d', '/c', join(root, 'script', 'clean-win.bat')]);
  }
  run('cmake', ['--build', '--preset', 'windows-release', '--parallel']);
  if (withMilkdrop) {
    run('MSBuild.exe', [milkdropSolution, ...(clean ? ['/t:Rebuild'] : []), '/restore', '/p:RestorePackagesConfig=true', '/m', '/nologo',
      '/verbosity:minimal', '/p:Configuration=Release', '/p:Platform=x64', '/p:PlatformToolset=v145']);
  }
  if (skipArchive) {
    console.log('Build complete; skipping archives.');
    return;
  }

  const appName = `musikcube_${version}_win64`;
  const wtlName = `musikcube_${version}_wtl_win64`;
  const app = join(dist, appName);
  const wtl = join(dist, wtlName);
  rmSync(app, { recursive: true, force: true });
  rmSync(wtl, { recursive: true, force: true });
  mkdirSync(app, { recursive: true });

  /* the WTL build installs the configured runtime. add only the terminal
  frontend and, when requested, the external MilkDrop files. */
  for (const file of ['musikcube.exe', 'musikcube-cmd.exe', 'resources/tui']) {
    cpSync(join(source, file), join(app, file), { recursive: true });
  }
  if (withMilkdrop) {
    for (const file of milkdropFiles) {
      cpSync(join(source, file), join(app, file), { recursive: true });
    }
  }
  run('cmake', [`-DCORE_BUILD=${build}`, `-DAPP_DIR=${app}`, `-DWTL_DIR=${wtl}`, `-DCLEAN=${clean}`,
    '-P', join(root, '.cmake/BuildWindowsWtl.cmake')]);
  run(process.execPath, [join(__dirname, 'scan-standalone-windows.js'), app, wtl]);
  for (const [variant, name] of [['tui', appName], ['wtl', wtlName]]) {
    zip(join(dist, name), name);
    run(process.execPath, [join(root, 'tests/scripts/check-windows-archive.js'), join(dist, `${name}.zip`), variant]);
  }

  const sdkName = `musikcore_sdk_${version}_win64`;
  const sdk = join(dist, sdkName);
  rmSync(sdk, { recursive: true, force: true });
  mkdirSync(sdk, { recursive: true });
  run('cmake', ['--install', build, '--config', 'Release', '--component', 'musikcoreSDK', '--prefix', sdk]);
  zip(sdk, sdkName);
};
