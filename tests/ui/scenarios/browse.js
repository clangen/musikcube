/* Exercise library navigation and actions on tracks, albums, and playlists. */
const assert = require('node:assert/strict');
const {
  QUEUE_TITLE, SEARCH_INPUT, FIRST_ALBUM, FIRST_TRACK, FILTERED_FIRST, DOWN, UP, END, HOME,
  activateShortcut, focusFirstSearchTrack, openFirstAlbumActions,
} = require('../support/library');

async function checkBrowse(terminal, { afterPlaylists, openSearch }) {
  if (!afterPlaylists) {
    await focusFirstSearchTrack(terminal);
  }
  terminal.send('`');
  await terminal.expect('debug logs');
  await terminal.expect('LocalLibrary');
  terminal.send('a');
  if (afterPlaylists) {
    /* Playlist checks leave a loaded queue and the queue view selected. */
    await terminal.expect(QUEUE_TITLE);
    terminal.send('X');
    await terminal.expect(QUEUE_TITLE, { absent: FIRST_TRACK });
    terminal.send(openSearch);
    await terminal.expect(SEARCH_INPUT);
    await terminal.expect(FIRST_TRACK);
  }
  await terminal.expect('tracks (sorted by');
  terminal.send('\x12');
  await terminal.expect('metadata indexer');
  terminal.send('\x1b');
  await terminal.expect('tracks (sorted by', { absent: 'metadata indexer' });

  terminal.send(DOWN + DOWN);
  terminal.send('r');
  await terminal.expect('rate track');
  terminal.send('5');
  await terminal.expect('tracks (sorted by', { absent: 'rate track' });

  /* The album divider queues the whole album through the typed category query. */
  await openFirstAlbumActions(terminal);
  terminal.send(END + UP + '\r');
  await terminal.expect('tracks (sorted by', { absent: 'album actions' });
  terminal.send('n');
  await terminal.expect(QUEUE_TITLE);
  await terminal.expect(FIRST_TRACK);
  await terminal.expect(`${FIRST_ALBUM} - Track 10`);
  terminal.send('X');
  await terminal.expect(QUEUE_TITLE, { absent: FIRST_TRACK });

  /* Switch album selections before the first one has time to publish a refresh. */
  terminal.send('b2');
  await terminal.expect('albums');
  terminal.send('6');
  await terminal.expect('select category');
  terminal.send('\x1b');
  await terminal.expect('albums', { absent: 'select category' });
  terminal.send('\x06');
  await terminal.expect('search');
  terminal.send('Album 02');
  await terminal.expect(FILTERED_FIRST, { absent: FIRST_TRACK });
  terminal.send('\x1b');
  await terminal.expect('search');
  await terminal.expect(FIRST_TRACK, { absent: FILTERED_FIRST });
  terminal.send(HOME + DOWN + UP + DOWN);
  await terminal.expect(FILTERED_FIRST, { absent: FIRST_TRACK });

  terminal.send('d');
  await terminal.expect('tracks in');
  await terminal.expect(FIRST_TRACK);

  terminal.send('n');
  await terminal.expect(QUEUE_TITLE, { absent: 'tracks in' });
  terminal.send('X');
  await terminal.expect(QUEUE_TITLE, { absent: FIRST_TRACK });

  /* Exercise the Browse playlist commands through their public API callbacks. */
  terminal.send('b5');
  await terminal.expect('playlists');
  terminal.send('\x1bn');
  await terminal.expect('new playlist name');
  terminal.send('Browse fixture\r');
  /* the dialog can disappear while its input text is still being repainted.
  wait for the saved name in the playlist column before opening rename. */
  await terminal.waitFor(() => {
    const screen = terminal.screen.text();
    return !screen.includes('new playlist name') && /^[│|] *Browse fixture *[│|]/m.test(screen);
  }, 'the saved Browse fixture row');
  terminal.send('\x06');
  await terminal.expect('search');
  terminal.send('\r' + HOME);
  terminal.send('\x1br');
  await terminal.expect('new playlist name');
  terminal.send(END + ' revised\r');
  await terminal.expect('Browse fixture revised', { absent: 'new playlist name' });

  if (openSearch === 'T') {
    await terminal.expect('F3  playlist actions');
    terminal.send('\x1bOR');
    await terminal.expect('new smart playlist');
    terminal.send('\x1b');
    await terminal.expect('Browse fixture revised', { absent: 'new smart playlist' });

    /* the scan banner temporarily moves the playlist shortcuts down one row. */
    terminal.send('\x12');
    await terminal.expect('scan for changes');
    terminal.send('\r');
    await terminal.waitFor(() => terminal.screen.cells[0].join('').includes('syncing metadata') &&
      terminal.screen.cells[1].join('').includes('F3  playlist actions') &&
      !terminal.screen.cells.at(-1).join('').includes('syncing metadata'),
      'scan progress above the playlist shortcuts');
    const { styles } = terminal.screen;
    assert(styles[0].every(style => style?.[1] === styles[1][0][1]),
      'scan progress and padding use the standard library background');
    await terminal.waitFor(() => terminal.screen.cells[0].join('').includes('F3  playlist actions') &&
      !terminal.screen.text().includes('syncing metadata'), 'playlist shortcuts back in the first row');
    await activateShortcut(terminal, 'F3  playlist actions', '\x1bOR', 'new smart playlist');
    terminal.send('\x1b');
    await terminal.expect('Browse fixture revised', { absent: 'new smart playlist' });
  }

}

module.exports = { checkBrowse };

if (require.main === module) require('../support/run-scenario').run('browse');
