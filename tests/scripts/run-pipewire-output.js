/* run the native output against an isolated PipeWire/PulseAudio null sink. */
const { execFile, spawn, spawnSync } = require('node:child_process');
const {
  chmodSync,
  closeSync,
  copyFileSync,
  mkdirSync,
  mkdtempSync,
  openSync,
  rmSync,
  writeFileSync,
} = require('node:fs');
const { basename, join, resolve } = require('node:path');
const { promisify } = require('node:util');
const { setTimeout: delay } = require('node:timers/promises');
const { stageTestRuntime } = require('./test-runtime');

const [dbus, parent, executable, plugin, driver = '', fixture = '', root] = process.argv.slice(2);
if (!dbus || !parent || !executable || !plugin) {
  throw new Error('Expected D-Bus launcher, fixture root, test executable, and plugin.');
}
if (!root) {
  const fixtureParent = join(resolve(parent), 'tests', 'bin', 'isolated');
  mkdirSync(fixtureParent, { recursive: true });
  const runtimeDir = mkdtempSync(join(fixtureParent, 'pipewire-'));
  chmodSync(runtimeDir, 0o700);
  const session = spawnSync(
    dbus,
    [
      '--',
      process.execPath,
      __filename,
      dbus,
      parent,
      executable,
      plugin,
      driver,
      fixture,
      runtimeDir,
    ],
    {
      env: { ...process.env, XDG_RUNTIME_DIR: runtimeDir },
      stdio: 'inherit',
    },
  );
  if (session.error) console.error(session.error.message);
  if (session.status === 0) rmSync(runtimeDir, { recursive: true, force: true });
  process.exit(session.status ?? 1);
}
const env = {
  ...process.env,
  XDG_RUNTIME_DIR: root,
  PIPEWIRE_RUNTIME_DIR: root,
  GIO_USE_VFS: 'local',
  XDG_CONFIG_HOME: join(root, 'config'),
  XDG_CACHE_HOME: join(root, 'cache'),
  XDG_STATE_HOME: join(root, 'state'),
  PIPEWIRE_REMOTE: 'pipewire-0',
  PULSE_SERVER: `unix:${join(root, 'pulse', 'native')}`,
};
const logs = openSync(join(root, 'services.log'), 'w');
const processes = [];
const execute = promisify(execFile);
const services = new AbortController();

function start(command) {
  const child = spawn(command, [], { env, stdio: ['ignore', logs, logs] });
  child.once('error', error => services.abort(error));
  const closed = new Promise(resolve =>
    child.once('close', (code, signal) => {
      services.abort(new Error(`${command} exited (${signal || code})`));
      resolve();
    }),
  );
  processes.push({ child, closed });
}

function run(command, args) {
  return execute(command, args, { env, signal: services.signal });
}

/* the CLI probes verify a working protocol connection. socket creation alone
does not guarantee that clients can issue commands yet. */
async function waitForServer(command, args) {
  while (true) {
    try {
      await run(command, args);
      return;
    } catch (error) {
      services.signal.throwIfAborted();
      if (typeof error.code !== 'number') throw error;
    }
    await delay(100, undefined, { signal: services.signal });
  }
}

async function* publishedNodes() {
  /* monitor emits an initial registry snapshot and subsequent change arrays. */
  const monitor = spawn('pw-dump', ['--monitor', '--no-colors'], {
    env,
    stdio: ['ignore', 'pipe', logs],
    signal: services.signal,
  });
  const closed = new Promise(resolve => monitor.once('close', resolve));
  monitor.once('error', error => services.abort(error));
  let pending = '';
  try {
    monitor.stdout.setEncoding('utf8');
    for await (const chunk of monitor.stdout) {
      pending += chunk;
      let end;
      while ((end = /^\]\s*$/m.exec(pending))) {
        const objects = JSON.parse(pending.slice(0, end.index + 1));
        pending = pending.slice(end.index + end[0].length);
        for (const item of objects) {
          if (item.type === 'PipeWire:Interface:Node' && item.info?.props) yield item;
        }
      }
    }
    services.signal.throwIfAborted();
    throw new Error('pw-dump exited while waiting for an audio node');
  } finally {
    monitor.kill('SIGKILL');
    await closed;
  }
}

