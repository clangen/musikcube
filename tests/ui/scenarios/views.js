const {
  DOWN, UP, FIRST_TRACK, SECOND_TRACK, FILTER, FILTERED_FIRST, QUEUE_TITLE, SEARCH_INPUT,
  expectSearchFocus, expectSelectedSearchTrack,
} = require('../support/library');
const { advancedSetting, clickLabel } = require('../support/settings');

/* use frame titles and transport labels so the same checks work
after resizing or adding a filter input to a pane. */
async function checkTabOrder(terminal, active, panes) {
  const { screen } = terminal;
  const order = [...panes, 'vol ', '0:00'];
  const ready = label => {
    const y = screen.cells.findIndex(row => row.join('').includes(label));
    if (y < 0) return false;
    const row = screen.cells[y].join('');
    const x = row.indexOf(label);
    const anchor = label === SEARCH_INPUT ? x : label.startsWith('─ ') ? row.lastIndexOf('┌', x) : x;
    return screen.styles[y][anchor]?.[0] === active;
  };
  const focused = label => terminal.waitFor(() => ready(label) &&
    order.every(other => other === label || !ready(other)), 'focus on ' + label, 1500);
  await focused(order[0]);
  for (const label of [...order.slice(1), order[0]]) {
    terminal.send('\t');
    await focused(label);
  }
  for (const label of [...order].reverse()) {
    terminal.send('\x1b[Z');
    await focused(label);
  }
}

async function checkSettingsFocus(terminal) {
  const { screen } = terminal;
  const first = 'configure local library';
  const advanced = 'advanced settings';
  const color = label => {
    const y = screen.cells.findIndex(row => row.join('').includes(label));
    return y < 0 ? undefined : screen.styles[y][screen.cells[y].join('').indexOf(label)]?.[0];
  };
  await terminal.waitFor(() => color(first) && color(advanced) && color(first) !== color(advanced) &&
    screen.cells.at(-1).join('').includes('logs'), 'settings ready with the first action focused', 1500);
  const active = color(first);
  const order = [first, 'configure remote libraries', 'output driver:', 'output device:',
    'preamp and replaygain', 'playback mode:', 'locale:', 'key bindings', 'last.fm', 'color theme:',
    ...['degrade to 256 color palette', 'transparent background'].filter(label => color(label)),
    'save session on exit', 'configure plugins', advanced];
  if (color('check for updates now')) order.push('check for updates now');
  const focus = async (label, key) => {
    if (key) terminal.send(key);
    await terminal.waitFor(() => color(label) === active &&
      order.every(other => other === label || color(other) !== active), 'only ' + label + ' focused', 1500);
  };

  /* cover wraparound in both directions, including controls which
  scroll off the screen when there is room for only one column. */
  for (const label of [...order.slice(1), first]) await focus(label, '\t');
  await terminal.resize(14, 56);
  await terminal.waitFor(() => screen.cells.at(-1).join('').includes('settings') &&
    !color(advanced) && color(first), 'single-column settings', 1500);
  for (const label of [...order].reverse()) await focus(label, '\x1b[Z');
  await terminal.resize(26, 108);
  await terminal.waitFor(() => color(first) && color(advanced) && screen.cells.at(-1).join('').includes('quit'),
    'settings expanded to two columns', 1500);
  await focus(first);
  if (!terminal.isConpty) {
    const { rows, columns } = screen;
    await terminal.resize(11, columns);
    await terminal.expect('terminal too small', { timeoutMs: 1500 });
    await terminal.resize(rows, columns);
    await terminal.waitFor(() => screen.cells.at(-1).join('').includes('quit') &&
      screen.text().includes('musikcube version') && order.every(label => color(label)),
      'all settings and command bar restored at the original size', 1500);
    await focus(first);
  }
  await focus(order.at(-1), '\x1b[Z');
  if (order.at(-1) !== advanced) await focus(advanced, '\x1b[Z');
  terminal.send('\r');
  await terminal.waitFor(() => advancedSetting(screen, 'AutoHideCommandBar'), 'advanced settings dialog', 1500);
  terminal.send('\r');
  await terminal.expect('│ true', { timeoutMs: 1500 });
  terminal.send('\x1b');
  await terminal.expect('AutoHideCommandBar', { absent: '│ true', timeoutMs: 1500 });
  terminal.send('\x1b');
  await terminal.expect('configure plugins', { absent: 'AutoHideCommandBar', timeoutMs: 1500 });
  await focus(advanced);
  /* leave a lower item focused, change the width in another view,
  then make sure the same item scrolls into view and accepts Enter. */
  terminal.send('a');
  await terminal.expect(SEARCH_INPUT, { absent: advanced });
  await terminal.resize(12, 54);
  await terminal.waitFor(() => screen.cells.at(-1).join('').includes('browse'), 'compact library', 1500);
  terminal.send('s');
  await focus(advanced);
  terminal.send('\r');
  await terminal.expect('AutoHideCommandBar', { timeoutMs: 1500 });
  terminal.send('\x1b');
  await terminal.expect('configure plugins', { absent: 'AutoHideCommandBar', timeoutMs: 1500 });
  await terminal.resize(26, 108);
  await terminal.waitFor(() => screen.cells.at(-1).join('').includes('quit') && color(first),
    'settings expanded with the lower action focused', 1500);
  await focus(advanced);
  await focus('configure plugins', '\x1b[Z');
}

