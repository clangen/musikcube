const assert = require('node:assert/strict');
const { execFile } = require('node:child_process');
const { once } = require('node:events');
const { readFileSync, renameSync, unlinkSync, writeFileSync } = require('node:fs');
const { join } = require('node:path');
const { createConnection, createServer } = require('node:net');
const { promisify } = require('node:util');
const {
  activateShortcut,
  shortcutRowFocused,
  focusFirstSearchTrack,
  openFirstAlbumActions,
  expectQueueRow,
  selectLibraryTab,
  DOWN,
  UP,
  HOME,
  END,
  FIRST_TRACK,
  FIRST_ALBUM,
  QUEUE_TITLE,
} = require('../support/library');

async function daemonPorts() {
  const servers = [createServer(), createServer()];
  try {
    await Promise.all(
      servers.map(server => {
        const listening = once(server, 'listening');
        server.listen(0, '127.0.0.1');
        return listening;
      }),
    );
    return servers.map(server => server.address().port);
  } finally {
    await Promise.all(servers.map(server => new Promise(resolve => server.close(resolve))));
  }
}

async function toggleDaemon(terminal, enabled) {
  terminal.send('s');
  await terminal.click('> configure local libraries');
  await terminal.expect('local library (default)');
  await terminal.expect(enabled ? 'music paths' : 'Turn this off');
  await terminal.click('local via daemon');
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
  assert.equal(readSettings().LibraryType, undefined);
  const server = JSON.parse(
    readFileSync(join(env.XDG_CONFIG_HOME, 'musikcube', 'plugin_remoteserver.json'), 'utf8'),
  );
  assert.equal(server.websocket_server_enabled, true);
  assert.equal(server.http_server_enabled, false);
  const label = 'local library (daemon)';
  await terminal.press('\r', 'configure local libraries', {
    absent: ['M-s  save', 'starts the daemon'],
  });
  assert(!terminal.screen.text().includes('configure local server'));
  assert(!terminal.screen.cells.at(-1).join('').includes('daemon'));
  await terminal.press('a', 'playback is stopped', { absent: 'configure local libraries' });
  await terminal.expect(FIRST_TRACK);
  assert(
    terminal.screen.cells[0].join('').includes('artists'),
    'daemon mode leaves the library full height',
  );
  await daemon('--command=volume', '35');
  await terminal.expect('35%');

  const libraryFile = join(env.XDG_CONFIG_HOME, 'musikcube', 'libraries.json');
  terminal = await restart(() => {
    writeFileSync(
      libraryFile,
      JSON.stringify({
        servers: [
          {
            id: 1,
            name: 'Studio',
            host: '127.0.0.1',
            metadata_port: metadataPort,
            password: 'local-daemon-test',
          },
        ],
        tabs: [0, 1],
        selected: 0,
      }),
      { mode: 0o600 },
    );
  });
  await terminal.expect('playback is stopped');
  await terminal.waitFor(() => {
    const row = terminal.screen.cells[0].join('');
    return row.includes(label) && row.includes('Studio');
  }, 'daemon mode on the Local tab');
  await terminal.expect(FIRST_TRACK);
  assert(!terminal.screen.cells.at(-1).join('').includes('daemon'));
  assert.equal((await daemon('--running')).stdout, original);
  assert.equal(readSettings().LibraryType, undefined);

  terminal = await restart(async () => {
    /* re-launch with the daemon stopped to exercise cold startup. */
    unlinkSync(libraryFile);
    assert.match((await daemon('--status')).stdout, /volume: 35%/);
    await daemon('--stop');
  });
  await terminal.expect('35%');

  /* without tabs, the library keeps the first row and the header cannot take focus. */
  await terminal.expect(FIRST_TRACK);
  assert(terminal.screen.cells[0].join('').includes('artists'), 'no daemon banner after restart');
  terminal.send('\x14');
  await terminal.press('n', QUEUE_TITLE);
  terminal.send('\x1b');
  await terminal.waitFor(() => shortcutRowFocused(terminal, -1), 'focused command bar');
  terminal.send(UP);
  await terminal.waitFor(() => !shortcutRowFocused(terminal, -1), 'leaving the command bar');
  await terminal.press('b', 'tracks (sorted by', { absent: QUEUE_TITLE });
  await terminal.press('5', 'no playlists');
  await terminal.press('\x1bg', 'playlist name');
  await terminal.press('Remote favorites\r', 'edit rules (matches 20 tracks)');
  await terminal.press('\x1bs', 'Remote favorites', { absent: 'edit rules (matches' });
  await terminal.expect('playlist order');
  await terminal.expect('M-c  save copy');
  await activateShortcut(terminal, 'M-e  edit rules', '\x1be', 'edit rules (matches 20 tracks)');

  /* losing a live connection must not retarget the open draft. */
  await terminal.press(HOME + DOWN.repeat(3) + '\r', 'maximum tracks');
  await terminal.press('4\r', 'edit rules (matches 4 tracks)');
  await terminal.press(HOME + '\r', 'playlist name');
  await daemon('--stop');
  await terminal.expect('offline', { absent: 'playlist name' });
  await daemon('--start');
  await terminal.expect('edit rules (matches 4 tracks)', { absent: 'offline' });
  await terminal.press('\x1bs', 'playlist order', { absent: 'edit rules (matches' });

  /* a concurrent rename advances the revision without replacing this client's draft. */
  await terminal.press('\x1be', 'edit rules (matches 4 tracks)');
  await terminal.press(HOME + '\r', 'playlist name');
  await terminal.press(END + ' unsaved\r', 'Remote favorites unsaved');
  await terminal.expect('edit rules (matches 4 tracks)');
  const peer = launch();
  try {
    await peer.expect('playback is stopped');
    await peer.press('n', '─ play queue ');
    await peer.press('\x1br', 'rename playlist');
    await peer.expect('Remote favorites');
    await peer.press('\r', 'new playlist name');
    await peer.press(END + ' revised\r', '─ play queue ', { absent: 'new playlist name' });
    await terminal.expect('playlist changed elsewhere');
    await terminal.press('\x1bs', 'saved version changed');
    await terminal.expect('Remote favorites unsaved');
    await terminal.press('\x1bOQ', 'reload saved version');
    await terminal.press(END + UP.repeat(2) + '\r', 'discard your changes and reload');
    await terminal.press('\r', 'Remote favorites revised', {
      absent: ['unsaved', 'discard your changes and reload'],
    });
    await terminal.expect('edit rules (matches 4 tracks)');
    await terminal.press('\x1b', 'playlist order', { absent: 'edit rules (matches' });
    /* a copy prompt must not silently switch to a replacement result with the same ID. */
    await terminal.expect('Album 01 - Track 04', { absent: 'Track 05' });
    await terminal.press('\x1bc', 'save as regular playlist');
    peer.send('b');
    await peer.waitFor(
      () => /tracks \(sorted by|playlist order/.test(peer.screen.text()),
      'peer browser',
    );
    if (!peer.screen.text().includes('playlist order')) peer.send('5');
    await peer.expect(['Remote favorites revised', 'playlist order']);
    await peer.press('\x1be', 'edit rules (matches 4 tracks)');
    await peer.press(HOME + DOWN.repeat(3) + '\r', 'maximum tracks');
    await peer.press(END + '0\r', 'edit rules (matches 20 tracks)');
    await peer.press('\x1bs', 'Album 01 - Track 05', { absent: 'edit rules (matches' });
    await terminal.expect('Album 01 - Track 09');
    await terminal.press('Stale copy\r', 'playlist changed · try again');
    await terminal.press('\x1b', 'playlist order', { absent: 'playlist changed · try again' });
    peer.send('\x04');
    await peer.expectExit();
  } finally {
    await peer.close();
  }

  /* after the daemon serves a different database, even the original database
  and revision must not revive a draft from the retired session. */
  await terminal.press('\x1be', 'edit rules (matches 20 tracks)');
  await terminal.press(HOME + DOWN.repeat(3) + '\r', 'maximum tracks');
  await terminal.press(HOME + '1\r', 'M-s  save', { absent: 'maximum tracks' });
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
  await terminal.press('\x1b', 'discard unsaved changes');
  await terminal.press('\r', 'playlist order', { absent: 'discard unsaved changes' });

  await toggleDaemon(terminal, false);
  await terminal.expect('configure local libraries', { absent: 'local via daemon' });
  await terminal.expect('configure local server');
  assert.equal(readSettings().RemoteLibraryConnectLocal, false);
  assert.match((await daemon('--running')).stdout, /is NOT running/);
  const socket = createConnection({ host: '127.0.0.1', port: metadataPort });
  try {
    await once(socket, 'connect');
  } finally {
    socket.destroy();
  }

  /* route only Studio through a relay so the album lookup cannot finish
  until the user has left Tracks. the local server still handles the request. */
  let replies, connection;
  const relay = createServer(client => {
    connection = client;
    replies = createConnection({ host: '127.0.0.1', port: metadataPort });
    client.on('error', error => terminal.fail(error));
    replies.on('error', error => terminal.fail(error));
    client.pipe(replies).pipe(client);
  });
  relay.listen(0, '127.0.0.1');
  await once(relay, 'listening');
  try {
    terminal = await restart(() => {
      writeFileSync(
        libraryFile,
        JSON.stringify({
          servers: [
            {
              id: 1,
              name: 'Studio',
              host: '127.0.0.1',
              metadata_port: relay.address().port,
              password: 'local-daemon-test',
            },
          ],
          tabs: [0, 1],
          selected: 0,
        }),
        { mode: 0o600 },
      );
    });
    await terminal.expect(['playback is stopped', 'Studio']);
    await selectLibraryTab(terminal, 'Studio');
    await terminal.expect(FIRST_TRACK);
    terminal.send('t');
    await focusFirstSearchTrack(terminal);
    await openFirstAlbumActions(terminal);
    replies.pause();
    await terminal.press(END + UP + '\r', 'tracks (sorted by', { absent: 'album actions' });
    await terminal.press('n', QUEUE_TITLE, { absent: ['Artist 001', 'tracks (sorted by'] });
    replies.resume();
    await expectQueueRow(terminal, 1, FIRST_TRACK);
    await expectQueueRow(terminal, 10, FIRST_ALBUM + ' - Track 10');
    await terminal.press('X', QUEUE_TITLE, { absent: 'Artist 001' });
  } finally {
    relay.close();
    replies?.destroy();
    connection?.destroy();
  }

  /* a local-server tab must resolve the new port when reopening a saved session. */
  terminal = await restart(() => {
    unlinkSync(join(env.XDG_CONFIG_HOME, 'musikcube', 'library-session-layouts.json'));
    writeFileSync(
      libraryFile,
      JSON.stringify({
        servers: [{ id: 1, name: 'Loopback', host: '', connect_local: true }],
        tabs: [0, 1],
        selected: 1,
      }),
    );
  });
  await terminal.expect(['● Loopback', FIRST_TRACK]);
  await terminal.press('s', '> configure remote libraries');
  await terminal.click('> configure remote libraries');
  await terminal.expect('[x] Loopback');
  await terminal.press(' ', '[ ] Loopback');
  await terminal.press('\x1b', '> configure local server', { absent: '[ ] Loopback' });
  await terminal.click('> configure local server');
  await terminal.expect(['audio streaming enabled', String(metadataPort)]);
  const [newPort] = await daemonPorts();
  await terminal.press(
    '\t' + HOME + '\x1b[3~'.repeat(String(metadataPort).length) + newPort,
    String(newPort),
  );
  await terminal.press('\x1bs', '> configure remote libraries', {
    absent: 'audio streaming enabled',
  });
  await terminal.click('> configure remote libraries', { center: true });
  await terminal.expect('[ ] Loopback');
  await terminal.press(' ', '[x] Loopback');
  await terminal.press('\r', '● Loopback', { absent: '[x] Loopback' });
  await terminal.press('a', FIRST_TRACK, { absent: 'configure remote libraries' });

  /* an unreadable library list must never redirect daemon commands to local playback. */
  terminal = await restart(() => {
    unlinkSync(join(env.XDG_CONFIG_HOME, 'musikcube', 'library-session-layouts.json'));
    writeFileSync(libraryFile, '[');
    writeFileSync(
      settingsPath,
      JSON.stringify({ ...readSettings(), RemoteLibraryConnectLocal: true }),
    );
  });
  await terminal.expect('Could not read the saved libraries');
  await terminal.press('\r', FIRST_TRACK, { absent: 'Could not read the saved libraries' });
  await daemon('--command=volume', '48');
  await terminal.expect('48%');
  await toggleDaemon(terminal, false);
  await terminal.expect('configure local server', { absent: 'local via daemon' });
  assert.equal(readSettings().RemoteLibraryConnectLocal, false);
  assert.equal(readFileSync(libraryFile, 'utf8'), '[');
}

module.exports = { checkLocalDaemon, daemonPorts };

if (require.main === module) require('../support/run-scenario').run('local-daemon');
