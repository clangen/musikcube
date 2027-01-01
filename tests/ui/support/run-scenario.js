/* Stage isolated libraries and run the selected PTY workflow. */

const { spawn, execFile } = require('node:child_process');
const fs = require('node:fs');
const { basename, dirname, join, resolve } = require('node:path');
const { performance } = require('node:perf_hooks');
const { parseArgs, promisify } = require('node:util');
const { sampleVariants, printMetrics, cpuMillisecondsPerTick } = require('./benchmark');
const { Terminal } = require('./terminal');
const { withRuntime } = require('./artifacts');
const { copyRuntimeLibraries, isWindowsPluginDependency } = require('../../scripts/test-runtime');

const SOURCE = resolve(__dirname, '../../..');
const TRACK_COUNT = 10000;
const isWindows = process.platform === 'win32';
const seederName = isWindows ? 'musikcube_seed_library.exe' : 'musikcube_seed_library';
const {
  SEARCH_INPUT,
  FIRST_TRACK,
  SECOND_TRACK,
  FILTERED_LAST,
  DISTANT_TRACK,
  DOWN,
  focusFirstSearchTrack,
} = require('./library');
const { checkSearch, checkSortOrder } = require('../scenarios/track-search');
const { stageLocale, checkLocale } = require('../scenarios/locale');
const { checkIntegrated } = require('../scenarios/visualizer');
const { checkLyrics } = require('../scenarios/lyrics');
const { appendToQueue, checkQueue } = require('../scenarios/queue');
const { checkTransport, checkVisualizer, openOutputGate } = require('../scenarios/transport');
const { checkPlaylists } = require('../scenarios/playlists');
const { checkBrowse } = require('../scenarios/browse');
const { checkSettings, startLastFmFixture } = require('../scenarios/settings');

/* Stage the production app/assets with only the plugins required to index the generated fixture. */
function stageRuntime(runtime, binaryDir, { settings, nullOutput, localDaemon }) {
  const stage = (source, destination) => {
    if (isWindows) fs.cpSync(source, destination, { recursive: true });
    else fs.symlinkSync(fs.realpathSync(source), destination);
  };
  if (isWindows) copyRuntimeLibraries(binaryDir, runtime);
  for (const name of fs.readdirSync(binaryDir)) {
    if (
      ['lib', 'locales', 'share', 'themes', 'resources'].includes(name) ||
      name.startsWith('libmusikcore')
    ) {
      stage(join(binaryDir, name), join(runtime, name));
    }
  }

  for (const name of [
    isWindows ? 'musikcube-cmd.exe' : 'musikcube',
    seederName,
    ...(localDaemon ? ['musikcubed'] : []),
  ]) {
    fs.copyFileSync(join(binaryDir, name), join(runtime, name));
  }

  fs.mkdirSync(join(runtime, 'plugins'));
  for (const name of fs.readdirSync(join(binaryDir, 'plugins'))) {
    if (
      isWindowsPluginDependency(name) ||
      /^(?:lib)?(?:taglibreader|taglib_plugin|ffmpegdecoder)\./.test(name) ||
      (settings && /^(?:lib)?(?:nullout|supereqdsp|server|gmedecoder)\./.test(name)) ||
      (nullOutput && /^(?:lib)?nullout\./.test(name))
    ) {
      stage(join(binaryDir, 'plugins', name), join(runtime, 'plugins', name));
    }
  }
}

/* Run the production indexer with a retained log and resolve its generated database path. */
async function seedLibrary(runtime, build, tracks, scenario) {
  const log = join(runtime, 'indexer.log');
  const output = fs.openSync(log, 'w');
  try {
    const child = spawn(
      process.execPath,
      [
        join(SOURCE, 'tests/scripts/seed-test-library.js'),
        '--tracks',
        String(tracks),
        ...(scenario === 'lyrics' ? ['--embedded-lyrics', '--seconds', '8'] : []),
        ...(scenario === 'visualizer' ? ['--tone', '--seconds', '12'] : []),
        ...(scenario === 'untitled-tracks' ? ['--title-fallbacks'] : []),
        '--indexer',
        join(runtime, seederName),
        '--fixture-dir',
        runtime,
        build,
      ],
      { timeout: 330000, stdio: ['ignore', output, output] },
    );
    await new Promise((resolve, reject) => {
      child.once('error', reject);
      child.once('close', (code, signal) => {
        if (code === 0) resolve();
        else reject(new Error(`Seeder exited with ${signal || code}`));
      });
    });
  } catch (error) {
    throw new Error(`Indexing fixture failed\n${error.message}\n${fs.readFileSync(log, 'utf8')}`);
  } finally {
    fs.closeSync(output);
  }

  const summary = fs.readFileSync(log, 'utf8');
  const database = summary.trimEnd().split(/\r?\n/).pop();
  if (!fs.existsSync(database)) throw new Error(`Missing fixture database\n${summary}`);
  return database;
}

