/* Exercise playback and plugin settings independently of library navigation. */
const { DOWN, UP, RIGHT, HOME, END } = require('../support/library');
const { advancedSetting } = require('../support/settings');
const { createServer } = require('node:http');
const { once } = require('node:events');

/* exercise account linking through the real HTTP client without contacting Last.fm. */
async function startLastFmFixture(env) {
  const server = createServer((request, response) => {
    const url = new URL(request.url, 'http://localhost');
    const params = url.searchParams;
    if (
      url.hostname === 'ws.audioscrobbler.com' &&
      params.get('method') === 'auth.getToken' &&
      /^[0-9a-f]{32}$/.test(params.get('api_sig'))
    ) {
      response.end(JSON.stringify({ token: 'fixture-link-token' }));
    } else {
      response.writeHead(400).end();
    }
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  env.http_proxy = 'http://127.0.0.1:' + server.address().port;
  env.no_proxy = '127.0.0.1,localhost';
  return server;
}

async function checkKeyBindings(terminal) {
  await terminal.press('?', 'navigate_library ');
  await terminal.expect('/  filter');
  const listColor = terminal.screen.styles[0][0][0];
  async function filterBy(text) {
    terminal.send('/');
    await terminal.waitFor(() => {
      const { cells, styles } = terminal.screen;
      const row = cells.findIndex(line => line.join('').includes('│search'));
      return row > 0 && styles[row][cells[row].indexOf('│')]?.[0] === listColor;
    }, 'key binding filter focused');
    terminal.send(text);
  }
  async function focusResults() {
    terminal.send('\r');
    await terminal.waitFor(
      () => terminal.screen.styles[0][0][0] === listColor,
      'key binding list focused',
    );
  }

  await filterBy('f5');
  await terminal.waitFor(
    () =>
      /view_refresh +F5 /.test(terminal.screen.text()) &&
      !terminal.screen.text().includes('navigate_library '),
    'filter by displayed key',
  );
  await focusResults();
  await terminal.press('\r', 'reassign key binding');
  await terminal.press('\x1b[19~', 'F8');
  await terminal.press('\r', '│f5', { absent: 'view_refresh' });
  await terminal.press('\x1b', 'navigate_library ', { absent: '│f5' });
  await filterBy('View Refresh');
  await terminal.waitFor(
    () => /view_refresh +F8 /.test(terminal.screen.text()),
    'find reassigned action by name',
  );
  await focusResults();
  await terminal.press('\x1b[3~', "reset the key binding for 'view_refresh'");
  terminal.send('\r');
  await terminal.waitFor(
    () => /view_refresh +F5 /.test(terminal.screen.text()),
    'reset the filtered binding',
  );
  await terminal.press('\x1b', 'navigate_library ', { absent: 'view_refresh' });

  async function editLibraryBinding() {
    const row = terminal.screen
      .text()
      .split('\n')
      .findIndex(line => line.includes('navigate_library '));
    await terminal.press(HOME + DOWN.repeat(row - 1) + '\r', 'reassign key binding');
  }

  await editLibraryBinding();
  const f5 = '\x1b[15~';
  await terminal.press(f5, 'F5', { absent: 'KEY_F(5)' });
  await terminal.press('\r', "conflict with 'view_refresh'", { absent: 'KEY_F(5)' });
  terminal.send('\r');
  await terminal.waitFor(
    () => /navigate_library +F5 /.test(terminal.screen.text()),
    'saved F5 binding',
  );
  await terminal.press(f5, 'b  browse', { absent: 'navigate_library ' });

  await terminal.press('?', 'navigate_library ');
  await editLibraryBinding();
  await terminal.press('\x1b[', 'M-[');
  await terminal.press('\x1b[1;9A', 'Super+Up');
  await terminal.press('\x1b[115;10u', 'Super+Shift+s');
  const superS = '\x1b[115;9u';
  await terminal.press(superS, 'Super+s');
  await terminal.press('\r', 'Super+s', { absent: 'reassign key binding' });
  await terminal.press(superS, 'b  browse', { absent: 'navigate_library ' });
}

async function checkSettingsGroups(terminal, hasServer) {
  await terminal.waitFor(() => {
    const rows = terminal.screen.cells;
    const middle = Math.floor(terminal.screen.columns / 2);
    const left = rows.map(row => row.slice(0, middle).join('').trimEnd());
    const right = rows.map(row => row.slice(middle).join('').trimEnd());
    const start = left.indexOf(' > configure local libraries');
    if (start < 0) return false;
    const matches = (column, labels) =>
      labels.every((label, i) =>
        label ? column[start + i]?.startsWith(label) : column[start + i] === '',
      );
    return (
      matches(left, [
        ' > configure local libraries',
        ...(hasServer ? [' > configure local server'] : []),
        ' > configure remote libraries',
        '',
        ' > output driver:',
        ' > output device:',
        ' > preamp and replaygain',
        ' > playback mode:',
        '',
        ' > locale:',
        ' > key bindings',
        ' > last.fm',
      ]) &&
      matches(
        right.map(label => label.replace(/^\[[ x]\] /, '')),
        [
          '> color theme:',
          'degrade to 256 color palette',
          'transparent background',
          '',
          'save session on exit',
          '',
          '> configure plugins',
          '> advanced settings',
          '',
          ...(right.includes('> check for updates now') ? ['> check for updates now'] : []),
        ],
      )
    );
  }, 'settings grouped in visual order with one row between groups');
}

async function checkLocalLibrary(terminal) {
  const open = async () => {
    await terminal.click('> configure local libraries');
    await terminal.expect(['> local library (default)', 'c  choose library'], {
      absent: ['[l]', '[c]'],
    });
    await terminal.expect('music paths');
    await terminal.expect('M-s  save');
  };
  const close = async () => {
    await terminal.expect('musikcube version', { absent: 'local library (default)' });
  };
  const pathRow = () => {
    const rows = terminal.screen.text().split('\n');
    const y = rows.findIndex(row => row.includes('music paths'));
    return y < 0 ? undefined : rows[y + 1]?.match(/│([^│]*)││\s*$/)?.[1].trim();
  };
  const layoutFits = (columns, wrapped) => {
    const rows = terminal.screen.text().split('\n');
    const title = rows.find(row => row.includes('─ configure local libraries '));
    const add = rows.findIndex(row => row.includes('SPACE  add'));
    const save = rows.findIndex(row => row.includes('M-s  save'));
    return (
      title?.[1] === '┌' &&
      title[columns - 2] === '┐' &&
      add > 0 &&
      (wrapped || rows[add - 1].slice(1, columns - 1) === '│' + ' '.repeat(columns - 4) + '│') &&
      save === add + (wrapped ? 1 : 0) &&
      pathRow()
    );
  };

  await open();
  await terminal.waitFor(() => layoutFits(140, false), 'local library frame and shortcuts');
  await terminal.click('c  choose library');
  const defaultRow = '│ local library (default)';
  await terminal.expect(defaultRow);
  await terminal.press('\r', '> local library (default)', { absent: defaultRow });
  const original = pathRow();
  const hasDaemon = terminal.screen.text().includes('local via daemon');
  /* the daemon checkbox leaves a single visible row in the browser. */
  await terminal.resize(12, 54, () => layoutFits(54, true), 'local library with wrapped shortcuts');
  if (hasDaemon) {
    const expectFolder = folder =>
      terminal.waitFor(() => {
        const rows = terminal.screen.text().split('\n');
        const browse = rows.findIndex(row => row.includes('─ browse '));
        return browse >= 0 && rows[browse + 1]?.includes('│' + folder + ' ');
      }, `fixture folder ${folder} visible after scrolling`);
    terminal.send(DOWN);
    await expectFolder('media');
    terminal.send(DOWN);
    await expectFolder('musikcube');
    terminal.send(UP);
    await expectFolder('media');
  }
  await terminal.resize(
    28,
    140,
    () => layoutFits(140, false),
    'local library with one shortcut row',
  );
  await terminal.click('Del  remove');
  await terminal.waitFor(() => pathRow() === '', 'staged path removal');
  const sync = 'sync metadata on startup';
  const checked = terminal.screen.text().includes('[x] ' + sync);
  await terminal.click(sync);
  await terminal.expect((checked ? '[ ] ' : '[x] ') + sync);
  terminal.send('\x1b');
  await close();

  await open();
  await terminal.waitFor(() => pathRow() === original, 'restored music path after cancel');
  await terminal.expect((checked ? '[x] ' : '[ ] ') + sync);
  await terminal.click('show dotfiles');
  await terminal.expect('[x] show dotfiles');
  await terminal.click('M-s  save');
  await close();

  await open();
  await terminal.expect('[x] show dotfiles');
  await terminal.click('ESC  cancel');
  await close();
}

async function checkSettings(terminal, { staged, hasServer }) {
  if (!terminal.isConpty) {
    await checkKeyBindings(terminal);
  }
  const equalizer = staged.some(name => /^(?:lib)?supereqdsp\./.test(name));
  if (equalizer) {
    await terminal.press('\x05', 'frequency bands');
    await terminal.press('\t' + RIGHT, '1 dB');
    await terminal.press('z', 'frequency bands', { absent: '1 dB' });
    await terminal.press('\x1b', 'playback is stopped', { absent: 'frequency bands' });
  }
  const nullPlugin = staged.find(name => /^(?:lib)?nullout\./.test(name));
  if (nullPlugin) {
    const expectSpectrumBackground = color =>
      terminal.waitFor(
        () =>
          terminal.screen.cells
            .at(-2)
            .some((cell, x) => cell === '▆' && terminal.screen.styles.at(-2)[x]?.[1] === color),
        'spectrum background ' + color,
      );
    await terminal.press('v', 'integrated');
    await terminal.press('\r', '1 Spectrum', { absent: 'visualizers' });
    await terminal.waitFor(() => {
      const bar = terminal.screen.cells.at(-1).join('');
      return (
        ['1 Spectrum', '1-5  view', 'h  hide', 'ESC  close'].every(label => bar.includes(label)) &&
        !bar.includes('quit') &&
        !bar.includes('library')
      );
    }, 'visualizer controls and mode in the command bar');
    if (!terminal.isConpty) {
      await expectSpectrumBackground('#171717');
    }
    await terminal.click('1-5  view');
    await terminal.expect('2 Ridgeline');
    await terminal.press(RIGHT, '3 Phosphor');
    await terminal.press('4', '4 Nightfall');
    await terminal.resize(
      28,
      140,
      () => terminal.screen.text().split('\n')[27]?.includes('4 Nightfall'),
      'visualizer command bar after resizing',
    );
    await terminal.press('5', '5 Galleria');
    if (equalizer) {
      await terminal.press('\x05', 'frequency bands');
      await terminal.press('\x1b', '5 Galleria', { absent: 'frequency bands' });
    }
    await terminal.click('h  hide');
    await terminal.waitFor(
      () =>
        !terminal.screen.text().includes('5 Galleria') &&
        !terminal.screen.text().includes('ESC  close'),
      'full-screen visualizer',
    );
    await terminal.press('h', '5 Galleria');
    await terminal.click('ESC  close');
    await terminal.expect('playback is stopped', { absent: '5 Galleria' });
    await terminal.press('V', '5 Galleria', { absent: 'visualizers' });
    await terminal.press('`', 'debug logs', { absent: '5 Galleria' });
    await terminal.press('V', '5 Galleria', { absent: 'debug logs' });
    await terminal.press('\x1b', 'debug logs', { absent: '5 Galleria' });
    await terminal.press('V', '5 Galleria', { absent: 'debug logs' });
    terminal.send('v');
    await terminal.waitFor(
      () =>
        terminal.screen.text().includes('debug logs') &&
        !terminal.screen.text().includes('▀') &&
        terminal.screen.text().split('\n')[27]?.includes('^D  quit'),
      'console and command bar restored after closing Galleria',
    );
    await terminal.press('s', 'output driver: Null');
    await checkSettingsGroups(terminal, hasServer);
    await checkLocalLibrary(terminal);
    await terminal.click('playback mode: gapless');
    await terminal.expect('crossfade');
    await terminal.press(DOWN + '\r', 'playback mode: crossfade');
    await terminal.press('\x1b[Z\r', 'preamp gain (dB):');
    await terminal.expect('replaygain: disabled');
    await terminal.press('\t\r', 'replaygain mode');
    await terminal.press(DOWN + '\r', 'replaygain: track');
    await terminal.press('\x1b', 'playback mode: crossfade', { absent: 'preamp gain (dB):' });
    if (hasServer) {
      await terminal.click('> configure local server');
      await terminal.expect('audio streaming enabled');
      await terminal.press('\x1b', 'playback mode: crossfade', {
        absent: 'audio streaming enabled',
      });
    }

    await terminal.click('configure plugins');
    const codec = staged.find(name => /^(?:lib)?gmedecoder\./.test(name));
    const pluginRows = () =>
      terminal.screen
        .text()
        .split('\n')
        .filter(row => row.includes('[v'));
    await terminal.waitFor(() => {
      const rows = pluginRows();
      return (
        rows.some(row => row.includes(`Null Output (${nullPlugin})`)) &&
        (!codec || rows.some(row => row.includes(`GME decoder (${codec})`)))
      );
    }, 'versioned plugin rows for the staged output and decoder');
    const plugins = pluginRows();
    /* the decoder and indexer are one plugin with one enabled setting. */
    if (codec) {
      const row = plugins.findIndex(line => line.includes(`(${codec})`));
      if (row < 0 || plugins.filter(line => line.includes('GME decoder')).length !== 1) {
        throw new Error('Expected one combined GME plugin row');
      }
      await terminal.expect(`[x] GME decoder (${codec})`);
      await terminal.press(HOME + DOWN.repeat(row) + ' ', `[ ] GME decoder (${codec})`);
      await terminal.press(' ', `[x] GME decoder (${codec})`);
    }
    const nullRow = plugins.findIndex(row => row.includes('Null Output'));
    terminal.send(HOME + DOWN.repeat(nullRow) + '\r');
    /* C null output intentionally has no settings schema. its row must remain
    configurable through the catalog without inventing a sample-rate setting. */
    await terminal.expect('does not provide any configurable settings.');
    terminal.send('\r');
    await terminal.waitFor(() => {
      const text = terminal.screen.text();
      return (
        !text.includes('no configuration') &&
        text.split('\n').some(row => row.includes('Null Output') && row.includes('[v'))
      );
    }, 'plugin list restored after dismissing no-schema dialog');
    terminal.send('\x1b');
    /* the driver and catalog now share a display name; use the binary name
    to distinguish the closed plugin overlay from the settings underneath. */
    await terminal.expect('configure plugins', { absent: `(${nullPlugin})` });

    terminal.send('\t\r');
    const black = () => advancedSetting(terminal.screen, 'VisualizerBlackBackground');
    await terminal.waitFor(
      () => black()?.value === 'false',
      'visualizer follows the standard background',
    );
    terminal.send(HOME + DOWN.repeat(black().index) + '\r');
    await terminal.waitFor(
      () =>
        terminal.screen
          .text()
          .split('\n')
          .some(row => /│ true\s+│/.test(row)),
      'visualizer background choices',
    );
    terminal.send(END + '\r');
    await terminal.waitFor(() => black()?.value === 'true', 'black visualizer background enabled');
    const duration = () => advancedSetting(terminal.screen, 'CrossfadeDurationMs');
    await terminal.waitFor(() => duration()?.value === '1500', 'default crossfade duration');
    if (!terminal.isConpty) {
      await terminal.press(
        HOME + DOWN.repeat(duration().index) + '\r',
        'CrossfadeDurationMs (1 - 65535)',
      );
      terminal.send(END + '\x7f'.repeat(4) + '750\r');
      await terminal.waitFor(() => duration()?.value === '750', 'saved crossfade duration');
    }
    if (process.platform !== 'win32') {
      const interval = () => advancedSetting(terminal.screen, 'DaemonRescanIntervalSeconds')?.value;
      const path = '/tmp/musikcubed override';
      terminal.send(END);
      const settingValue = () => advancedSetting(terminal.screen, 'DaemonExecutablePath')?.value;
      await terminal.waitFor(() => settingValue() === '', 'empty daemon executable override');
      await terminal.waitFor(() => interval() === '0', 'disabled periodic daemon scans');
      await terminal.press(UP + '\r', 'DaemonRescanIntervalSeconds', {
        absent: 'DaemonExecutablePath',
      });
      terminal.send(END + '\x7f300\r');
      await terminal.waitFor(() => interval() === '300', 'saved daemon scan interval');
      terminal.send(END + '\r' + path + '\r');
      await terminal.waitFor(() => settingValue() === path, 'saved daemon executable override');
      terminal.send('\r' + END + '\x7f'.repeat(path.length) + '\r');
      await terminal.waitFor(() => settingValue() === '', 'cleared daemon executable override');
    }
    await terminal.press('\x1b', 'configure plugins', { absent: 'AutoHideCommandBar' });

    await terminal.press('V', '5 Galleria');
    await terminal.press('1', '1 Spectrum');
    if (!terminal.isConpty) {
      await expectSpectrumBackground('rgb(0,0,0)');
    }
    await terminal.press('q', 'configure plugins', { absent: '1 Spectrum' });

    await terminal.click('> last.fm');
    await terminal.expect('no last.fm account registered');
    if (!terminal.isConpty) {
      await terminal.press('\r', 'fixture-link-token');
    }
    await terminal.press('\x1b', 'configure plugins', { absent: 'last.fm registration' });
  }
}

module.exports = { checkSettings, startLastFmFixture };

if (require.main === module) require('../support/run-scenario').run('settings');
