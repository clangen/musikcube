const assert = require('node:assert/strict');
const { spawn } = require('node:child_process');
const { once } = require('node:events');
const { createInterface } = require('node:readline');
const {
  QUEUE_TITLE,
  SEARCH_INPUT,
  FIRST_TRACK,
  DOWN,
  UP,
  HOME,
  focusFirstSearchTrack,
  expectLibraryTab,
  selectLibraryTab,
} = require('../support/library');
const { appendToQueue } = require('./queue');

async function expectRemoteIndicator(terminal, state, name = '127.0.0.1') {
  const colors =
    state === 'connected'
      ? ['rgb(175,215,0)', 'rgb(166,226,46)', '#008000', '#0f0']
      : ['rgb(215,95,95)', 'rgb(220,82,86)', '#800000', '#f00'];
  await terminal.waitFor(() => {
    const { cells, styles } = terminal.screen;
    const x = cells[0].join('').indexOf('● ' + name + ' ');
    return x >= 0 && colors.includes(styles[0][x]?.[0]);
  }, 'remote library indicator ' + state);
  assert(
    terminal.screen.cells[0].join('').trimEnd().endsWith(name),
    'the strip ends with the last library name',
  );
}

/* the fixture publishes its bound loopback port before the TUI starts.
   stdin controls when it drops the connection. */
async function withRemotePlayer(executable, run) {
  const server = spawn(executable, ['--serve-tui-playback'], {
    stdio: ['pipe', 'pipe', 'inherit'],
  });
  const lines = createInterface({ input: server.stdout });
  const closed = once(server, 'close');
  try {
    const [port] = await Promise.race([
      once(lines, 'line'),
      closed.then(() => {
        throw new Error('Remote player exited before publishing its port');
      }),
    ]);
    if (!/^\d+$/.test(port)) throw new Error('Invalid remote player port: ' + port);
    const result = await run(Number(port), command => server.stdin.write(command + '\n'));
    server.stdin.end();
    const [status] = await closed;
    if (status !== 0)
      throw new Error('Expected one pause toggle, one mute, one row removal and a reconnect');
    return result;
  } finally {
    lines.close();
    if (server.exitCode === null) server.kill();
    await closed;
  }
}

async function openRemoteConnection(terminal) {
  await terminal.click('> configure remote libraries');
  await terminal.expect('e  edit');
  await terminal.press('e', 'M-s  save');
}

async function closeRemoteConnection(terminal) {
  await terminal.press('\x1bs', 'e  edit', { absent: 'M-s  save' });
  await terminal.press('\x1b', 'musikcube version', { absent: 'e  edit' });
}

async function toggleRemotePlayback(terminal, checked) {
  await terminal.expect(`playback mode: ${checked ? 'remote' : 'streaming'}`);
  await terminal.click('playback mode: ' + (checked ? 'remote' : 'streaming'));
  await terminal.waitFor(
    () =>
      terminal.screen
        .text()
        .split('\n')
        .some(line => /│ remote\s+│/.test(line)),
    'playback destination choices',
  );
  terminal.send((checked ? UP : DOWN) + '\r');
}

