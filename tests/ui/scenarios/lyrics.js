/* Verify that visible lyrics follow playback and clear on stop. */
const { focusFirstSearchTrack, FIRST_TRACK, SECOND_TRACK } = require('../support/library');

async function checkLyrics(terminal) {
  const expectTitle = async title => {
    if (!terminal.isConpty) {
      await terminal.waitFor(() => terminal.screen.title === title, 'terminal title ' + title);
    }
  };
  await focusFirstSearchTrack(terminal);
  await terminal.press('\r', 'playing ' + FIRST_TRACK);
  await expectTitle('musikcube [Artist 001 - ' + FIRST_TRACK + ']');
  await terminal.press('\x0c', `lyrics for '${FIRST_TRACK}' by 'Artist 001'`);
  await terminal.expect('Fixture lyrics for track 1');

  await terminal.press('l', `lyrics for '${SECOND_TRACK}' by 'Artist 001'`);
  await terminal.expect('Fixture lyrics for track 2', { absent: 'Fixture lyrics for track 1' });
  await expectTitle('musikcube [Artist 001 - ' + SECOND_TRACK + ']');

  await terminal.press('\x18', "can't show lyrics because nothing is playing!");
  await expectTitle('musikcube');
}

module.exports = { checkLyrics };

if (require.main === module) require('../support/run-scenario').run('lyrics');
