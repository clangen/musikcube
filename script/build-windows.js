const { existsSync, readFileSync } = require('node:fs');
const { join } = require('node:path');
const root = require('./shared/root');
const run = require('./shared/run');
const { buildConfiguration } = require('./windows/build-config');
const { ask } = require('./shared/cli');

function eguiTools(cache) {
  if (!existsSync(cache)) {
    return;
  }

  const content = readFileSync(cache, 'utf8');
  const tools = /^MUSIKCUBE_EGUI_TOOLS:INTERNAL=(.*)$/m.exec(content);

  if (tools && !tools[1].split(';').every(file => existsSync(file))) {
    return;
  }

  const missing = /^MUSIKCUBE_EGUI_MISSING:INTERNAL=(.*)$/m.exec(content);

  return missing?.[1].split(';').filter(Boolean);
}

async function build({ app, configuration }) {
  const { directory, preset, targets } = buildConfiguration(configuration, app);
  const cache = join(directory, 'CMakeCache.txt');
  const wantsEgui = app === 'all' || app === 'egui';
  let missing = wantsEgui ? eguiTools(cache) : [];
  const generate = () => run(process.execPath, ['script/windows/generate-solution.js']);
  const solution = () =>
    ['musikcube.slnx', 'musikcube.sln'].find(
      name => existsSync(join(directory, name)) && existsSync(join(root, name)),
    );

  /* recheck previously missing tools in case the user installed them since configuration. */
  if (
    !solution() ||
    !existsSync(cache) ||
    !existsSync(join(directory, 'musikcube-apps.vcxproj')) ||
    missing?.length !== 0
  ) {
    generate();
    missing = wantsEgui ? eguiTools(cache) : [];
  }

  if (missing?.length) {
    const names = missing
      .map(name => (name === 'rust' ? 'Rust (rustc and Cargo)' : name))
      .join(' and ');
    const question = `${names} unavailable. Install locally in build/tooling for egui? [y/N] `;
    const install =
      process.stdin.isTTY && !process.env.CI && /^y(es)?$/i.test(await ask(question, 'n'));

    if (install) {
      require('./windows/stage-egui-tools')(missing);
      generate();

      if (eguiTools(cache)?.length !== 0) {
        throw new Error('CMake could not use the staged egui tools. Check the [egui] diagnostics.');
      }
    } else {
      const message = 'Skipping egui because ' + names + ' could not be found or used.';

      if (app === 'egui') {
        throw new Error(message);
      }

      console.warn(message);
    }
  }

  if (app === 'egui' || app === 'winapi') {
    const file = solution();
    if (file && !readFileSync(join(directory, file), 'utf8').includes(targets[0] + '.vcxproj')) {
      const setup =
        app === 'egui'
          ? 'Check Rust and Cargo and enable MUSIKCUBE_BUILD_EGUI.'
          : 'Enable MUSIKCUBE_BUILD_NATIVE_APP.';

      throw new Error(`${app} is missing from ${file}. ${setup} Regenerate the solution.`);
    }
  }

  run('cmake', ['--build', '--preset', preset, '--parallel', '--target', ...targets]);
}

module.exports = { build };

if (require.main === module) {
  const configuration = process.argv[2] ?? 'release';
  if (process.argv.length > 3 || !['release', 'debug'].includes(configuration)) {
    console.error('Usage: node script/build-windows.js [release|debug]');
    process.exit(1);
  }
  build({ app: 'all', configuration }).catch(error => {
    console.error(error.message);
    process.exitCode = error.status ?? 1;
  });
}