async function checkViews(terminal) {
  const { screen } = terminal;
  const focusColor = await expectSearchFocus(terminal);
  const selected = title => expectSelectedSearchTrack(terminal, title, focusColor);
  const press = async (key, text, absent) => {
    terminal.send(key);
    await terminal.expect(text, { absent, timeoutMs: 2000 });
  };

  await checkTabOrder(terminal, focusColor, [SEARCH_INPUT, '─ tracks (sorted by']);
  terminal.send(DOWN);
  await selected(FIRST_TRACK);
  terminal.send(DOWN);
  await selected(SECOND_TRACK);
  await press('r', 'rate track');
  await terminal.resize(26, 108);
  await terminal.waitFor(() => screen.cells.at(-1).join('').includes('quit') &&
    screen.text().includes('rate track'), 'rating dialog over the resized library', 2000);
  await press('\x1b', SEARCH_INPUT, 'rate track');
  await selected(SECOND_TRACK);
  await press('\x1bs', 'select sort order');
  await press('\x1b', SEARCH_INPUT, 'select sort order');
  await selected(SECOND_TRACK);

  await press('s', 'configure plugins', SEARCH_INPUT);
  await checkSettingsFocus(terminal);
  await press('?', 'navigate_library ', 'configure plugins');
  await press('\r', 'reassign key binding');
  await press('\x1b', 'navigate_library ', 'reassign key binding');
  await press('`', 'debug logs', 'navigate_library ');
  await terminal.waitFor(() => screen.cells.at(-1).join('').includes('logs') &&
    !screen.text().includes('move_library_tab'), 'console controls replace the key bindings', 1500);
  await press('a', SEARCH_INPUT, 'debug logs');
  await selected(SECOND_TRACK);
  terminal.send(UP);
  await selected(FIRST_TRACK);
  await press('n', QUEUE_TITLE, SEARCH_INPUT);
  await checkTabOrder(terminal, focusColor, [QUEUE_TITLE]);
  await press('b', '─ artists', QUEUE_TITLE);
  await checkTabOrder(terminal, focusColor, ['─ artists', '─ tracks (sorted by']);
  await press('\x06', SEARCH_INPUT);
  terminal.send('\r');
  await checkTabOrder(terminal, focusColor, ['─ artists', SEARCH_INPUT, '─ tracks (sorted by']);
  await press('\x06', '─ artists', SEARCH_INPUT);
  await press('6', 'select category');
  await press('\x1b', '─ artists', 'select category');
  await press('d', 'tracks in', '─ artists');
  await press('f', '─ genres', 'tracks in');
  await terminal.expect(SEARCH_INPUT);
  await checkTabOrder(terminal, focusColor, [SEARCH_INPUT, '─ albums', '─ artists', '─ genres']);
  terminal.send(DOWN);
  await terminal.waitFor(() => screen.cells.some((row, y) => row.join('').includes('─ albums') &&
    screen.styles[y][0]?.[0] === focusColor), 'focus album results', 1500);
  await press('t', 'tracks (sorted by', '─ genres');
  await expectSearchFocus(terminal);
  await press(FILTER, FILTERED_FIRST, FIRST_TRACK);
  terminal.send(DOWN);
  await selected(FILTERED_FIRST);
  await press('s', 'configure remote libraries', FILTERED_FIRST);
  await press('a', '│' + FILTER, 'configure remote libraries');
  await selected(FILTERED_FIRST);

  if (!terminal.isConpty) {
    /* a mouse click moves focus to the action. Escape must restore that
    focus so Enter can reopen it, then the driver quits with the list live. */
    await press('s', 'configure remote libraries', FILTERED_FIRST);
    await clickLabel(terminal, 'configure remote libraries');
    await terminal.expect('no remote libraries', { timeoutMs: 1500 });
    await press('\x1b', 'configure remote libraries', 'no remote libraries');
    await press('\r', 'no remote libraries');
    await terminal.expect('a  add', { timeoutMs: 1500 });
  }
}

module.exports = { checkViews };

if (require.main === module) require('../support/run-scenario').run('views');
