const {
  QUEUE_TITLE,
  DOWN,
  UP,
  HOME,
  END,
  FIRST_TRACK,
  focusFirstSearchTrack,
  openFirstAlbumActions,
  expectQueueRow,
} = require('../support/library');
const { advancedSetting } = require('../support/settings');

async function checkTitles(terminal) {
  await terminal.resize(
    30,
    140,
    () => terminal.screen.cells[29].join('').includes('^D  quit'),
    'command bar on the resized bottom row',
  );
  terminal.send('t');
  await focusFirstSearchTrack(terminal);
  const expectTitles = async filenameOnly => {
    await terminal.expect('Side A/B');
    const row = filenameOnly ? /\b3\s+03\.wav\s/ : /\b3\s+(?:[A-Za-z]:)?[\\/]/;
    await terminal.waitFor(
      () =>
        terminal.screen
          .text()
          .split('\n')
          .some(line => row.test(line)),
      filenameOnly ? 'untagged track filename' : 'untagged track full path',
    );
  };
  await expectTitles(false);
  await openFirstAlbumActions(terminal);
  await terminal.press(END + UP + '\r', 'tracks (sorted by', { absent: 'album actions' });
  await terminal.press('n', QUEUE_TITLE);
  await expectQueueRow(terminal, 1, FIRST_TRACK);
  await expectTitles(false);

  await terminal.press('s', 'musikcube version');
  await terminal.click('advanced settings');
  const key = 'ShowFilenameForUntitledTracks';
  const setting = () => advancedSetting(terminal.screen, key);
  await terminal.waitFor(
    () => setting()?.value === 'false',
    'full-path default for untitled tracks',
  );
  terminal.send(HOME + DOWN.repeat(setting().index) + '\r');
  await terminal.waitFor(
    () =>
      terminal.screen
        .text()
        .split('\n')
        .some(row => /│ true\s+│/.test(row)),
    'filename display choices',
  );
  terminal.send(END + '\r');
  await terminal.waitFor(() => setting()?.value === 'true', 'filename display enabled');
  await terminal.press('\x1b', 'configure plugins', { absent: key });
  await terminal.press('a', QUEUE_TITLE);
  await expectTitles(true);
  await terminal.press('d', 'tracks in');
  await expectTitles(true);
}

module.exports = { checkTitles };

if (require.main === module) {
  require('../support/run-scenario').run('untitled-tracks');
}
