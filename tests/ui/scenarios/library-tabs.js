const assert = require('node:assert/strict');
const { on, once } = require('node:events');
const fs = require('node:fs');
const { createServer } = require('node:net');
const { join } = require('node:path');
const {
  FILTER,
  FILTERED_FIRST,
  expectSearchFocus,
  DOWN,
  UP,
  LEFT,
  RIGHT,
  HOME,
  END,
  FIRST_ALBUM,
  FIRST_TRACK,
  SECOND_TRACK,
  focusFirstSearchTrack,
  expectSelectedSearchTrack,
  shortcutRowFocused,
  expectLibraryTab,
  libraryTabSelected,
  previewLibraryTab,
  selectLibraryTab,
} = require('../support/library');

const f2 = '\x1bOQ';
const altLeft = '\x1b[1;3D';
const altRight = '\x1b[1;3C';

function commands(terminal) {
  return terminal.screen.cells.at(-1).join('');
}

function expectTabFocus(terminal, name, shortcut = '^D  quit') {
  return terminal.waitFor(
    () =>
      libraryTabSelected(terminal, name, true) &&
      !shortcutRowFocused(terminal, -1) &&
      commands(terminal).includes(shortcut),
    'focused library tab and unfocused command bar',
  );
}

function expectCommandFocus(terminal) {
  return terminal.waitFor(
    () =>
      libraryTabSelected(terminal, 'local library') &&
      shortcutRowFocused(terminal, -1) &&
      commands(terminal).includes('^D  quit'),
    'focused command bar',
  );
}

function assertTabHighlight(terminal, name, focused = false) {
  const { cells, styles } = terminal.screen;
  const row = cells[0].join('');
  const x = row.indexOf(name);
  assert(x >= 2);
  assert(!row.includes('> '), 'focus only changes the tab label style');

  if (!terminal.isConpty) {
    const color = focused ? 'rgb(215,95,95)' : 'rgb(215,215,95)';
    assert.equal(styles[0][x][0], color);
  }
}

function assertCentered(terminal) {
  const cells = terminal.screen.cells[0];
  const left = cells.findIndex(cell => cell !== ' ');
  /* the final glyph in the last tab occupies two cells. */
  const right = cells.length - cells.lastIndexOf('楽') - 2;
  assert(Math.abs(left - right) <= 1, 'center the tabs across the window');
}

function assertTabBackground(terminal) {
  const { styles } = terminal.screen;
  const background = styles.at(-1)[0][1];
  assert(
    styles[0].every(style => style?.[1] === background),
    'tab labels, indicators and padding share the shortcuts bar background',
  );
}

async function checkTabFocus(terminal) {
  await focusFirstSearchTrack(terminal);
  terminal.send('\x1b');
  await expectCommandFocus(terminal);
  if (!terminal.isConpty) {
    const highlighted = label => {
      const index = commands(terminal).indexOf(label);
      return index >= 0 && terminal.screen.styles.at(-1)[index][1] === 'rgb(175,215,0)';
    };
    for (const label of ['n  play queue', 's  settings']) {
      terminal.send(RIGHT);
      await terminal.waitFor(() => highlighted(label), 'highlight ' + label);
    }
    terminal.send(UP);
    await expectTabFocus(terminal, 'local library');
    terminal.send(DOWN);
    await expectCommandFocus(terminal);
    await terminal.waitFor(() => highlighted('t  tracks'), 'restore the active tracks shortcut');
  }
  terminal.send(UP);
  await expectTabFocus(terminal, 'local library');
  assertTabHighlight(terminal, 'local library', true);
  terminal.send(DOWN);
  await expectCommandFocus(terminal);
  assertTabHighlight(terminal, 'local library');
  terminal.send(UP);
  await expectTabFocus(terminal, 'local library');
  terminal.send('\x1b');
  await expectLibraryTab(terminal, 'local library');
  terminal.send(DOWN);
  await expectSelectedSearchTrack(terminal, SECOND_TRACK);

  await previewLibraryTab(terminal, 'Studio One');
  await expectTabFocus(terminal, 'Studio One');
  assertTabHighlight(terminal, 'Studio One', true);
  assertCentered(terminal);
  assertTabBackground(terminal);
  await terminal.resize(
    16,
    70,
    () =>
      libraryTabSelected(terminal, 'Studio One', true) &&
      terminal.screen.cells[0].join('').includes('Studio One  > '),
    'preview survives a narrower window',
  );
  await terminal.resize(
    18,
    140,
    () =>
      libraryTabSelected(terminal, 'Studio One', true) && terminal.screen.cells[0].includes('楽'),
    'preview survives restoring the window',
  );
  await expectTabFocus(terminal, 'Studio One');
  terminal.send('\x1b');
  await expectLibraryTab(terminal, 'local library');
  terminal.send(UP);
  await expectSelectedSearchTrack(terminal, FIRST_TRACK);
}

