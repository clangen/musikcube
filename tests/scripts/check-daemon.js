/* Exercise the installed-style daemon with an isolated library and lockfile. */
const assert = require('node:assert/strict');
const { once } = require('node:events');
const { createConnection } = require('node:net');
const { spawn, execFile } = require('node:child_process');
const {
  copyFileSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  rmSync,
  writeFileSync,
} = require('node:fs');
const { basename, dirname, join, resolve } = require('node:path');
const { promisify } = require('node:util');
const { stageTestRuntime } = require('./test-runtime');

const [parent, executable, gatePlugin] = process.argv.slice(2);
mkdirSync(parent, { recursive: true });
const root = mkdtempSync(join(resolve(parent), 'daemon-'));
const daemon = stageTestRuntime(resolve(executable), root);
const lockfile = join(root, 'daemon.lock');
const env = { ...process.env, XDG_CONFIG_HOME: root, MUSIKCUBED_LOCKFILE_OVERRIDE: lockfile };

function waitFor(child, stream, marker) {
  return new Promise((resolve, reject) => {
    let output = '';

    function onExit(code, signal) {
      stream.off('data', onData);
      reject(new Error(`Daemon exited before ${marker} (${code}, ${signal}): ${output}`));
    }

    function onData(chunk) {
      output += chunk;
      if (output.includes(marker)) {
        stream.off('data', onData);
        child.off('exit', onExit);
        resolve();
      }
    }

    child.once('exit', onExit);
    stream.on('data', onData);
  });
}

function run(...args) {
  return promisify(execFile)(daemon, args, { env, timeout: 7000 });
}

