const assert = require('node:assert/strict');
const { execFile } = require('node:child_process');
const { once } = require('node:events');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');
const { createConnection, createServer } = require('node:net');
const { promisify } = require('node:util');
const { DOWN, UP } = require('../support/catalog');

async function daemonPorts() {
  const servers = [createServer(), createServer()];
  try {
    await Promise.all(servers.map(server => {
      const listening = once(server, 'listening');
      server.listen(0, '127.0.0.1');
      return listening;
    }));
    return servers.map(server => server.address().port);
  } finally {
    await Promise.all(servers.map(server => new Promise(resolve => server.close(resolve))));
  }
}

async function selectMode(terminal, keys) {
  terminal.send('s');
  await terminal.expect('library type:');
  terminal.send('\r');
  await terminal.waitFor(() => {
    const rows = terminal.screen.text().split('\n');
    const local = rows.findIndex(row => /│ local\s+│/.test(row));
    return local >= 0 && /│ local via daemon\s+│/.test(rows[local + 1]) &&
      /│ remote\s+│/.test(rows[local + 2]);
  }, 'Local, Local via daemon, Remote in the library picker');
  terminal.send(keys + '\r');
}

async function checkLocalDaemon(terminal, restart, executable, env, metadataPort) {
  const daemon = (...args) => promisify(execFile)(executable, args, { env, timeout: 8000 });
  const settingsPath = join(env.XDG_CONFIG_HOME, 'musikcube', 'settings.json');
  const readSettings = () => JSON.parse(readFileSync(settingsPath, 'utf8'));

  await selectMode(terminal, DOWN);
  await terminal.expect('starts the daemon if it is not already running');
  await terminal.expect('the server plugin is disabled in this app');
  const original = (await daemon('--running')).stdout;
  assert.match(original, /musikcubed is running with pid/);
  assert.equal(readSettings().RemoteLibraryConnectLocal, true);
  assert.equal(readSettings().LibraryType, 1);
  const server = JSON.parse(readFileSync(join(env.XDG_CONFIG_HOME, 'musikcube', 'plugin_remoteserver.json'), 'utf8'));
  assert.equal(server.websocket_server_enabled, true);
  assert.equal(server.http_server_enabled, false);
  terminal.send('\r');
  await terminal.expect('library type: local via daemon', { absent: 'configure connection' });
  await terminal.expect('connected to local daemon', { absent: 'server setup' });
  terminal.send('a');
  await terminal.expect('playback is stopped', { absent: 'library type:' });
  await daemon('--command=volume', '35');
  await terminal.expect('35%');

  terminal = await restart();
  await terminal.expect('connected to local daemon');
  assert.equal((await daemon('--running')).stdout, original);
  assert.equal(readSettings().LibraryType, 1);

  terminal = await restart(async () => {
    /* re-launch with the daemon stopped to exercise cold startup. */
    assert.match((await daemon('--status')).stdout, /volume: 35%/);
    await daemon('--stop');
  });
  await terminal.expect('connected to local daemon');
  await terminal.expect('35%');

  await selectMode(terminal, UP);
  await terminal.expect('library type: local', { absent: 'local via daemon' });
  await terminal.expect('server setup');
  assert.equal(readSettings().RemoteLibraryConnectLocal, false);
  assert.match((await daemon('--running')).stdout, /is NOT running/);
  const socket = createConnection({ host: '127.0.0.1', port: metadataPort });
  try {
    await once(socket, 'connect');
  } finally {
    socket.destroy();
  }
}

module.exports = { checkLocalDaemon, daemonPorts };

if (require.main === module) require('../support/run-scenario').run('local-daemon');
