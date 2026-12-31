const {
  focusFirstSearchTrack,
  expectSearchFocus,
  expectSelectedSearchTrack,
  selectLibraryTab,
  expectLibraryTab,
  libraryTabSelected,
  DOWN,
  UP,
  FIRST_TRACK,
  SECOND_TRACK,
  SEARCH_INPUT,
} = require('../support/library');

async function checkIntegrated(terminal) {
  const { screen } = terminal;
  await expectLibraryTab(terminal, 'local library');
  const home = screen.cells[0].join('').indexOf('home');
  if (home < 0) throw new Error('expected the home tab beside the local library');
  await focusFirstSearchTrack(terminal);
  await terminal.press('\r', 'playing ' + FIRST_TRACK);
  terminal.send(DOWN);
  await expectSelectedSearchTrack(terminal, SECOND_TRACK);
  const background = screen.styles.at(-2)[0][1];
  await terminal.press('v', 'integrated');
  terminal.send('\r');
  await terminal.waitFor(
    () => terminal.screen.cells.at(-1).includes('▆'),
    'spectrum uses the last row when auto-hide is enabled',
  );
  /* a click where the remote tab used to be must hit the image. */
  const click = '\x1b[<0;' + (home + 1) + ';1';
  terminal.send(click + 'M' + click + 'm');
  await terminal.press('h', '1 Spectrum', { absent: 'visualizers' });
  await expectLibraryTab(terminal, 'local library');

  /* the test tone should light a low band. pausing must release the
  last FFT snapshot so the bars fall, then resume on fresh samples. */
  const lit = () =>
    terminal.screen.styles
      .at(-2)
      .slice(0, 32)
      .some(style => style?.[0] === 'rgb(57,210,114)');
  await terminal.waitFor(lit, 'illuminated spectrum bar');
  if (screen.styles.at(-2)[0][1] !== background) {
    throw new Error('spectrum should keep the library background');
  }
  terminal.send(' ');
  await terminal.waitFor(() => !lit(), 'spectrum decay while paused');
  terminal.send(' ');
  await terminal.waitFor(lit, 'live spectrum after resuming playback');

  async function reopenSpectrum() {
    terminal.send('V');
    await terminal.waitFor(
      () => terminal.screen.cells.at(-1).includes('▆'),
      'full-screen spectrum',
    );
    await terminal.press('h', '1 Spectrum');
  }

  /* preserve the selected result and keyboard focus across a push and pop. */
  await terminal.press('\x1b', SEARCH_INPUT, { absent: '1 Spectrum' });
  await expectSelectedSearchTrack(terminal, SECOND_TRACK);
  terminal.send(UP);
  await expectSelectedSearchTrack(terminal, FIRST_TRACK);

  /* switching search views clears the filter. a temporary layout preserves it. */
  terminal.send('t');
  const focusColor = await expectSearchFocus(terminal);
  await terminal.press('Album 01', '│Album 01');
  terminal.send(DOWN);
  await expectSelectedSearchTrack(terminal, FIRST_TRACK, focusColor);
  await terminal.press('f', '─ genres', { absent: '│Album 01' });
  await terminal.expect(SEARCH_INPUT);
  await terminal.press('Album 02', '│Album 02');
  terminal.send(DOWN);
  await terminal.waitFor(
    () =>
      terminal.screen.cells.some(
        (row, y) =>
          row.join('').includes('─ albums') && terminal.screen.styles[y][0]?.[0] === focusColor,
      ),
    'album results have focus',
  );
  await reopenSpectrum();
  await terminal.press('q', '│Album 02', { absent: '1 Spectrum' });
  await terminal.press('t', 'tracks (sorted by', { absent: '─ genres' });
  await focusFirstSearchTrack(terminal);

  /* a library change replaces the suspended view without closing the visualizer. */
  await reopenSpectrum();
  await selectLibraryTab(terminal, 'home');
  await terminal.expect('1 Spectrum');
  await terminal.press('q', 'could not connect to home', { absent: '1 Spectrum' });
  await reopenSpectrum();
  await selectLibraryTab(terminal, 'local library');
  await terminal.expect('1 Spectrum');
  await terminal.press('\x1b', SEARCH_INPUT, { absent: '1 Spectrum' });
  await terminal.expect(FIRST_TRACK);
  await focusFirstSearchTrack(terminal);

  await reopenSpectrum();
  await terminal.press('5', '5 Galleria');
  await terminal.waitFor(
    () => terminal.screen.cells.at(-2).every(cell => cell === '▀'),
    'Galleria fills the row directly above the shortcuts',
  );
  /* returning to the same dimensions after the warning can leave native
  panels stretched over the shortcuts or the library tabs. */
  const { rows, columns } = screen;
  await terminal.resize(
    6,
    60,
    () => terminal.screen.text().includes('terminal too small'),
    'terminal too small',
  );
  await terminal.resize(
    rows,
    columns,
    () =>
      screen.cells[0].join('').includes('local library') &&
      screen.cells.at(-1).join('').includes('5 Galleria') &&
      screen.cells.slice(1, -1).every(line => line.every(cell => cell === '▀')),
    'Galleria restored between header and shortcuts after the size warning',
  );
  const row = () => JSON.stringify(terminal.screen.styles[5]);
  const first = row();
  await terminal.waitFor(() => row() !== first, 'moving corridor');
  terminal.send('h');
  await terminal.waitFor(
    () => terminal.screen.cells.at(-1).every(cell => cell === '▀'),
    'Galleria extends to the bottom of the terminal',
  );
  terminal.send('\x14');
  await terminal.waitFor(
    () =>
      libraryTabSelected(terminal, 'local library', true) &&
      screen.cells.at(-1).join('').includes('5 Galleria'),
    'Ctrl-T reveals and focuses the tabs',
  );
  terminal.send('\x1b');
  await terminal.waitFor(
    () =>
      screen.cells[0].every(cell => cell === '▀') &&
      screen.cells.at(-1).every(cell => cell === '▀'),
    'Escape restores the full-screen image',
  );
  await terminal.resize(
    22,
    152,
    () =>
      screen.cells.every(line => line.every(cell => cell === '▀')) &&
      (process.platform === 'win32' || terminal.transcript.includes('\x1b[?2026l')),
    'complete Galleria frame after resize',
  );
  await terminal.press('`', 'debug logs', { absent: '▀' });
  terminal.send('V');
  await terminal.waitFor(
    () => terminal.screen.cells.at(-1).every(cell => cell === '▀'),
    'reopening Galleria respects the auto-hide preference',
  );
  /* the driver quits with capture active to exercise cleanup. */
}

module.exports = { checkIntegrated };

if (require.main === module) require('../support/run-scenario').run('visualizer');
