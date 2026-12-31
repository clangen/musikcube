/* Measure track search, filtering, and paging. */
const { performance } = require('node:perf_hooks');
const {
  SEARCH_INPUT,
  expectSearchFocus,
  expectSelectedSearchTrack,
  FILTER,
  FIRST_ALBUM,
  FIRST_TRACK,
  FILTERED_FIRST,
  FILTERED_LAST,
  FIRST_WINDOW_MISS,
  DISTANT_TRACK,
  DOWN,
  UP,
  END,
  HOME,
  PAGE_DOWN,
  DISTANT_PAGE,
} = require('../support/library');

async function checkEditingKeys(terminal) {
  const expectInput = text =>
    terminal.waitFor(
      () => terminal.screen.cells[1].join('').split('│')[1]?.trimEnd() === text,
      'track search input to show ' + text,
    );
  terminal.send('ist\x01Art');
  await expectInput('Artist');
  terminal.send('\x05 001');
  await expectInput('Artist 001');
  terminal.send('\x01é');
  await expectInput('éArtist 001');
  terminal.send('\x15');
  await expectInput('Artist 001');
  terminal.send('\x05\x15');
  await expectInput('search');

  await terminal.press('Album 02', FILTERED_FIRST, { absent: FIRST_TRACK });
  const cursorShows = terminal.screen.cursorShowsAtOrigin;
  terminal.send('\x1b');
  await expectInput('search');
  await expectSelectedSearchTrack(terminal, FIRST_TRACK);
  if (terminal.isConpty && terminal.screen.cursorShowsAtOrigin !== cursorShows) {
    throw new Error('Escape moved the visible search cursor to the first screen cell');
  }
  terminal.send(HOME + UP);
  await expectSearchFocus(terminal);
}

async function checkSearch(terminal, { pilot, windows, cache, openSearch, capture }) {
  const ready = terminal.processStats();
  let started = performance.now();
  await terminal.press(openSearch, pilot ? 'search' : SEARCH_INPUT);
  await terminal.expect(FIRST_TRACK);
  const openMs = performance.now() - started;
  if (!pilot) await terminal.expect(`${FIRST_ALBUM} - 0:10`);
  await capture('01-search', `${FIRST_ALBUM} - Track 08`);

  if (!pilot) await checkEditingKeys(terminal);

  /* Filter to a different album and scroll beyond the first viewport. */
  started = performance.now();
  await terminal.press(FILTER, FILTERED_FIRST, { absent: FIRST_TRACK });
  const filterMs = performance.now() - started;
  if (terminal.screen.text().includes(FILTERED_LAST)) {
    throw new Error('The last result already fits in the viewport');
  }
  await capture('02-filtered', `${FILTER} - Track 08`);

  started = performance.now();
  await terminal.press(DOWN + END, FILTERED_LAST, { absent: FILTERED_FIRST });
  const scrollMs = performance.now() - started;
  await capture('03-scrolled', FILTERED_LAST);

  const result = { openMs, filterMs, scrollMs };
  if (windows) {
    /* Widen the filter and verify whether Page Down uses a prefetched page. */
    await terminal.press(HOME + UP + '\x7f'.repeat(3), FIRST_TRACK, { absent: FILTERED_LAST });
    if (pilot && cache.prefetch) await terminal.expect('adjacent page ready');
    started = performance.now();
    await terminal.press(DOWN + PAGE_DOWN, FIRST_WINDOW_MISS, { absent: FIRST_TRACK });
    result.nextMs = performance.now() - started;
    if (pilot) await terminal.expect(cache.prefetch ? 'cache hit' : 'cache miss');

    started = performance.now();
    await terminal.press(HOME, FIRST_TRACK);
    result.warmMs = performance.now() - started;

    started = performance.now();
    await terminal.press(END, DISTANT_TRACK);
    result.jumpMs = performance.now() - started;
    if (pilot && cache.prefetch < DISTANT_PAGE) await terminal.expect('cache miss');
  }

  const finished = terminal.processStats();
  if (finished) {
    result.peakRssKiB = finished.peakRssKiB;
    if (finished.cpuTicks !== undefined) {
      result.cpuTicks = finished.cpuTicks - ready.cpuTicks;
      result.totalCpuTicks = finished.cpuTicks;
    } else {
      result.cpuMs = finished.cpuMs - ready.cpuMs;
      result.totalCpuMs = finished.cpuMs;
    }
  }
  if (pilot && windows) {
    await terminal.press(HOME + 'j\r', `Selected track: ${FIRST_ALBUM} - Track 02`);
  }
  return result;
}

async function checkSortOrder(terminal) {
  await terminal.press('\x1bs', 'select sort order');
  await terminal.press(DOWN + '\r', 'tracks (sorted by track title)', {
    absent: 'select sort order',
  });
}

module.exports = { checkSearch, checkSortOrder };

if (require.main === module) require('../support/run-scenario').run('search');
