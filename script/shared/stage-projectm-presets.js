/* refresh independently of the vendor cache so a new preset needs no library rebuild. */
const { execFileSync } = require('node:child_process');
const {
  copyFileSync,
  cpSync,
  existsSync,
  lstatSync,
  mkdirSync,
  readFileSync,
  rmSync,
  writeFileSync,
} = require('node:fs');
const { dirname, join } = require('node:path');
const sanitizePresets = require('../vendor-packages/shared/sanitize-projectm-presets');

const { url: repository, ref } = require('../vendor-packages/manifest.json').assets
  .additionalPresets;
const [work, vendor, plugins] = process.argv.slice(2);
const source = join(work, 'source');
const assets = join(work, 'assets');
const runtime = join(plugins, 'projectM');

function git(...args) {
  return execFileSync('git', args, {
    cwd: source,
    encoding: 'utf8',
    stdio: 'pipe',
    timeout: 30000,
  });
}

mkdirSync(source, { recursive: true });
if (!existsSync(join(source, '.git'))) {
  git('init', '--quiet');
  git('config', 'core.autocrlf', 'false');
}

let revision;
try {
  git('fetch', '--quiet', '--depth=1', '--no-tags', repository, ref);
  revision = 'FETCH_HEAD';
} catch (error) {
  try {
    revision = git('rev-parse', '--verify', 'HEAD').trim();
  } catch {
    throw error;
  }
  console.warn(
    `Could not refresh ${repository}, using cached revision ${revision}. ${error.message}`,
  );
}
git('checkout', '--quiet', '--detach', revision);

/* both collections identify their revision in the staged readme. leave
hundreds of unchanged files alone when rebuilding the same configuration. */
const readme =
  readFileSync(join(vendor, 'README.md'), 'utf8') +
  `Additional presets from ${repository}, revision ${git('rev-parse', 'HEAD').trim()}.\n`;
function current(directory) {
  const path = join(directory, 'README.md');
  return existsSync(path) && readFileSync(path, 'utf8') === readme;
}
if (current(assets) && current(runtime)) {
  return;
}

/* only ship tracked preset files, excluding Git metadata and repository tooling. */
const files = git('ls-files', '-z', '--', '*.milk').split('\0').filter(Boolean);
if (!files.length) {
  throw new Error(`No projectM presets found in ${repository}`);
}
rmSync(assets, { recursive: true, force: true });
cpSync(vendor, assets, { recursive: true });
for (const file of files) {
  const path = join(source, file);
  if (!lstatSync(path).isFile()) {
    throw new Error(`Expected a projectM preset file at ${path}`);
  }
  const destination = join(assets, file);
  mkdirSync(dirname(destination), { recursive: true });
  copyFileSync(path, destination);
}
sanitizePresets(assets);

/* publish the same collection as the SDK install, including upstream removals. */
rmSync(runtime, { recursive: true, force: true });
cpSync(assets, runtime, { recursive: true });
writeFileSync(join(assets, 'README.md'), readme);
writeFileSync(join(runtime, 'README.md'), readme);
