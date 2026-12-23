const {
  QUEUE_TITLE, DOWN, UP, HOME, END,
  focusFirstSearchTrack, openFirstAlbumActions,
} = require('../support/library');
const { advancedSetting, clickLabel } = require('../support/settings');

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
  await clickLabel(terminal, 'advanced settings');
  const key = 'ShowFilenameForUntitledTracks';
  const setting = () => advancedSetting(terminal.screen, key);
  await terminal.waitFor(() => setting()?.value === 'false', 'full-path default for untitled tracks', 1500);
  terminal.send(HOME + DOWN.repeat(setting().index) + '\r');
  await terminal.waitFor(() => terminal.screen.text().split('\n').some(row => /│ true\s+│/.test(row)),
    'filename display choices');
  terminal.send(END + '\r');
  await terminal.waitFor(() => setting()?.value === 'true', 'filename display enabled', 1500);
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