/* Stage the optional ABI-only search pilot beside its experimental shared library. */
function stagePilot(runtime, binaryDir) {
  fs.mkdirSync(runtime);
  const library =
    process.platform === 'darwin' ? 'libmusikcore-abi0.dylib' : 'libmusikcore-abi0.so';
  fs.symlinkSync(fs.realpathSync(join(binaryDir, library)), join(runtime, library));
  fs.copyFileSync(join(binaryDir, 'musikcube_abi_search_pilot'), join(runtime, 'musikcube'));
}

/* Launch the PTY with isolated settings, then run the selected checks. */
async function checkWorkflow(
  runtime,
  database,
  screenshots,
  {
    pilot = false,
    windows = false,
    windowsHost,
    cache,
    tracks,
    scenario = 'all',
    playbackMode = 'gapless',
    termValue,
    remotePort,
    remoteControl,
  } = {},
) {
  const fixture = dirname(dirname(dirname(database)));
  /* Keep startup from reindexing the fixture. */
  const settingsPath = join(fixture, 'musikcube', 'settings.json');
  const settings = fs.existsSync(settingsPath)
    ? JSON.parse(fs.readFileSync(settingsPath, 'utf8'))
    : {};
  const libraries = {
    default_local: { scan_on_startup: false },
    servers: [],
    tabs: [0],
    selected: 0,
  };
  settings.ShowDotfiles = false;
  settings.FirstRunSettingsDisplayed = true;
  settings.AutoUpdateCheck = false;
  if (scenario === 'visualizer') {
    settings.AutoHideCommandBar = true;
  }
  if (scenario === 'library-tabs') {
    /* 3.0.5 saved one unscoped browsing session for all libraries. */
    fs.writeFileSync(
      join(fixture, 'musikcube', 'session.json'),
      JSON.stringify({
        LastLibraryView: 'TrackFilter',
        LastTrackFilter: 'legacy filter',
      }),
    );
  }
  if (scenario === 'term' || scenario === 'locale' || scenario === 'visualizer') {
    const server = { id: 1, name: 'home', host: 'localhost' };
    if (scenario === 'visualizer') {
      /* use an unused port so the disconnected tab cannot reach a local musikcubed. */
      server.host = '127.0.0.1';
      [server.metadata_port] = await require('../scenarios/local-daemon').daemonPorts();
    }
    libraries.servers.push(server);
    libraries.tabs.push(server.id);
  }
  if (scenario === 'term') {
    settings.AppQuitKey = 'KEY_F(10)';
    settings.ColorTheme = 'nord';
    settings.UsePaletteColors = true;
    if (termValue === 'screen-256color') {
      const themes = join(fixture, 'musikcube', 'themes');
      fs.mkdirSync(themes, { recursive: true });
      settings.ColorTheme = 'hex-only';
      fs.writeFileSync(
        join(themes, 'hex-only.json'),
        JSON.stringify({
          name: settings.ColorTheme,
          schemaVersion: 1,
          colors: {
            button_foreground_normal: { hex: '#333333' },
            button_background_normal: { hex: '#58d689' },
          },
        }),
      );
    }
  }
  if (scenario === 'lyrics' && !isWindows) {
    settings.DisableWindowTitleUpdates = false;
  }
  if (remotePort) {
    libraries.servers = [
      { id: 1, name: '127.0.0.1', host: '127.0.0.1', metadata_port: remotePort },
    ];
    libraries.tabs = [0, 1];
    fs.writeFileSync(join(fixture, 'musikcube', 'playback.json'), JSON.stringify({ Volume: 0.8 }));
  }
  if (scenario === 'untitled-tracks') {
    delete settings.ShowFilenameForUntitledTracks;
  }
  if (scenario === 'settings' || scenario === 'all') {
    delete settings.CrossfadeDurationMs;
    delete settings.DaemonRescanIntervalSeconds;
  }
  delete settings.TrackSearchSortOrder;
  if (scenario === 'transport') settings.LastVisualizer = 'Missing plugin';
  fs.writeFileSync(join(fixture, 'musikcube', 'libraries.json'), JSON.stringify(libraries));
  fs.writeFileSync(settingsPath, JSON.stringify(settings));
  if (scenario === 'transport') {
    const transport = playbackMode === 'crossfade' ? 1 : 0;
    fs.writeFileSync(
      join(fixture, 'musikcube', 'playback.json'),
      JSON.stringify({ Transport: transport }),
    );
  }
  const openSearch = !pilot && scenario === 'browse' ? 'T' : 't';
  if (openSearch !== 't') {
    fs.writeFileSync(
      join(fixture, 'musikcube', 'hotkeys.json'),
      JSON.stringify({
        navigate_library_tracks: openSearch,
        browse_playlist_actions: 'KEY_F(3)',
      }),
    );
  }
  const staged = pilot ? [] : fs.readdirSync(join(runtime, 'plugins'));
  const hasServer = staged.some(name => /^(?:lib)?server\./.test(name));
  const localDaemon = scenario === 'local-daemon';
  const daemonExecutable = join(runtime, 'musikcubed');
  let daemonMetadataPort;
  if (localDaemon) {
    const [metadataPort, audioPort] = await require('../scenarios/local-daemon').daemonPorts();
    daemonMetadataPort = metadataPort;
    fs.writeFileSync(
      join(fixture, 'musikcube', 'plugin_remoteserver.json'),
      JSON.stringify({
        websocket_server_enabled: true,
        http_server_enabled: false,
        websocket_server_port: metadataPort,
        http_server_port: audioPort,
        password: 'local-daemon-test',
      }),
    );
  } else if (hasServer || remotePort) {
    fs.writeFileSync(
      join(fixture, 'musikcube', 'plugin_remoteserver.json'),
      JSON.stringify({
        websocket_server_enabled: false,
        http_server_enabled: false,
        websocket_server_port: remotePort,
      }),
    );
  }

  const env = {
    ...process.env,
    HOME: fixture,
    XDG_CONFIG_HOME: fixture,
    TERM: 'xterm-256color',
    APPDATA: fixture,
    USERPROFILE: fixture,
    MUSIKCUBE_SEARCH_DATA: dirname(database),
    MUSIKCUBE_TEST_SYNC_OUTPUT: '1',
    LC_ALL: process.platform === 'darwin' ? 'en_US.UTF-8' : 'C.UTF-8',
  };
  if (localDaemon) env.MUSIKCUBED_LOCKFILE_OVERRIDE = join(runtime, 'daemon.lock');
  delete env.MUSIKCUBE_GUI_CONFIG;
  delete env.LANGUAGE;
  if (scenario === 'term') {
    if (termValue === undefined) delete env.TERM;
    else env.TERM = termValue;
  }
  const outputGate = scenario === 'transport' ? await openOutputGate() : undefined;
  if (outputGate) env.MUSIKCORE_TEST_TRANSPORT_GATE = outputGate.port;
  if (pilot) {
    delete env.MUSIKCUBE_SEARCH_CACHE_PAGES;
    delete env.MUSIKCUBE_SEARCH_PREFETCH_PAGES;
    if (cache.capacityOverride !== undefined)
      env.MUSIKCUBE_SEARCH_CACHE_PAGES = String(cache.capacity);
    if (cache.prefetchOverride !== undefined)
      env.MUSIKCUBE_SEARCH_PREFETCH_PAGES = String(cache.prefetch);
    env.MUSIKCUBE_SEARCH_CACHE_DIAGNOSTICS = '1';
  }

  const launch = () => new Terminal(runtime, env, localDaemon ? 28 : 18, 140, { windowsHost });
  const lastFm =
    !isWindows && ['settings', 'all'].includes(scenario)
      ? await startLastFmFixture(env)
      : undefined;
  let terminal = launch();

  /* Wait for the final intended row before capturing; an earlier matching
     header alone could yield an SVG of an incompletely repainted viewport. */
  const capture = async (name, lastVisibleTrack) => {
    if (!screenshots) return;
    await terminal.expect(lastVisibleTrack);
    fs.writeFileSync(join(screenshots, `${name}.svg`), terminal.screen.svg());
  };

  try {
    await terminal.expect(pilot ? 'Track Search Pilot' : 'playback is stopped');
    const result = {};
    if (pilot || scenario === 'search' || scenario === 'all') {
      Object.assign(
        result,
        await checkSearch(terminal, { pilot, windows, cache, openSearch, capture }),
      );
      if (!pilot && scenario === 'search') await checkSortOrder(terminal);
    } else if (
      ![
        'settings',
        'playback-mode',
        'library-tabs',
        'local-daemon',
        'term',
        'untitled-tracks',
        'smart-playlists',
      ].includes(scenario)
    ) {
      /* Browse can already show the same track. */
      await terminal.press(openSearch, [SEARCH_INPUT, FIRST_TRACK]);
    }

    if (!pilot && ['all', 'queue', 'playlists', 'transport'].includes(scenario)) {
      let queuedTrack = FIRST_TRACK;
      if (scenario === 'all') {
        queuedTrack = windows ? DISTANT_TRACK : FILTERED_LAST;
      } else if (scenario === 'playlists') {
        queuedTrack = SECOND_TRACK;
        await focusFirstSearchTrack(terminal);
        terminal.send(DOWN);
      } else {
        await focusFirstSearchTrack(terminal);
      }
      await appendToQueue(terminal, queuedTrack);
      if (scenario === 'transport') await checkTransport(terminal, queuedTrack, outputGate);
      if (scenario === 'queue') await checkQueue(terminal, queuedTrack);
      if (scenario === 'all' || scenario === 'playlists') {
        await checkPlaylists(terminal, queuedTrack);
      }
    }

    if (!pilot && (scenario === 'all' || scenario === 'browse')) {
      await checkBrowse(terminal, { afterPlaylists: scenario === 'all', openSearch });
    }
    if (!pilot && (scenario === 'all' || scenario === 'settings')) {
      await checkSettings(terminal, { staged, hasServer });
    }
    const restart = async beforeLaunch => {
      terminal.send('\x04');
      await terminal.expectExit();
      await terminal.close();
      await beforeLaunch?.();
      terminal = launch();
      return terminal;
    };
    if (!pilot && scenario === 'transport') {
      await checkVisualizer(terminal, restart);
    }
    if (!pilot && scenario === 'library-tabs') {
      await require('../scenarios/library-tabs').checkLibraryTabs(
        terminal,
        restart,
        join(fixture, 'musikcube'),
      );
    }
    if (!pilot && scenario === 'playback-mode') {
      await require('../scenarios/playback-mode').checkPlaybackMode(
        terminal,
        remoteControl,
        restart,
      );
    }
    if (!pilot && localDaemon) {
      await require('../scenarios/local-daemon').checkLocalDaemon(
        terminal,
        restart,
        daemonExecutable,
        env,
        daemonMetadataPort,
        launch,
      );
    }
    if (!pilot && scenario === 'untitled-tracks') {
      await require('../scenarios/untitled-tracks').checkTitles(terminal);
    }
    if (!pilot && scenario === 'smart-playlists') {
      await require('../scenarios/smart-playlists').checkSmartPlaylists(terminal, tracks, capture);
    }
    if (!pilot && scenario === 'locale') await checkLocale(terminal);
    if (!pilot && scenario === 'lyrics') await checkLyrics(terminal);
    if (!pilot && scenario === 'views') await require('../scenarios/views').checkViews(terminal);
    if (!pilot && scenario === 'visualizer') await checkIntegrated(terminal);

    /* The driver must observe a clean application exit, not just a screen that
       happened to match before a shutdown crash. */
    if (scenario === 'term') {
      await terminal.expect('F10  quit', { absent: 'KEY_F(10)' });
      const rows = terminal.screen.text().split('\n');
      const y = rows.findIndex(line => line.includes('F10  quit'));
      const active = terminal.screen.styles[y][rows[y].indexOf('b  browse')];
      if (termValue === 'xterm-16color' && (active[0] !== '#000' || active[1] !== '#008000')) {
        throw new Error('Expected black on green for the basic active shortcut, got ' + active);
      }
      const tab = terminal.screen.styles[0][rows[0].indexOf('local library')];
      if (rows[0].includes('> ● ') || tab?.[2] !== 'underline') {
        throw new Error('Expected only an underline on the selected library, got ' + tab);
      }
      if (termValue === 'xterm-256color' || termValue === 'screen-256color') {
        const [foreground, background] = terminal.screen.styles[y][rows[y].indexOf('F10  quit')];
        const expected = termValue === 'screen-256color' ? 'rgb(95,215,135)' : 'rgb(135,175,215)';
        if (foreground !== 'rgb(48,48,48)' || background !== expected) {
          throw new Error(
            'Unexpected ' +
              settings.ColorTheme +
              ' shortcut colors, got ' +
              foreground +
              ' on ' +
              background,
          );
        }
      }
      if (termValue === 'xterm-256color') {
        await terminal.press('s', '> configure remote libraries');
        await terminal.click('> configure remote libraries');
        await terminal.expect('[x] home');
        await terminal.press('e', 'M-s  save');
        const { cells, styles } = terminal.screen;
        const server = cells.findIndex(row => row.join('').includes('[x] home'));
        const name = cells[server].join('').indexOf('home');
        const [text, fill] = styles[server][name];
        if (text !== 'rgb(228,228,228)' || fill !== 'rgb(48,48,48)') {
          throw new Error('Unexpected nord unfocused selection colors ' + text + ' on ' + fill);
        }
        await terminal.press('\x1b', 'e  edit', { absent: 'M-s  save' });
        await terminal.press('\x1b', '> configure remote libraries', { absent: 'e  edit' });
        await terminal.press('a', '─ artists ', { absent: '> configure remote libraries' });
        await terminal.expect('F10  quit');
        const click = '\x1b[<0;' + (rows[y].indexOf('F10  quit') + 1) + ';' + (y + 1);
        terminal.send(click + 'M' + click + 'm');
      } else {
        terminal.send('\x1b[21~');
      }
    } else {
      terminal.send('\x04');
    }
    await terminal.expectExit();
    return result;
  } catch (error) {
    const directory = join(runtime, 'failure');
    terminal.saveArtifacts(directory);
    if (outputGate && process.platform === 'darwin' && !terminal.result) {
      try {
        const pid = fs.readFileSync(terminal.pidFile, 'utf8').trim();
        if (!/^[1-9]\d*$/.test(pid)) throw new Error('missing app PID');
        await promisify(execFile)(
          '/usr/bin/sample',
          [pid, '1', '10', '-file', join(directory, 'transport.sample.txt')],
          { timeout: 5000 },
        );
      } catch (cause) {
        console.error('Could not sample the failed transport test:', cause.message);
      }
    }
    throw new Error(
      `${error.message}\n${terminal.screen.text()}\nPTY output tail ${JSON.stringify(terminal.transcript.toString())}`,
    );
  } finally {
    lastFm?.close();
    outputGate?.close();
    await terminal.close();
    if (localDaemon)
      await promisify(execFile)(daemonExecutable, ['--stop'], { env, timeout: 8000 });
  }
}

