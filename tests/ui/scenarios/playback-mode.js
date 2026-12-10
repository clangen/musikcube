const { spawn } = require('node:child_process');
const { once } = require('node:events');
const { createInterface } = require('node:readline');
const { FIRST_TRACK, DOWN, UP, HOME, END } = require('../support/catalog');
const { appendToQueue } = require('./queue');

/* the fixture publishes its bound loopback port before the TUI starts.
   stdin controls when it drops the connection. */
async function withRemotePlayer(executable, run) {
  const server = spawn(executable, ['--serve-tui-playback'], { stdio: ['pipe', 'pipe', 'inherit'] });
  const lines = createInterface({ input: server.stdout });
  const closed = once(server, 'close');
  try {
    const [port] = await Promise.race([
      once(lines, 'line'),
      closed.then(() => { throw new Error('Remote player exited before publishing its port'); }),
    ]);
    if (!/^\d+$/.test(port)) throw new Error('Invalid remote player port: ' + port);
    const result = await run(Number(port), command => server.stdin.write(command + '\n'));
    server.stdin.end();
    const [status] = await closed;
    if (status !== 0) throw new Error('Remote player did not observe the expected mute, row removal and disconnect');
    return result;
  } finally {
    lines.close();
    if (server.exitCode === null) server.kill();
    await closed;
  }
}

async function clickLabel(terminal, label) {
  await terminal.expect(label);
  const rows = terminal.screen.text().split('\n');
  const y = rows.findIndex(row => row.includes(label));
  const click = `\x1b[<0;${rows[y].indexOf(label) + 1};${y + 1}`;
  terminal.send(click + 'M' + click + 'm');
}

async function openRemoteConnection(terminal) {
  await terminal.expect('library type:');
  if (terminal.screen.text().includes('library type: local')) {
    terminal.send('\r');
    await terminal.waitFor(() => terminal.screen.text().split('\n').some(line => /│ remote\s+│/.test(line)),
      'library type choices');
    terminal.send(END + '\r');
  } else {
    await clickLabel(terminal, 'configure connection');
  }
  await terminal.expect('remote connection (Esc to save and close)');
}

async function closeRemoteConnection(terminal) {
  await terminal.expect('transcode audio');
  terminal.send('\x1b');
  await terminal.expect('musikcube version', { absent: 'remote connection (Esc to save and close)' });
}

async function toggleRemotePlayback(terminal, checked) {
  await terminal.expect(`playback mode: ${checked ? 'remote' : 'streaming'}`);
  /* tab past playback mode to the hostname field, then shift-tab back and open it. */
  terminal.send('\t'.repeat(10) + '\x1b[Z\r');
  await terminal.waitFor(() => terminal.screen.text().split('\n').some(line => /│ remote\s+│/.test(line)),
    'playback destination choices');
  terminal.send((checked ? UP : DOWN) + '\r');
}

async function checkPlaybackMode(terminal, remoteControl, restart) {
  const removeRow = process.platform === 'darwin' ? '\x7f' : '\x1b[3~';
  if (remoteControl) {
    await terminal.expect('80%', { absent: 'muted' });
    terminal.send('t');

    /* browse can already show the same title while the tracks screen is opening. */
    await terminal.expect('│search');
    await terminal.expect(FIRST_TRACK);
    const { screen } = terminal;
    const searchRow = screen.cells.findIndex(row => row.join('').includes('│search'));
    const searchBorder = screen.cells[searchRow].indexOf('│');
    /* focus moves the search field's border color to the tracks pane. */
    const focusColor = screen.styles[searchRow][searchBorder][0];

    terminal.send(DOWN);
    await terminal.waitFor(() => screen.cells.some((row, index) => {
      const column = row.join('').indexOf(FIRST_TRACK);
      if (column < 0) {
        return false;
      }
      const border = screen.styles[index][0];
      const title = screen.styles[index][column];
      return border && title && border[0] === focusColor && title[1] !== border[1];
    }), 'first track highlighted in the focused tracks pane');
    await appendToQueue(terminal, FIRST_TRACK);
    terminal.send(removeRow);
    await terminal.expect('play queue', { absent: FIRST_TRACK });
  }
  terminal.send('s');
  await openRemoteConnection(terminal);
  if (remoteControl) {
    await closeRemoteConnection(terminal);
    await terminal.expect('(streaming audio)');
    await openRemoteConnection(terminal);
  }
  await toggleRemotePlayback(terminal, false);
  if (!remoteControl) {
    await terminal.expect('Could not select playback destination');
    terminal.send('\r');
    await terminal.expect('playback mode: streaming', { absent: 'Could not select playback destination' });
    return;
  }

  await terminal.expect('playback mode: remote');
  await closeRemoteConnection(terminal);
  await terminal.expect('(remote control)');
  terminal = await restart();
  await terminal.expect('35%');
  terminal.send('s');
  await openRemoteConnection(terminal);
  await terminal.expect('playback mode: remote');
  await closeRemoteConnection(terminal);
  terminal.send('\x1b[Z\r');
  await terminal.waitFor(() => terminal.screen.text().split('\n').some(line => /│ local\s+│/.test(line)),
    'library selection menu');
  terminal.send(HOME + '\r');
  await terminal.expect('library type: local');
  terminal.send('a');
  await terminal.expect('play queue');
  await terminal.expect('80%', { absent: 'server playback unavailable' });
  terminal = await restart();
  await terminal.expect('80%', { absent: 'server playback unavailable' });
  terminal.send('s');
  await openRemoteConnection(terminal);
  await terminal.expect('playback mode: remote');
  await closeRemoteConnection(terminal);
  terminal.send('a');
  await terminal.expect('play queue');
  await terminal.expect('35%');
  const remoteTrack = 'Remote fixture track';
  await terminal.expect(remoteTrack, { absent: FIRST_TRACK });
  terminal.send('m');
  await terminal.expect('muted');
  terminal.send(removeRow);
  await terminal.expect('play queue', { absent: remoteTrack });

  remoteControl('disconnect');
  await terminal.expect('could not connect to');
  remoteControl('reconnect');
  await terminal.expect('55%', { absent: 'muted' });

  terminal = await restart();
  await terminal.expect('55%');
  terminal.send('s');
  await openRemoteConnection(terminal);
  await toggleRemotePlayback(terminal, true);
  await terminal.expect('playback mode: streaming');
  await closeRemoteConnection(terminal);
  terminal.send('a');
  await terminal.expect('80%', { absent: 'muted' });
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
  await terminal.expect('(streaming audio)');
  terminal.send('a');
  await terminal.expect('play queue');
}

module.exports = { checkPlaybackMode, withRemotePlayer };

if (require.main === module) require('../support/run-scenario').run('playback-mode');
