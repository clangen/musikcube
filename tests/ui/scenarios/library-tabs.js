const assert = require('node:assert/strict');
const { on, once } = require('node:events');
const fs = require('node:fs');
const { createServer } = require('node:net');
const { join } = require('node:path');
const {
  FILTER, FILTERED_FIRST, expectSearchFocus,
  DOWN, UP, LEFT, RIGHT, HOME, END, FIRST_TRACK, SECOND_TRACK, focusFirstSearchTrack, expectSelectedSearchTrack,
  shortcutRowFocused, expectLibraryTab, libraryTabSelected, previewLibraryTab, selectLibraryTab,
} = require('../support/library');
const { clickLabel } = require('../support/settings');

const f2 = '\x1bOQ';
const altLeft = '\x1b[1;3D';
const altRight = '\x1b[1;3C';

function commands(terminal) {
  return terminal.screen.cells.at(-1).join('');
}

function expectTabFocus(terminal, name, shortcut = '^D  quit') {
  return terminal.waitFor(() => libraryTabSelected(terminal, name, true) &&
    !shortcutRowFocused(terminal, -1) && commands(terminal).includes(shortcut),
    'focused library tab and unfocused command bar', 1500);
}

function expectCommandFocus(terminal) {
  return terminal.waitFor(() => libraryTabSelected(terminal, 'local library') &&
    shortcutRowFocused(terminal, -1) && commands(terminal).includes('^D  quit'), 'focused command bar', 1500);
}

function assertTabHighlight(terminal, name, focused = false) {
  const { cells, styles } = terminal.screen;
  const row = cells[0].join('');
  const x = row.indexOf('● ' + name);
  assert(x >= 0);
  assert(!row.includes('> ● '), 'focus only changes the tab label style');
  if (!terminal.isConpty) {
    const color = focused ? 'rgb(215,95,95)' : 'rgb(215,215,95)';
    assert.equal(styles[0][x + 2][0], color);
  }
}

function assertCentered(terminal) {
  const cells = terminal.screen.cells[0];
  const left = cells.indexOf('●');
  /* the final glyph in the last tab occupies two cells. */
  const right = cells.length - cells.lastIndexOf('楽') - 2;
  assert(Math.abs(left - right) <= 1, 'center the tabs across the window');
}

function assertTabBackground(terminal) {
  const { styles } = terminal.screen;
  const background = styles.at(-1)[0][1];
  assert(styles[0].every(style => style?.[1] === background),
    'tab labels, indicators and padding share the shortcuts bar background');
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
      await terminal.waitFor(() => highlighted(label), 'highlight ' + label, 1500);
    }
    terminal.send(UP);
    await expectTabFocus(terminal, 'local library');
    terminal.send(DOWN);
    await expectCommandFocus(terminal);
    await terminal.waitFor(() => highlighted('t  tracks'), 'restore the active tracks shortcut', 1500);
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
  await terminal.resize(16, 70);
  await terminal.waitFor(() => libraryTabSelected(terminal, 'Studio One', true) &&
    terminal.screen.cells[0].join('').includes('Studio One  > '), 'preview survives a narrower window', 1500);
  await terminal.resize(18, 140);
  await terminal.waitFor(() => libraryTabSelected(terminal, 'Studio One', true) &&
    terminal.screen.cells[0].includes('楽'), 'preview survives restoring the window', 1500);
  await expectTabFocus(terminal, 'Studio One');
  terminal.send('\x1b');
  await expectLibraryTab(terminal, 'local library');
  terminal.send(UP);
  await expectSelectedSearchTrack(terminal, FIRST_TRACK);
}

