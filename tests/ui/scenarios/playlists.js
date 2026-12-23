/* Save, extend, reload, rename, and delete a playlist. */
const {
  activateShortcut, expectModifiedPlaylist, QUEUE_TITLE, focusFirstSearchTrack, FIRST_TRACK, DOWN, END, HOME,
} = require('../support/library');

const { checkReorderContinuity } = require('../support/reorder');

async function checkPlaylists(terminal, queuedTrack) {
  /* Save the queue, then add a track from Search. Reloading must show both
     writes in order, even though they came through different UI paths. */
  const playlistName = `Fixture ${Date.now()}`;
  terminal.send('\x1bs');
  await terminal.expect('save playlist');
  terminal.send('\r');
  await terminal.expect('playlist name');
  terminal.send(playlistName + '\r');
  await terminal.expect(QUEUE_TITLE, { absent: 'playlist name' });

  /* Append a second track through Track Search's playlist picker. */
  terminal.send('t');
  await focusFirstSearchTrack(terminal);
  terminal.send('\x1b\r');
  await terminal.expect('track actions', { timeoutMs: 2000 });
  terminal.send(HOME + DOWN.repeat(3) + '\r');
  await terminal.expect(playlistName);
  terminal.send(END + '\r');
  await terminal.expect('tracks (sorted by', { absent: playlistName });
  terminal.send('n');
  await terminal.expect(QUEUE_TITLE, { absent: 'tracks (sorted by' });

  /* Now Playing refreshes from the queue notification after clear. */
  terminal.send('X');
  await terminal.expect(QUEUE_TITLE, { absent: queuedTrack });
  terminal.send('\x1bl');
  await terminal.expect(playlistName);
  terminal.send(END + '\r');
  await terminal.waitFor(() => {
    const screen = terminal.screen.text();
    const first = screen.indexOf(queuedTrack);
    return !screen.includes('load playlist') && first >= 0 && screen.indexOf(FIRST_TRACK) > first;
  }, 'both saved tracks in queue order');

  /* The saved playlist editor has its own reorder path, separate from the queue. */
  terminal.send('b5');
  await terminal.expect('playlists');
  terminal.send(END);
  await terminal.expect(queuedTrack, { absent: 'Track 03' });
  await terminal.expect(FIRST_TRACK);
  /* F5 starts the same refresh as a save. open F2 before the replies arrive. */
  terminal.send('\x1b[15~\x1bOQ');
  await terminal.expect('edit tracks', { absent: 'M-g' });
  terminal.send('\r');
  await terminal.expect('move', { absent: 'edit tracks' });
  await terminal.expect('remove');
  /* saving an unchanged list must return focus to the playlist names. */
  terminal.send('\x1bs');
  await terminal.expect('F2  playlist actions', { absent: 'remove' });
  terminal.send('\x1bOQ');
  await terminal.expect('edit tracks');
  terminal.send('\r');
  await terminal.expect('move up', { absent: 'edit tracks' });

  /* highlighting save must not shift the mouse targets. */
  await terminal.waitFor(() => terminal.screen.cells[0].join('').trimEnd().endsWith('M-s  save'),
    'complete playlist editing shortcuts');
  const cleanBar = terminal.screen.text().split('\n')[0];
  await activateShortcut(terminal, 'Ctrl+Down  move down', '\x1b[1;5B', () => expectModifiedPlaylist(terminal));
  await terminal.waitFor(() => {
    const text = terminal.screen.text();
    return text.includes(FIRST_TRACK) && text.indexOf(queuedTrack) > text.indexOf(FIRST_TRACK) &&
      text.split('\n')[0] === cleanBar;
  }, 'first track moved down');
  /* kitty's Super+s must leave the edited playlist focused for Ctrl+Up.
  treating the digits as browse commands opens the unsaved changes dialog. */
  const superS = terminal.isConpty ? '' : '\x1b[115;9u';
  terminal.send(superS + '\x1b[1;5A');
  await terminal.waitFor(() => {
    const text = terminal.screen.text();
    return !text.includes('unsaved playlist changes') && text.includes(queuedTrack) &&
      text.indexOf(FIRST_TRACK) > text.indexOf(queuedTrack);
  }, 'original order after moving up', 1500);
  await terminal.resize(18, 54);
  await terminal.waitFor(() => {
    const row = terminal.screen.cells[0].join('');
    const bar = row.slice(row.indexOf('┐') + 1);
    return bar.trim() === 'F2  actions   M-s  save' && Math.abs(bar.trimStart().length - bar.trimEnd().length) <= 1 &&
      terminal.screen.cells[1].join('').includes('tracks (playlist order)');
  }, 'centered actions and save shortcuts at 54 columns');
  await expectModifiedPlaylist(terminal);
  await activateShortcut(terminal, 'M-s  save', '\x1bs', 'F2  playlist actions');
  await terminal.resize(18, 140);
  await terminal.waitFor(() => {
    const row = terminal.screen.text().split('\n')[0];
    return row.indexOf('F2  playlist actions') > 54 && terminal.screen.text().includes(queuedTrack);
  }, 'playlist actions restored at 140 columns');
  await activateShortcut(terminal, 'F2  playlist actions', '\x1bOQ', 'edit tracks');
  terminal.send('\r');
  await terminal.expect('move', { absent: 'edit tracks' });
  await checkReorderContinuity(terminal, queuedTrack, FIRST_TRACK, 'Playlist');
  /* saving from the actions popup returns focus to the playlist names. */
  await expectModifiedPlaylist(terminal);
  terminal.send('\x1bOQ');
  await terminal.expect('rename playlist', { absent: 'finish editing' });
  terminal.send('\r');
  await terminal.expect('F2  playlist actions', { absent: 'rename playlist' });
  terminal.send('\x1bOQ');
  await terminal.expect('edit tracks');
  terminal.send('\r');
  await terminal.expect('move', { absent: 'edit tracks' });
  /* discarding the reorder must still open the requested action on this playlist. */
  for (const [steps, title] of [[1, 'new playlist name'], [2, 'are you sure you want to delete']]) {
    terminal.send(END + '\x1b[1;5A');
    await expectModifiedPlaylist(terminal);
    terminal.send('\x1bOQ');
    await terminal.expect('rename playlist');
    terminal.send(HOME + DOWN.repeat(steps) + '\r');
    await terminal.expect('unsaved playlist changes');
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
    }, 'a blank line between cancel and the unsaved playlist shortcuts', 1500);
    terminal.send(HOME + DOWN + '\r');
    await terminal.expect(title, { absent: 'unsaved playlist changes', timeoutMs: 1500 });
    terminal.send('\x1b');
    await terminal.waitFor(() => {
      const text = terminal.screen.text();
      return !text.includes(title) && text.includes('move') && text.includes(queuedTrack) &&
        text.indexOf(FIRST_TRACK) > text.indexOf(queuedTrack);
    }, 'original track order after canceling ' + title);
  }
  await checkReorderContinuity(terminal, queuedTrack, FIRST_TRACK, 'Playlist');

  /* a second writer in the same app can append while the editor holds a draft. */
  terminal.send('t');
  await focusFirstSearchTrack(terminal);
  terminal.send('\x1b\r');
  await terminal.expect('track actions');
  terminal.send(HOME + DOWN.repeat(3) + '\r');
  await terminal.expect(playlistName);
  terminal.send(END + '\r');
  await terminal.expect('tracks (sorted by', { absent: playlistName });
  terminal.send('n');
  await terminal.expect(QUEUE_TITLE);
  terminal.send('\x1bl');
  await terminal.expect(playlistName);
  terminal.send(END + '\r');
  await terminal.waitFor(() => terminal.screen.text().split(FIRST_TRACK).length === 3, 'three saved occurrences');
  terminal.send('b');
  await expectModifiedPlaylist(terminal);
  terminal.send('\x1bs');
  await terminal.expect('playlist changed elsewhere', { timeoutMs: 1500 });
  await terminal.expect('save as new');
  terminal.send('\r');
  await expectModifiedPlaylist(terminal, 'save as new');

  /* switching categories must not silently replace unsaved manual edits. */
  terminal.send('1');
  await terminal.expect('unsaved playlist changes');
  terminal.send('\r');
  await expectModifiedPlaylist(terminal, 'unsaved playlist changes');
  terminal.send('1');
  await terminal.expect('unsaved playlist changes');
  terminal.send(HOME + DOWN + '\r');
  await terminal.expect('artists', { absent: 'unsaved playlist changes' });
  terminal.send('n');
  await terminal.expect(QUEUE_TITLE, { absent: 'playlists' });

  /* Rename/delete exercise separate modal focus transitions; checking the
     resulting names prevents an unnoticed picker action on the wrong row. */
  terminal.send('\x1br');
  await terminal.expect('rename playlist');
  terminal.send('\r');
  await terminal.expect('new playlist name');
  terminal.send(END + ' revised\r');
  await terminal.expect(QUEUE_TITLE, { absent: 'new playlist name' });

  terminal.send('\x1bx');
  await terminal.expect('delete playlist');
  await terminal.expect(playlistName + ' revised');
  terminal.send('\r');
  await terminal.expect('are you sure you want to delete');
  terminal.send('\r');
  await terminal.expect(QUEUE_TITLE, { absent: 'are you sure you want to delete' });
  terminal.send('\x1bl');
  await terminal.expect("you haven't saved any playlists yet!");
  terminal.send('\r');
}

module.exports = { checkPlaylists };

if (require.main === module) require('../support/run-scenario').run('playlists');
