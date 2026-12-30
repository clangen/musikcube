const FILTER = 'Artist 001 - Album 02';
const FIRST_ALBUM = 'Artist 001 - Album 01';
const FIRST_TRACK = `${FIRST_ALBUM} - Track 01`;
const SECOND_TRACK = `${FIRST_ALBUM} - Track 02`;
const FILTERED_FIRST = `${FILTER} - Track 01`;
const FILTERED_LAST = `${FILTER} - Track 10`;
const FIRST_WINDOW_MISS = `${FIRST_ALBUM} - Track 10`;
const DISTANT_TRACK = 'Artist 001 - Album 10 - Track 10';
const DOWN = '\x1bOB';
const UP = '\x1bOA';
const LEFT = '\x1bOD';
const RIGHT = '\x1bOC';
const END = '\x1bOF';
const HOME = '\x1bOH';
const PAGE_DOWN = '\x1b[6~';
const DISTANT_PAGE = 12;

const QUEUE_TITLE = '─ play queue ';
const SEARCH_INPUT = '│search';

function shortcutRowFocused(terminal, row) {
  return terminal.screen.styles.at(row).some(style => {
    const background = style?.[1];
    return background === 'rgb(175,95,95)' || background === 'rgb(175,66,71)' ||
      (terminal.isConpty && (background === '#800000' || background === '#f00'));
  });
}

/* the preview pointer disappears on Enter or Esc. the overflow arrow
at the right edge can still be visible. */
function libraryTabSelected(terminal, name, focused = false) {
  const { cells, styles } = terminal.screen;
  const row = cells[0].join('');
  if (focused ? !row.includes('> ● ' + name + '  ') : row.includes('> ● ')) return false;
  if (terminal.isConpty) {
    const start = cells[0].findIndex((cell, x) => cell === '●' && cells[0].slice(x + 2).join('').startsWith(name + '  '));
    const colors = focused
      ? ['#800000', '#f00', 'rgb(215,95,95)', 'rgb(220,82,86)']
      : ['#808000', '#ff0', 'rgb(215,215,95)', 'rgb(230,220,116)'];
    return start >= 0 && colors.includes(styles[0][start + 2]?.[0]);
  }
  return cells[0].filter((cell, i) => styles[0][i]?.[2] === 'underline').join('') === name;
}

function expectLibraryTab(terminal, name) {
  return terminal.waitFor(() => libraryTabSelected(terminal, name), 'selected library tab ' + name);
}

async function previewLibraryTab(terminal, name, direction = RIGHT) {
  terminal.send('\x14');
  await terminal.waitFor(() => terminal.screen.cells[0].join('').includes('> ● '),
    'focused library tab', 1500);
  terminal.send(direction);
  await terminal.waitFor(() => libraryTabSelected(terminal, name, true), 'preview library tab ' + name, 1500);
}

async function selectLibraryTab(terminal, name, direction = RIGHT) {
  await previewLibraryTab(terminal, name, direction);
  terminal.send('\r');
  await expectLibraryTab(terminal, name);
}

function searchRowStyle(screen, label) {
  for (const [index, cells] of screen.cells.entries()) {
    const text = cells.join('');
    const column = text.indexOf(label);
    if (text.startsWith('│') && column > 0) {
      return { border: screen.styles[index][0], label: screen.styles[index][column] };
    }
  }
}

async function expectSearchFocus(terminal) {
  const { screen } = terminal;
  let focusColor;
  /* the title can appear in Browse, or while Tracks is still taking focus.
  the inactive frame uses the same foreground as an ordinary track row. */
  await terminal.waitFor(() => {
    const row = screen.cells.findIndex(cells => cells.join('').includes(SEARCH_INPUT));
    const first = searchRowStyle(screen, FIRST_TRACK);
    const second = searchRowStyle(screen, SECOND_TRACK);
    if (row < 0 || !first?.border || !second?.label) {
      return false;
    }
    focusColor = screen.styles[row][screen.cells[row].indexOf('│')]?.[0];
    return focusColor && focusColor !== first.border[0] && first.border[0] === second.label[0];
  }, 'search input focused above loaded tracks');
  return focusColor;
}

async function focusFirstSearchTrack(terminal) {
  const focusColor = await expectSearchFocus(terminal);
  terminal.send(DOWN);
  await expectSelectedSearchTrack(terminal, FIRST_TRACK, focusColor);
}

async function expectSelectedSearchTrack(terminal, title, focusColor) {
  await terminal.waitFor(() => {
    const style = searchRowStyle(terminal.screen, title);
    return style?.border && style.label && style.label[1] !== style.border[1] &&
      (focusColor === undefined || style.border[0] === focusColor);
  }, 'highlighted search result: ' + title);
}

async function openFirstAlbumActions(terminal) {
  const heading = FIRST_ALBUM + ' - 0:10';
  await terminal.expect(heading);
  const background = searchRowStyle(terminal.screen, heading).label[1];
  terminal.send(HOME);
  await terminal.waitFor(() => {
    const style = searchRowStyle(terminal.screen, heading);
    return style?.label && style.label[1] !== background;
  }, 'first album header highlighted');
  terminal.send('\r');
  await terminal.expect('album actions', { timeoutMs: 2000 });
}

/* check the save key against another key in the same theme. */
function expectModifiedPlaylist(terminal, absent) {
  return terminal.waitFor(() => {
    const row = terminal.screen.cells[0].join('');
    const styles = terminal.screen.styles[0];
    const actions = styles[row.indexOf('F2  actions')];
    const save = styles[row.indexOf('M-s  save')];
    return actions && save && save[1] !== actions[1] && (!absent || !terminal.screen.text().includes(absent));
  }, 'highlighted playlist save key');
}

async function activateShortcut(terminal, label, key, destination) {
  await terminal.expect(label);
  const reached = () => typeof destination === 'function' ? destination() : terminal.expect(destination);
  if (terminal.isConpty) {
    terminal.send(key);
    await reached();
    return;
  }
  const rows = terminal.screen.text().split('\n');
  const y = rows.findIndex(row => row.includes(label));
  const x = rows[y].indexOf(label) + Math.floor(label.length / 2);
  const click = '\x1b[<0;' + (x + 1) + ';' + (y + 1);
  /* Send both reports together so ncurses can queue them under one KEY_MOUSE.
     A release left in the queue can hide the next shortcut press. */
  terminal.send(click + 'M' + click + 'm');
  await reached();
}

module.exports = {
  activateShortcut, expectModifiedPlaylist, shortcutRowFocused, expectLibraryTab, libraryTabSelected,
  previewLibraryTab, selectLibraryTab,
  QUEUE_TITLE, SEARCH_INPUT, expectSearchFocus, focusFirstSearchTrack, openFirstAlbumActions, expectSelectedSearchTrack,
  FILTER, FIRST_ALBUM, FIRST_TRACK, SECOND_TRACK, FILTERED_FIRST, FILTERED_LAST,
  FIRST_WINDOW_MISS, DISTANT_TRACK, DOWN, UP, LEFT, RIGHT, END, HOME, PAGE_DOWN, DISTANT_PAGE,
};
