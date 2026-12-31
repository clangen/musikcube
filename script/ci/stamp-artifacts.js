/* Name the final downloads without changing package metadata or archive contents. */
const { execFileSync } = require('node:child_process');
const { existsSync, readdirSync, renameSync } = require('node:fs');
const { join } = require('node:path');
const archiveVersion = require('../shared/archive-version');

const platform = process.argv[2];
const extensions = {
  linux: ['.tar.bz2', '.deb', '.rpm'],
  macos: ['.zip', '.dmg'],
  windows: ['.zip'],
}[platform];

try {
  if (!extensions || process.argv.length !== 3) {
    throw new Error('Usage: node script/ci/stamp-artifacts.js <linux|macos|windows>');
  }
  const root = require('../shared/root');
  const version = archiveVersion();
  const commit = execFileSync('git', ['rev-parse', '--short=7', 'HEAD'], {
    cwd: root,
    encoding: 'utf8',
  }).trim();
  const directory =
    platform === 'windows' ? join(root, 'build', 'windows-archives') : join(root, 'dist', version);
  const files = readdirSync(directory, { withFileTypes: true })
    .filter(entry => entry.isFile())
    .map(entry => entry.name);
  if (platform === 'linux' && files.some(file => file.endsWith('.tar.gz'))) {
    extensions.push('.tar.gz');
  }
  const renames = extensions.flatMap(extension => {
    const matches = files.filter(file => file.endsWith(extension));
    if (!matches.length) {
      throw new Error(`No ${extension} artifacts in ${directory}`);
    }
    return matches.map(file => {
      let stem = file.slice(0, -extension.length);
      if (stem.endsWith(`-${commit}`)) {
        return [file, file];
      }
      if (platform === 'linux' && extension === '.tar.gz') {
        if (!/^musikcube-egui-.+-linux-x64$/.test(stem)) {
          throw new Error(`Unexpected Linux egui archive: ${file}`);
        }
        stem = `musikcube_${version}_linux_egui_x86_64`;
      } else if (platform === 'macos') {
        stem = stem.replace(
          `musikcube-appkit_${version}_macos_`,
          `musikcube_${version}_macos_appkit_`,
        );
      } else if (platform === 'windows') {
        const match = stem.match(/^musikcube-(.+)-windows-(\w+)$/);
        if (!match) {
          throw new Error(`Unexpected Windows archive: ${file}`);
        }
        const [, app, arch] = match;
        const variant = app === 'tui' ? '' : `_${app}`;
        stem = `musikcube_${version}_windows${variant}_${arch}`;
      }
      return [file, `${stem}-${commit}${extension}`];
    });
  });
  for (const [from, to] of renames) {
    if (from !== to && existsSync(join(directory, to))) {
      throw new Error(`Artifact already exists: ${to}`);
    }
  }
  for (const [from, to] of renames) {
    if (from !== to) renameSync(join(directory, from), join(directory, to));
    console.log(to);
  }
} catch (error) {
  console.error(error.message);
  process.exitCode = 1;
}
