/* Build, audit, and package the standalone Unix application. */
const run = require('../shared/run');
const {
  copyFileSync,
  cpSync,
  existsSync,
  mkdirSync,
  readdirSync,
  realpathSync,
  rmSync,
} = require('node:fs');
const { join } = require('node:path');
const { auditRuntime } = require('./runtime');
const {
  compilerNames,
  archiveCompiler,
  glibcVersion,
  packageArchive,
} = require('../shared/build-config');
const buildStandalone = require('./build-standalone');
const source = realpathSync(require('../shared/root'));

function stageArchive(config, output) {
  const { files, extension, strip, stripArguments, runtime: bin } = config;
  rmSync(output, { recursive: true, force: true });
  for (const directory of ['lib', 'plugins', 'locales', 'themes']) {
    mkdirSync(join(output, directory), { recursive: true });
  }
  for (const file of files) {
    copyFileSync(join(bin, file), join(output, file));
  }

  copyFileSync(join(source, 'LICENSE.txt'), join(output, 'LICENSE.txt'));

  /* keep assets separate from the binaries passed to the strip tool. */
  for (const directory of ['locales', 'themes']) {
    for (const name of readdirSync(join(bin, directory))) {
      if (name.endsWith('.json')) {
        copyFileSync(join(bin, directory, name), join(output, directory, name));
      }
    }
  }
  const presets = join(bin, 'plugins/projectM');
  if (files.includes('plugins/libprojectm' + extension) && existsSync(presets)) {
    cpSync(presets, join(output, 'plugins/projectM'), { recursive: true });
  }
  cpSync(join(bin, 'share/terminfo'), join(output, 'share/terminfo'), {
    recursive: true,
    verbatimSymlinks: true,
  });

  const binaries = files.map(file => join(output, file));

  console.log('Stripping staged binaries');
  run(strip, [...stripArguments, ...binaries], { env: config.env });
  if (config.codesign) {
    console.log('Signing staged binaries');
    for (const file of binaries) {
      run('codesign', ['--force', '--sign=-', file], { env: config.env });
    }
  }
}

exports.usage = compilerNames
  ? '[--tests] [--compiler=<name>]' +
    (glibcVersion ? ' [--sysroot <path>]' : '') +
    '\nCompiler profiles: ' +
    compilerNames.join(', ') +
    '. Default: ' +
    archiveCompiler +
    '.'
  : '';
exports.options = {
  compiler: { type: 'string' },
  sysroot: { type: 'string' },
  tests: { type: 'boolean' },
};

exports.build = async function build(options) {
  if (!packageArchive) {
    throw new Error('Standalone builds require Linux or macOS.');
  }
  const { version, 'skip-archive': skipArchive } = options;
  const config = await buildStandalone({ ...options, distribution: true });
  if (skipArchive) {
    console.log('Build complete; skipping archives.');
    return;
  }

  /* Scan the staged archive before creating release files. */
  const outName = `musikcube_${version}_${config.osArch}`;
  const destination = join(source, 'dist', version);
  const output = join(destination, outName);
  stageArchive(config, output);
  auditRuntime(output, config, run);

  run('tar', ['-cjf', output + '.tar.bz2', '-C', destination, outName], { env: config.env });
  packageArchive(destination, output, config, version);
  console.log('Standalone archives written to ' + destination);
};
