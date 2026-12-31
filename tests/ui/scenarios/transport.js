const { createServer } = require('node:net');
const { performance } = require('node:perf_hooks');
const { once, EventEmitter } = require('node:events');
const { QUEUE_TITLE, HOME, END, focusFirstSearchTrack } = require('../support/library');
const { appendToQueue } = require('./queue');

/* the device connects after accepting one buffer and rejecting the next. wait until the
terminal has actually drawn buffering, then let the device complete it. */
async function openOutputGate() {
  const events = new EventEmitter();
  const history = [];
  const start = performance.now();
  const trace = message => history.push(Math.round(performance.now() - start) + 'ms ' + message);
  let device;
  let released = false;
  let completed = false;
  let error;
  function record(message) {
    trace(message);
    events.emit('update');
  }
  function fail(message) {
    error = message;
    record(message);
  }

  const server = createServer(socket => {
    device = socket;
    record('device queue full with first PCM pending');
    socket.on('data', bytes => {
      if (bytes.toString() === '1') {
        completed = true;
        record('first PCM completed');
      } else if (bytes.toString() === 'C') {
        fail('first PCM cancelled');
      } else {
        fail('first PCM completion failed');
      }
    });
    socket.on('error', cause => fail(cause.message));
    socket.on('close', () => {
      if (!completed && !error) fail('output disconnected before completing PCM');
    });
    if (released) socket.write('1');
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  return {
    port: String(server.address().port),
    events,
    history,
    trace,
    get completed() {
      return completed;
    },
    get error() {
      return error;
    },
    release() {
      released = true;
      record('driver released first PCM');
      device?.write('1');
    },
    close() {
      device?.destroy();
      server.close();
    },
  };
}

async function checkVolumeKeys(terminal) {
  const volumeColor = () => {
    const { cells, styles } = terminal.screen;
    const row = cells.findIndex(line => line.join('').includes(' vol '));
    return row < 0 ? undefined : styles[row][cells[row].indexOf('v')]?.[0];
  };
  const inactive = volumeColor();
  terminal.send('\t');
  await terminal.waitFor(
    () => volumeColor() && volumeColor() !== inactive,
    'highlighted volume slider',
  );
  for (const [key, percent] of [
    ['5', 50],
    ['1', 10],
    ['9', 90],
    ['`', 0],
    ['0', 100],
  ]) {
    await terminal.press(key, ' ' + percent + '%');
  }

  terminal.send('\t');
  await terminal.waitFor(() => volumeColor() === inactive, 'focus moved off volume');
  await terminal.press('b', 'tracks (sorted by');
  await terminal.press('5', 'no playlists');
  await terminal.expect(' 100%');
}

async function checkTransport(terminal, queuedTrack, gate) {
  /* play the second copy. looking up the track by id would jump to the first. */
  terminal.send('t');
  await focusFirstSearchTrack(terminal);
  await appendToQueue(terminal, queuedTrack, 2);
  const copies = () => {
    const { cells, styles } = terminal.screen;
    return cells.flatMap((row, y) => {
      const x = row.join('').indexOf(queuedTrack);
      if (row[0] !== '│' || x < 0 || !styles[y][x] || !styles[y][0]) return [];
      const background = styles[y][x][1];
      return [{ background, selected: background !== styles[y][0][1] }];
    });
  };
  const copyBackgrounds = () => copies().map(row => row.background);
  const select = async (key, index) => {
    terminal.send(key);
    await terminal.waitFor(
      () => {
        const rows = copies();
        return rows.length === 2 && rows[index].selected && !rows[1 - index].selected;
      },
      'selected queue copy ' + (index + 1),
    );
  };
  await select(HOME, 0);
  await select(END, 1);

  const startup = [];
  let state;
  let leaking = false;
  let starting = true;
  function readTransport() {
    const screen = terminal.screen.text();
    const row = screen.split('\n').find(line => /\bshuffle\s*$/.test(line));
    const status = row?.trimStart().match(/^(buffering|playing|paused)\b/)?.[1];
    /* shuffle can survive from the previous frame while the PTY is still
    delivering the title. only count states with their required metadata. */
    const next =
      status && row.includes(queuedTrack)
        ? status
        : row?.includes('playback is stopped')
          ? 'stopped'
          : undefined;
    if (next && next !== state) {
      gate.trace('screen ' + next);
      if (starting && (next !== 'stopped' || startup.length) && next !== startup.at(-1))
        startup.push(next);
    }
    state = next;
    leaking ||= /\$(?:title|artist|album|state)\b/.test(
      screen + '\n' + terminal.transcript.toString(),
    );
  }

  /* terminal reads and output acknowledgments can arrive in either order.
  every wait checks the latched state after subscribing and on each event. */
  const deviceUpdate = () => terminal.events.emit('update');
  gate.events.on('update', deviceUpdate);
  terminal.events.on('update', readTransport);
  readTransport();
  async function expect(description, ready) {
    await terminal.waitFor(() => gate.error || leaking || ready(), description);
    if (gate.error) throw new Error(gate.error);
    if (leaking) throw new Error('Unresolved format directive in transport');
  }
  async function command(name, key, expected) {
    gate.trace(name);
    terminal.send(key);
    await expect(name + ' to show ' + expected, () => state === expected);
  }
  try {
    await command('start', '\r', 'buffering');
    gate.release();
    await expect(
      'first PCM completion and playing metadata',
      () => gate.completed && state === 'playing',
    );
    starting = false;
    if (startup.join(',') !== 'buffering,playing') {
      throw new Error('Unexpected startup sequence ' + startup.join(' -> '));
    }
    await command('pause', '\x10', 'paused');
    /* both the playing row and the cursor have a background. wait for the
    cursor to leave the first copy and return to the highlighted playing row. */
    const [normal] = copyBackgrounds();
    const playing = copyBackgrounds().at(-1);
    terminal.send(HOME);
    await terminal.waitFor(() => {
      const colors = copyBackgrounds();
      return colors[0] !== normal && colors.at(-1) !== playing;
    }, 'browse away from the playing row');
    const backOnPlayingRow = () => {
      const colors = copyBackgrounds();
      return colors[0] === normal && colors.at(-1) === playing;
    };
    terminal.send('x');
    await terminal.waitFor(backOnPlayingRow, 'jump to the playing copy');
    await command('resume', ' ', 'playing');
    terminal.send('\x10');
    const busy = () => terminal.screen.text().includes('Audio output is busy');
    await expect(
      'a busy output warning while playback continues',
      () => busy() && state === 'playing',
    );
    terminal.send('\r');
    await expect('dismiss the busy output warning', () => !busy() && state === 'playing');
    await command('stop', '\x18', 'stopped');
    await checkVolumeKeys(terminal);
  } catch (error) {
    throw new Error(error.message + '\nTransport events: ' + gate.history.join(' -> '));
  } finally {
    terminal.events.off('update', readTransport);
    gate.events.off('update', deviceUpdate);
  }
}

async function checkVisualizer(terminal, restart) {
  /* the saved plugin is missing. choose the capture plugin instead. */
  await terminal.press('V', 'Capture spectrum');
  await terminal.press('\r', 'no playlists', { absent: 'Capture spectrum' });

  terminal = await restart();
  await terminal.expect('playback is stopped');
  await terminal.press('v', 'Capture spectrum');
  await terminal.press('\x1b', 'playback is stopped', { absent: 'Capture spectrum' });

  /* V should reopen the saved choice and v should hide it. a picker
  from either key would intercept navigation to the queue. */
  await terminal.press('Vvn', QUEUE_TITLE, { absent: 'Capture spectrum' });
}

module.exports = { checkTransport, checkVisualizer, openOutputGate };

if (require.main === module) require('../support/run-scenario').run('transport');