/* Create an isolated library/runtime, run selected variants, report measurements, and clean up. */
async function main(defaultScenario) {
  const { values } = parseArgs({
    options: {
      'build-dir': { type: 'string', default: SOURCE },
      'bin-dir': { type: 'string', default: join(SOURCE, 'bin') },
      'capture-output': { type: 'string' },
      'remote-player': { type: 'string' },
      'conpty-host': { type: 'string' },
      'playback-mode': { type: 'string', default: 'gapless' },
      screenshots: { type: 'string' },
      tracks: {
        type: 'string',
        default: ['search', 'all'].includes(defaultScenario) ? String(TRACK_COUNT) : '1000',
      },
      runs: { type: 'string', default: '1' },
      compare: { type: 'boolean' },
      windows: { type: 'boolean' },
      scenario: { type: 'string', default: defaultScenario },
      'pilot-control': { type: 'string' },
      'cache-pages': { type: 'string' },
      'prefetch-pages': { type: 'string' },
      help: { type: 'boolean' },
    },
  });

  if (values.help) {
    console.log(
      `Usage: node ${basename(process.argv[1])} [--build-dir <dir>] [--bin-dir <dir>] [--conpty-host <launcher.exe>] [--screenshots <dir>] [--tracks <count>] [--runs <count>] [--windows] [--scenario search|queue|playlists|smart-playlists|browse|settings|playback-mode|library-tabs|local-daemon|locale|lyrics|views|visualizer|transport|term|untitled-tracks|all] [--capture-output <path>] [--playback-mode gapless|crossfade] [--compare | --pilot-control <dir>] [--cache-pages <count>] [--prefetch-pages <count>]`,
    );
    return;
  }
  if (isWindows && !values['conpty-host']) {
    throw new Error('Windows UI scenarios require --conpty-host <launcher.exe>');
  }
  if (isWindows && (values.compare || values['pilot-control'])) {
    throw new Error('Windows builds do not provide the ABI-only search pilot');
  }

  if (
    ![
      'search',
      'queue',
      'playlists',
      'smart-playlists',
      'browse',
      'settings',
      'playback-mode',
      'library-tabs',
      'local-daemon',
      'locale',
      'lyrics',
      'views',
      'visualizer',
      'transport',
      'term',
      'untitled-tracks',
      'all',
    ].includes(values.scenario)
  ) {
    throw new Error('Unknown UI scenario: ' + values.scenario);
  }
  if (values.scenario === 'transport' && !values['capture-output']) {
    throw new Error('The transport scenario requires --capture-output');
  }
  if (!['gapless', 'crossfade'].includes(values['playback-mode'])) {
    throw new Error('Choose playback mode gapless or crossfade');
  }

  const build = resolve(values['build-dir']);
  const tracks = Number(values.tracks);
  const runs = Number(values.runs);
  if (!Number.isSafeInteger(tracks) || tracks < 20 || !Number.isSafeInteger(runs) || runs < 1) {
    throw new Error('Use at least 20 tracks and one run');
  }

  /* Comparison mode uses identical generated data for both executables so
     differences reflect the implementation rather than a different library. */
  const controlDir = values['pilot-control'];
  const compare = values.compare || controlDir !== undefined;
  if (values.compare && controlDir !== undefined) throw new Error('Choose one comparison mode');
  const windows = Boolean(values.windows || compare);
  if (windows && tracks < 100)
    throw new Error('The viewport scenario requires at least 100 tracks');

  /* Capacity must leave room for the viewport before any prefetch is enabled. */
  const capacity = Number(values['cache-pages'] ?? '3');
  const prefetch = Number(values['prefetch-pages'] ?? Math.min(1, capacity - 1));
  if (
    !Number.isSafeInteger(capacity) ||
    capacity < 1 ||
    !Number.isSafeInteger(prefetch) ||
    prefetch < 0 ||
    prefetch >= capacity
  ) {
    throw new Error(
      'Cache pages must be positive and prefetch pages must be smaller than cache pages',
    );
  }
  const cache = {
    capacity,
    prefetch,
    capacityOverride: values['cache-pages'],
    prefetchOverride: values['prefetch-pages'],
  };

  /* Keep generated databases, settings, staged assets, and screenshots under
     explicit test roots rather than the user's normal app configuration. */
  const tickMs = await cpuMillisecondsPerTick();
  const work = join(build, 'tests', 'bin');
  fs.mkdirSync(work, { recursive: true });
  const screenshots = values.screenshots ? resolve(values.screenshots) : undefined;
  if (screenshots) fs.mkdirSync(screenshots, { recursive: true });
  const runtime = fs.mkdtempSync(join(work, 'tui-'));

  await withRuntime(runtime, async () => {
    /* Stage each implementation separately to prevent loading the wrong core
       library while retaining the same library for comparison runs. */
    const nullOutput = ['lyrics', 'visualizer'].includes(values.scenario);
    const localDaemon = values.scenario === 'local-daemon';
    stageRuntime(runtime, resolve(values['bin-dir']), {
      settings: ['all', 'settings', 'local-daemon'].includes(values.scenario),
      nullOutput,
      localDaemon,
    });
    if (values.scenario === 'locale') stageLocale(runtime);
    if (values.scenario === 'transport') {
      const output = fs.realpathSync(values['capture-output']);
      const target = join(runtime, 'plugins', basename(output));
      if (isWindows) fs.copyFileSync(output, target);
      else fs.symlinkSync(output, target);
    }
    let control = { name: 'Production', runtime, pilot: false };
    if (controlDir !== undefined) {
      const controlRuntime = join(runtime, 'control');
      stagePilot(controlRuntime, resolve(controlDir));
      control = { name: 'ABI0 control', runtime: controlRuntime, pilot: true };
    }

    const variants = [control];
    if (compare) {
      const pilot = join(runtime, 'pilot');
      stagePilot(pilot, join(build, 'bin', 'abi0'));
      variants.push({ name: 'ABI0 pilot', runtime: pilot, pilot: true });
    }

    /* Index once outside measured interactions; reseeding per launch would
       dominate runtime and make cache/viewport comparisons harder to interpret. */
    const started = performance.now();
    const database = await seedLibrary(runtime, build, tracks, values.scenario);
    const fixture = dirname(dirname(dirname(database)));
    const seedMs = performance.now() - started;

    /* each run starts from the indexed profile, including its empty queue,
    playlists and default settings. restarts within a run share their changes. */
    const profile = join(fixture, 'musikcube');
    const pristine = join(runtime, 'initial-profile');
    if (runs > 1 || compare) fs.cpSync(profile, pristine, { recursive: true });
    let first = true;
    const results = await sampleVariants(variants, runs, async variant => {
      if (!first) {
        fs.rmSync(profile, { recursive: true });
        fs.cpSync(pristine, profile, { recursive: true });
      }
      first = false;
      const options = {
        pilot: variant.pilot,
        windows,
        cache,
        tracks,
        scenario: values.scenario,
        playbackMode: values['playback-mode'],
        windowsHost: isWindows ? resolve(values['conpty-host']) : undefined,
      };
      if (values.scenario === 'term') {
        for (const termValue of [
          'xterm-16color',
          'xterm-256color',
          'screen-256color',
          undefined,
          'musikcube-invalid-terminal',
        ]) {
          try {
            await checkWorkflow(variant.runtime, database, undefined, { ...options, termValue });
          } catch (error) {
            throw new Error(`TERM=${termValue ?? '<unset>'}: ${error.message}`, { cause: error });
          }
        }
        return {};
      }
      if (values['remote-player']) {
        const { withRemotePlayer } = require('../scenarios/playback-mode');
        return await withRemotePlayer(values['remote-player'], (remotePort, remoteControl) =>
          checkWorkflow(variant.runtime, database, screenshots, {
            ...options,
            remotePort,
            remoteControl,
          }),
        );
      }
      return await checkWorkflow(
        variant.runtime,
        database,
        variant.pilot ? undefined : screenshots,
        options,
      );
    });

    /* Report functional success separately from descriptive latency samples;
       this runner does not enforce machine-specific performance thresholds. */
    console.log(
      `UI ${values.scenario} passed with ${tracks.toLocaleString('en-US')} tracks across ${runs} runs.`,
    );
    console.log(`Generate and index ${(seedMs / 1000).toFixed(2)} s`);
    if (compare)
      console.log(
        `ABI0 cache: ${capacity} pages, ${prefetch} prefetched in the direction of travel`,
      );
    if (compare || ['search', 'all'].includes(values.scenario))
      printMetrics(results, [
        ['Open', 'openMs', 'ms'],
        ['Filter', 'filterMs', 'ms'],
        ['Scroll', 'scrollMs', 'ms'],
        ['Next window', 'nextMs', 'ms'],
        ['Back to first window', 'warmMs', 'ms'],
        ['Jump to last window', 'jumpMs', 'ms'],
        ['Peak RSS', 'peakRssKiB', 'KiB'],
        ['Search scenario CPU', 'cpuTicks', 'ms', tickMs],
        ['Startup + search CPU', 'totalCpuTicks', 'ms', tickMs],
        ['Search scenario CPU', 'cpuMs', 'ms'],
        ['Startup + search CPU', 'totalCpuMs', 'ms'],
      ]);
    if (screenshots && !control.pilot) console.log(`Screenshots saved to ${screenshots}`);
  });
}

function run(scenario) {
  main(scenario).catch(error => {
    console.error(error.message);
    process.exitCode = 1;
  });
}

module.exports = { run };
