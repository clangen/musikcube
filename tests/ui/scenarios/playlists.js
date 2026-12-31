/* Save, extend, reload, rename, and delete a playlist. */
const {
  activateShortcut,
  expectModifiedPlaylist,
  QUEUE_TITLE,
  focusFirstSearchTrack,
  FIRST_TRACK,
  DOWN,
  END,
  HOME,
} = require('../support/library');

const { checkReorderContinuity } = require('../support/reorder');

async function checkPlaylists(terminal, queuedTrack) {
  /* Save the queue, then add a track from Search. Reloading must show both
     writes in order, even though they came through different UI paths. */
  const playlistName = 'Fixture playlist';
  await terminal.press('\x1bs', 'save playlist');
  await terminal.press('\r', 'playlist name');
  await terminal.press(playlistName + '\r', QUEUE_TITLE, { absent: 'playlist name' });

  /* Append a second track through Track Search's playlist picker. */
  terminal.send('t');
  await focusFirstSearchTrack(terminal);
  await terminal.press('\x1b\r', 'track actions');
  await terminal.press(HOME + DOWN.repeat(3) + '\r', playlistName);
  await terminal.press(END + '\r', 'tracks (sorted by', { absent: playlistName });
  await terminal.press('n', QUEUE_TITLE, { absent: 'tracks (sorted by' });

  /* Now Playing refreshes from the queue notification after clear. */
  await terminal.press('X', QUEUE_TITLE, { absent: queuedTrack });
  await terminal.press('\x1bl', playlistName);
  terminal.send(END + '\r');
  await terminal.waitFor(() => {
    const screen = terminal.screen.text();
    const first = screen.indexOf(queuedTrack);
    return !screen.includes('load playlist') && first >= 0 && screen.indexOf(FIRST_TRACK) > first;
  }, 'both saved tracks in queue order');

  /* The saved playlist editor has its own reorder path, separate from the queue. */
  await terminal.press(
    'b5',
    ['playlists', playlistName, 'tracks (playlist order)', queuedTrack, FIRST_TRACK],
    { absent: [QUEUE_TITLE, 'Track 03'] },
  );
  /* F5 starts the same refresh as a save. open F2 before the replies arrive. */
  await terminal.press('\x1b[15~\x1bOQ', 'edit tracks', { absent: 'M-g' });
  await terminal.press('\r', 'move', { absent: 'edit tracks' });
  await terminal.expect('remove');
  /* saving an unchanged list must return focus to the playlist names. */
  await terminal.press('\x1bs', 'F2  playlist actions', { absent: 'remove' });
  await terminal.press('\x1bOQ', 'edit tracks');
  await terminal.press('\r', 'move up', { absent: 'edit tracks' });

  /* highlighting save must not shift the mouse targets. */
  await terminal.waitFor(
    () => terminal.screen.cells[0].join('').trimEnd().endsWith('M-s  save'),
    'complete playlist editing shortcuts',
  );
  const cleanBar = terminal.screen.text().split('\n')[0];
  await activateShortcut(terminal, 'Ctrl+Down  move down', '\x1b[1;5B', () =>
    expectModifiedPlaylist(terminal),
  );
  await terminal.waitFor(() => {
    const text = terminal.screen.text();
    return (
      text.includes(FIRST_TRACK) &&
      text.indexOf(queuedTrack) > text.indexOf(FIRST_TRACK) &&
      text.split('\n')[0] === cleanBar
    );
  }, 'first track moved down');
  /* kitty's Super+s must leave the edited playlist focused for Ctrl+Up.
  treating the digits as browse commands opens the unsaved changes dialog. */
  const superS = terminal.isConpty ? '' : '\x1b[115;9u';
  terminal.send(superS + '\x1b[1;5A');
  await terminal.waitFor(() => {
    const text = terminal.screen.text();
    return (
      !text.includes('unsaved playlist changes') &&
      text.includes(queuedTrack) &&
      text.indexOf(FIRST_TRACK) > text.indexOf(queuedTrack)
    );
  }, 'original order after moving up');
  await terminal.resize(
    18,
    54,
    () => {
      const row = terminal.screen.cells[0].join('');
      const bar = row.slice(row.indexOf('┐') + 1);
      return (
        bar.trim() === 'F2  actions   M-s  save' &&
        Math.abs(bar.trimStart().length - bar.trimEnd().length) <= 1 &&
        terminal.screen.cells[1].join('').includes('tracks (playlist order)')
      );
    },
    'centered actions and save shortcuts at 54 columns',
  );
  await expectModifiedPlaylist(terminal);
  await activateShortcut(terminal, 'M-s  save', '\x1bs', 'F2  playlist actions');
  await terminal.resize(
    18,
    140,
    () => {
      const row = terminal.screen.text().split('\n')[0];
      return (
        row.indexOf('F2  playlist actions') > 54 && terminal.screen.text().includes(queuedTrack)
      );
    },
    'playlist actions restored at 140 columns',
  );
  await activateShortcut(terminal, 'F2  playlist actions', '\x1bOQ', 'edit tracks');
  await terminal.press('\r', 'move', { absent: 'edit tracks' });
  await checkReorderContinuity(terminal, queuedTrack, FIRST_TRACK, 'Playlist');
  /* saving from the actions popup returns focus to the playlist names. */
  await expectModifiedPlaylist(terminal);
  await terminal.press('\x1bOQ', 'rename playlist', { absent: 'finish editing' });
  await terminal.press('\r', 'F2  playlist actions', { absent: 'rename playlist' });
  await terminal.press('\x1bOQ', 'edit tracks');
  await terminal.press('\r', 'move', { absent: 'edit tracks' });
  /* discarding the reorder must still open the requested action on this playlist. */
  for (const [steps, title] of [
    [1, 'new playlist name'],
    [2, 'are you sure you want to delete'],
  ]) {
    terminal.send(END + '\x1b[1;5A');
    await expectModifiedPlaylist(terminal);
    await terminal.press('\x1bOQ', 'rename playlist');
    await terminal.press(HOME + DOWN.repeat(steps) + '\r', 'unsaved playlist changes');
    await terminal.waitFor(() => {
      const rows = terminal.screen.text().split('\n');
      const footer = rows.findIndex(row => row.includes('ENTER  select'));
      if (footer < 2) {
        return false;
      }
      const bar = rows[footer].split(/[│|]/).find(part => part.includes('ENTER  select'));
      const left = rows[footer].indexOf(bar);
      const content = row => row.slice(left, left + bar.length).trim();
      return content(rows[footer - 2]) === 'cancel' && content(rows[footer - 1]) === '';
    }, 'a blank line between cancel and the unsaved playlist shortcuts');
    await terminal.press(HOME + DOWN + '\r', title, { absent: 'unsaved playlist changes' });
    terminal.send('\x1b');
    await terminal.waitFor(() => {
      const text = terminal.screen.text();
      return (
        !text.includes(title) &&
        text.includes('move') &&
        text.includes(queuedTrack) &&
        text.indexOf(FIRST_TRACK) > text.indexOf(queuedTrack)
      );
    }, 'original track order after canceling ' + title);
  }
  await checkReorderContinuity(terminal, queuedTrack, FIRST_TRACK, 'Playlist');

  /* a second writer in the same app can append while the editor holds a draft. */
  terminal.send('t');
  await focusFirstSearchTrack(terminal);
  await terminal.press('\x1b\r', 'track actions');
  await terminal.press(HOME + DOWN.repeat(3) + '\r', playlistName);
  await terminal.press(END + '\r', 'tracks (sorted by', { absent: playlistName });
  await terminal.press('n', QUEUE_TITLE);
  await terminal.press('\x1bl', playlistName);
  terminal.send(END + '\r');
  await terminal.waitFor(
    () => terminal.screen.text().split(FIRST_TRACK).length === 3,
    'three saved occurrences',
  );
  terminal.send('b');
  await expectModifiedPlaylist(terminal);
  await terminal.press('\x1bs', 'playlist changed elsewhere');
  await terminal.expect('save as new');
  terminal.send('\r');
  await expectModifiedPlaylist(terminal, 'save as new');

  /* switching categories must not silently replace unsaved manual edits. */
  await terminal.press('1', 'unsaved playlist changes');
  terminal.send('\r');
  await expectModifiedPlaylist(terminal, 'unsaved playlist changes');
  await terminal.press('1', 'unsaved playlist changes');
  await terminal.press(HOME + DOWN + '\r', 'artists', { absent: 'unsaved playlist changes' });
  await terminal.press('n', QUEUE_TITLE, { absent: 'playlists' });

  /* Rename/delete exercise separate modal focus transitions; checking the
     resulting names prevents an unnoticed picker action on the wrong row. */
  await terminal.press('\x1br', 'rename playlist');
  await terminal.press('\r', 'new playlist name');
  await terminal.press(END + ' revised\r', QUEUE_TITLE, { absent: 'new playlist name' });

  await terminal.press('\x1bx', 'delete playlist');
  await terminal.expect(playlistName + ' revised');
  await terminal.press('\r', 'are you sure you want to delete');
  await terminal.press('\r', QUEUE_TITLE, { absent: 'are you sure you want to delete' });
  await terminal.press('\x1bl', "you haven't saved any playlists yet!");
  terminal.send('\r');
}

module.exports = { checkPlaylists };

if (require.main === module) require('../support/run-scenario').run('playlists');