async function main() {
  const timeout = setTimeout(
    () => services.abort(new Error('PipeWire startup deadline expired')),
    10000,
  );
  try {
    start('pipewire');
    await waitForServer('pw-cli', ['info', '0']);
    start('wireplumber');
    start('pipewire-pulse');
    await waitForServer('pactl', ['info']);
    const sink = await run('pactl', [
      'load-module',
      'module-null-sink',
      'sink_name=musikcube_plugin_test',
    ]);
    /* some PulseAudio compatibility servers accept the request without creating a module. */
    if (!sink.stdout.trim()) {
      await run('pw-cli', [
        'create-node',
        'adapter',
        '{ factory.name = support.null-audio-sink node.name = musikcube_plugin_test media.class = Audio/Sink object.linger = true audio.position = [ FL FR ] }',
      ]);
    }
    /* subscribe before launching the client so even a short stream is visible.
    only the native PipeWire plugin test checks the stream name. */
    let output;
    for await (const node of publishedNodes()) {
      const props = node.info.props;
      if (!output) {
        if (props['node.name'] !== 'musikcube_plugin_test') continue;
        output = runOutput(String(node.id));
        if (!driver && !fixture) {
          output.catch(error => services.abort(error));
          continue;
        }
      } else {
        if (props['media.class'] !== 'Stream/Output/Audio') continue;
        if (props['node.name'] !== 'musikcube') {
          throw new Error(`Expected playback node.name musikcube, got ${props['node.name']}`);
        }
      }
      clearTimeout(timeout);
      return await output;
    }
  } catch (error) {
    services.abort(error);
    throw services.signal.reason || error;
  } finally {
    clearTimeout(timeout);
  }
}

async function runOutput(id) {
  let command = executable;
  let args = fixture ? [plugin, fixture] : [plugin];
  if (driver) {
    command = stageTestRuntime(resolve(executable), root);
    copyFileSync(plugin, join(root, 'runtime', 'plugins', basename(plugin)));
    args = [driver, driver === 'PulseAudio' ? 'musikcube_plugin_test' : ''];
  }
  if (driver === 'PipeWire' || (!driver && !fixture)) {
    // The null sink needs no D-Bus integration in the client. Unloading the
    // client's D-Bus module can leave libdbus caches visible to LeakSanitizer.
    const clientConfig = join(env.XDG_CONFIG_HOME, 'pipewire', 'client.conf.d');
    mkdirSync(clientConfig, { recursive: true });
    writeFileSync(
      join(clientConfig, '90-test.conf'),
      'context.properties = { support.dbus = false }\n',
    );
  }
  try {
    await execute(command, args, {
      env: {
        ...env,
        MUSIKCUBE_TEST_PIPEWIRE_DEVICE: id,
        MUSIKCUBE_TEST_PULSE_DEVICE: 'musikcube_plugin_test',
      },
      timeout: 15000,
      signal: services.signal,
      killSignal: 'SIGKILL',
    });
  } catch (error) {
    throw (
      services.signal.reason ||
      new Error(`PipeWire output failed: ${error.stderr || error.message}`)
    );
  }
}

main()
  .catch(error => {
    console.error(`${error.message}; service log: ${join(root, 'services.log')}`);
    process.exitCode = 1;
  })
  .finally(async () => {
    const exited = Promise.all(processes.map(service => service.closed));
    const escalate = setTimeout(() => {
      for (const { child } of processes) child.kill('SIGKILL');
    }, 500);
    try {
      for (const { child } of processes.reverse()) child.kill('SIGTERM');
      await exited;
    } finally {
      clearTimeout(escalate);
      closeSync(logs);
    }
  });