async function check() {
  await assert.rejects(
    run('--status'),
    error => error.code === 1 && /not running/i.test(error.stdout),
  );
  await assert.rejects(
    run('--command=pause'),
    error => error.code === 1 && /not running/i.test(error.stdout),
  );
  await assert.rejects(
    run('--command=unknown'),
    error => error.code === 1 && /--command=/.test(error.stderr),
  );
  const children = Array.from({ length: 4 }, () => {
    const child = spawn(daemon, ['--foreground'], { env, stdio: ['ignore', 'pipe', 'pipe'] });
    return { child, exited: once(child, 'exit') };
  });
  const deadline = setTimeout(() => children.forEach(({ child }) => child.kill('SIGKILL')), 15000);
  try {
    const winner = await Promise.any(
      children.map(async entry => {
        await waitFor(entry.child, entry.child.stdout, 'musikcubed ready');
        return entry;
      }),
    );
    for (const entry of children) {
      if (entry !== winner) {
        assert.deepEqual(await entry.exited, [0, null]);
      }
    }
    assert.equal(Number(readFileSync(lockfile, 'utf8')), winner.child.pid);
    assert.match((await run('--running')).stdout, /is running with pid/);

    /* Drain the startup scan before requesting and observing a second scan. */
    await waitFor(winner.child, winner.child.stderr, 'daemon: startup scan finished');
    const status = (await run('--status')).stdout;
    const lines = status.split('\n').map(line => line.trim());
    for (const field of [
      `musikcubed is running with pid ${winner.child.pid}`,
      `lockfile: ${lockfile}`,
      'indexer: idle',
      'rescan interval: disabled',
      'playback: stopped',
    ]) {
      assert(lines.includes(field), `Missing "${field}" in --status output:\n${status}`);
    }
    assert.match(status, /^[ \t]*volume: \d+%[ \t]*$/m);
    /* an incomplete command can span writes while the daemon serves other clients. */
    const socket = createConnection(`/tmp/musikcubed-${process.getuid()}/${winner.child.pid}.sock`);
    try {
      await once(socket, 'connect');
      socket.write('sta');
      await run('--command=pause');
      socket.end('tus\n');
      let reply = '';
      for await (const chunk of socket) {
        reply += chunk;
      }
      assert(reply.startsWith('+'));
      assert(reply.includes(`musikcubed is running with pid ${winner.child.pid}`));
    } finally {
      socket.destroy();
    }

    /* playback commands address the existing daemon, including when its queue is empty. */
    const commands = [
      'play',
      'pause',
      'play-pause',
      'stop',
      'next',
      'previous',
      'seek-forward',
      'seek-back',
    ];
    await Promise.all(commands.map(command => run('--command=' + command)));
    assert.equal(Number(readFileSync(lockfile, 'utf8')), winner.child.pid);
    assert.match((await run('--status')).stdout, /playback: stopped/);
    for (const percent of [0, 100, 37]) {
      await run('--command=volume', String(percent));
      assert((await run('--status')).stdout.includes(`volume: ${percent}%`));
    }
    for (const invalid of ['', '-1', '101', '3.5', '37x']) {
      await assert.rejects(run('--command=volume', invalid), { code: 1 });
    }
    assert((await run('--status')).stdout.includes('volume: 37%'));
    const rescanned = waitFor(winner.child, winner.child.stderr, 'daemon: manual scan finished');
    assert(winner.child.kill('SIGUSR1'));
    await rescanned;

    assert(winner.child.kill('SIGTERM'));
    assert.deepEqual(await winner.exited, [0, null]);
    assert(!existsSync(lockfile));

    /* Background startup must return failure when the child cannot publish its PID. */
    const blocked = lockfile + '.pid';
    mkdirSync(blocked);
    await assert.rejects(run('--start'), { code: 1 });
    assert(!existsSync(lockfile));
    rmSync(blocked, { recursive: true });

    /* competing launchers should report success only after an owner is ready. */
    await Promise.all(
      Array.from({ length: 4 }, async () => {
        await run('--start');
        assert(existsSync(lockfile));
      }),
    );
    assert(existsSync(lockfile));
    assert.match((await run('--running')).stdout, /is running with pid/);
    await run('--stop');
    assert(!existsSync(lockfile));
    /* the timer must start the indexer even when startup scanning is disabled. */
    writeFileSync(
      join(root, 'musikcube', 'libraries.json'),
      JSON.stringify({
        default_local: { scan_on_startup: false },
        servers: [],
        tabs: [0],
        selected: 0,
      }),
    );
    writeFileSync(
      join(root, 'musikcube', 'settings.json'),
      JSON.stringify({
        DaemonRescanIntervalSeconds: 1,
      }),
    );
    /* hold a real scan inside the indexer provider with its write transaction open. */
    copyFileSync(gatePlugin, join(dirname(daemon), 'plugins', basename(gatePlugin)));
    const scanning = spawn(daemon, ['--foreground'], {
      env: { ...env, MUSIKCORE_TEST_INDEX_MODE: 'cancel' },
      stdio: ['ignore', 'pipe', 'pipe'],
    });
    const exited = once(scanning, 'exit');
    children.push({ child: scanning, exited });
    await Promise.all([
      waitFor(scanning, scanning.stderr, 'starting periodic scan'),
      waitFor(scanning, scanning.stderr, 'waiting'),
    ]);
    await waitFor(scanning, scanning.stderr, 'skipping periodic scan');
    assert.match((await run('--status')).stdout, /rescan interval: 1 s/);
    assert.match((await run('--status')).stdout, /^[ \t]*indexer: indexing[ \t]*$/m);
    assert(scanning.kill('SIGTERM'));
    assert.deepEqual(await exited, [0, null]);
    await assert.rejects(
      run('--status'),
      error => error.code === 1 && /not running/i.test(error.stdout),
    );
    rmSync(root, { recursive: true });
  } catch (error) {
    children.forEach(({ child }) => child.kill('SIGKILL'));
    await run('--stop').catch(() => {});
    console.error(`Daemon fixture retained at ${root}`);
    throw error;
  } finally {
    clearTimeout(deadline);
  }
}

check().catch(error => {
  console.error(error);
  process.exitCode = 1;
});