async function checkUnsavedPlaylist(terminal) {
  terminal.send('\x1b\r');
  await terminal.expect('track actions');
  terminal.send(HOME + DOWN.repeat(3) + '\r');
  await terminal.expect('select a playlist');
  terminal.send(HOME + '\r');
  await terminal.expect('playlist name');
  terminal.send('Draft ' + Date.now() + '\r');
  await terminal.expect('tracks (sorted by', { absent: 'playlist name' });
  terminal.send('b5');
  await terminal.expect('tracks (playlist order)');
  await terminal.expect(FIRST_TRACK);
  terminal.send(f2);
  await terminal.expect('edit tracks');
  terminal.send('\r');
  await terminal.expect('  remove', { absent: 'edit tracks' });
  terminal.send(process.platform === 'darwin' ? '\x7f' : '\x1b[3~');
  await terminal.expect('M-s  save', { absent: FIRST_TRACK });
  await previewLibraryTab(terminal, 'Studio One');
  terminal.send('\r');
  await terminal.expect('unsaved playlist changes');
  terminal.send('\r');
  await terminal.expect('M-s  save', { absent: 'unsaved playlist changes' });
  assert(libraryTabSelected(terminal, 'local library'));

  /* inspecting and saving an inactive connection leaves the playlist intact.
  only selecting a different library should ask about the pending edits. */
  terminal.send('s');
  await clickLabel(terminal, '> configure remote libraries');
  await terminal.expect('e  edit', { absent: 'unsaved playlist changes', timeoutMs: 1500 });
  terminal.send('e');
  await terminal.expect('M-s  save', { absent: 'e  edit' });
  terminal.send('\x1bs');
  await terminal.expect('ESC  close', { absent: 'M-s  save', timeoutMs: 1500 });
  terminal.send('\r');
  await terminal.expect('unsaved playlist changes', { timeoutMs: 1500 });
  /* both dialogs show ENTER select. their Escape actions distinguish them during a redraw. */
  await terminal.expect('ESC  cancel', { timeoutMs: 1500 });
  terminal.send('\r');
  await terminal.expect('ESC  close', { absent: 'ESC  cancel', timeoutMs: 1500 });
  terminal.send('\x1b');
  await terminal.expect('a  library', { absent: 'ESC  close' });
  terminal.send('a');
  await terminal.expect('M-s  save', { absent: FIRST_TRACK });
  assert(libraryTabSelected(terminal, 'local library'));

  terminal.send('1');
  await terminal.expect('unsaved playlist changes');
  terminal.send(HOME + DOWN + '\r');
  await terminal.expect('artists', { absent: 'unsaved playlist changes' });
}

