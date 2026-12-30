/* Check that Cube applies a locale resource's overlay width. */
const fs = require('node:fs');
const { join } = require('node:path');
const { DOWN, UP, FIRST_TRACK, expectLibraryTab, expectSelectedSearchTrack, libraryTabSelected } = require('../support/library');

const SORT_OVERLAY_WIDTH = 60;
const local = 'configure the local music library and folders';
const integrated = 'visualizers built into this terminal';
const remote = 'configure your remote music library connections';

function stageLocale(runtime) {
  /* Override the width in the isolated runtime. */
  const locales = process.platform === 'win32' ? join(runtime, 'resources', 'tui', 'locales') : join(runtime, 'locales');
  const resource = JSON.parse(fs.readFileSync(join(locales, 'en_US.json'), 'utf8'));
  resource.integers.track_search_sort_order_width = SORT_OVERLAY_WIDTH;
  resource.strings.settings_configure_local_library = local;
  resource.strings.settings_configure_remote_libraries = remote;
  resource.strings.settings_library_paths = 'selected music folders';
  resource.strings.settings_library_add = 'add a connection';
  resource.strings.settings_library_hide_tab = 'hide this library from the tab bar';
  resource.strings.settings_library_show_tab = 'show this library in the tab bar';
  resource.strings.settings_library_type_remote_wss_port = 'metadata service port:';
  resource.strings.shortcuts_play_queue = 'current play queue';
  resource.strings.visualizer_integrated = integrated;
  resource.strings.visualizer_view = 'choose view';
  resource.strings.visualizer_hide = 'hide bar';
  if (fs.lstatSync(locales).isSymbolicLink()) {
    fs.unlinkSync(locales);
    fs.mkdirSync(locales);
  }
  fs.writeFileSync(join(locales, 'en_US.json'), JSON.stringify(resource));
}

async function checkLocale(terminal) {
  terminal.send('\x14');
  await terminal.waitFor(() => libraryTabSelected(terminal, 'local library', true) &&
    terminal.screen.cells.at(-1).join('').includes('n  current play queue'),
    'expanded command label while selecting a library');
  terminal.send('\x1b');
  await expectLibraryTab(terminal, 'local library');
  terminal.send(DOWN + '\x1bs');
  const left = Math.floor(terminal.screen.columns / 2) - SORT_OVERLAY_WIDTH / 2;
  const right = left + SORT_OVERLAY_WIDTH - 1;
  /* the PTY can deliver the title before the rest of its frame. */
  await terminal.waitFor(() => {
    const row = terminal.screen.text().split('\n').find(line => line.includes('select sort order'));
    return row && /[│x]/.test(row[left]) && row[right] === row[left];
  }, 'sort overlay with locale-specific width');
  terminal.send('\x1b');
  await terminal.expect('tracks (sorted by', { absent: 'select sort order' });
  terminal.send('v');
  await terminal.expect(integrated, { timeoutMs: 1500 });
  terminal.send('\r');
  const hasControls = row => ['1-5  choose view', 'h  hide bar', 'ESC  close', '2 Ridgeline']
    .every(label => row?.includes(label));
  await terminal.expect('1 Spectrum', { absent: integrated });
  terminal.send('2');
  await terminal.waitFor(() => hasControls(terminal.screen.cells.at(-1).join('')),
    'translated visualizer shortcuts and longest mode name');
  await terminal.resize(12, 54);
  await terminal.waitFor(() => {
    const rows = terminal.screen.text().split('\n');
    return libraryTabSelected(terminal, 'local library') && hasControls(rows[11]);
  }, 'all visualizer shortcuts on the last row at the minimum terminal size');
  await terminal.resize(18, 140);
  await terminal.waitFor(() => hasControls(terminal.screen.text().split('\n')[17]),
    'visualizer shortcuts on the last row after growing the terminal');
  terminal.send('q');
  await terminal.expect('tracks (sorted by', { absent: '2 Ridgeline' });
  await expectSelectedSearchTrack(terminal, FIRST_TRACK);
  terminal.send('s');
  await terminal.expect('> ' + remote);
  await terminal.resize(12, 54);
  /* both labels also fit in the old left column. wait for the settings
  and command bar to move to their new rows before sending Up. */
  await terminal.waitFor(() => {
    const rows = terminal.screen.text().split('\n');
    return rows[1].includes('> ' + local) && rows[2].includes('> ' + remote) &&
      rows.at(-1).includes('^D  quit');
  }, 'stacked library settings with expanded labels');
  /* wrap to the last action and move one control above the visible rows. */
  terminal.send(UP);
  const controls = () => terminal.screen.cells.slice(1, -1)
    .map(row => row.slice(1, -1).join('').trim()).filter(row => /^[>\[]/.test(row));
  await terminal.waitFor(() => {
    const last = terminal.screen.cells.at(-2).join('').trim();
    return last === '> check for updates now' || last === '> advanced settings';
  }, 'last settings action at the bottom of the screen', 1500);
  const visible = controls();
  terminal.send(UP.repeat(visible.length));
  await terminal.waitFor(() => {
    const rows = controls();
    return rows[1] === visible[0] && rows.some(row => row.includes('> color theme:'));
  }, 'previous settings scroll into view above the appearance controls', 1500);
  terminal.send('\t'.repeat(visible.length + 1));
  await terminal.expect('> ' + local, { absent: '> advanced settings', timeoutMs: 1500 });
  terminal.send('\r');
  await terminal.expect('selected music folders');
  await terminal.expect('M-s  save');
  terminal.send('\x1b');
  await terminal.expect('> ' + local, { absent: 'M-s  save' });
  terminal.send('\t\r');
  await terminal.expect('terminal too small', { timeoutMs: 1500 });
  await terminal.resize(18, 140);
  await terminal.expect('a  add a connection');
  await terminal.expect('metadata service port: 7905');
  await terminal.expect('SPACE  hide this library from the tab bar');
  await terminal.expect('ESC  close');
  terminal.send(' ');
  await terminal.expect('SPACE  show this library in the tab bar', { absent: 'ENTER  select' });
  await terminal.expect('ESC  close');
  terminal.send('\x1b');
  await terminal.expect('> ' + remote, { absent: 'ESC  close' });
}

module.exports = { stageLocale, checkLocale };

if (require.main === module) require('../support/run-scenario').run('locale');
