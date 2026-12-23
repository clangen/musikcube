/* exercise the playlist browser and rule editor in the production TUI. */
const { activateShortcut, expectModifiedPlaylist, DOWN, HOME, END, QUEUE_TITLE, FIRST_TRACK } = require('../support/library');

async function checkSmartPlaylists(terminal, tracks, capture) {
  terminal.send('n');
  await terminal.expect(QUEUE_TITLE);
  terminal.send('b');
  await terminal.expect('tracks (sorted by');
  terminal.send('5');
  await terminal.expect('no playlists');
  terminal.send('\x1bOQ');
  await terminal.expect('new smart playlist');
  terminal.send('\r');
  await terminal.expect('playlist name');
  terminal.send('Road 7!+');
  await terminal.expect('Road 7!+');
  await activateShortcut(terminal, 'ENTER  ok', '\r', 'all tracks');
  const send = async (keys, expected, absent) => {
    terminal.send(keys);
    await terminal.expect(expected, { absent });
  };
  const expectShortcutBar = () => terminal.waitFor(() => {
    const rows = terminal.screen.text().split('\n');
    const y = rows.findIndex(row => row.includes('M-s  save'));
    if (y < 1) return false;
    const keys = rows[y].split(/[│|]/);
    const bar = keys.find(part => part.includes('M-s  save'));
    const gap = rows[y - 1].slice(rows[y].indexOf(bar), rows[y].indexOf(bar) + bar.length);
    return !gap.trim() && Math.abs(bar.trimStart().length - bar.trimEnd().length) <= 1;
  }, 'centered editor shortcuts below a blank row');
  const resizeEditor = async (rows, columns) => {
    await terminal.resize(rows, columns);
    /* the previous frame can reflow before the app handles the resize.
    wait for the editor and shortcuts at their new positions. */
    await terminal.waitFor(() => {
      const lines = terminal.screen.text().split('\n');
      const title = lines[1].includes('edit rules') || (!terminal.isConpty && lines[0].includes('edit rules'));
      return title && lines[rows - 3].includes('M-s  save');
    }, `editor title and save shortcut at ${columns}x${rows}`);
  };
  await terminal.expect(`edit rules (matches ${tracks} tracks)`, { absent: 'playlist name' });
  await send(HOME + DOWN + '\r', 'files');
  await send(DOWN + '\r', `edit rules (matches ${tracks} tracks)`, 'all sources');
  await send(DOWN.repeat(2) + '\r', 'maximum tracks');
  await send('0\r', 'enter a limit from 1');
  await terminal.expect('enter a limit from 1', { absent: 'M-s  save', timeoutMs: 1000 });
  await send('\x1bs\r', 'maximum tracks');
  await send(END + '3\r', 'edit rules (matches 3 tracks)', 'counting matches...');
  await activateShortcut(terminal, '+  add', '+', 'add group');
  await terminal.expect('add group');
  await send('\r', 'choose field');
  await send('\r', 'contains', 'choose field');
  await send(DOWN + '\r', 'title contains');
  await send('Track 01\r', 'title contains Track 01');
  await terminal.expect('edit rules (matches 3 tracks)');
  await send('+', 'add group');
  await send(DOWN + '\r', 'choose field');
  await send('tit', 'filter fields');
  await send('\r', 'choose field');
  await send('\r', 'contains', 'choose field');
  await send(DOWN + '\r', 'title contains', 'starts with');
  await send('01\r', 'title contains 01');
  await send('\x1bOD\r', 'match rules');
  await send(DOWN + '\r', '[-] match any');
  await send(END + '-', 'add a rule to the empty group');
  await send('-', 'remove this group');
  await send('\r', 'edit rules (matches 3 tracks)', 'match any');
  await terminal.resize(24, 80);
  await terminal.waitFor(() => terminal.screen.text().split('\n').some(row =>
    /^.{0,9}edit rules \(matches 3 tracks\)/.test(row)), 'editor at 80 columns');
  await expectShortcutBar();
  await capture('smart-playlist-editor', 'title contains Track 01');
  await resizeEditor(12, 54);
  await terminal.expect('edit rules (matches 3 tracks)', { absent: 'ENTER  edit' });
  if (!terminal.isConpty) {
    await terminal.resize(12, 40);
    await terminal.expect('terminal too small');
  }
  await resizeEditor(18, 140);
  await terminal.expect('ENTER  edit');
  await activateShortcut(terminal, 'M-s  save', '\x1bs', FIRST_TRACK);
  await terminal.expect(FIRST_TRACK, { absent: 'edit rules (matches' });
  await terminal.expect('Road 7!+');
  for (const [columns, last] of [[64, 'M-e  edit rules'], [140, 'M-c  save copy']]) {
    await terminal.resize(18, columns);
    await terminal.waitFor(() => {
      const row = terminal.screen.cells[0].join('');
      const start = row.indexOf('┐') + 1;
      const bar = row.slice(start);
      return start > 0 && bar.includes('F2  actions') && bar.trimEnd().endsWith(last) &&
        Math.abs(bar.trimStart().length - bar.trimEnd().length) <= 1;
    }, 'centered playlist shortcuts at ' + columns + ' columns');
  }
  await activateShortcut(terminal, 'M-e  edit rules', '\x1be', 'edit rules (matches 3 tracks)');
  await terminal.waitFor(() => terminal.screen.text().split('\n').some(row =>
    row.includes('edit rules') && row.lastIndexOf('┐', 120) - row.indexOf('┌', 1) >= 90),
  'wide editor on a 140-column terminal');
  await terminal.expect('title contains Track 01');
  await terminal.expect('edit rules (matches 3 tracks)');
  await activateShortcut(terminal, 'ESC  close', '\x1b', 'playlist order');
  await terminal.expect('playlist order', { absent: 'edit rules (matches' });
  await activateShortcut(terminal, 'M-c  save copy', '\x1bc', 'save as regular playlist');
  terminal.send('Frozen\r');
  await terminal.waitFor(() => /^[│|] *Frozen *[│|]/m.test(terminal.screen.text()), 'fixed copy in playlist names');
  await terminal.expect('* Road 7!+');
  await send(HOME + '\x1bOQ', 'save as regular playlist');
  await send('\x1b', FIRST_TRACK, 'save as regular playlist');
  await send('\x1be', 'title contains Track 01');
  await send(END + '!', 'not title contains Track 01');
  await terminal.expect('edit rules (matches 3 tracks)');
  await send('\x1bs', 'Album 01 - Track 02', 'edit rules (matches');
  await terminal.expect('playlist order', { absent: FIRST_TRACK });
  await send(END, FIRST_TRACK);
  await send(HOME, 'Album 01 - Track 02', FIRST_TRACK);
  await send('\x06', 'search');
  await send('7!+%', 'no names match', 'Road 7!+');
  await send('\r\x1bOQ', 'clear filter');
  await send(END + '\x1bOA\r', 'Road 7!+', 'clear filter');
  await send('\x06', 'Album 01 - Track 02', 'search');
  await send('\x1bs', 'edit rules to change the tracks');
  await send('\x1b', 'playlist order', 'edit rules to change the tracks');

  /* cancel a partial addition, then save a result with no matching tracks. */
  await send('\x1be', 'not title contains Track 01');
  await send(END + '+', 'add group');
  await send('\r', 'choose field');
  await send('\x1b', 'not title contains Track 01', 'choose field');
  await send('!', 'title contains Track 01', 'not title');
  await send('\r', 'change value');
  await send('\r', 'title contains', 'change value');
  await send(END + ' absent\r', 'title contains Track 01 absent');
  await terminal.expect('edit rules (matches 0 tracks)');
  await send('\x1bs', 'no matching tracks', 'edit rules (matches');
  /* the earlier copy still has its tracks. reopen the empty result after the save refresh. */
  await send(END, FIRST_TRACK, 'no matching tracks');
  await send(HOME, 'no matching tracks', FIRST_TRACK);
  await send('\x1bc', 'save as regular playlist');
  terminal.send('Empty\r');
  await terminal.waitFor(() => /^[│|] *Empty *[│|]/m.test(terminal.screen.text()), 'empty fixed copy in playlist names');
  await terminal.expect('* Road 7!+');
  await terminal.expect('no matching tracks');
  /* scroll past the root, then resize and check that the same leaf is still active. */
  await send(END, FIRST_TRACK, 'no matching tracks');
  await send(HOME, 'no matching tracks', FIRST_TRACK);
  await send('\x1bOQ', 'save as regular playlist');
  await capture('smart-playlist-actions', 'refresh');
  await send('\x1b', 'no matching tracks', 'save as regular playlist');
  await send('\x1be', 'edit rules (matches 0 tracks)');
  for (let i = 1; i <= 12; ++i) {
    await send(END + '+', 'add group');
    await send('\r', 'choose field');
    await send('\r', 'starts with', 'choose field');
    await send(DOWN + '\r', 'title contains', 'starts with');
    await send('rule-' + i + '\r', 'title contains rule-' + i);
  }
  await terminal.expect('edit rules (matches 0 tracks)');
  await resizeEditor(12, 54);
  await terminal.expect('title contains rule-12', { absent: 'ENTER  edit' });
  await terminal.expect('match all');
  await expectShortcutBar();
  await capture('smart-playlist-small', 'edit rules (matches 0 tracks)');
  await send('\r', 'change value');
  await terminal.expect('title contains rule-12');
  await send('\x1b', 'edit rules (matches 0 tracks)', 'change value');
  await resizeEditor(18, 140);
  await terminal.expect('ENTER  edit');
  await send('\x1b', 'discard unsaved changes');
  await send('\r', 'no matching tracks', 'discard unsaved changes');
  /* the new smart playlist sorts ahead of the older smart playlist and both copies. */
  await send('\x1bg', 'playlist name');
  await send('Jazz\r', 'all tracks');
  await terminal.expect(`edit rules (matches ${tracks} tracks)`);
  await send(HOME + DOWN.repeat(3) + '\r', 'maximum tracks');
  await send('1\r', 'edit rules (matches 1 track)');
  await send('\x1bs', FIRST_TRACK, 'edit rules (matches');
  await terminal.waitFor(() => {
    const names = terminal.screen.text().split('\n').slice(1, 5).map(row => row.split(/[│|]/)[1]?.trim());
    return names.join('|') === '* Jazz|* Road 7!+|Empty|Frozen';
  }, 'smart playlists above regular playlists, each group in name order');
  await terminal.expect('F2  actions', { absent: '* smart playlists' });
  await capture('playlists', '* Jazz');
  /* moving through both the filter and the names while dirty must allow cancellation. */
  await send(END, 'Album 02 - Track 01');
  await send('\x06', 'search');
  await send('\r\x1bOQ', 'edit tracks');
  await send('\r', 'move', 'edit tracks');
  terminal.send(END + '\x1b[1;5A');
  await expectModifiedPlaylist(terminal);
  await send('\x1b[Zx', 'unsaved playlist changes');
  terminal.send('\r');
  await expectModifiedPlaylist(terminal, 'unsaved playlist changes');
  await send('\x1b[Z' + HOME, 'unsaved playlist changes');
  terminal.send('\r');
  await expectModifiedPlaylist(terminal, 'unsaved playlist changes');
  if (!terminal.isConpty) {
    /* right-clicking Empty must not open Frozen's actions above the leave prompt. */
    const emptyRow = () => terminal.screen.text().split('\n').findIndex(line => /^[│|] *Empty *[│|]/.test(line));
    await terminal.waitFor(() => emptyRow() >= 0, 'Empty playlist restored after cancel');
    const click = '\x1b[<2;3;' + (emptyRow() + 1);
    await send(click + 'M' + click + 'm', 'unsaved playlist changes');
    terminal.send('\x1b');
    await expectModifiedPlaylist(terminal, 'unsaved playlist changes');
  }
  await send(HOME, 'unsaved playlist changes');
  await send(HOME + DOWN + '\r', 'playlist order', 'Album 02 - Track 01');
  await send('\x06', '* Jazz', 'search');

  /* the owner and ID must survive truncation in both views. */
  await send('\x1bg', 'playlist name');
  await send('Jazz\r', 'all tracks');
  await terminal.expect('M-s  save');
  await send(HOME + DOWN + '\r', 'files');
  await send(DOWN + '\r', 'M-s  save', 'all sources');
  await send(HOME + DOWN.repeat(3) + '\r', 'maximum tracks');
  await send('2\r\x1bs', 'files · Jazz', 'edit rules (matches');
  await terminal.expect('all sources · Jazz');
  await send('n', QUEUE_TITLE, FIRST_TRACK);
  /* both pickers show Frozen. identify each picker by its title and wait
  for its last row to disappear before sending input to the queue. */
  await send('\x1bl', 'load playlist');
  await terminal.expect('files · Jazz');
  await terminal.expect('all sources · Jazz');
  await terminal.expect('Frozen');
  await send('\x1b', QUEUE_TITLE, 'Frozen');
  await send('\x1bs', 'save playlist');
  await terminal.expect('Frozen', { absent: 'Road 7!+' });
  await send('\x1b', QUEUE_TITLE, 'Frozen');

  await send('b5', 'F2  actions');
  /* fill more than a page so Home would scroll the edited row out of view. */
  for (let i = 0; i < 14; ++i) {
    await send('\x1bn', 'playlist name');
    const name = 'Extra ' + i;
    terminal.send(name + '\r');
    /* ConPTY can erase the dialog title before echoing the name at the old
    cursor position. wait for the saved playlist to become the selection. */
    await terminal.waitFor(() => {
      const { cells, styles } = terminal.screen;
      const y = cells.findIndex(row => row.join('').split(/[│|]/)[1]?.trim() === name);
      if (y < 0) {
        return false;
      }
      const border = styles[y][0];
      const label = styles[y][cells[y].join('').indexOf(name)];
      return border && label && label[1] !== border[1];
    }, 'selected playlist ' + name);
  }
  await send(END, 'Album 02 - Track 01');
  await terminal.expect('Frozen', { absent: 'Road 7!+' });
  await send('\x1bOQ', 'edit tracks');
  await send('\r', 'move', 'edit tracks');
  terminal.send(END + '\x1b[1;5A');
  await expectModifiedPlaylist(terminal);
  for (const key of ['\x1b[Z' + HOME, '\x1b[5~']) {
    await send(key, 'unsaved playlist changes');
    await send('\r', 'Frozen', 'unsaved playlist changes');
    await expectModifiedPlaylist(terminal, 'Road 7!+');
  }
  await send(HOME, 'unsaved playlist changes');
  await send(HOME + DOWN + '\r', 'Road 7!+', 'M-s  save');

  /* the runner quits with the editor still focused and a nonempty validation message. */
  await send('\x1bg', 'playlist name');
  await send('Quit\r', 'all tracks');
  await send(HOME + DOWN.repeat(3) + '\r', 'maximum tracks');
  await send('0\r', 'enter a limit from 1');
}

module.exports = { checkSmartPlaylists };

if (require.main === module) require('../support/run-scenario').run('smart-playlists');