async function checkUnsavedPlaylist(terminal) {
  await terminal.press('\x1b\r', 'track actions');
  await terminal.press(HOME + DOWN.repeat(3) + '\r', 'select a playlist');
  await terminal.press(HOME + '\r', 'playlist name');
  await terminal.press('Draft playlist\r', 'tracks (sorted by', { absent: 'playlist name' });
  await terminal.press('b5', 'tracks (playlist order)');
  await terminal.expect(FIRST_TRACK);
  await terminal.press(f2, 'edit tracks');
  await terminal.press('\r', '  remove', { absent: 'edit tracks' });
  await terminal.press(process.platform === 'darwin' ? '\x7f' : '\x1b[3~', 'M-s  save', {
    absent: FIRST_TRACK,
  });
  await previewLibraryTab(terminal, 'Studio One');
  await terminal.press('\r', 'unsaved playlist changes');
  await terminal.press('\r', 'M-s  save', { absent: 'unsaved playlist changes' });
  assert(libraryTabSelected(terminal, 'local library'));

  /* inspecting and saving an inactive connection leaves the playlist intact.
  only selecting a different library should ask about the pending edits. */
  terminal.send('s');
  await terminal.click('> configure remote libraries');
  await terminal.expect('e  edit', { absent: 'unsaved playlist changes' });
  await terminal.press('e', 'M-s  save', { absent: 'e  edit' });
  await terminal.press('\x1bs', 'ESC  close', { absent: 'M-s  save' });
  await terminal.press('\r', 'unsaved playlist changes');
  /* both dialogs show ENTER select. their Escape actions distinguish them during a redraw. */
  await terminal.expect('ESC  cancel');
  await terminal.press('\r', 'ESC  close', { absent: 'ESC  cancel' });
  await terminal.press('\x1b', 'a  library', { absent: 'ESC  close' });
  await terminal.press('a', 'M-s  save', { absent: FIRST_TRACK });
  assert(libraryTabSelected(terminal, 'local library'));

  await terminal.press('1', 'unsaved playlist changes');
  await terminal.press(HOME + DOWN + '\r', 'artists', { absent: 'unsaved playlist changes' });
}

