/* Exercise playback and plugin settings independently of library navigation. */
const { DOWN, RIGHT, HOME, END } = require('../support/library');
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

async function checkSettings(terminal, { staged, hasServer }) {
  if (!terminal.isConpty) {
    await checkKeyBindings(terminal);
  }
  if (staged.some(name => /^(?:lib)?supereqdsp\./.test(name))) {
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
    terminal.send('v');
    await terminal.expect('no visualizers found!');
    terminal.send('\r');
    await terminal.expect('playback is stopped', { absent: 'no visualizers found!' });
    await terminal.resize(28, 140);
    await terminal.waitFor(() => terminal.screen.text().split('\n')[27]?.includes('^D  quit'),
      'redrawn command bar after resizing');
    terminal.send('s');
    await terminal.expect('output driver: Null');
    const clickLabel = async label => {
      await terminal.expect(label);
      const rows = terminal.screen.text().split('\n');
      const y = rows.findIndex(row => row.includes(label));
      const x = rows[y].indexOf(label);
      const click = `\x1b[<0;${x + 1};${y + 1}`;
      terminal.send(click + 'M' + click + 'm');
    };
    await clickLabel('playback mode: gapless');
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
      await terminal.expect('server setup');
      terminal.send('\t'.repeat(5) + '\r');
      await terminal.expect('audio streaming enabled');
      terminal.send('\x1b');
      await terminal.expect('playback mode: crossfade', { absent: 'audio streaming enabled' });
    }

    await terminal.expect('configure plugins');
    terminal.send('\t'.repeat(hasServer ? 7 : 11) + '\r');
    await terminal.expect('Null Output');
    /* a PTY update may end midway through the name; wait for its whole row
    before deriving a navigation index from the rendered plugin list. */
    await terminal.waitFor(() => terminal.screen.text().split('\n').some(
      row => row.includes('Null Output') && row.includes('[v')), 'complete Null plugin row');
    const pluginRows = terminal.screen.text().split('\n').filter(row => row.includes('[v'));
    /* the decoder and indexer are one plugin with one enabled setting. */
    const codec = staged.find(name => /^(?:lib)?gmedecoder\./.test(name));
    if (codec) {
      const row = pluginRows.findIndex(line => line.includes(`(${codec})`));
      if (row < 0 || pluginRows.filter(line => line.includes('GME decoder')).length !== 1) {
        throw new Error('Expected one combined GME plugin row');
      }
      await terminal.expect(`[x] GME decoder (${codec})`);
      terminal.send(HOME + DOWN.repeat(row) + ' ');
      await terminal.expect(`[ ] GME decoder (${codec})`);
      terminal.send(' ');
      await terminal.expect(`[x] GME decoder (${codec})`);
    }
    const nullRow = pluginRows.findIndex(row => row.includes('Null Output'));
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
    await terminal.expect('AutoHideCommandBar');
    await terminal.waitFor(() => /CrossfadeDurationMs +1500 /.test(terminal.screen.text()),
      'default crossfade duration', 1500);
    if (!terminal.isConpty) {
      const rows = terminal.screen.text().split('\n');
      const first = rows.findIndex(line => line.includes('advanced settings')) + 2;
      const duration = rows.findIndex(line => line.includes('CrossfadeDurationMs'));
      terminal.send(HOME + DOWN.repeat(duration - first) + '\r');
      await terminal.expect('CrossfadeDurationMs (1 - 65535)');
      terminal.send(END + '\x7f'.repeat(4) + '750\r');
      await terminal.waitFor(() => /CrossfadeDurationMs +750 /.test(terminal.screen.text()),
        'saved crossfade duration', 1500);
    }
    if (process.platform !== 'win32') {
      const path = '/tmp/musikcubed override';
      terminal.send(END);
      await terminal.expect('DaemonExecutablePath');
      const settingValue = () => {
        const row = terminal.screen.text().split('\n').find(line => /│ {1,2}DaemonExecutablePath\s/.test(line));
        return row?.match(/DaemonExecutablePath([^│]*)│/)?.[1].trim();
      };
      terminal.send('\r' + path + '\r');
      await terminal.waitFor(() => settingValue() === path, 'saved daemon executable override');
      terminal.send('\r' + END + '\x7f'.repeat(path.length) + '\r');
      await terminal.waitFor(() => settingValue() === '', 'cleared daemon executable override');
    }
    terminal.send('\x1b');
    await terminal.expect('configure plugins', { absent: 'AutoHideCommandBar' });

    terminal.send('\x1b[Z'.repeat(hasServer ? 11 : 10) + '\r');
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
