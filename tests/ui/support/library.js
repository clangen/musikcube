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

/* the play queue starts immediately below its frame title. the old
Tracks pane can still show the same titles lower down during a repaint. */
function queueRow(screen, number, title) {
  const rows = screen.text().split('\n');
  const top = rows.findIndex(row => row.includes(QUEUE_TITLE));
  if (top < 0) return false;
  const row = rows[top + number]?.match(/^│\s*(\d+)\s+(.+)/);
  return Number(row?.[1]) === number && row[2].startsWith(title);
}

function expectQueueRow(terminal, number, title) {
  return terminal.waitFor(
    () => queueRow(terminal.screen, number, title),
    `queue row ${number} showing ${title}`,
  );
}

function shortcutRowFocused(terminal, row) {
  return terminal.screen.styles.at(row).some(style => {
    const background = style?.[1];
    return (
      background === 'rgb(175,95,95)' ||
      background === 'rgb(175,66,71)' ||
      (terminal.isConpty && (background === '#800000' || background === '#f00'))
    );
  });
}

/* focus changes the label color. ConPTY can drop the underline. */
function libraryTabSelected(terminal, name, focused = false) {
  const { cells, styles } = terminal.screen;
  const colors = focused
    ? ['#800000', '#f00', 'rgb(215,95,95)', 'rgb(220,82,86)']
    : ['#808000', '#ff0', 'rgb(215,215,95)', 'rgb(230,220,116)'];
  const start = cells[0].findIndex(
    (cell, x) => /^[●\p{Script=Braille}]$/u.test(cell) && colors.includes(styles[0][x + 2]?.[0]),
  );
  if (start < 0) return false;
  if (!name) return true;
  const label = cells[0]
    .slice(start + 2)
    .join('')
    .split(/   [●\p{Script=Braille}] |  > /u, 1)[0]
    .trimEnd();
  if (label !== name) return false;
  return (
    terminal.isConpty ||
    cells[0].filter((cell, i) => styles[0][i]?.[2] === 'underline').join('') === name
  );
}

function expectLibraryTab(terminal, name) {
  return terminal.waitFor(() => libraryTabSelected(terminal, name), 'selected library tab ' + name);
}

async function previewLibraryTab(terminal, name, direction = RIGHT) {
  terminal.send('\x14');
  await terminal.waitFor(() => libraryTabSelected(terminal, null, true), 'focused library tab');
  terminal.send(direction);
  await terminal.waitFor(
    () => libraryTabSelected(terminal, name, true),
    'preview library tab ' + name,
  );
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
    return (
      style?.border &&
      style.label &&
      style.label[1] !== style.border[1] &&
      (focusColor === undefined || style.border[0] === focusColor)
    );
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
  await terminal.press('\r', 'album actions');
}

/* check the save key against another key in the same theme. */
function expectModifiedPlaylist(terminal, absent) {
  return terminal.waitFor(() => {
    const row = terminal.screen.cells[0].join('');
    const styles = terminal.screen.styles[0];
    const actions = styles[row.indexOf('F2  actions')];
    const save = styles[row.indexOf('M-s  save')];
    return (
      actions &&
      save &&
      save[1] !== actions[1] &&
      (!absent || !terminal.screen.text().includes(absent))
    );
  }, 'highlighted playlist save key');
}

async function activateShortcut(terminal, label, key, destination) {
  if (terminal.isConpty) {
    await terminal.expect(label);
    terminal.send(key);
  } else {
    await terminal.click(label, { center: true });
  }
  if (typeof destination === 'function') await destination();
  else await terminal.expect(destination);
}

module.exports = {
  queueRow,
  expectQueueRow,
  activateShortcut,
  expectModifiedPlaylist,
  shortcutRowFocused,
  expectLibraryTab,
  libraryTabSelected,
  previewLibraryTab,
  selectLibraryTab,
  QUEUE_TITLE,
  SEARCH_INPUT,
  expectSearchFocus,
  focusFirstSearchTrack,
  openFirstAlbumActions,
  expectSelectedSearchTrack,
  FILTER,
  FIRST_ALBUM,
  FIRST_TRACK,
  SECOND_TRACK,
  FILTERED_FIRST,
  FILTERED_LAST,
  FIRST_WINDOW_MISS,
  DISTANT_TRACK,
  DOWN,
  UP,
  LEFT,
  RIGHT,
  END,
  HOME,
  PAGE_DOWN,
  DISTANT_PAGE,
};
