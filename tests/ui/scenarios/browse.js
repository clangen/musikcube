/* Exercise library navigation and actions on tracks, albums, and playlists. */
const assert = require('node:assert/strict');
const {
  QUEUE_TITLE,
  SEARCH_INPUT,
  FIRST_ALBUM,
  FIRST_TRACK,
  FILTERED_FIRST,
  DOWN,
  UP,
  END,
  HOME,
  activateShortcut,
  focusFirstSearchTrack,
  openFirstAlbumActions,
  expectQueueRow,
} = require('../support/library');

async function checkBrowse(terminal, { afterPlaylists, openSearch }) {
  if (!afterPlaylists) {
    await focusFirstSearchTrack(terminal);
  }
  await terminal.press('`', 'debug logs');
  await terminal.expect('LocalLibrary');
  terminal.send('a');
  if (afterPlaylists) {
    /* Playlist checks leave a loaded queue and the queue view selected. */
    await terminal.expect(QUEUE_TITLE);
    await terminal.press('X', QUEUE_TITLE, { absent: FIRST_TRACK });
    await terminal.press(openSearch, SEARCH_INPUT);
    await terminal.expect(FIRST_TRACK);
  }
  await terminal.expect('tracks (sorted by', { absent: 'debug logs' });
  await terminal.press('\x12', 'metadata indexer');
  await terminal.press('\x1b', 'tracks (sorted by', { absent: 'metadata indexer' });

  terminal.send(DOWN + DOWN);
  await terminal.press('r', 'rate track');
  await terminal.press('5', 'tracks (sorted by', { absent: 'rate track' });

  /* The album divider queues the whole album through the typed category query. */
  await openFirstAlbumActions(terminal);
  await terminal.press(END + UP + '\r', 'tracks (sorted by', { absent: 'album actions' });
  await terminal.press('n', QUEUE_TITLE);
  await expectQueueRow(terminal, 1, FIRST_TRACK);
  await expectQueueRow(terminal, 10, `${FIRST_ALBUM} - Track 10`);
  await terminal.press('X', QUEUE_TITLE, { absent: FIRST_TRACK });

  /* Switch album selections before the first one has time to publish a refresh. */
  await terminal.press('b2', 'albums');
  await terminal.press('6', 'select category');
  await terminal.press('\x1b', 'albums', { absent: 'select category' });
  await terminal.press('\x06', SEARCH_INPUT);
  await terminal.press('Album 02', FILTERED_FIRST, { absent: FIRST_TRACK });
  await terminal.press('\x1b', SEARCH_INPUT);
  await terminal.expect(FIRST_TRACK, { absent: FILTERED_FIRST });
  await terminal.press(HOME + DOWN + UP + DOWN, FILTERED_FIRST, { absent: FIRST_TRACK });

  await terminal.press('d', 'tracks in');
  await terminal.expect(FIRST_TRACK);

  await terminal.press('n', QUEUE_TITLE, { absent: 'tracks in' });

  /* Exercise the Browse playlist commands through their public API callbacks. */
  await terminal.press('b5', 'playlists');
  await terminal.press('\x1bn', 'new playlist name');
  terminal.send('Browse fixture\r');
  /* the dialog can disappear while its input text is still being repainted.
  wait for the saved name in the playlist column before opening rename. */
  await terminal.waitFor(() => {
    const screen = terminal.screen.text();
    return !screen.includes('new playlist name') && /^[│|] *Browse fixture *[│|]/m.test(screen);
  }, 'the saved Browse fixture row');
  await terminal.press('\x06', 'Browse fixture', { absent: SEARCH_INPUT });
  terminal.send(HOME);
  await terminal.press('\x1br', 'new playlist name');
  await terminal.press(END + ' revised\r', 'Browse fixture revised', {
    absent: 'new playlist name',
  });

  if (openSearch === 'T') {
    await terminal.expect('F3  playlist actions');
    await terminal.press('\x1bOR', 'new smart playlist');
    await terminal.press('\x1b', 'Browse fixture revised', { absent: 'new smart playlist' });

    /* the scan banner temporarily moves the playlist shortcuts down one row. */
    await terminal.press('\x12', 'scan for changes');
    terminal.send('\r');
    await terminal.waitFor(() => {
      const { cells, styles } = terminal.screen;
      if (
        !cells[0].join('').includes('syncing metadata') ||
        !cells[1].join('').includes('F3  playlist actions') ||
        cells.at(-1).join('').includes('syncing metadata')
      ) {
        return false;
      }

      /* the same PTY read can also contain the repaint that removes the banner. */
      assert(
        styles[0].every(style => style?.[1] === styles[1][0][1]),
        'scan progress and padding use the standard library background',
      );
      return true;
    }, 'scan progress above the playlist shortcuts');
    await terminal.waitFor(
      () =>
        terminal.screen.cells[0].join('').includes('F3  playlist actions') &&
        !terminal.screen.text().includes('syncing metadata'),
      'playlist shortcuts back in the first row',
    );
    await activateShortcut(terminal, 'F3  playlist actions', '\x1bOR', 'new smart playlist');
    await terminal.press('\x1b', 'Browse fixture revised', { absent: 'new smart playlist' });
  }
}

module.exports = { checkBrowse };

if (require.main === module) require('../support/run-scenario').run('browse');