async function checkLocalTabs(terminal, restart, dataDir, unfocusedSelection) {
  const root = join(dataDir, '..', 'JazzFiles');
  fs.mkdirSync(root);
  fs.copyFileSync(
    join(dataDir, '..', 'media', 'Artist 001', 'Artist 001 - Album 01', '01.wav'),
    join(root, '01.wav'),
  );

  await terminal.click('> configure local libraries');
  await terminal.expect(['local library (default)', '[x] show tab'], {
    absent: ['e  rename', 'r  remove', 'SPACE  hide tab'],
  });
  /* The default library has no rename action. The next key must still open Add. */
  await terminal.press('ea', ['new library', 'name:']);
  await terminal.press('Jazz', 'name: Jazz');
  await terminal.press(
    '\x1bs',
    ['> Jazz', 'music paths', '│JazzFiles', 'e  rename', '[x] show tab'],
    {
      absent: 'name:',
    },
  );
  await terminal.waitFor(() => {
    const { cells, styles } = terminal.screen;
    const y = cells.findIndex(row => row.join('').includes('─ browse '));
    const x = cells[y]?.join('').indexOf('─ browse ');
    const paths = cells[y]?.join('').indexOf('─ music paths ');
    return x > 0 && paths > x && styles[y][x]?.[0] !== styles[y][paths]?.[0];
  }, 'directory browser focused');

  terminal.send(DOWN);
  await terminal.waitFor(() => {
    const { cells, styles } = terminal.screen;
    const y = cells.findIndex(row => row.join('').includes('│JazzFiles'));
    const x = cells[y]?.join('').indexOf('JazzFiles');
    return x > 0 && styles[y][x]?.[1] !== styles[y][x - 1]?.[1];
  }, 'selected directory in the new local library');

  await terminal.click('SPACE  add');
  await terminal.waitFor(
    () =>
      terminal.screen
        .text()
        .split('\n')
        .some(line => /││[^│\s][^│]+││/.test(line) && !line.includes('─')),
    'new music path staged',
  );

  const { cells, styles } = terminal.screen;
  const y = cells.findIndex(row => row.join('').includes('│JazzFiles'));
  const x = cells[y].join('').indexOf('JazzFiles');
  const focused = styles[y][x];
  terminal.send('\t');
  await terminal.waitFor(
    () => terminal.screen.styles[y][x]?.[1] !== focused[1],
    'directory selection loses focus when moving to music paths',
  );
  assert.deepEqual(terminal.screen.styles[y][x].slice(0, 2), unfocusedSelection);

  const cleanup = 'remove missing files from library';
  const startup = 'sync metadata on startup';
  await terminal.expect('[x] ' + cleanup);
  await terminal.click(cleanup);
  await terminal.expect('[ ] ' + cleanup);
  await terminal.expect('[x] ' + startup);

  /* a failed database open must leave the draft editable and keep the saved tabs intact. */
  const storage = join(dataDir, 'libraries');
  const settings = join(dataDir, 'libraries.json');
  const before = fs.readFileSync(settings);
  fs.writeFileSync(storage, 'blocked', { flag: 'wx' });
  const failure = 'Could not save the changes to this library.';
  await terminal.press('\x1bs', failure);
  assert.deepEqual(fs.readFileSync(settings), before);
  fs.renameSync(storage, storage + '.blocked');
  await terminal.press('\r', ['> Jazz', 'M-s  save'], { absent: failure });
  await terminal.press('\x1bs', '> configure local libraries', { absent: 'M-s  save' });
  await expectLibraryTab(terminal, 'local library');

  /* the label stays clickable while the first scan changes the indicator. */
  await terminal.click('Jazz');
  await expectLibraryTab(terminal, 'Jazz');
  await terminal.press('a', FIRST_TRACK, { absent: [SECOND_TRACK, FILTERED_FIRST] });

  /* a scan on the secondary tab must leave the default library's saved search alone. */
  fs.copyFileSync(
    join(dataDir, '..', 'media', 'Artist 001', 'Artist 001 - Album 01', '02.wav'),
    join(root, '02.wav'),
  );
  await terminal.press('\x12', 'scan for changes');
  await terminal.press('\r', SECOND_TRACK, { absent: 'scan for changes' });
  /* a startup scan should find the third track without dropping the missing first one. */
  const absent = join(dataDir, '..', 'absent.wav');
  terminal = await restart(() => {
    fs.renameSync(join(root, '01.wav'), absent);
    fs.copyFileSync(
      join(dataDir, '..', 'media', 'Artist 001', 'Artist 001 - Album 01', '03.wav'),
      join(root, '03.wav'),
    );
  });
  await expectLibraryTab(terminal, 'Jazz');
  await terminal.expect([FIRST_TRACK, SECOND_TRACK, FIRST_ALBUM + ' - Track 03']);
  terminal = await restart(() => {
    fs.renameSync(absent, join(root, '01.wav'));
    fs.renameSync(storage, storage + '.offline');
  });
  await expectLibraryTab(terminal, 'Jazz');
  const offline = 'Could not open Jazz.';
  await terminal.expect([offline, 'F5  retry'], { absent: FILTERED_FIRST });
  assert(!fs.existsSync(storage), 'opening an offline tab must not create a replacement');
  fs.renameSync(storage + '.offline', storage);
  /* Ctrl+R on an offline tab must leave F5 available to retry the open. */
  terminal.send('\x12');
  await terminal.press('\x1b[15~', [FIRST_TRACK, SECOND_TRACK], {
    absent: [offline, FILTERED_FIRST, 'scan for changes'],
  });

  await terminal.click('s  settings');
  await terminal.click('> configure local libraries');
  await terminal.expect(['> Jazz', 'music paths', '[x] ' + startup, '[ ] ' + cleanup]);
  await terminal.click('> Jazz');
  await terminal.expect('local library (default)');
  await terminal.press(UP + '\r', '> local library (default)', { absent: 'r  remove' });
  await terminal.expect(['[ ] ' + startup, '[x] ' + cleanup]);
  await terminal.expect('[x] show tab', { absent: 'e  rename' });
  await terminal.click('show tab');
  await terminal.expect('[ ] show tab');
  await terminal.press('\x1bs', '> configure local libraries', { absent: 'M-s  save' });
  await expectLibraryTab(terminal, 'Jazz');
  assert.equal(terminal.screen.cells[0].filter(cell => cell === '●').length, 2);
  await terminal.press('\r', ['> Jazz', 'music paths']);
  await terminal.press('a', ['new library', 'name:']);
  await terminal.press('jazz\x1bs', 'Enter a unique library name.');
  await terminal.press('\r', 'name:', { absent: 'Enter a unique library name.' });
  await terminal.press('\x1b', '> Jazz', { absent: 'name:' });
  await terminal.press('e', ['rename local library', 'name: Jazz']);
  await terminal.press(END + ' Archive\x1bs', '> Jazz Archive', { absent: 'name:' });
  await terminal.press('r', 'Remove this library');
  await terminal.press('\r', '> local library (default)', { absent: 'Remove this library' });
  await terminal.expect('[ ] show tab', { absent: 'e  rename' });
  await terminal.press('\t\t\t ', '[x] show tab');
  await terminal.press('\x1bs', '> configure local libraries', { absent: 'M-s  save' });
  await terminal.press('a', FILTERED_FIRST, { absent: FIRST_TRACK });
  assert(fs.existsSync(join(root, '01.wav')));

  /* move the forgotten library only after the context has released its writer. */
  const archive = join(dataDir, '..', 'Archive');
  terminal = await restart(() => {
    fs.renameSync(join(storage, fs.readdirSync(storage)[0]), archive);
  });
  await terminal.expect(FILTERED_FIRST);
  await terminal.click('s  settings');
  await terminal.click('> configure local libraries');
  await terminal.expect('│Archive');
  terminal.send(DOWN);
  await terminal.waitFor(() => {
    const { cells, styles } = terminal.screen;
    const y = cells.findIndex(row => row.join('').includes('│Archive'));
    const x = cells[y]?.join('').indexOf('Archive');
    return x > 0 && styles[y][x]?.[1] !== styles[y][x - 1]?.[1];
  }, 'highlight the existing library directory');
  await terminal.press('o', ['Open this library in place?', 'Older versions', 'Archive']);
  await terminal.press('\r', 'name:');
  await terminal.press('Archive\x1bs', 'Save to open this library');
  await terminal.press('\x1bs', '> configure local libraries', { absent: 'M-s  save' });
  await terminal.click('● Archive');
  await expectLibraryTab(terminal, 'Archive');
  await terminal.press('a', [FIRST_TRACK, SECOND_TRACK], { absent: FILTERED_FIRST });
  assert(fs.existsSync(join(archive, 'musik.db')));
  assert.deepEqual(fs.readdirSync(storage), []);

  /* a competing writer requires a restart before any more edits. */
  await terminal.click('s  settings');
  await terminal.click('> configure local libraries');
  await terminal.expect(['> Archive', 'music paths']);
  fs.unlinkSync(settings);
  await terminal.press('\x1bs', 'Restart musikcube before editing');
  assert(!fs.existsSync(settings));
  await terminal.press('\r', '> Archive', { absent: 'Restart musikcube' });
  await terminal.press('\x1b', '> configure remote libraries', { absent: 'music paths' });
}

