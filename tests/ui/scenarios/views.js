const {
  DOWN,
  UP,
  FIRST_TRACK,
  SECOND_TRACK,
  FILTER,
  FILTERED_FIRST,
  QUEUE_TITLE,
  SEARCH_INPUT,
  expectSearchFocus,
  expectSelectedSearchTrack,
} = require('../support/library');
const { advancedSetting } = require('../support/settings');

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
    const anchor =
      label === SEARCH_INPUT ? x : label.startsWith('─ ') ? row.lastIndexOf('┌', x) : x;
    return screen.styles[y][anchor]?.[0] === active;
  };
  const focused = label =>
    terminal.waitFor(
      () => ready(label) && order.every(other => other === label || !ready(other)),
      'focus on ' + label,
    );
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
  const first = 'configure local libraries';
  const advanced = 'advanced settings';
  const color = label => {
    const y = screen.cells.findIndex(row => row.join('').includes(label));
    return y < 0 ? undefined : screen.styles[y][screen.cells[y].join('').indexOf(label)]?.[0];
  };
  await terminal.waitFor(
    () =>
      color(first) &&
      color(advanced) &&
      color(first) !== color(advanced) &&
      screen.cells.at(-1).join('').includes('logs'),
    'settings ready with the first action focused',
  );
  const active = color(first);
  const order = [
    first,
    'configure remote libraries',
    'output driver:',
    'output device:',
    'preamp and replaygain',
    'playback mode:',
    'locale:',
    'key bindings',
    'last.fm',
    'color theme:',
    ...['degrade to 256 color palette', 'transparent background'].filter(label => color(label)),
    'save session on exit',
    'configure plugins',
    advanced,
  ];
  if (color('check for updates now')) order.push('check for updates now');
  const focus = async (label, key) => {
    if (key) terminal.send(key);
    await terminal.waitFor(
      () =>
        color(label) === active && order.every(other => other === label || color(other) !== active),
      'only ' + label + ' focused',
    );
  };

  /* cover wraparound in both directions, including controls which
  scroll off the screen when there is room for only one column. */
  for (const label of [...order.slice(1), first]) await focus(label, '\t');
  await terminal.resize(
    14,
    56,
    () => screen.cells.at(-1).join('').includes('settings') && !color(advanced) && color(first),
    'single-column settings',
  );
  for (const label of [...order].reverse()) await focus(label, '\x1b[Z');
  await terminal.resize(
    26,
    108,
    () => color(first) && color(advanced) && screen.cells.at(-1).join('').includes('quit'),
    'settings expanded to two columns',
  );
  await focus(first);
  if (!terminal.isConpty) {
    const { rows, columns } = screen;
    await terminal.resize(
      11,
      columns,
      () => terminal.screen.text().includes('terminal too small'),
      'terminal too small',
    );
    await terminal.resize(
      rows,
      columns,
      () =>
        screen.cells.at(-1).join('').includes('quit') &&
        screen.text().includes('musikcube version') &&
        order.every(label => color(label)),
      'all settings and command bar restored at the original size',
    );
    await focus(first);
  }
  await focus(order.at(-1), '\x1b[Z');
  if (order.at(-1) !== advanced) await focus(advanced, '\x1b[Z');
  terminal.send('\r');
  await terminal.waitFor(
    () => advancedSetting(screen, 'AutoHideCommandBar'),
    'advanced settings dialog',
  );
  await terminal.press('\r', '│ true');
  await terminal.press('\x1b', 'AutoHideCommandBar', { absent: '│ true' });
  await terminal.press('\x1b', 'configure plugins', { absent: 'AutoHideCommandBar' });
  await focus(advanced);
  /* leave a lower item focused, change the width in another view,
  then make sure the same item scrolls into view and accepts Enter. */
  await terminal.press('a', SEARCH_INPUT, { absent: advanced });
  await terminal.resize(
    12,
    54,
    () => screen.cells.at(-1).join('').includes('browse'),
    'compact library',
  );
  terminal.send('s');
  await focus(advanced);
  await terminal.press('\r', 'AutoHideCommandBar');
  await terminal.press('\x1b', 'configure plugins', { absent: 'AutoHideCommandBar' });
  await terminal.resize(
    26,
    108,
    () => screen.cells.at(-1).join('').includes('quit') && color(first),
    'settings expanded with the lower action focused',
  );
  await focus(advanced);
  await focus('configure plugins', '\x1b[Z');
}

