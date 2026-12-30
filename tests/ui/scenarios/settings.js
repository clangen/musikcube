/* Exercise playback and plugin settings independently of library navigation. */
const { DOWN, UP, RIGHT, HOME, END } = require('../support/library');
const { advancedSetting, clickLabel } = require('../support/settings');
const { createServer } = require('node:http');
const { once } = require('node:events');

/* exercise account linking through the real HTTP client without contacting Last.fm. */
async function startLastFmFixture(env) {
  const server = createServer((request, response) => {
    const url = new URL(request.url, 'http://localhost');
    const params = url.searchParams;
    if (url.hostname === 'ws.audioscrobbler.com' && params.get('method') === 'auth.getToken' &&
      /^[0-9a-f]{32}$/.test(params.get('api_sig'))) {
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
  terminal.send('?');
  await terminal.expect('navigate_library ');
  await terminal.expect('/  filter', { timeoutMs: 1500 });
  const listColor = terminal.screen.styles[0][0][0];
  async function filterBy(text) {
    terminal.send('/');
    await terminal.waitFor(() => {
      const { cells, styles } = terminal.screen;
      const row = cells.findIndex(line => line.join('').includes('│search'));
      return row > 0 && styles[row][cells[row].indexOf('│')]?.[0] === listColor;
    }, 'key binding filter focused', 1500);
    terminal.send(text);
  }
  async function focusResults() {
    terminal.send('\r');
    await terminal.waitFor(() => terminal.screen.styles[0][0][0] === listColor,
      'key binding list focused', 1500);
  }

  await filterBy('f5');
  await terminal.waitFor(() => /view_refresh +F5 /.test(terminal.screen.text()) &&
    !terminal.screen.text().includes('navigate_library '), 'filter by displayed key', 1500);
  await focusResults();
  terminal.send('\r');
  await terminal.expect('reassign key binding');
  terminal.send('\x1b[19~');
  await terminal.expect('F8');
  terminal.send('\r');
  await terminal.expect('│f5', { absent: 'view_refresh' });
  terminal.send('\x1b');
  await terminal.expect('navigate_library ', { absent: '│f5' });
  await filterBy('View Refresh');
  await terminal.waitFor(() => /view_refresh +F8 /.test(terminal.screen.text()),
    'find reassigned action by name', 1500);
  await focusResults();
  terminal.send('\x1b[3~');
  await terminal.expect("reset the key binding for 'view_refresh'");
  terminal.send('\r');
  await terminal.waitFor(() => /view_refresh +F5 /.test(terminal.screen.text()),
    'reset the filtered binding', 1500);
  terminal.send('\x1b');
  await terminal.expect('navigate_library ', { absent: 'view_refresh' });

  async function editLibraryBinding() {
    const row = terminal.screen.text().split('\n').findIndex(line => line.includes('navigate_library '));
    terminal.send(HOME + DOWN.repeat(row - 1) + '\r');
    await terminal.expect('reassign key binding');
  }

  await editLibraryBinding();
  const f5 = '\x1b[15~';
  terminal.send(f5);
  await terminal.expect('F5', { absent: 'KEY_F(5)', timeoutMs: 1500 });
  terminal.send('\r');
  await terminal.expect("conflict with 'view_refresh'", { absent: 'KEY_F(5)', timeoutMs: 1500 });
  terminal.send('\r');
  await terminal.waitFor(() => /navigate_library +F5 /.test(terminal.screen.text()),
    'saved F5 binding', 1500);
  terminal.send(f5);
  await terminal.expect('b  browse', { absent: 'navigate_library ' });

  terminal.send('?');
  await terminal.expect('navigate_library ');
  await editLibraryBinding();
  terminal.send('\x1b[');
  await terminal.expect('M-[', { timeoutMs: 1500 });
  terminal.send('\x1b[1;9A');
  await terminal.expect('Super+Up', { timeoutMs: 1500 });
  terminal.send('\x1b[115;10u');
  await terminal.expect('Super+Shift+s', { timeoutMs: 1500 });
  const superS = '\x1b[115;9u';
  terminal.send(superS);
  await terminal.expect('Super+s', { timeoutMs: 1500 });
  terminal.send('\r');
  await terminal.expect('Super+s', { absent: 'reassign key binding' });
  terminal.send(superS);
  await terminal.expect('b  browse', { absent: 'navigate_library ' });
}

async function checkSettingsGroups(terminal, hasServer) {
  await terminal.waitFor(() => {
    const rows = terminal.screen.cells;
    const middle = Math.floor(terminal.screen.columns / 2);
    const left = rows.map(row => row.slice(0, middle).join('').trimEnd());
    const right = rows.map(row => row.slice(middle).join('').trimEnd());
    const start = left.indexOf(' > configure local library');
    if (start < 0) return false;
    const matches = (column, labels) => labels.every((label, i) =>
      label ? column[start + i]?.startsWith(label) : column[start + i] === '');
    return matches(left, [
      ' > configure local library', ...(hasServer ? [' > configure local server'] : []),
      ' > configure remote libraries', '',
      ' > output driver:', ' > output device:', ' > preamp and replaygain', ' > playback mode:', '',
      ' > locale:', ' > key bindings', ' > last.fm',
    ]) && matches(right.map(label => label.replace(/^\[[ x]\] /, '')), [
      '> color theme:', 'degrade to 256 color palette', 'transparent background', '',
      'save session on exit', '',
      '> configure plugins', '> advanced settings', '',
      ...(right.includes('> check for updates now') ? ['> check for updates now'] : []),
    ]);
  }, 'settings grouped in visual order with one row between groups', 1500);
}

async function checkLocalLibrary(terminal) {
  const open = async () => {
    await clickLabel(terminal, '> configure local library');
    await terminal.expect('music paths');
    await terminal.expect('M-s  save');
  };
  const close = () => terminal.expect('musikcube version', { absent: 'M-s  save' });
  const pathRow = () => {
    const rows = terminal.screen.text().split('\n');
    const y = rows.findIndex(row => row.includes('music paths'));
    return y < 0 ? undefined : rows[y + 1]?.match(/│([^│]*)││\s*$/)?.[1].trim();
  };
  const expectLayout = (columns, wrapped) => terminal.waitFor(() => {
    const rows = terminal.screen.text().split('\n');
    const title = rows.find(row => row.includes('─ configure local library '));
    const add = rows.findIndex(row => row.includes('SPACE  add'));
    const save = rows.findIndex(row => row.includes('M-s  save'));
    return title?.[1] === '┌' && title[columns - 2] === '┐' &&
      add > 0 && rows[add - 1].slice(1, columns - 1) === '│' + ' '.repeat(columns - 4) + '│' &&
      save === add + (wrapped ? 1 : 0) && pathRow();
  }, `local library frame and shortcut spacing at ${columns} columns`);

  await open();
  await expectLayout(140, false);
  const original = pathRow();
  const hasDaemon = terminal.screen.text().includes('local via daemon');
  await terminal.resize(12, 54);
  await expectLayout(54, true);
  /* the daemon checkbox leaves a single visible row in the browser. */
  if (hasDaemon) {
    const expectFolder = folder => terminal.waitFor(() => {
      const rows = terminal.screen.text().split('\n');
      const browse = rows.findIndex(row => row.includes('─ browse '));
      return browse >= 0 && rows[browse + 1]?.includes('│' + folder + ' ');
    }, `fixture folder ${folder} visible after scrolling`, 1500);
    terminal.send(DOWN);
    await expectFolder('media');
    terminal.send(DOWN);
    await expectFolder('musikcube');
    terminal.send(UP);
    await expectFolder('media');
  }
  await terminal.resize(28, 140);
  await expectLayout(140, false);
  await clickLabel(terminal, 'Del  remove');
  await terminal.waitFor(() => pathRow() === '', 'staged path removal');
  await clickLabel(terminal, 'sync metadata on startup');
  await terminal.expect('[x] sync metadata on startup');
  terminal.send('\x1b');
  await close();

  await open();
  await terminal.waitFor(() => pathRow() === original, 'restored music path after cancel');
  await terminal.expect('[ ] sync metadata on startup');
  await clickLabel(terminal, 'show dotfiles');
  await terminal.expect('[x] show dotfiles');
  await clickLabel(terminal, 'M-s  save');
  await close();

  await open();
  await terminal.expect('[x] show dotfiles');
  await clickLabel(terminal, 'ESC  cancel');
  await close();
}

async function checkSettings(terminal, { staged, hasServer }) {
  if (!terminal.isConpty) {
    await checkKeyBindings(terminal);
  }
  const equalizer = staged.some(name => /^(?:lib)?supereqdsp\./.test(name));
  if (equalizer) {
    terminal.send('\x05');
    await terminal.expect('frequency bands');
    terminal.send('\t' + RIGHT);
    await terminal.expect('1 dB');
    terminal.send('z');
    await terminal.expect('frequency bands', { absent: '1 dB' });
    terminal.send('\x1b');
    await terminal.expect('playback is stopped', { absent: 'frequency bands' });
  }
  const nullPlugin = staged.find(name => /^(?:lib)?nullout\./.test(name));
  if (nullPlugin) {
    const expectSpectrumBackground = color => terminal.waitFor(() =>
      terminal.screen.cells.at(-2).some((cell, x) =>
        cell === '▆' && terminal.screen.styles.at(-2)[x]?.[1] === color),
      'spectrum background ' + color, 1500);
    terminal.send('v');
    await terminal.expect('integrated', { timeoutMs: 1500 });
    terminal.send('\r');
    await terminal.expect('1 Spectrum', { absent: 'visualizers' });
    await terminal.waitFor(() => {
      const bar = terminal.screen.cells.at(-1).join('');
      return ['1 Spectrum', '1-5  view', 'h  hide', 'ESC  close'].every(label => bar.includes(label)) &&
        !bar.includes('quit') && !bar.includes('library');
    }, 'visualizer controls and mode in the command bar', 1500);
    if (!terminal.isConpty) {
      await expectSpectrumBackground('#171717');
    }
    await clickLabel(terminal, '1-5  view');
    await terminal.expect('2 Ridgeline');
    terminal.send(RIGHT);
    await terminal.expect('3 Phosphor');
    terminal.send('4');
    await terminal.expect('4 Nightfall');
    await terminal.resize(28, 140);
    await terminal.waitFor(() => terminal.screen.text().split('\n')[27]?.includes('4 Nightfall'),
      'visualizer command bar after resizing');
    terminal.send('5');
    await terminal.expect('5 Galleria');
    if (equalizer) {
      terminal.send('\x05');
      await terminal.expect('frequency bands');
      terminal.send('\x1b');
      await terminal.expect('5 Galleria', { absent: 'frequency bands' });
    }
    await clickLabel(terminal, 'h  hide');
    await terminal.waitFor(() => !terminal.screen.text().includes('5 Galleria') &&
      !terminal.screen.text().includes('ESC  close'), 'full-screen visualizer');
    terminal.send('h');
    await terminal.expect('5 Galleria');
    await clickLabel(terminal, 'ESC  close');
    await terminal.expect('playback is stopped', { absent: '5 Galleria' });
    terminal.send('V');
    await terminal.expect('5 Galleria', { absent: 'visualizers' });
    terminal.send('`');
    await terminal.expect('debug logs', { absent: '5 Galleria', timeoutMs: 1500 });
    terminal.send('V');
    await terminal.expect('5 Galleria', { absent: 'debug logs' });
    terminal.send('\x1b');
    await terminal.expect('debug logs', { absent: '5 Galleria' });
    terminal.send('V');
    await terminal.expect('5 Galleria', { absent: 'debug logs' });
    terminal.send('v');
    await terminal.waitFor(() => terminal.screen.text().includes('debug logs') &&
      !terminal.screen.text().includes('▀') &&
      terminal.screen.text().split('\n')[27]?.includes('^D  quit'),
      'console and command bar restored after closing Galleria');
    terminal.send('s');
    await terminal.expect('output driver: Null');
    await checkSettingsGroups(terminal, hasServer);
    await checkLocalLibrary(terminal);
    await clickLabel(terminal, 'playback mode: gapless');
    await terminal.expect('crossfade');
    terminal.send(DOWN + '\r');
    await terminal.expect('playback mode: crossfade');
    terminal.send('\x1b[Z\r');
    await terminal.expect('preamp gain (dB):');
    await terminal.expect('replaygain: disabled');
    terminal.send('\t\r');
    await terminal.expect('replaygain mode');
    terminal.send(DOWN + '\r');
    await terminal.expect('replaygain: track');
    terminal.send('\x1b');
    await terminal.expect('playback mode: crossfade', { absent: 'preamp gain (dB):' });
    if (hasServer) {
      await clickLabel(terminal, '> configure local server');
      await terminal.expect('audio streaming enabled');
      terminal.send('\x1b');
      await terminal.expect('playback mode: crossfade', { absent: 'audio streaming enabled' });
    }

    await clickLabel(terminal, 'configure plugins');
    const codec = staged.find(name => /^(?:lib)?gmedecoder\./.test(name));
    const pluginRows = () => terminal.screen.text().split('\n').filter(row => row.includes('[v'));
    await terminal.waitFor(() => {
      const rows = pluginRows();
      return rows.some(row => row.includes(`Null Output (${nullPlugin})`)) &&
        (!codec || rows.some(row => row.includes(`GME decoder (${codec})`)));
    }, 'versioned plugin rows for the staged output and decoder');
    const plugins = pluginRows();
    /* the decoder and indexer are one plugin with one enabled setting. */
    if (codec) {
      const row = plugins.findIndex(line => line.includes(`(${codec})`));
      if (row < 0 || plugins.filter(line => line.includes('GME decoder')).length !== 1) {
        throw new Error('Expected one combined GME plugin row');
      }
      await terminal.expect(`[x] GME decoder (${codec})`);
      terminal.send(HOME + DOWN.repeat(row) + ' ');
      await terminal.expect(`[ ] GME decoder (${codec})`);
      terminal.send(' ');
      await terminal.expect(`[x] GME decoder (${codec})`);
    }
    const nullRow = plugins.findIndex(row => row.includes('Null Output'));
    terminal.send(HOME + DOWN.repeat(nullRow) + '\r');
    /* C null output intentionally has no settings schema. its row must remain
    configurable through the catalog without inventing a sample-rate setting. */
    await terminal.expect('does not provide any configurable settings.');
    terminal.send('\r');
    await terminal.waitFor(() => {
      const text = terminal.screen.text();
      return !text.includes('no configuration') && text.split('\n').some(
        row => row.includes('Null Output') && row.includes('[v'));
    }, 'plugin list restored after dismissing no-schema dialog');
    terminal.send('\x1b');
    /* the driver and catalog now share a display name; use the binary name
    to distinguish the closed plugin overlay from the settings underneath. */
    await terminal.expect('configure plugins', { absent: `(${nullPlugin})` });

    terminal.send('\t\r');
    const black = () => advancedSetting(terminal.screen, 'VisualizerBlackBackground');
    await terminal.waitFor(() => black()?.value === 'false', 'visualizer follows the standard background');
    terminal.send(HOME + DOWN.repeat(black().index) + '\r');
    await terminal.waitFor(() => terminal.screen.text().split('\n').some(row => /│ true\s+│/.test(row)),
      'visualizer background choices');
    terminal.send(END + '\r');
    await terminal.waitFor(() => black()?.value === 'true', 'black visualizer background enabled');
    const duration = () => advancedSetting(terminal.screen, 'CrossfadeDurationMs');
    await terminal.waitFor(() => duration()?.value === '1500', 'default crossfade duration', 1500);
    if (!terminal.isConpty) {
      terminal.send(HOME + DOWN.repeat(duration().index) + '\r');
      await terminal.expect('CrossfadeDurationMs (1 - 65535)');
      terminal.send(END + '\x7f'.repeat(4) + '750\r');
      await terminal.waitFor(() => duration()?.value === '750', 'saved crossfade duration', 1500);
    }
    if (process.platform !== 'win32') {
      const interval = () => advancedSetting(terminal.screen, 'DaemonRescanIntervalSeconds')?.value;
      const path = '/tmp/musikcubed override';
      terminal.send(END);
      const settingValue = () => advancedSetting(terminal.screen, 'DaemonExecutablePath')?.value;
      await terminal.waitFor(() => settingValue() === '', 'empty daemon executable override');
      await terminal.waitFor(() => interval() === '0', 'disabled periodic daemon scans');
      terminal.send(UP + '\r');
      await terminal.expect('DaemonRescanIntervalSeconds', { absent: 'DaemonExecutablePath' });
      terminal.send(END + '\x7f300\r');
      await terminal.waitFor(() => interval() === '300', 'saved daemon scan interval');
      terminal.send(END + '\r' + path + '\r');
      await terminal.waitFor(() => settingValue() === path, 'saved daemon executable override');
      terminal.send('\r' + END + '\x7f'.repeat(path.length) + '\r');
      await terminal.waitFor(() => settingValue() === '', 'cleared daemon executable override');
    }
    terminal.send('\x1b');
    await terminal.expect('configure plugins', { absent: 'AutoHideCommandBar' });

    terminal.send('V');
    await terminal.expect('5 Galleria');
    terminal.send('1');
    await terminal.expect('1 Spectrum');
    if (!terminal.isConpty) {
      await expectSpectrumBackground('rgb(0,0,0)');
    }
    terminal.send('q');
    await terminal.expect('configure plugins', { absent: '1 Spectrum' });

    await clickLabel(terminal, '> last.fm');
    await terminal.expect('no last.fm account registered');
    if (!terminal.isConpty) {
      terminal.send('\r');
      await terminal.expect('fixture-link-token', { timeoutMs: 2000 });
    }
    terminal.send('\x1b');
    await terminal.expect('configure plugins', { absent: 'last.fm registration' });
  }
}

module.exports = { checkSettings, startLastFmFixture };

if (require.main === module) require('../support/run-scenario').run('settings');
