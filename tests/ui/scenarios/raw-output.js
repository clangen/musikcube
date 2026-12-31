const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const { Screen } = require('../support/screen');

function render(term, colorterm, mode) {
  const output = execFileSync(process.argv[2], mode === 'native' ? [term] : [term, '--raw'], {
    env: { ...process.env, TERM: term, COLORTERM: colorterm },
    encoding: 'utf8',
  });
  assert(!output.includes('\x1b]4;'), 'palette was rewritten');
  const frames = output.split('\f');
  const screen = new Screen(24, 80);
  const expected = [
    '',
    ' AAAAABBBBBB',
    ' AAA  hi  BB',
    ' CCC  hi  BB',
    ' CCCCCBBBBBB',
    ' CCCCCCCCBBB',
    '  DDD BBBBBB',
    '  DDD BBBBBB',
    '',
    '  DDD BBBBBB',
    '',
  ];
  for (const [i, row] of expected.entries()) {
    const frame = frames[i];
    const raw = mode !== 'native' && row && i !== 7;
    if (raw) {
      assert(
        frame.startsWith('\x1b[?2026h') && frame.endsWith('\x1b[?2026l'),
        term + ' unbalanced update ' + i,
      );
      if (i === 3) {
        assert(frame.startsWith('\x1b[?2026h\x1b7'), 'curses repainted under a moving image');
      }
    } else {
      assert(!frame.includes('?2026'), term + ' unnecessary synchronized update ' + i);
    }
    if (raw && i === 1) {
      /* inspect the placeholder before the raw image covers it. */
      const split = frame.indexOf('\x1b7');
      screen.feed(Buffer.from(frame.slice(0, split)));
      assert.equal(screen.styles[2][1]?.[1], '#000080', 'placeholder follows the theme');
      screen.feed(Buffer.from(frame.slice(split)));
    } else {
      screen.feed(Buffer.from(frame));
    }
    if (i === 7) assert.equal(frame, '', 'flushing twice produced additional output');
    assert.equal(screen.cells[0].join('').trimEnd(), i === 8 ? 'terminal too small' : '');
    assert.equal(screen.cells[3].join('').trimEnd(), row, term + ' frame ' + i);
    if (raw && i === 1) {
      assert.equal(screen.styles[2][1][1], '#000080', 'unpainted background follows the theme');
      assert.equal(screen.styles[2][2][1], 'rgb(0,0,0)', 'explicit black remains black');
      const colors =
        mode === 'rgb' ? ['rgb(249,28,18)', 'rgb(24,32,255)'] : ['rgb(255,0,0)', 'rgb(0,0,255)'];
      assert.deepEqual(screen.styles[3][1].slice(0, 2), colors, term);
    }
    if (raw && i === 6) {
      assert.equal(
        screen.styles[2][2][1],
        '#171717',
        'inherited background after changing the theme',
      );
      assert.equal(screen.styles[2][3][1], 'rgb(0,0,0)', 'explicit black stays opaque');
    }
  }
}

render('xterm-256color', '24bit', 'rgb');
render('xterm-256color', '', 'indexed');
render('xterm-16color', '', 'native');
render('linux', 'truecolor', 'native');

/* use a 256-color curses screen with the framebuffer terminal's
environment. even an inherited truecolor hint must leave curses in
charge. a custom theme reserves part of the usual color cube. */
execFileSync(process.argv[2], ['xterm-256color', '--native-colors'], {
  env: { ...process.env, TERM: 'fbterm', TERM_PROGRAM: '', COLORTERM: 'truecolor' },
});