async function checkPlaybackMode(terminal, remoteControl, restart) {
  const removeRow = process.platform === 'darwin' ? '\x7f' : '\x1b[3~';
  if (!remoteControl) {
    /* an offline server may be configured for remote control. its shortcuts
    must not reach the local player while the connection is unavailable. */
    const { createServer } = require('node:net');
    const server = createServer(socket => socket.destroy());
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    try {
      await terminal.expect('playback is stopped', { absent: 'muted' });
      terminal.send('s');
      await terminal.click('> configure remote libraries');
      await terminal.expect('no remote libraries');
      await terminal.press('a', 'M-s  save');
      const port = server.address().port;
      await terminal.press(
        'Unavailable\t127.0.0.1\t' + HOME + '\x1b[3~'.repeat(4) + port,
        'metadata port: ' + port,
      );
      await toggleRemotePlayback(terminal, false);
      await terminal.expect('playback mode: remote');
      await closeRemoteConnection(terminal);
      await expectLibraryTab(terminal, 'local library');
      await terminal.press('a', 'playback is stopped');
      await selectLibraryTab(terminal, 'Unavailable');
      await terminal.expect([
        'could not connect to Unavailable',
        'F5  retry',
        'e  edit connection',
      ]);
      await expectRemoteIndicator(terminal, 'error', 'Unavailable');
      await terminal.click('edit connection');
      await terminal.expect(['M-s  save', 'metadata port: ' + port]);
      await terminal.press('\x1b', 'e  edit', { absent: 'M-s  save' });
      await terminal.press('\x1b', 'could not connect to Unavailable', { absent: 'M-s  save' });
      terminal.send('m');
      await selectLibraryTab(terminal, 'local library');
      await terminal.expect('playback is stopped', { absent: 'muted' });
    } finally {
      server.close();
    }
    return;
  }

  await terminal.expect('80%', { absent: 'muted' });
  await expectLibraryTab(terminal, 'local library');
  await terminal.expect(' 127.0.0.1');
  await expectRemoteIndicator(terminal, 'connected');
  await expectLibraryTab(terminal, 'local library');
  terminal.send('t');
  await focusFirstSearchTrack(terminal);
  await appendToQueue(terminal, FIRST_TRACK);
  await terminal.press(removeRow, QUEUE_TITLE, { absent: FIRST_TRACK });

  await selectLibraryTab(terminal, '127.0.0.1');
  await expectRemoteIndicator(terminal, 'connected');
  terminal.send('s');
  await terminal.click('> configure local libraries');
  await terminal.expect('local library (default)');
  await terminal.expect('music paths');
  await terminal.expect('M-s  save');
  await terminal.press('\x1bs', 'musikcube version', { absent: 'local library (default)' });
  await expectLibraryTab(terminal, '127.0.0.1');
  await openRemoteConnection(terminal);
  await toggleRemotePlayback(terminal, false);
  await terminal.expect('playback mode: remote');
  await closeRemoteConnection(terminal);
  await expectRemoteIndicator(terminal, 'connected');
  await terminal.press('a', '35%');
  terminal = await restart();
  await terminal.expect('35%');
  terminal.send('s');
  await openRemoteConnection(terminal);
  await terminal.expect('playback mode: remote');
  await closeRemoteConnection(terminal);
  await selectLibraryTab(terminal, 'local library');
  await expectRemoteIndicator(terminal, 'connected');
  await terminal.press('a', QUEUE_TITLE);
  await terminal.expect('80%', { absent: 'server playback unavailable' });
  terminal = await restart();
  await terminal.expect('80%', { absent: 'server playback unavailable' });
  await expectLibraryTab(terminal, 'local library');
  await selectLibraryTab(terminal, '127.0.0.1');
  await terminal.expect('35%');
  await terminal.press('n', QUEUE_TITLE);
  const remoteTrack = 'Remote fixture track';
  await terminal.expect(remoteTrack, { absent: FIRST_TRACK });
  await terminal.press('\x10', 'paused');
  await terminal.press('m', 'muted');
  await terminal.press(removeRow, QUEUE_TITLE, { absent: remoteTrack });

  remoteControl('disconnect');
  await terminal.expect('could not connect to');
  await expectRemoteIndicator(terminal, 'error');
  remoteControl('reconnect');
  await terminal.expect('55%', { absent: 'muted' });
  await expectRemoteIndicator(terminal, 'connected');

  terminal = await restart();
  await terminal.expect('55%');
  terminal.send('s');
  await openRemoteConnection(terminal);
  await toggleRemotePlayback(terminal, true);
  await terminal.expect('playback mode: streaming');
  await closeRemoteConnection(terminal);
  await terminal.press('a', '80%', { absent: 'muted' });
  terminal = await restart();
  await terminal.expect('80%', { absent: 'muted' });
  terminal.send('s');
  await openRemoteConnection(terminal);
  await terminal.expect('playback mode: streaming');
  await terminal.expect('hostname:', { absent: 'connect to local server / daemon' });
  await terminal.expect('metadata port:');
  await terminal.expect('audio port:');
  await terminal.expect('password:');
  await closeRemoteConnection(terminal);
  await expectRemoteIndicator(terminal, 'connected');
  await terminal.press('a', QUEUE_TITLE);

  /* the same local playback service is active in both tabs. each browser
  should still restore its own view after a switch and a restart. */
  await terminal.press('t', SEARCH_INPUT);
  await terminal.press('studio filter', '│studio filter');
  await selectLibraryTab(terminal, 'local library');
  await terminal.expect(QUEUE_TITLE, { absent: '│studio filter' });
  terminal = await restart();
  await expectLibraryTab(terminal, 'local library');
  await terminal.expect(QUEUE_TITLE);
  await selectLibraryTab(terminal, '127.0.0.1');
  await expectRemoteIndicator(terminal, 'connected');
  await terminal.expect('│studio filter', { absent: QUEUE_TITLE });
}

module.exports = { checkPlaybackMode, withRemotePlayer };

if (require.main === module) require('../support/run-scenario').run('playback-mode');
