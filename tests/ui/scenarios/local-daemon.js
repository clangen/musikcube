const { clickLabel } = require('../support/settings');
const assert = require('node:assert/strict');
const { execFile } = require('node:child_process');
const { once } = require('node:events');
const { readFileSync, renameSync, unlinkSync, writeFileSync } = require('node:fs');
const { join } = require('node:path');
const { createConnection, createServer } = require('node:net');
const { promisify } = require('node:util');
const { activateShortcut, shortcutRowFocused, DOWN, UP, HOME, END, FIRST_TRACK, QUEUE_TITLE } = require('../support/library');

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

async function toggleDaemon(terminal, enabled) {
  terminal.send('s');
  await clickLabel(terminal, '> configure local library');
  await terminal.expect(enabled ? 'music paths' : 'Turn this off');
  await clickLabel(terminal, 'local via daemon');
  await terminal.expect(enabled ? '[x] local via daemon' : '[ ] local via daemon');
  terminal.send('\x1bs');
}

async function checkLocalDaemon(terminal, restart, executable, env, metadataPort, launch) {
  const daemon = (...args) => promisify(execFile)(executable, args, { env, timeout: 8000 });
  const settingsPath = join(env.XDG_CONFIG_HOME, 'musikcube', 'settings.json');
  const readSettings = () => JSON.parse(readFileSync(settingsPath, 'utf8'));

  await toggleDaemon(terminal, true);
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
  const label = 'local library (daemon)';
  await terminal.expect('configure local library', { absent: 'M-s  save' });
  assert(!terminal.screen.text().includes('configure local server'));
  assert(!terminal.screen.cells.at(-1).join('').includes('daemon'));
  terminal.send('a');
  await terminal.expect('playback is stopped', { absent: 'configure local library' });
  await terminal.expect(FIRST_TRACK);
  assert(terminal.screen.cells[0].join('').includes('artists'), 'daemon mode leaves the library full height');
  await daemon('--command=volume', '35');
  await terminal.expect('35%');

  const profiles = join(env.XDG_CONFIG_HOME, 'musikcube', 'remote-libraries.json');
  terminal = await restart(() => {
    writeFileSync(profiles, JSON.stringify({
      servers: [{ id: 1, name: 'Studio', host: '127.0.0.1', metadata_port: metadataPort, password: 'local-daemon-test' }],
      tabs: [0, 1], selected: 0,
    }), { mode: 0o600 });
  });
  await terminal.expect('playback is stopped');
  await terminal.waitFor(() => {
    const row = terminal.screen.cells[0].join('');
    return row.includes(label) && row.includes('Studio');
  }, 'daemon mode on the Local tab');
  await terminal.expect(FIRST_TRACK);
  assert(!terminal.screen.cells.at(-1).join('').includes('daemon'));
  assert.equal((await daemon('--running')).stdout, original);
  assert.equal(readSettings().LibraryType, 1);

  terminal = await restart(async () => {
    /* re-launch with the daemon stopped to exercise cold startup. */
    unlinkSync(profiles);
    assert.match((await daemon('--status')).stdout, /volume: 35%/);
    await daemon('--stop');
  });
  await terminal.expect('35%');

  /* without tabs, the library keeps the first row and the header cannot take focus. */
  await terminal.expect(FIRST_TRACK);
  assert(terminal.screen.cells[0].join('').includes('artists'), 'no daemon banner after restart');
  terminal.send('\x14');
  terminal.send('n');
  await terminal.expect(QUEUE_TITLE);
  terminal.send('\x1b');
  await terminal.waitFor(() => shortcutRowFocused(terminal, -1), 'focused command bar');
  terminal.send(UP);
  await terminal.waitFor(() => !shortcutRowFocused(terminal, -1), 'leaving the command bar');
  terminal.send('b');
  await terminal.expect('tracks (sorted by', { absent: QUEUE_TITLE });
  terminal.send('5');
  await terminal.expect('no playlists');
  terminal.send('\x1bg');
  await terminal.expect('playlist name');
  terminal.send('Remote favorites\r');
  await terminal.expect('edit rules (matches 20 tracks)');
  terminal.send('\x1bs');
  await terminal.expect('Remote favorites', { absent: 'edit rules (matches' });
  await terminal.expect('playlist order');
  await terminal.expect('M-c  save copy');
  await activateShortcut(terminal, 'M-e  edit rules', '\x1be', 'edit rules (matches 20 tracks)');

  /* losing a live connection must not retarget the open draft. */
  terminal.send(HOME + DOWN.repeat(3) + '\r');
  await terminal.expect('maximum tracks');
  terminal.send('4\r');
  await terminal.expect('edit rules (matches 4 tracks)');
  terminal.send(HOME + '\r');
  await terminal.expect('playlist name');
  await daemon('--stop');
  await terminal.expect('offline', { absent: 'playlist name' });
  await daemon('--start');
  await terminal.expect('edit rules (matches 4 tracks)', { absent: 'offline' });
  terminal.send('\x1bs');
  await terminal.expect('playlist order', { absent: 'edit rules (matches' });

  /* a concurrent rename advances the revision without replacing this client's draft. */
  terminal.send('\x1be');
  await terminal.expect('edit rules (matches 4 tracks)');
  terminal.send(HOME + '\r');
  await terminal.expect('playlist name');
  terminal.send(END + ' unsaved\r');
  await terminal.expect('Remote favorites unsaved');
  await terminal.expect('edit rules (matches 4 tracks)');
  const peer = launch();
  try {
    await peer.expect('playback is stopped');
    peer.send('n');
    await peer.expect('─ play queue ');
    peer.send('\x1br');
    await peer.expect('rename playlist');
    await peer.expect('Remote favorites');
    peer.send('\r');
    await peer.expect('new playlist name');
    peer.send(END + ' revised\r');
    await peer.expect('─ play queue ', { absent: 'new playlist name' });
    await terminal.expect('playlist changed elsewhere');
    terminal.send('\x1bs');
    await terminal.expect('saved version changed');
    await terminal.expect('Remote favorites unsaved');
    terminal.send('\x1bOQ');
    await terminal.expect('reload saved version');
    terminal.send(END + UP.repeat(2) + '\r');
    await terminal.expect('discard your changes and reload');
    terminal.send('\r');
    await terminal.expect('Remote favorites revised', { absent: 'unsaved' });
    await terminal.expect('edit rules (matches 4 tracks)');
    terminal.send('\x1b');
    await terminal.expect('playlist order', { absent: 'edit rules (matches' });
    /* a copy prompt must not silently switch to a replacement result with the same ID. */
    await terminal.expect('Album 01 - Track 04', { absent: 'Track 05' });
    terminal.send('\x1bc');
    await terminal.expect('save as regular playlist');
    peer.send('b');
    await peer.waitFor(() => /tracks \(sorted by|playlist order/.test(peer.screen.text()), 'peer browser');
    peer.send('5');
    await peer.expect('Remote favorites revised');
    await peer.expect('playlist order');
    peer.send('\x1be');
    await peer.expect('edit rules (matches 4 tracks)');
    peer.send(HOME + DOWN.repeat(3) + '\r');
    await peer.expect('maximum tracks');
    peer.send(END + '0\r');
    await peer.expect('edit rules (matches 20 tracks)');
    peer.send('\x1bs');
    await peer.expect('Album 01 - Track 05', { absent: 'edit rules (matches' });
    await terminal.expect('Album 01 - Track 09');
    terminal.send('Stale copy\r');
    await terminal.expect('playlist changed · try again');
    terminal.send('\x1b');
    await terminal.expect('playlist order', { absent: 'playlist changed · try again' });
    peer.send('\x04');
    await peer.expectExit();
  } finally {
    await peer.close();
  }

  /* after the daemon serves a different database, even the original database
  and revision must not revive a draft from the retired session. */
  terminal.send('\x1be');
  await terminal.expect('edit rules (matches 20 tracks)');
  terminal.send(HOME + DOWN.repeat(3) + '\r');
  await terminal.expect('maximum tracks');
  terminal.send(HOME + '1\r');
  await terminal.expect('M-s  save', { absent: 'maximum tracks' });
  const data = env.MUSIKCUBE_SEARCH_DATA;
  await daemon('--stop');
  await terminal.expect('offline');
  renameSync(data, data + '-original');
  await daemon('--start');
  await terminal.expect('cannot save this draft here');
  await daemon('--stop');
  await terminal.expect('offline');
  renameSync(data, data + '-replacement');
  renameSync(data + '-original', data);
  await daemon('--start');
  await terminal.expect('cannot save this draft here', { absent: 'M-s  save' });
  terminal.send('\x1b');
  await terminal.expect('discard unsaved changes');
  terminal.send('\r');
  await terminal.expect('playlist order', { absent: 'discard unsaved changes' });

  await toggleDaemon(terminal, false);
  await terminal.expect('configure local library', { absent: 'local via daemon' });
  await terminal.expect('configure local server');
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
