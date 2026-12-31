const assert = require('node:assert/strict');
const { execFileSync, spawnSync } = require('node:child_process');
const fs = require('node:fs');
const { join, resolve } = require('node:path');
const test = require('node:test');
const { pathToFileURL } = require('node:url');

test('projectM follows HEAD alongside the vendor collection and reuses a cached checkout offline', t => {
  const root = resolve(__dirname, '../..');
  fs.mkdirSync(join(root, 'build'), { recursive: true });
  const dir = fs.mkdtempSync(join(root, 'build/test-projectm-'));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  const repo = join(dir, 'repository');
  const presets = join(dir, 'plugins/projectM');
  fs.mkdirSync(join(dir, 'vendor'));
  fs.writeFileSync(join(dir, 'vendor/README.md'), 'Vendor presets.\n');
  fs.writeFileSync(join(dir, 'vendor/base.milk'), 'base');

  /* redirect Git to a local repository and forbid network access. */
  function stage() {
    return spawnSync(
      process.execPath,
      [join(root, 'script/shared/stage-projectm-presets.js'), 'work', 'vendor', 'plugins'],
      {
        cwd: dir,
        encoding: 'utf8',
        env: {
          ...process.env,
          GIT_ALLOW_PROTOCOL: 'file',
          GIT_CONFIG_COUNT: '1',
          GIT_CONFIG_KEY_0: `url.${pathToFileURL(repo).href}.insteadOf`,
          GIT_CONFIG_VALUE_0: 'https://github.com/clangen/projectM-presets.git',
        },
      },
    );
  }
  function git(...args) {
    execFileSync(
      'git',
      [
        '-c',
        'user.email=test@example.org',
        '-c',
        'user.name=test',
        '-c',
        'commit.gpgsign=false',
        ...args,
      ],
      { cwd: repo },
    );
  }

  assert.notEqual(stage().status, 0);
  fs.mkdirSync(repo);
  git('init', '--quiet');
  fs.writeFileSync(join(repo, 'extra.milk'), 'extra');
  fs.writeFileSync(join(repo, 'ignore.txt'), 'unrelated');
  git('add', '.');
  git('commit', '-qm', 'initial');
  assert.equal(stage().status, 0);
  assert.deepEqual(fs.readdirSync(presets).sort(), ['README.md', 'base.milk', 'extra.milk']);

  git('mv', 'extra.milk', 'new [mix].milk');
  git('commit', '-qm', 'rename');
  assert.equal(stage().status, 0);
  assert.deepEqual(fs.readdirSync(presets).sort(), ['README.md', 'base.milk', 'new (mix).milk']);
  fs.renameSync(repo, join(dir, 'offline'));
  fs.rmSync(presets, { recursive: true });
  const offline = stage();
  assert.equal(offline.status, 0, offline.stderr);
  assert.match(offline.stderr, /using cached revision/);
  assert.equal(fs.readFileSync(join(presets, 'new (mix).milk'), 'utf8'), 'extra');
});
