/* Protect the screen model independently of the app: an incorrect terminal
   parser can make a good UI fail or allow a broken UI scenario to pass. */

const assert = require('node:assert/strict');
const { test } = require('node:test');
const { Screen } = require('../support/screen');
const {
  activateShortcut,
  FIRST_TRACK,
  queueRow,
  shortcutRowFocused,
} = require('../support/library');
const { Terminal } = require('../support/terminal');
const { advancedSetting } = require('../support/settings');

/* Feed explicit byte boundaries, including boundaries inside UTF-8 and CSI tokens. */
function feedChunks(screen, text, chunkSize = 1) {
  const bytes = Buffer.from(text);
  for (let offset = 0; offset < bytes.length; offset += chunkSize) {
    screen.feed(bytes.subarray(offset, offset + chunkSize));
  }
}

test('ConPTY true color distinguishes the focused command bar from an idle bar', () => {
  const terminal = { screen: new Screen(1, 16), isConpty: true };
  feedChunks(terminal.screen, '\x1b[48;2;66;66;56m settings ');
  assert.equal(shortcutRowFocused(terminal, -1), false);
  feedChunks(terminal.screen, '\r\x1b[48;2;175;66;71m settings ');
  assert.equal(shortcutRowFocused(terminal, -1), true);
});

test('advanced settings wait for the value and dialog border across terminal writes', () => {
  const screen = new Screen(5, 64);
  const key = 'ShowFilenameForUntitledTracks';
  /* the settings pane behind the dialog already has a border farther right. */
  feedChunks(screen, '\x1b[4;52H│\x1b[H│             advanced settings             │');
  feedChunks(screen, '\x1b[4;1H│  ' + key);
  assert.equal(advancedSetting(screen, key), undefined);
  feedChunks(screen, '     false  ');
  assert.equal(advancedSetting(screen, key), undefined);
  feedChunks(screen, '│');
  assert.deepEqual(advancedSetting(screen, key), { index: 1, value: 'false' });
});

/* Reads can split every UTF-8 character; the visible text must remain intact. */
test('split UTF-8 and wide/combining glyphs keep cell positions', () => {
  const screen = new Screen(3, 12);
  feedChunks(screen, 'A音e\u0301B');
  assert.equal(screen.text().split('\n')[0], 'A音e\u0301B');
  assert.equal(screen.column, 5);
  assert.equal(screen.cells[0][2], '');
  assert.equal(screen.cells[0][3], 'e\u0301');
});

/* An incomplete escape must wait for its final byte rather than printing junk. */
test('split cursor and OSC sequences are decoded incrementally', () => {
  const screen = new Screen(3, 12);
  feedChunks(screen, '\x1b]0;ignored title\x07\x1b[2;4HX');
  assert.equal(screen.cells[1][3], 'X');
  assert.equal(screen.pending, '');
  assert.equal(screen.text(), '\n   X\n');
});

test('OSC string terminator can span PTY reads', () => {
  const screen = new Screen(2, 12);
  feedChunks(screen, '\x1b]0;ignored\x1b\\ready');
  assert.equal(screen.text(), 'ready\n');
});

/* a fresh cursor command restarts drawing after an interrupted escape. */
test('interrupted escapes do not hide later PTY output', () => {
  for (const interrupted of ['\x1b[38;5;', '\x1b]0;title', '\x1b(']) {
    const screen = new Screen(3, 24);
    feedChunks(screen, interrupted + '\x1b[2;1Hplayback is stopped');
    assert.equal(screen.text(), '\nplayback is stopped\n');
  }
});

/* Relative addressing, carriage returns and backspace must address rendered cells. */
test('cursor movement overwrites the intended cells', () => {
  const screen = new Screen(3, 10);
  feedChunks(screen, 'hello\rY\x1b[3G!\x1b[1B\x1b[2DZ\bQ');
  assert.equal(screen.text(), 'Ye!lo\n Q\n');
});

/* Rendering a new view must remove old content instead of matching transcript text. */
test('line and screen erase remove stale visible text', () => {
  const screen = new Screen(3, 12);
  feedChunks(screen, 'old content\x1b[1;4H\x1b[Knew');
  assert.equal(screen.text(), 'oldnew\n\n');
  feedChunks(screen, '\x1b[2J\x1b[Hfresh');
  assert.equal(screen.text(), 'fresh\n\n');
});

test('deleting cells shifts shortcut text and colors without moving the cursor', () => {
  const screen = new Screen(2, 16);
  feedChunks(screen, 'F2  remove\x1b[43msave\x1b[0m');
  const save = screen.styles[0][10];
  feedChunks(screen, '\x1b[5G\x1b[6P');
  assert.equal(screen.text(), 'F2  save\n');
  assert.equal(screen.column, 4);
  assert.deepEqual(screen.styles[0][4], save);
  assert.deepEqual(screen.styles[0][10], screen.style);
});

/* A write to the continuation half must not leave an orphaned CJK glyph. */
test('overwriting and erasing a wide glyph clears both halves', () => {
  const screen = new Screen(2, 8);
  feedChunks(screen, '音B\x1b[1;2HX');
  assert.equal(screen.text(), ' XB\n');
  feedChunks(screen, '\x1b[H音\x1b[1;2H\x1b[K');
  assert.equal(screen.text(), '\n');
});

/* Line feed scrolls only the selected list region, keeping fixed rows untouched. */
test('scroll regions preserve headers and footers', () => {
  const screen = new Screen(4, 8);
  feedChunks(screen, 'header\x1b[2;1Hone\x1b[3;1Htwo\x1b[4;1Hfooter');
  feedChunks(screen, '\x1b[2;3r\x1b[3;1H\nnew');
  assert.equal(screen.text(), 'header\ntwo\nnew\nfooter');
  feedChunks(screen, '\x1b[99;100r\x1b[S');
  assert.equal(screen.text(), 'header\nnew\n\nfooter');
});

