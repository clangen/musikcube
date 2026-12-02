const { spawn } = require('node:child_process');
const { once } = require('node:events');
const { createInterface } = require('node:readline');
const { FIRST_TRACK, DOWN, UP } = require('../support/catalog');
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
    terminal.send(DOWN + '\r');
  } else {
    await clickLabel(terminal, 'configure connection');
  }
  await terminal.expect('remote connection (Esc to save and close)');
}

async function closeRemoteConnection(terminal) {
  await terminal.expect('transcode audio');
  terminal.send('\x1b');
  await terminal.expect('musikcube version', { absent: 'connect to local server / daemon' });
}

async function toggleRemotePlayback(terminal, checked) {
  await terminal.expect(`playback mode: ${checked ? 'remote' : 'streaming'}`);
  const local = terminal.screen.text().includes('[x] connect to local server / daemon');
  /* tab past playback mode to the first checkbox, then shift-tab back and open it. */
  terminal.send('\t'.repeat(local ? 5 : 11) + '\x1b[Z\r');
  await terminal.waitFor(() => terminal.screen.text().split('\n').some(line => /│ remote\s+│/.test(line)),
    'playback destination choices');
  terminal.send((checked ? UP : DOWN) + '\r');
}

async function checkPlaybackMode(terminal, remoteControl, restart) {
  const removeRow = process.platform === 'darwin' ? '\x7f' : '\x1b[3~';
  if (remoteControl) {
    await terminal.expect('80%', { absent: 'muted' });
    terminal.send('t');
    await terminal.expect(FIRST_TRACK);
    terminal.send(DOWN);
    await appendToQueue(terminal, FIRST_TRACK);
    terminal.send(removeRow);
    await terminal.expect('play queue', { absent: FIRST_TRACK });
  }
  terminal.send('s');
  await openRemoteConnection(terminal);
  if (remoteControl) {
    await terminal.expect('(streaming audio)');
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
  terminal.send(UP + '\r');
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
  await terminal.expect('(streaming audio)');
  await terminal.expect('[x] connect to local server / daemon', { absent: 'hostname:' });
  terminal.send(' ');
  await terminal.expect('[ ] connect to local server / daemon');
  await terminal.expect('metadata port: 1_');
  terminal.send(' ');
  await terminal.expect('[x] connect to local server / daemon', { absent: 'hostname:' });
  terminal.send(' ');
  await terminal.waitFor(() => {
    const rows = terminal.screen.text().split('\n');
    const top = rows.findIndex(row => row.includes('remote connection (Esc to save and close)'));
    return top >= 0 &&
      rows[top + 4]?.includes('hostname:') &&
      rows[top + 5]?.includes('metadata port: 1_') &&
      rows[top + 6]?.includes('audio port:') &&
      rows[top + 7]?.includes('password:') &&
      rows[top + 9]?.includes('use tls') &&
      rows[top + 10]?.includes('allow untrusted https certificates') &&
      rows[top + 12]?.includes('transcode audio');
  }, 'remote connection fields aligned after reopening');
  terminal.send(' ');
  await terminal.expect('[x] connect to local server / daemon', { absent: 'hostname:' });
  await closeRemoteConnection(terminal);
  terminal.send('a');
  await terminal.expect('play queue');
}

module.exports = { checkPlaybackMode, withRemotePlayer };

if (require.main === module) require('../support/run-scenario').run('playback-mode');
