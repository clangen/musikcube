/* Add a track through Search, then verify the queue and playback. */
const {
  QUEUE_TITLE, END, UP, DOWN, HOME, FIRST_TRACK, SECOND_TRACK,
  focusFirstSearchTrack, expectSelectedSearchTrack,
} = require('../support/library');

const { checkReorderContinuity } = require('../support/reorder');

async function appendToQueue(terminal, queuedTrack) {
  /* Append the selected search result through its track actions menu. */
  await expectSelectedSearchTrack(terminal, queuedTrack);
  terminal.send('\x1b\r');
  await terminal.expect('play now', { timeoutMs: 2000 });
  terminal.send(END + UP + UP + '\r');
  await terminal.expect('tracks (sorted by', { absent: 'play now' });
  terminal.send('n');
  await terminal.expect(QUEUE_TITLE);
  await terminal.expect(queuedTrack);
}

async function checkQueue(terminal, queuedTrack) {
  /* build a two-row queue through the same menus used interactively. */
  terminal.send('t');
  await focusFirstSearchTrack(terminal);
  terminal.send(HOME + DOWN + DOWN);
  await appendToQueue(terminal, SECOND_TRACK);
  await terminal.expect(FIRST_TRACK);
  await terminal.expect(SECOND_TRACK);
  terminal.send(HOME + DOWN);

  await checkReorderContinuity(terminal, FIRST_TRACK, SECOND_TRACK, 'Queue');

  const shuffleColor = () => {
    const { cells, styles } = terminal.screen;
    const row = cells.findIndex(line => line.join('').trimEnd().endsWith('shuffle'));
    return row < 0 ? undefined : styles[row][cells[row].join('').indexOf('shuffle')]?.[0];
  };
  await terminal.waitFor(shuffleColor, 'shuffle indicator before toggling');
  const off = shuffleColor();
  terminal.send(',');
  await terminal.waitFor(() => {
    const text = terminal.screen.text();
    return shuffleColor() && shuffleColor() !== off && text.includes(queuedTrack) && text.includes(SECOND_TRACK);
  }, 'shuffle enabled with both queue rows visible');

  const text = terminal.screen.text();
  terminal.send(text.indexOf(queuedTrack) < text.indexOf(SECOND_TRACK) ? HOME : END);
  await expectSelectedSearchTrack(terminal, queuedTrack);
  terminal.send(process.platform === 'darwin' ? '\x7f' : '\x1b[3~');
  await terminal.expect(SECOND_TRACK, { absent: queuedTrack, timeoutMs: 1500 });
  terminal.send(',');
  await terminal.waitFor(() => shuffleColor() === off, 'shuffle disabled');
  await terminal.expect(SECOND_TRACK, { absent: queuedTrack });

  terminal.send('X');
  await terminal.expect(QUEUE_TITLE, { absent: SECOND_TRACK });
}

module.exports = { appendToQueue, checkQueue };

if (require.main === module) require('../support/run-scenario').run('queue');
