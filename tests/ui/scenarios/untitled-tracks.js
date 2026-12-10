const {
  QUEUE_TITLE, DOWN, UP, HOME, END,
  focusFirstSearchTrack, openFirstAlbumActions,
} = require('../support/catalog');

async function checkTitles(terminal) {
  await terminal.resize(30, 140);
  await terminal.waitFor(() => terminal.screen.cells[29].join('').includes('^D  quit'),
    'command bar on the resized bottom row');
  terminal.send('t');
  await focusFirstSearchTrack(terminal);
  const expectTitles = async filenameOnly => {
    await terminal.expect('Side A/B');
    const row = filenameOnly ? /\b3\s+03\.wav\s/ : /\b3\s+(?:[A-Za-z]:)?[\\/]/;
    await terminal.waitFor(() => terminal.screen.text().split('\n').some(line => row.test(line)),
      filenameOnly ? 'untagged track filename' : 'untagged track full path');
  };
  await expectTitles(false);
  await openFirstAlbumActions(terminal);
  terminal.send(END + UP + '\r');
  await terminal.expect('tracks (sorted by', { absent: 'album actions' });
  terminal.send('n');
  await terminal.expect(QUEUE_TITLE);
  await expectTitles(false);

  terminal.send('s');
  await terminal.expect('musikcube version');
  await terminal.expect('advanced settings');
  const hasUpdateCheck = terminal.screen.text().includes('check for updates now');
  terminal.send('\x1b[Z'.repeat(hasUpdateCheck ? 2 : 1) + '\r');
  await terminal.expect('DisableRatingColumn');
  const key = 'ShowFilenameForUntitledTracks';
  await terminal.expect(key);
  const rows = terminal.screen.text().split('\n').filter(row => /│\s+\w+\s+(?:false|true|\d+)\s+│/.test(row));
  const index = rows.findIndex(row => row.includes(key));
  if (index < 0 || !rows[index].match(/false\s+│/)) {
    throw new Error('Expected full-path default');
  }
  terminal.send(HOME + DOWN.repeat(index) + '\r');
  await terminal.waitFor(() => terminal.screen.text().split('\n').some(row => /│ true\s+│/.test(row)),
    'filename display choices');
  terminal.send(END + '\r');
  await terminal.waitFor(() => terminal.screen.text().split('\n').some(
    row => row.includes(key) && row.includes('true')), 'filename display enabled');
  terminal.send('\x1b');
  await terminal.expect('configure plugins', { absent: key });
  terminal.send('a');
  await terminal.expect(QUEUE_TITLE);
  await expectTitles(true);
  terminal.send('d');
  await terminal.expect('tracks in');
  await expectTitles(true);
}

module.exports = { checkTitles };

if (require.main === module) {
  require('../support/run-scenario').run('untitled-tracks');
}