async function checkLibraryTabs(terminal, restart, dataDir) {
  await terminal.expect('─ artists ', { absent: 'legacy filter' });
  await terminal.expect(FIRST_TRACK, { absent: 'legacy filter' });

  /* hold the handshake. closing a pending login can reset the socket on Windows. */
  const sockets = [];
  const server = createServer(socket => {
    socket.on('error', error => {
      if (error.code !== 'ECONNRESET') {
        throw error;
      }
    });
    sockets.push(socket);
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const connections = on(server, 'connection');
  const port = String(server.address().port);

  const row = () => terminal.screen.cells[0].join('');
  const longName = '音楽'.repeat(13);
  async function openManager() {
    terminal.send('s');
    await terminal.click('> configure remote libraries');
    await terminal.expect('a  add');
  }
  async function add(name) {
    await terminal.press('a', 'M-s  save');
    await terminal.press(
      name + '\t127.0.0.1\t' + HOME + '\x1b[3~'.repeat(4) + port,
      'metadata port: ' + port,
    );
    await terminal.press('\x1bs', 'e  edit', { absent: 'M-s  save' });
    await terminal.expect('hostname: 127.0.0.1');
    await terminal.expect('d  disconnect');
    await connections.next();
  }

  try {
    await openManager();
    await terminal.expect('no remote libraries');
    await add('Studio');
    await add(longName);
    await terminal.waitFor(() => {
      const rows = terminal.screen.text().split('\n');
      const first = rows.findIndex(line => /│\s*\[x\] Studio\s*│/.test(line));
      return (
        first >= 0 &&
        rows[first].includes('name: 音楽') &&
        rows[first + 1].includes('[x] 音楽') &&
        rows[first + 1].includes('hostname: 127.0.0.1')
      );
    }, 'one connection name per row beside the selected library details');
    await terminal.press(UP, 'name: Studio', { absent: 'name: 音楽' });
    if (!terminal.isConpty) {
      await terminal.click('hostname:');
      await terminal.expect('M-s  save');
      await terminal.press(END + 'x', 'hostname: 127.0.0.1x');
      await terminal.expect('unsaved changes');
      await terminal.click('音楽');
      await terminal.expect('ESC  keep editing');
      await terminal.press('\x1b', 'hostname: 127.0.0.1x', { absent: 'keep editing' });
      await terminal.press('\x7f', 'hostname: 127.0.0.1', { absent: 'unsaved changes' });
      await terminal.press('\x1b', 'e  edit', { absent: 'M-s  save' });
    }
    assert.equal(sockets.length, 2, 'saving each remote library starts one login');

    await terminal.press('a', 'M-s  save', { absent: 'name: Studio' });
    await terminal.press('Discarded', 'name: Discarded');
    await terminal.press('\x1bs', 'Enter a unique name');
    await terminal.press('\r', 'name: Discarded', { absent: 'Enter a unique name' });
    await terminal.resize(
      17,
      80,
      () =>
        terminal.screen.text().includes('terminal too small') &&
        !terminal.screen.text().includes('M-s  save'),
      'terminal too small',
    );
    await terminal.resize(
      18,
      80,
      () => {
        const rows = terminal.screen.text().split('\n');
        return (
          rows[16].includes('M-s  save') &&
          !rows[16].includes('TAB') &&
          /│ +│/.test(rows[15]) &&
          rows[14].includes('bitrate:') &&
          rows.some(line => line.includes('name: Discarded'))
        );
      },
      'the draft and all fields fit at 80×18 with a blank row before the shortcuts',
    );
    await terminal.press('\x1b', 'discard');
    await terminal.press('d', 'e  edit', { absent: 'Discarded' });

    await terminal.expect('name: Studio', { absent: 'Discarded' });
    await terminal.press('e', 'M-s  save');
    const serverRow = terminal.screen.cells.findIndex(row => row.join('').includes('[x] Studio'));
    const serverName = terminal.screen.cells[serverRow].join('').indexOf('Studio');
    const unfocusedSelection = terminal.screen.styles[serverRow][serverName].slice(0, 2);
    await terminal.press(END + ' One\x1bs', 'name: Studio One', { absent: 'M-s  save' });
    await terminal.press('\x1b', 'musikcube version', { absent: 'a  add' });
    await terminal.resize(
      18,
      140,
      () => row().includes(longName),
      'wide tab row after configuring libraries',
      () => terminal.screen.text().includes('^D  quit'),
      '^D  quit',
    );
    assert(!commands(terminal).includes('^T'));
    const movedOrder = ['● Studio One', '● local library', '● ' + longName].join('   ');
    const originalOrder = ['● local library', '● Studio One', '● ' + longName].join('   ');
    await previewLibraryTab(terminal, 'Studio One');
    terminal.send(altLeft);
    await terminal.waitFor(
      () => row().trim() === movedOrder && libraryTabSelected(terminal, 'Studio One', true),
      'Alt+Left moves the highlighted server before Local and keeps it focused',
    );
    terminal.send(altLeft + '\x1b');
    await expectLibraryTab(terminal, 'local library');
    assert.equal(row().trim(), movedOrder, 'moving the first tab left stops at the edge');
    assert.equal(sockets.length, 2, 'renaming and reordering preserve live connections');
    terminal = await restart(() => {
      const libraries = JSON.parse(fs.readFileSync(join(dataDir, 'libraries.json'), 'utf8'));
      if (process.platform === 'win32') {
        assert(libraries.dpapi);
      } else {
        assert.deepEqual(
          libraries.servers.map(library => library.name),
          ['Studio One', longName],
        );
        assert.equal(libraries.selected, 0);
        assert.deepEqual(libraries.tabs, [libraries.servers[0].id, 0, libraries.servers[1].id]);
      }
      assert(!fs.existsSync(join(dataDir, 'apps')));
      assert(!fs.readdirSync(dataDir).some(name => name.startsWith('tui-session-')));
    });
    await connections.next();
    await connections.next();
    await terminal.waitFor(
      () =>
        libraryTabSelected(terminal, 'local library') &&
        commands(terminal).includes('^D  quit') &&
        row().includes('Studio One') &&
        row().includes(longName),
      'restored libraries and command bar',
    );
    assert(!commands(terminal).includes('^T'));
    assert.equal(row().trim(), movedOrder, 'restart preserves order and the active library');
    await previewLibraryTab(terminal, 'Studio One', LEFT);
    terminal.send(altRight);
    await terminal.waitFor(
      () => row().trim() === originalOrder && libraryTabSelected(terminal, 'Studio One', true),
      'Alt+Right returns the focused tab to its previous position',
    );
    terminal.send('\x1b');
    await expectLibraryTab(terminal, 'local library');
    assertCentered(terminal);
    assertTabHighlight(terminal, 'local library');
    assertTabBackground(terminal);
    if (!terminal.isConpty) {
      assert.equal(
        terminal.screen.styles[0][row().indexOf('● local library')][0],
        'rgb(175,215,0)',
      );
      assert.equal(terminal.screen.styles[0][row().indexOf('● Studio One')][0], 'rgb(215,95,95)');

      terminal.send('\x14');
      await expectTabFocus(terminal, 'local library');
      assertCentered(terminal);
      terminal.send(RIGHT);
      await expectTabFocus(terminal, 'Studio One');
      await terminal.click('t  tracks');
      await expectLibraryTab(terminal, 'local library');
      await expectSearchFocus(terminal);
      const idle = row();
      const indicator = idle.indexOf('● local library');
      assert(indicator >= 0);

      await terminal.press('\x12', 'scan for changes');
      terminal.send('\r');
      await terminal.waitFor(() => {
        const scanning = row();
        if (scanning === idle) {
          return false;
        }

        /* check the matching repaint even if the same read also completes the scan. */
        assert.equal(
          scanning.slice(0, indicator) + '●' + scanning.slice(indicator + 1),
          idle,
          'only the scanning library indicator can change',
        );
        assert.match(scanning[indicator], /^[⠋⠙⠹⠸⠼⠴⠦⠧⠇⠏]$/);
        assert(libraryTabSelected(terminal, 'local library'));

        return true;
      }, 'Braille spinner on the selected local library');
      await terminal.waitFor(() => row() === idle, 'original library dots and tab positions');
    } else {
      terminal.send('t');
    }
    assert.equal(sockets.length, 4, 'restart connects both servers while local is selected');
    await checkTabFocus(terminal);
    await checkUnsavedPlaylist(terminal);

    await terminal.resize(
      12,
      60,
      () =>
        libraryTabSelected(terminal, 'local library') &&
        row().trim() === '● local library   ● Studio One  >',
      'right arrow beside the last visible tab',
    );
    assert(!row().includes('^T'));
    await terminal.waitFor(
      () => commands(terminal).includes('n  play queue'),
      'library commands at 60 columns',
    );
    await previewLibraryTab(terminal, longName, LEFT);
    await expectTabFocus(terminal, longName, 'n  play queue');
    assert(row().includes(' <  ● ' + longName));
    assert.equal(sockets.length, 4, 'preview and cancelled switches preserve pending logins');
    terminal.send('\r');
    await terminal.waitFor(
      () =>
        row().includes(' <  ● ') &&
        libraryTabSelected(terminal, longName) &&
        row().trimEnd().endsWith(longName),
      'keep the full library name while connecting',
    );
    await terminal.resize(
      12,
      54,
      () => row().includes(' <  ● 音') && row().trimEnd().endsWith('..'),
      'clip only the library name when it cannot fit',
    );
    await terminal.resize(
      12,
      60,
      () => row().includes(' <  ● ') && libraryTabSelected(terminal, longName),
      'restored overflow arrow and full name',
    );
    /* click the outer padding on both buttons, including the final cell on the right. */
    await terminal.click(' <  ● ');
    await expectLibraryTab(terminal, 'Studio One');
    await terminal.waitFor(() => row().includes('Studio One  > '), 'next button after Studio One');
    const right = terminal.screen.cells[0].indexOf('>') + 1;
    const click = '\x1b[<0;' + (right + 1) + ';1';
    terminal.send(click + 'M' + click + 'm');
    await expectLibraryTab(terminal, longName);
    await terminal.click('<  ● ');
    await expectLibraryTab(terminal, 'Studio One');
    await selectLibraryTab(terminal, 'local library', LEFT);
    if (terminal.isConpty) {
      await selectLibraryTab(terminal, 'Studio One');
      await selectLibraryTab(terminal, 'local library', LEFT);
    } else {
      await terminal.click('● Studio One');
      await expectLibraryTab(terminal, 'Studio One');
      await terminal.click(' local library ');
    }
    await expectLibraryTab(terminal, 'local library');

    await terminal.resize(18, 140, () => row().includes(longName), 'wide tab row');
    await openManager();
    await terminal.expect('ENTER  select');
    await terminal.press(HOME + '\r', 'musikcube version', { absent: 'ENTER  select' });
    await expectLibraryTab(terminal, 'Studio One');
    /* selection returns focus to configure remote libraries. a second
    click at the same position can register as a double click. */
    await terminal.press('\r', 'd  disconnect');
    await terminal.press('d', 'Disconnect this library?');
    await terminal.press('\r', 'e  edit', { absent: 'd  disconnect' });
    await terminal.press('\x1b', 'musikcube version', { absent: 'e  edit' });
    await terminal.waitFor(
      () => libraryTabSelected(terminal, 'Studio One') && row().trimEnd().endsWith(longName),
      'active tab remains selected after disconnect',
    );
    if (!terminal.isConpty) {
      assert.equal(terminal.screen.styles[0][row().indexOf('● Studio One')][0], 'rgb(215,95,95)');
    }
    assert(!row().includes('^T'));
    assertCentered(terminal);

    /* closing the dialog returns focus to configure remote libraries. */
    await terminal.press('\r', 'ENTER  retry');
    await terminal.press(' ', '[ ] Studio One', { absent: 'ENTER  retry' });
    await terminal.expect('SPACE  show tab');
    await terminal.expect('[x] 音楽');
    await terminal.press(DOWN, 'name: 音楽');
    await terminal.click('[x] 音楽');
    await terminal.expect('[ ] 音楽', { absent: 'd  disconnect' });
    await terminal.press('\x1b', 'musikcube version', { absent: '● local library' });
    terminal = await restart();
    await terminal.expect('playback is stopped', { absent: ' local library ' });
    await openManager();
    await terminal.expect('[ ] Studio One', { absent: 'ENTER  select' });
    await terminal.expect('[ ] 音楽');
    assert.equal(sockets.length, 4, 'hidden libraries stay disconnected across restart');
    await terminal.press('e', 'M-s  save');
    await terminal.press('\x1bs', '[ ] Studio One', { absent: 'M-s  save' });
    await terminal.press(' ', '[x] Studio One');
    await connections.next();
    await terminal.press('\x1b', 'musikcube version', { absent: 'SPACE  hide tab' });
    await expectLibraryTab(terminal, 'local library');
    assert(row().includes('Studio One') && !row().includes('音楽'));
    await terminal.press('\r', 'SPACE  hide tab');
    assert.equal(sockets.length, 5, 'rechecking a hidden library starts one login');
    /* changing the password on an open remote library should save immediately and start one new login. */
    await terminal.press('e', 'M-s  save');
    await terminal.press('\t\t\t\tfixture-secret\x1bs', 'e  edit', { absent: 'M-s  save' });
    await connections.next();
    assert.equal(sockets.length, 6, 'saving the changed password starts one new login');
    for (const [name, next] of [
      ['Studio One', 'name: 音楽'],
      ['音楽', 'no remote libraries'],
    ]) {
      await terminal.expect('name: ' + name);
      await terminal.press('r', 'Remove this saved library?');
      terminal.send('\r');
      await terminal.waitFor(() => {
        const rows = terminal.screen.text().split('\n');
        return rows[2].includes(next) && rows[16].includes('a  add') && rows[17].includes('└');
      }, 'updated library list and commands after removal');
    }
    await terminal.expect('no remote libraries');
    await terminal.press('\x1b', 'musikcube version', { absent: 'no remote libraries' });
    terminal = await restart(() => {
      const document = JSON.parse(fs.readFileSync(join(dataDir, 'libraries.json'), 'utf8'));
      if (process.platform === 'win32') assert(document.dpapi);
      else assert.deepEqual(document.servers, []);
    });
    await terminal.expect('playback is stopped', { absent: ' local library ' });
    await terminal.waitFor(
      () => row().startsWith('┌') && commands(terminal).includes('^D  quit'),
      'full-height pane and commands after the last removal',
    );
    assert(!commands(terminal).includes('^T'));
    assert.equal(sockets.length, 6, 'removed libraries stay disconnected across restart');

    terminal.send('t');
    await expectSearchFocus(terminal);
    await terminal.press(FILTER, FILTERED_FIRST, { absent: FIRST_TRACK });
    terminal = await restart(() => {
      const layouts = JSON.parse(
        fs.readFileSync(join(dataDir, 'library-session-layouts.json'), 'utf8'),
      );
      const local = Object.keys(layouts.tui[0]);
      assert.equal(local.length, 1);
      assert.match(local[0], /^[0-9a-f-]{36}$/i);
      assert.equal(layouts.tui[0][local[0]].LastTrackFilter, FILTER);
    });
    await terminal.waitFor(
      () => terminal.screen.cells[1].join('').split('│')[1]?.trimEnd() === FILTER,
      'saved filter in the local track search input',
    );
    await terminal.expect(FILTERED_FIRST, { absent: FIRST_TRACK });

    /* another frontend may use the translated Local label as a server name. */
    terminal = await restart(() => {
      fs.writeFileSync(
        join(dataDir, 'libraries.json'),
        JSON.stringify({
          servers: [
            { id: 1, name: 'local library', host: '127.0.0.1', metadata_port: Number(port) },
          ],
          default_local: { scan_on_startup: false },
          tabs: [0, 1],
          selected: 0,
        }),
      );
    });
    await expectLibraryTab(terminal, 'local library');
    await terminal.expect(FILTERED_FIRST);
    await terminal.click('s  settings');
    await terminal.click('> configure remote libraries');
    await terminal.expect('[x] local library');
    await terminal.press(' ', '[ ] local library', { absent: 'SPACE  hide tab' });
    await terminal.press(' ', '[x] local library');
    await terminal.press('\x1b', 'musikcube version', { absent: 'SPACE  hide tab' });
    assert(
      row().includes('local library (127.0.0.1)'),
      'disambiguate the remote tab with its host',
    );
    await checkLocalTabs(terminal, restart, dataDir, unfocusedSelection);
  } finally {
    await connections.return();
    server.close();
    for (const socket of sockets) socket.destroy();
  }
}

module.exports = { checkLibraryTabs };
if (require.main === module) require('../support/run-scenario').run('library-tabs');