test('reverse index inserts a row at the top of the scroll region', () => {
  const screen = new Screen(5, 12);
  feedChunks(screen, 'head\r\n\x1b[7mRoad\x1b[0m\r\nEmpty\r\nFrozen\r\nfoot');
  const selected = screen.styles[1][0];
  feedChunks(screen, '\x1b[2;4r\x1b[2;1H\x1bMJazz');
  assert.equal(screen.text(), 'head\nJazz\nRoad\nEmpty\nfoot');
  assert.equal(screen.styles[2][0], selected);
  feedChunks(screen, '\x1b[4;2H\x1bM!');
  assert.equal(screen.text(), 'head\nJazz\nR!ad\nEmpty\nfoot');
});

/* Curses uses both DEC saved cursors and alternate-screen resets. */
test('saved cursors and alternate screen reset do not leak old state', () => {
  const screen = new Screen(3, 10);
  feedChunks(screen, '\x1b[2;3H\x1b7\x1b[HX\x1b8Y');
  assert.equal(screen.cells[1][2], 'Y');
  feedChunks(screen, '\x1b[?1049hZ');
  assert.equal(screen.text(), 'Z\n\n');
});

/* SGR colors and inverse-video must survive into diagnostic SVG captures. */
test('style changes and SVG escaping preserve diagnostic content', () => {
  const screen = new Screen(2, 12);
  feedChunks(screen, '\x1b[31m<&>\x1b[7mR\x1b[0mN\x1b[4mU\x1b[24mT');
  assert.deepEqual(screen.styles[0][0], ['#800000', '#171717']);
  assert.deepEqual(screen.styles[0][3], ['#171717', '#800000']);
  assert.deepEqual(screen.styles[0][4], ['#ddd', '#171717']);
  assert.equal(screen.styles[0][5][2], 'underline');
  assert.deepEqual(screen.styles[0][6], screen.styles[0][4]);
  assert.match(screen.svg(), /text-decoration="underline"[^>]*>U<\/text>/);
  assert.match(screen.svg(), /&lt;&amp;&gt;/);
  assert.match(screen.svg(), /fill="#800000"/);
});

/* A wide glyph cannot start in the final column; it wraps as one unit. */
test('wide glyph wrapping keeps its continuation on the same row', () => {
  const screen = new Screen(3, 4);
  feedChunks(screen, 'abc音Z');
  assert.equal(screen.text(), 'abc\n音Z\n');
  assert.equal(screen.column, 3);
});

/* Resizing a live PTY changes the model dimensions before the app repaints. */
test('resize preserves intersecting content and clamps cursor state', () => {
  const screen = new Screen(3, 10);
  feedChunks(screen, 'hello\x1b[3;10H');
  screen.resize(2, 6);
  assert.equal(screen.text(), 'hello\n');
  assert.equal(screen.row, 1);
  assert.equal(screen.column, 6);
  screen.resize(4, 14);
  assert.equal(screen.cells.length, 4);
  assert.equal(screen.cells[0].length, 14);
  assert.equal(screen.scrollBottom, 3);
  assert.throws(() => screen.resize(0, 10), RangeError);
});

test('deleting lines shifts only the cursor row through the bottom margin', () => {
  const screen = new Screen(6, 8);
  feedChunks(screen, 'header\x1b[2;1Hone\x1b[3;1Htwo\x1b[4;1Hthree\x1b[5;1Hfour\x1b[6;1Hfooter');
  feedChunks(screen, '\x1b[2;5r\x1b[3;1H\x1b[2M');
  assert.equal(screen.text(), 'header\none\nfour\n\n\nfooter');
});

test('waiters see each synchronized repaint once, regardless of PTY read boundaries', () => {
  const bytes = Buffer.from(
    '\x1b[?2026hnew\x1b[2;1Hready\x1b[?2026l' + '\x1b[?2026h\x1b[Hend\x1b[2;1Hdone \x1b[?2026l',
  );
  for (let split = 0; split <= bytes.length; ++split) {
    const screen = new Screen(2, 10);
    feedChunks(screen, 'old\r\nwait\x1b[H');
    const updates = [];
    const publish = () => updates.push(screen.text());
    screen.feed(bytes.subarray(0, split), publish);
    assert.equal(screen.text(), updates.at(-1) ?? 'old\nwait');
    screen.feed(bytes.subarray(split), publish);
    assert.deepEqual(updates, ['new\nready', 'end\ndone']);
  }
});

test('a queue title above leftover search rows does not confirm an album insert', () => {
  const screen = new Screen(6, 54);
  feedChunks(screen, '\x1b[1;1H┌─ play queue ─┐\x1b[5;1H│  1   ' + FIRST_TRACK + ' │');
  assert.equal(queueRow(screen, 1, FIRST_TRACK), false);
  feedChunks(screen, '\x1b[2;1H│  1   ' + FIRST_TRACK + ' │');
  assert.equal(queueRow(screen, 1, FIRST_TRACK), true);
  assert.equal(queueRow(screen, 2, FIRST_TRACK), false);
});

test('shortcut clicks use terminal columns after a wide label', async () => {
  const screen = new Screen(2, 40);
  feedChunks(screen, '音楽  F2  edit');
  const terminal = {
    screen,
    click: Terminal.prototype.click,
    expect: async text => assert.ok(screen.text().includes(text)),
    send: keys => {
      const column = Number(keys.match(/<0;(\d+);/)[1]) - 1;
      assert.equal(column, 10);
      feedChunks(screen, '\r\neditor');
    },
  };
  await activateShortcut(terminal, 'F2  edit', '', 'editor');
});