async function checkLibraryTabs(terminal, restart, dataDir) {
  await terminal.expect('─ artists ', { absent: 'legacy filter', timeoutMs: 1500 });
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
    await clickLabel(terminal, '> configure remote libraries');
    await terminal.expect('a  add', { timeoutMs: 1500 });
  }
  async function add(name) {
    terminal.send('a');
    await terminal.expect('M-s  save', { timeoutMs: 1500 });
    terminal.send(name + '\t127.0.0.1\t' + HOME + '\x1b[3~'.repeat(4) + port);
    await terminal.expect('metadata port: ' + port);
    terminal.send('\x1bs');
    await terminal.expect('e  edit', { absent: 'M-s  save', timeoutMs: 1500 });
    await terminal.expect('hostname: 127.0.0.1', { timeoutMs: 1500 });
    await terminal.expect('d  disconnect', { timeoutMs: 1500 });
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
      return first >= 0 && rows[first].includes('name: 音楽') &&
        rows[first + 1].includes('[x] 音楽') && rows[first + 1].includes('hostname: 127.0.0.1');
    }, 'one connection name per row beside the selected library details', 1500);
    terminal.send(UP);
    await terminal.expect('name: Studio', { absent: 'name: 音楽', timeoutMs: 1500 });
    if (!terminal.isConpty) {
      await clickLabel(terminal, 'hostname:');
      await terminal.expect('M-s  save');
      terminal.send(END + 'x');
      await terminal.expect('hostname: 127.0.0.1x', { timeoutMs: 1500 });
      await terminal.expect('unsaved changes');
      await clickLabel(terminal, '音楽');
      await terminal.expect('ESC  keep editing');
      terminal.send('\x1b');
      await terminal.expect('hostname: 127.0.0.1x', { absent: 'keep editing' });
      terminal.send('\x7f');
      await terminal.expect('hostname: 127.0.0.1', { absent: 'unsaved changes' });
      terminal.send('\x1b');
      await terminal.expect('e  edit', { absent: 'M-s  save' });
    }
    assert.equal(sockets.length, 2, 'saving each profile starts one login');

    terminal.send('a');
    await terminal.expect('M-s  save', { absent: 'name: Studio' });
    terminal.send('Discarded');
    await terminal.expect('name: Discarded');
    terminal.send('\x1bs');
    await terminal.expect('Enter a unique name');
    terminal.send('\r');
    await terminal.expect('name: Discarded', { absent: 'Enter a unique name' });
    await terminal.resize(17, 80);
    await terminal.expect('terminal too small', { absent: 'M-s  save', timeoutMs: 1500 });
    await terminal.resize(18, 80);
    await terminal.waitFor(() => {
      const rows = terminal.screen.text().split('\n');
      return rows[16].includes('M-s  save') && !rows[16].includes('TAB') &&
        /│ +│/.test(rows[15]) && rows[14].includes('bitrate:') &&
        rows.some(line => line.includes('name: Discarded'));
    }, 'the draft and all fields fit at 80×18 with a blank row before the shortcuts', 1500);
    terminal.send('\x1b');
    await terminal.expect('discard', { timeoutMs: 1500 });
    terminal.send('d');
    await terminal.expect('e  edit', { absent: 'Discarded' });

    terminal.send(HOME);
    await terminal.expect('name: Studio');
    terminal.send('e');
    await terminal.expect('M-s  save');
    terminal.send(END + ' One\x1bs');
    await terminal.expect('name: Studio One', { absent: 'M-s  save' });
    terminal.send('\x1b');
    await terminal.expect('musikcube version', { absent: 'a  add' });
    await terminal.resize(18, 140);
    await terminal.waitFor(() => row().includes(longName), 'wide tab row after configuring libraries');
    await terminal.expect('^D  quit');
    assert(!commands(terminal).includes('^T'));
    const movedOrder = ['● Studio One', '● local library', '● ' + longName].join('   ');
    const originalOrder = ['● local library', '● Studio One', '● ' + longName].join('   ');
    await previewLibraryTab(terminal, 'Studio One');
    terminal.send(altLeft);
    await terminal.waitFor(() => row().trim() === movedOrder && libraryTabSelected(terminal, 'Studio One', true),
      'Alt+Left moves the highlighted server before Local and keeps it focused', 1500);
    terminal.send(altLeft + '\x1b');
    await expectLibraryTab(terminal, 'local library');
    assert.equal(row().trim(), movedOrder, 'moving the first tab left stops at the edge');
    assert.equal(sockets.length, 2, 'renaming and reordering preserve live connections');
    terminal = await restart(() => {
      const libraries = JSON.parse(fs.readFileSync(join(dataDir, 'remote-libraries.json'), 'utf8'));
      if (process.platform === 'win32') {
        assert(libraries.dpapi);
      } else {
        assert.deepEqual(libraries.servers.map(library => library.name), ['Studio One', longName]);
        assert.equal(libraries.selected, 0);
        assert.deepEqual(libraries.tabs, [libraries.servers[0].id, 0, libraries.servers[1].id]);
      }
      assert(!fs.existsSync(join(dataDir, 'apps')));
      assert(!fs.readdirSync(dataDir).some(name => name.startsWith('tui-session-')));
    });
    await connections.next();
    await connections.next();
    await terminal.waitFor(() => libraryTabSelected(terminal, 'local library') && commands(terminal).includes('^D  quit') &&
      row().includes('Studio One') && row().includes(longName), 'restored libraries and command bar');
    assert(!commands(terminal).includes('^T'));
    assert.equal(row().trim(), movedOrder, 'restart preserves order and the active library');
    await previewLibraryTab(terminal, 'Studio One', LEFT);
    terminal.send(altRight);
    await terminal.waitFor(() => row().trim() === originalOrder && libraryTabSelected(terminal, 'Studio One', true),
      'Alt+Right returns the focused tab to its previous position', 1500);
    terminal.send('\x1b');
    await expectLibraryTab(terminal, 'local library');
    assertCentered(terminal);
    assertTabHighlight(terminal, 'local library');
    assertTabBackground(terminal);
    if (!terminal.isConpty) {
      assert.equal(terminal.screen.styles[0][row().indexOf('● local library')][0], 'rgb(175,215,0)');
      assert.equal(terminal.screen.styles[0][row().indexOf('● Studio One')][0], 'rgb(215,95,95)');

      terminal.send('\x14');
      await expectTabFocus(terminal, 'local library');
      assertCentered(terminal);
      terminal.send(RIGHT);
      await expectTabFocus(terminal, 'Studio One');
      await clickLabel(terminal, 't  tracks');
      await expectLibraryTab(terminal, 'local library');
      await expectSearchFocus(terminal);
      terminal.send('\x12');
      await terminal.expect('scan for changes');
      terminal.send('\r');
      await expectLibraryTab(terminal, 'local library · syncing');
      await expectLibraryTab(terminal, 'local library');
    } else {
      terminal.send('t');
    }
    assert.equal(sockets.length, 4, 'restart connects both servers while local is selected');
    await checkTabFocus(terminal);
    await checkUnsavedPlaylist(terminal);

    await terminal.resize(12, 60);
    await terminal.waitFor(() => libraryTabSelected(terminal, 'local library') &&
      row().trim() === '● local library   ● Studio One  >', 'right arrow beside the last visible tab');
    assert(!row().includes('^T'));
    await terminal.waitFor(() => commands(terminal).includes('n  play queue'), 'library commands at 60 columns');
    await previewLibraryTab(terminal, longName, LEFT);
    await expectTabFocus(terminal, longName, 'n  play queue');
    assert(row().includes(' <  ● ' + longName));
    assert.equal(sockets.length, 4, 'preview and cancelled switches preserve pending logins');
    terminal.send('\r');
    await terminal.waitFor(() => row().includes(' <  ● ') && libraryTabSelected(terminal, longName) &&
      row().trimEnd().endsWith(longName), 'keep the full library name while connecting');
    await terminal.resize(12, 54);
    await terminal.waitFor(() => row().includes(' <  ● 音') && row().trimEnd().endsWith('..'),
      'clip only the library name when it cannot fit');
    await terminal.resize(12, 60);
    await terminal.waitFor(() => row().includes(' <  ● ') && libraryTabSelected(terminal, longName),
      'restored overflow arrow and full name');
    /* click the outer padding on both buttons, including the final cell on the right. */
    await clickLabel(terminal, ' <  ● ');
    await expectLibraryTab(terminal, 'Studio One');
    await terminal.waitFor(() => row().includes('Studio One  > '), 'next button after Studio One');
    const right = terminal.screen.cells[0].indexOf('>') + 1;
    const click = '\x1b[<0;' + (right + 1) + ';1';
    terminal.send(click + 'M' + click + 'm');
    await expectLibraryTab(terminal, longName);
    await clickLabel(terminal, '<  ● ');
    await expectLibraryTab(terminal, 'Studio One');
    await selectLibraryTab(terminal, 'local library', LEFT);
    if (terminal.isConpty) {
      await selectLibraryTab(terminal, 'Studio One');
      await selectLibraryTab(terminal, 'local library', LEFT);
    } else {
      await clickLabel(terminal, '● Studio One');
      await expectLibraryTab(terminal, 'Studio One');
      await clickLabel(terminal, ' local library ');
    }
    await expectLibraryTab(terminal, 'local library');

    await terminal.resize(18, 140);
    await terminal.waitFor(() => row().includes(longName), 'wide tab row');
    await openManager();
    await terminal.expect('ENTER  select');
    terminal.send(HOME + '\r');
    await terminal.expect('musikcube version', { absent: 'ENTER  select' });
    await expectLibraryTab(terminal, 'Studio One');
    /* selection returns focus to configure remote libraries. a second
    click at the same position can register as a double click. */
    terminal.send('\r');
    await terminal.expect('d  disconnect');
    terminal.send('d');
    await terminal.expect('Disconnect this library?');
    terminal.send('\r');
    await terminal.expect('e  edit', { absent: 'd  disconnect' });
    terminal.send('\x1b');
    await terminal.expect('musikcube version', { absent: 'e  edit' });
    await terminal.waitFor(() => libraryTabSelected(terminal, 'Studio One') && row().trimEnd().endsWith(longName),
      'active tab remains selected after disconnect');
    if (!terminal.isConpty) {
      assert.equal(terminal.screen.styles[0][row().indexOf('● Studio One')][0], 'rgb(215,95,95)');
    }
    assert(!row().includes('^T'));
    assertCentered(terminal);

    /* closing the dialog returns focus to configure remote libraries. */
    terminal.send('\r');
    await terminal.expect('ENTER  retry');
    terminal.send(' ');
    await terminal.expect('[ ] Studio One', { absent: 'ENTER  retry' });
    await terminal.expect('SPACE  show tab');
    await terminal.expect('[x] 音楽');
    terminal.send(DOWN);
    await terminal.expect('name: 音楽');
    await clickLabel(terminal, '[x] 音楽');
    await terminal.expect('[ ] 音楽', { absent: 'd  disconnect' });
    terminal.send('\x1b');
    await terminal.expect('musikcube version', { absent: '● local library' });
    terminal = await restart();
    await terminal.expect('playback is stopped', { absent: ' local library ' });
    await openManager();
    await terminal.expect('[ ] Studio One', { absent: 'ENTER  select' });
    await terminal.expect('[ ] 音楽');
    assert.equal(sockets.length, 4, 'hidden libraries stay disconnected across restart');
    terminal.send('e');
    await terminal.expect('M-s  save');
    terminal.send('\x1bs');
    await terminal.expect('[ ] Studio One', { absent: 'M-s  save' });
    terminal.send(' ');
    await terminal.expect('[x] Studio One');
    await connections.next();
    terminal.send('\x1b');
    await terminal.expect('musikcube version', { absent: 'SPACE  hide tab' });
    await expectLibraryTab(terminal, 'local library');
    assert(row().includes('Studio One') && !row().includes('音楽'));
    terminal.send('\r');
    await terminal.expect('SPACE  hide tab');
    assert.equal(sockets.length, 5, 'rechecking a hidden library starts one login');
    /* changing the password on an open profile should save immediately and start one new login. */
    terminal.send('e');
    await terminal.expect('M-s  save');
    terminal.send('\t\t\t\tfixture-secret\x1bs');
    await terminal.expect('e  edit', { absent: 'M-s  save', timeoutMs: 1500 });
    await connections.next();
    assert.equal(sockets.length, 6, 'saving the changed password starts one new login');
    for (const [name, next] of [['Studio One', 'name: 音楽'], ['音楽', 'no remote libraries']]) {
      await terminal.expect('name: ' + name);
      terminal.send('r');
      await terminal.expect('Remove this saved library?');
      terminal.send('\r');
      await terminal.waitFor(() => {
        const rows = terminal.screen.text().split('\n');
        return rows[2].includes(next) && rows[16].includes('a  add') && rows[17].includes('└');
      }, 'updated library list and commands after removal', 1500);
    }
    await terminal.expect('no remote libraries');
    terminal.send('\x1b');
    await terminal.expect('musikcube version', { absent: 'no remote libraries' });
    terminal = await restart(() => {
      const document = JSON.parse(fs.readFileSync(join(dataDir, 'remote-libraries.json'), 'utf8'));
      if (process.platform === 'win32') assert(document.dpapi);
      else assert.deepEqual(document.servers, []);
    });
    await terminal.expect('playback is stopped', { absent: ' local library ' });
    await terminal.waitFor(() => row().startsWith('┌') && commands(terminal).includes('^D  quit'),
      'full-height pane and commands after the last removal');
    assert(!commands(terminal).includes('^T'));
    assert.equal(sockets.length, 6, 'removed libraries stay disconnected across restart');

    terminal.send('t');
    await expectSearchFocus(terminal);
    terminal.send(FILTER);
    await terminal.expect(FILTERED_FIRST, { absent: FIRST_TRACK });
    terminal = await restart(() => {
      const layouts = JSON.parse(fs.readFileSync(join(dataDir, 'library-session-layouts.json'), 'utf8'));
      const local = Object.keys(layouts.tui[0]);
      assert.equal(local.length, 1);
      assert.match(local[0], /^[0-9a-f-]{36}$/i);
      assert.equal(layouts.tui[0][local[0]].LastTrackFilter, FILTER);
    });
    await terminal.waitFor(() => terminal.screen.cells[1].join('').split('│')[1]?.trimEnd() === FILTER,
      'saved filter in the local track search input');
    await terminal.expect(FILTERED_FIRST, { absent: FIRST_TRACK });

    /* another frontend may use the translated Local label as a server name. */
    terminal = await restart(() => {
      fs.writeFileSync(join(dataDir, 'remote-libraries.json'), JSON.stringify({
        servers: [{ id: 1, name: 'local library', host: '127.0.0.1', metadata_port: Number(port) }],
        tabs: [0, 1], selected: 0,
      }));
    });
    await expectLibraryTab(terminal, 'local library');
    await terminal.expect(FILTERED_FIRST);
    await clickLabel(terminal, 's  settings');
    await clickLabel(terminal, '> configure remote libraries');
    await terminal.expect('[x] local library');
    terminal.send(' ');
    await terminal.expect('[ ] local library', { absent: 'SPACE  hide tab', timeoutMs: 1500 });
    terminal.send(' ');
    await terminal.expect('[x] local library');
    terminal.send('\x1b');
    await terminal.expect('musikcube version', { absent: 'SPACE  hide tab' });
    assert(row().includes('local library (127.0.0.1)'), 'disambiguate the remote tab with its host');
  } finally {
    await connections.return();
    server.close();
    for (const socket of sockets) socket.destroy();
  }
}

module.exports = { checkLibraryTabs };
if (require.main === module) require('../support/run-scenario').run('library-tabs');
