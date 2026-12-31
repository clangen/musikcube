/* build the Finder layout without opening Finder or requiring automation access. */
const repo = require('../shared/root');
const { createHash } = require('node:crypto');
const {
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  renameSync,
  rmSync,
  writeFileSync,
} = require('node:fs');
const { join, resolve } = require('node:path');
const run = require('../shared/run');

const [app, image] = process.argv.slice(2);
if (process.argv.length !== 4 || !app.endsWith('.app') || !image.endsWith('.dmg')) {
  throw new Error('Usage: node script/macos/create-appkit-dmg.js <bundle.app> <output.dmg>');
}

/* Xcode may put its older python3 ahead of Homebrew in PATH. */
const python = run('which', ['-a', 'python3'], { capture: true })
  .trim()
  .split('\n')
  .find(path => {
    const version = run(path, ['--version'], { capture: true });
    return Number(version.split('.')[1]) >= 11;
  });
if (!python) {
  throw new Error('Packaging a DMG requires Python 3.11 or newer with pip.');
}

const build = join(repo, 'build');
const contents = resolve(app, 'Contents');
const size = { width: 640, height: 430 };

/* keep the pinned tools local to the build and reuse them when signing. */
function installTools(staging) {
  const requirements = join(__dirname, 'dmgbuild-requirements.txt');
  const key = createHash('sha256').update(readFileSync(requirements)).digest('hex').slice(0, 12);
  const tools = join(build, 'dmgbuild-' + key);
  if (!existsSync(tools)) {
    const pending = join(staging, 'tools');
    run(python, [
      '-I',
      '-m',
      'pip',
      'install',
      '--disable-pip-version-check',
      '--quiet',
      '--only-binary=:all:',
      '--require-hashes',
      '--target',
      pending,
      '-r',
      requirements,
    ]);
    renameSync(pending, tools);
  }
  return tools;
}

function bundleValue(key) {
  return run('plutil', ['-extract', key, 'raw', join(contents, 'Info.plist')], {
    capture: true,
  }).trim();
}

mkdirSync(build, { recursive: true });
const staging = mkdtempSync(join(build, 'appkit-dmg-'));
try {
  const tools = installTools(staging);

  /* sips renders the Retina artwork at its native size. dmgbuild combines
  the two resolutions into a single Finder background. */
  const template = join(repo, 'src/musikcube/appkit/resources/installer.svg');
  const svg = join(staging, 'installer.svg');
  const retina = join(staging, 'installer@2x.png');
  const background = join(staging, 'installer.png');
  const version = bundleValue('CFBundleShortVersionString');
  const commit = bundleValue('MusikcubeCommit');
  if (!/^\d+(?:\.\d+){0,2}$/.test(version) || !/^[0-9a-f]{7,40}$/.test(commit)) {
    throw new Error('Expected a numeric version and Git revision in the app bundle.');
  }
  writeFileSync(
    svg,
    readFileSync(template, 'utf8').replace('{{VERSION}}', version).replace('{{COMMIT}}', commit),
  );
  run('sips', ['-s', 'format', 'png', svg, '--out', retina], { capture: true });
  run('sips', ['--resampleWidth', String(size.width), retina, '--out', background], {
    capture: true,
  });

  const settings = join(staging, 'layout.json');
  writeFileSync(
    settings,
    JSON.stringify({
      title: 'musikcube',
      format: 'UDZO',
      icon: join(contents, 'Resources/musikcube.icns'),
      background,
      window: { size },
      'icon-size': 112,
      'text-size': 14,
      contents: [
        { path: resolve(app), name: 'musikcube.app', x: 155, y: 214 },
        { path: '/Applications', type: 'link', x: 485, y: 214 },
      ],
    }),
  );
  const output = join(staging, 'musikcube.dmg');
  run(python, ['-s', '-m', 'dmgbuild', '-s', settings, 'musikcube', output], {
    env: { ...process.env, PYTHONPATH: tools, TMPDIR: staging },
  });
  renameSync(output, resolve(image));
  console.log('Created ' + image);
} finally {
  rmSync(staging, { recursive: true, force: true });
}
