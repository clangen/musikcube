const { cpSync, mkdirSync, readFileSync, readdirSync, rmSync } = require('node:fs');
const { join } = require('node:path');
const platform = process.platform === 'darwin' ? require('../macos/runtime') : require('../linux/runtime');

function auditRuntime(runtime, { audit, env }, run, files) {
  console.log('Scanning standalone dependencies in ' + runtime);
  const args = [join(__dirname, 'scan-standalone.js'), runtime, ...audit];
  if (files) {
    args.push('--files', ...files);
  }
  run(process.execPath, args, { env });
}

function stageRuntime(config, run) {
  const { buildDirectory, runtime, vendor, extension, type = 'Release', targets = [] } = config;
  /* use the production targets for this build. stale plugins and a previously
  built terminal player may still be present in an incremental build. */
  const manifest = join(buildDirectory, 'CMakeFiles', `runtime-plugins-${type}.txt`);
  const plugins = readFileSync(manifest, 'utf8').split(/\r?\n/).filter(Boolean);
  const files = ['musikcubed', 'libmusikcore' + extension, ...plugins];
  if (!targets.length || targets.includes('musikcube') || targets.includes('musikcube-appkit')) {
    files.unshift('musikcube');
  }

  const lib = join(runtime, 'lib');
  const terminfo = join(runtime, 'share/terminfo');
  rmSync(lib, { recursive: true, force: true });
  mkdirSync(lib, { recursive: true });
  rmSync(terminfo, { recursive: true, force: true });
  cpSync(join(vendor, 'sysroot/usr/share/terminfo'), terminfo, { recursive: true, verbatimSymlinks: true });

  platform.stageLibraries({ ...config, files }, run);
  for (const name of readdirSync(lib)) {
    files.push(join('lib', name));
  }
  platform.fixupRuntime(runtime, files, run);
  auditRuntime(runtime, config, run, files);
  return files;
}

module.exports = { stageRuntime, auditRuntime };
