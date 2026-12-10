/* Add a track through Search, then verify the queue and playback. */
const { END, UP, DOWN, HOME, FIRST_TRACK, SECOND_TRACK } = require('../support/catalog');

const { checkReorderContinuity } = require('../support/reorder');

async function appendToQueue(terminal, queuedTrack) {
  /* Append the selected search result through its track actions menu. */
  terminal.send('\x1b\r');
  await terminal.expect('play now', { timeoutMs: 2000 });
  terminal.send(END + UP + UP + '\r');
  terminal.send('n');
  await terminal.expect(queuedTrack, { absent: 'tracks (sorted by' });
}

async function checkQueue(terminal, queuedTrack) {
  /* build a two-row queue through the same menus used interactively. */
  terminal.send('t');
  await terminal.expect('tracks (sorted by');
  await terminal.expect(FIRST_TRACK);
  terminal.send(DOWN + HOME + DOWN + DOWN);
  await appendToQueue(terminal, SECOND_TRACK);
  await terminal.expect(FIRST_TRACK);
  await terminal.expect(SECOND_TRACK);
  terminal.send(HOME + DOWN);

  await checkReorderContinuity(terminal, FIRST_TRACK, SECOND_TRACK, 'Queue');
  terminal.send('X');
  await terminal.expect('play queue', { absent: queuedTrack });
}

module.exports = { appendToQueue, checkQueue };

if (require.main === module) require('../support/run-scenario').run('queue');