async function checkViews(terminal) {
  const { screen } = terminal;
  const focusColor = await expectSearchFocus(terminal);
  const selected = title => expectSelectedSearchTrack(terminal, title, focusColor);

  await checkTabOrder(terminal, focusColor, [SEARCH_INPUT, '─ tracks (sorted by']);
  terminal.send(DOWN);
  await selected(FIRST_TRACK);
  terminal.send(DOWN);
  await selected(SECOND_TRACK);
  await terminal.press('r', 'rate track');
  await terminal.resize(
    26,
    108,
    () => screen.cells.at(-1).join('').includes('quit') && screen.text().includes('rate track'),
    'rating dialog over the resized library',
  );
  await terminal.press('\x1b', SEARCH_INPUT, { absent: 'rate track' });
  await selected(SECOND_TRACK);
  await terminal.press('\x1bs', 'select sort order');
  await terminal.press('\x1b', SEARCH_INPUT, { absent: 'select sort order' });
  await selected(SECOND_TRACK);

  await terminal.press('s', 'configure plugins', { absent: SEARCH_INPUT });
  await checkSettingsFocus(terminal);
  await terminal.press('?', 'navigate_library ', { absent: 'configure plugins' });
  await terminal.press('\r', 'reassign key binding');
  await terminal.press('\x1b', 'navigate_library ', { absent: 'reassign key binding' });
  await terminal.press('`', 'debug logs', { absent: 'navigate_library ' });
  await terminal.waitFor(
    () =>
      screen.cells.at(-1).join('').includes('logs') && !screen.text().includes('move_library_tab'),
    'console controls replace the key bindings',
  );
  await terminal.press('a', SEARCH_INPUT, { absent: 'debug logs' });
  await selected(SECOND_TRACK);
  terminal.send(UP);
  await selected(FIRST_TRACK);
  await terminal.press('n', QUEUE_TITLE, { absent: SEARCH_INPUT });
  await checkTabOrder(terminal, focusColor, [QUEUE_TITLE]);
  await terminal.press('b', '─ artists', { absent: QUEUE_TITLE });
  await checkTabOrder(terminal, focusColor, ['─ artists', '─ tracks (sorted by']);
  await terminal.press('\x06', SEARCH_INPUT);
  terminal.send('\r');
  await checkTabOrder(terminal, focusColor, ['─ artists', SEARCH_INPUT, '─ tracks (sorted by']);
  await terminal.press('\x06', '─ artists', { absent: SEARCH_INPUT });
  await terminal.press('6', 'select category');
  await terminal.press('\x1b', '─ artists', { absent: 'select category' });
  await terminal.press('d', 'tracks in', { absent: '─ artists' });
  await terminal.press('f', '─ genres', { absent: 'tracks in' });
  await terminal.expect(SEARCH_INPUT);
  await checkTabOrder(terminal, focusColor, [SEARCH_INPUT, '─ albums', '─ artists', '─ genres']);
  terminal.send(DOWN);
  await terminal.waitFor(
    () =>
      screen.cells.some(
        (row, y) => row.join('').includes('─ albums') && screen.styles[y][0]?.[0] === focusColor,
      ),
    'focus album results',
  );
  await terminal.press('t', 'tracks (sorted by', { absent: '─ genres' });
  await expectSearchFocus(terminal);
  await terminal.press(FILTER, FILTERED_FIRST, { absent: FIRST_TRACK });
  terminal.send(DOWN);
  await selected(FILTERED_FIRST);
  await terminal.press('s', 'configure remote libraries', { absent: FILTERED_FIRST });
  await terminal.press('a', '│' + FILTER, 'configure remote libraries');
  await selected(FILTERED_FIRST);

  if (!terminal.isConpty) {
    /* a mouse click moves focus to the action. Escape must restore that
    focus so Enter can reopen it, then the driver quits with the list live. */
    await terminal.press('s', 'configure remote libraries', { absent: FILTERED_FIRST });
    await terminal.click('configure remote libraries');
    await terminal.expect('no remote libraries');
    await terminal.press('\x1b', 'configure remote libraries', { absent: 'no remote libraries' });
    await terminal.press('\r', 'no remote libraries');
    await terminal.expect('a  add');
  }
}

module.exports = { checkViews };

if (require.main === module) require('../support/run-scenario').run('views');
