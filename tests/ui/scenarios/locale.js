/* Check that Cube applies a locale resource's overlay width. */
const fs = require('node:fs');
const { join } = require('node:path');
const {
  DOWN,
  UP,
  FIRST_TRACK,
  expectLibraryTab,
  expectSelectedSearchTrack,
  libraryTabSelected,
} = require('../support/library');

const SORT_OVERLAY_WIDTH = 60;
const local = 'configure local music libraries and directories';
const sync = 'sync music metadata when starting this library';
const remove = 'remove missing music files from this library';
const integrated = 'visualizers built into this terminal';
const remote = 'configure your remote music library connections';

function stageLocale(runtime) {
  /* Override the width in the isolated runtime. */
  const locales =
    process.platform === 'win32'
      ? join(runtime, 'resources', 'tui', 'locales')
      : join(runtime, 'locales');
  const resource = JSON.parse(fs.readFileSync(join(locales, 'en_US.json'), 'utf8'));
  resource.integers.track_search_sort_order_width = SORT_OVERLAY_WIDTH;
  resource.strings.settings_configure_local_libraries = local;
  resource.strings.settings_local_rename_title = 'rename this local music library';
  resource.strings.settings_local_default = 'local music library (default on this device)';
  resource.strings.settings_library_name = 'display name for this library:';
  resource.strings.settings_configure_remote_libraries = remote;
  resource.strings.settings_sync_on_startup = sync;
  resource.strings.settings_remove_missing = remove;
  resource.strings.settings_library_paths = 'selected music paths';
  resource.strings.settings_local_open = 'open this library';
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
  await terminal.waitFor(
    () =>
      libraryTabSelected(terminal, 'local library', true) &&
      terminal.screen.cells.at(-1).join('').includes('n  current play queue'),
    'expanded command label while selecting a library',
  );
  terminal.send('\x1b');
  await expectLibraryTab(terminal, 'local library');
  terminal.send(DOWN + '\x1bs');
  const left = Math.floor(terminal.screen.columns / 2) - SORT_OVERLAY_WIDTH / 2;
  const right = left + SORT_OVERLAY_WIDTH - 1;
  /* the PTY can deliver the title before the rest of its frame. */
  await terminal.waitFor(() => {
    const row = terminal.screen
      .text()
      .split('\n')
      .find(line => line.includes('select sort order'));
    return row && /[│x]/.test(row[left]) && row[right] === row[left];
  }, 'sort overlay with locale-specific width');
  await terminal.press('\x1b', 'tracks (sorted by', { absent: 'select sort order' });
  await terminal.press('v', integrated);
  const hasControls = row =>
    ['1-5  choose view', 'h  hide bar', 'ESC  close', '2 Ridgeline'].every(label =>
      row?.includes(label),
    );
  await terminal.press('\r', '1 Spectrum', { absent: integrated });
  terminal.send('2');
  await terminal.waitFor(
    () => hasControls(terminal.screen.cells.at(-1).join('')),
    'translated visualizer shortcuts and longest mode name',
  );
  await terminal.resize(
    12,
    54,
    () => {
      const rows = terminal.screen.text().split('\n');
      return libraryTabSelected(terminal, 'local library') && hasControls(rows[11]);
    },
    'all visualizer shortcuts on the last row at the minimum terminal size',
  );
  await terminal.resize(
    18,
    140,
    () => hasControls(terminal.screen.text().split('\n')[17]),
    'visualizer shortcuts on the last row after growing the terminal',
  );
  await terminal.press('q', 'tracks (sorted by', { absent: '2 Ridgeline' });
  await expectSelectedSearchTrack(terminal, FIRST_TRACK);
  await terminal.press('s', '> ' + remote);
  /* both labels also fit in the old left column. wait for the settings
  and command bar to move to their new rows before sending Up. */
  await terminal.resize(
    12,
    54,
    () => {
      const rows = terminal.screen.text().split('\n');
      return (
        rows[1].includes('> ' + local) &&
        rows[2].includes('> ' + remote) &&
        rows.at(-1).includes('^D  quit')
      );
    },
    'stacked library settings with expanded labels',
  );
  /* wrap to the last action and move one control above the visible rows. */
  terminal.send(UP);
  const controls = () =>
    terminal.screen.cells
      .slice(1, -1)
      .map(row => row.slice(1, -1).join('').trim())
      .filter(row => /^[>\[]/.test(row));
  await terminal.waitFor(() => {
    const last = terminal.screen.cells.at(-2).join('').trim();
    return last === '> check for updates now' || last === '> advanced settings';
  }, 'last settings action at the bottom of the screen');
  const visible = controls();
  terminal.send(UP.repeat(visible.length));
  await terminal.waitFor(() => {
    const rows = controls();
    return rows[1] === visible[0] && rows.some(row => row.includes('> color theme:'));
  }, 'previous settings scroll into view above the appearance controls');
  await terminal.press('\t'.repeat(visible.length + 1), '> ' + local, {
    absent: '> advanced settings',
  });
  const pinned = 'local music library (default on this device)';
  const selector = '> ' + pinned;
  await terminal.press('\r', [
    selector,
    'c  choose library',
    'a  add a connection',
    'selected music paths',
    'o  open this library',
    sync,
    remove,
    'M-s  save',
  ]);
  const defaults = [sync, remove].map(label =>
    terminal.screen.text().includes('[x] ' + label) ? '[x] ' + label : '[ ] ' + label,
  );
  const missing = 'Choose a directory containing musik.db.';
  await terminal.press('o', missing);
  await terminal.press('\r', selector, { absent: missing });
  await terminal.press('a', 'display name for this library:');
  await terminal.press('Jazz', 'display name for this library: Jazz');
  await terminal.press(
    '\x1bs',
    ['> Jazz', 'c  choose library', 'r  remove', '[x] ' + sync, '[x] ' + remove],
    {
      absent: ['display name for this library:', 'local via daemon'],
    },
  );
  await terminal.press('e', [
    'rename this local music library',
    'display name for this library: Jazz',
  ]);
  await terminal.press('\x1b', '> Jazz', { absent: 'rename this local music library' });
  await terminal.click(sync);
  await terminal.expect('[ ] ' + sync);
  await terminal.click(remove);
  await terminal.expect('[ ] ' + remove);

  /* switch the staged selection twice before discarding the whole edit. */
  await terminal.press('c', pinned);
  await terminal.press(UP + '\r', [selector, ...defaults], { absent: 'r  remove' });
  await terminal.press('c', 'Jazz');
  await terminal.press(DOWN + '\r', ['> Jazz', '[ ] ' + sync, '[ ] ' + remove], { absent: pinned });
  await terminal.press('\x1b', '> ' + local, { absent: '> Jazz' });
  await terminal.press('\t\r', 'terminal too small');
  await terminal.resize(
    18,
    140,
    () => terminal.screen.text().includes('a  add a connection'),
    'a  add a connection',
  );
  await terminal.expect('metadata service port: 7905');
  await terminal.expect('SPACE  hide this library from the tab bar');
  await terminal.expect('ESC  close');
  await terminal.press(' ', 'SPACE  show this library in the tab bar', { absent: 'ENTER  select' });
  await terminal.expect('ESC  close');
  await terminal.press('\x1b', '> ' + remote, { absent: 'ESC  close' });

  /* after closing the remote tab, the default is the only remaining tab. */
  await terminal.press(UP + '\r', [selector, ...defaults]);
  const firstRow = '│ ' + pinned;
  await terminal.press('c', firstRow, { absent: 'Jazz' });
  await terminal.press('\r', selector, { absent: firstRow });
  const show = 'show this library in the tab bar';
  await terminal.expect('[x] ' + show, { absent: 'e  rename' });
  await terminal.click(show);
  await terminal.expect('Show another tab before hiding');
  await terminal.press('\r', '[x] ' + show, { absent: 'Show another tab' });
  await terminal.press('\x1b', '> ' + local, { absent: selector });
}

module.exports = { stageLocale, checkLocale };

if (require.main === module) require('../support/run-scenario').run('locale');
