const { readFileSync, writeFileSync } = require('node:fs');
const { join } = require('node:path');
const { createInterface } = require('node:readline');
const root = require('./shared/root');
const host = require('./shared/build-config');
const { build } = host.name === 'windows' ? require('./build-windows') : require('./unix/build');
const lastBuild = join(root, 'build-last.json');
const apps = [...Object.keys(host.apps), 'all'];
const configurations = ['release', 'debug'];
const modes = host.modes;

function loadSettings() {
  try {
    const settings = JSON.parse(readFileSync(lastBuild, 'utf8'));
    if (
      settings?.platform === process.platform &&
      apps.includes(settings.app) &&
      configurations.includes(settings.configuration) &&
      (modes.length ? modes.includes(settings.mode) : settings.mode === undefined)
    ) {
      return settings;
    }
  } catch (error) {
    if (error.code !== 'ENOENT' && !(error instanceof SyntaxError)) {
      throw error;
    }
  }
}

async function configure() {
  const input = createInterface({ input: process.stdin, output: process.stdout });
  const lines = input[Symbol.asyncIterator]();
  async function choose(label, choices, fallback) {
    for (;;) {
      process.stdout.write(`${label} (${choices.join(', ')}) [${fallback}]: `);
      const { done, value } = await lines.next();
      if (done) {
        throw new Error('Build configuration cancelled.');
      }
      const selection = value.trim().toLowerCase() || fallback;
      if (choices.includes(selection)) {
        return selection;
      }
    }
  }

  try {
    const app = await choose('App', apps, 'all');
    const mode = modes.length ? await choose('Build mode', modes, 'regular') : undefined;
    const configuration = await choose('Configuration', configurations, 'release');
    return { platform: process.platform, app, mode, configuration };
  } finally {
    input.close();
  }
}

async function main(args) {
  const usage =
    'Usage: node script/build.js [--configure | <app> [release|debug]' +
    (modes.length ? ' [--regular|--standalone]' : '') +
    ']\nApps: ' +
    apps.join(', ') +
    '\nRun without arguments to repeat the last build. Use --configure to choose again.';
  if (args.length === 1 && ['--help', '-h'].includes(args[0])) {
    console.log(usage);
    return;
  }

  let settings = args.length ? undefined : loadSettings();
  if (!settings) {
    if (!args.length || (args.length === 1 && args[0] === '--configure')) {
      settings = await configure();
    } else {
      const index = args.findIndex(arg => modes.some(mode => arg === '--' + mode));
      const mode = index === -1 ? modes[0] : args.splice(index, 1)[0].slice(2);
      const [app, configuration = 'release', extra] = args;
      if (extra !== undefined || !apps.includes(app) || !configurations.includes(configuration)) {
        throw new Error(usage);
      }
      settings = { platform: process.platform, app, mode, configuration };
    }
    writeFileSync(lastBuild, JSON.stringify(settings, null, 2) + '\n');
  }

  console.log(
    'Building ' + [settings.app, settings.mode, settings.configuration].filter(Boolean).join(' '),
  );
  await build(settings);
}

main(process.argv.slice(2)).catch(error => {
  console.error(error.message);
  process.exitCode = error.status ?? 1;
});
