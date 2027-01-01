/* all test data stays under build/. each integration run gets a fresh profile
so indexer state, playlists and output settings cannot touch the real library. */
const fs = require('node:fs');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const { project: root, build, binary } = require('./paths');
function run(command, args, env = process.env, timeout) {
  const result = spawnSync(command, args, { cwd: root, env, stdio: 'inherit', timeout });
  if (result.error) throw result.error;
  if (result.status !== 0) {
    process.exit(result.status || 1);
  }
}
run(process.execPath, ['--test', path.join(__dirname, 'distribution.test.js')]);
run(process.execPath, [path.join(__dirname, 'fixture.js')]);
run('cargo', ['fmt', '--all', '--', '--check']);
run('cargo', ['test', '--locked', '--workspace']);
run('cargo', ['build', '--locked', '--features', 'checks']);
const directory = fs.mkdtempSync(path.join(build, 'integration-'));
fs.mkdirSync(path.join(directory, 'musikcube'), { recursive: true });
fs.writeFileSync(
  path.join(directory, 'musikcube/plugin_remoteserver.json'),
  JSON.stringify({ websocket_server_enabled: false, http_server_enabled: false }),
);
// Physical drives are outside the 72-track test fixture.
fs.writeFileSync(
  path.join(directory, 'musikcube/plugins.json'),
  JSON.stringify({ 'cddadecoder.dll': false }),
);
const profile = {
  ...process.env,
  APPDATA: directory,
  XDG_CONFIG_HOME: directory,
  MUSIKCUBE_GUI_CONFIG: directory,
};
const fixture = path.join(build, 'fixtures/library');
const subset = path.join(directory, 'subset');
fs.mkdirSync(subset);
fs.copyFileSync(path.join(fixture, '1-1-1.flac'), path.join(subset, '1-1-1.flac'));
run(binary, ['--verify-fixture', fixture], profile);
run(binary, ['--verify-ui'], profile, 60000);
const runtime =
  process.env.MUSIKCORE_RUNTIME_DIR ??
  path.join(process.env.MUSIKCORE_SDK ?? path.join(build, 'sdk'), 'share/musikcube');
const daemon = path.resolve(runtime, 'musikcubed');
if (process.platform !== 'win32' && fs.existsSync(daemon)) {
  run(process.execPath, [path.join(__dirname, '../check-gui-daemon.js'), binary, daemon]);
}
