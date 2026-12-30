/* run with an appkit-check or checks-enabled egui binary and its musikcubed.
use separate processes so startup has to recover the setting from disk. */
const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } = require('node:fs');
const { join, resolve } = require('node:path');
const { daemonPorts } = require('../ui/scenarios/local-daemon');

async function check() {
    const [app, daemon] = process.argv.slice(2).map(file => resolve(file));
    const [metadata, audio] = await daemonPorts();
    mkdirSync(join(__dirname, '../../build'), { recursive: true });
    const root = mkdtempSync(join(__dirname, '../../build/gui-daemon-'));
    const settings = join(root, 'musikcube');
    mkdirSync(settings);
    const env = {
        ...process.env,
        XDG_CONFIG_HOME: root,
        MUSIKCUBE_GUI_CONFIG: root,
        MUSIKCUBED_LOCKFILE_OVERRIDE: join(root, 'daemon.lock'),
    };
    const prefs = join(settings, 'settings.json');
    const read = () => JSON.parse(readFileSync(prefs, 'utf8'));
    writeFileSync(prefs, JSON.stringify({ DaemonExecutablePath: daemon, SaveSessionOnExit: true }));
    writeFileSync(join(settings, 'plugin_remoteserver.json'), JSON.stringify({
        websocket_server_enabled: true, websocket_server_port: metadata,
        http_server_enabled: false, http_server_port: audio,
        password: 'local-daemon-test', use_ipv6: false,
    }));
    const run = (binary, flag) => execFileSync(binary, [flag], {
        env, timeout: 20000, stdio: ['ignore', 'pipe', 'inherit'], encoding: 'utf8',
    });
    try {
        run(app, '--enable-daemon');
        assert.equal(read().RemoteLibraryConnectLocal, true);
        assert.equal(read().SaveSessionOnExit, true);
        const server = JSON.parse(readFileSync(join(settings, 'plugin_remoteserver.json'), 'utf8'));
        assert.equal(server.websocket_server_enabled, true);
        assert.equal(server.http_server_enabled, false);
        assert.match(run(daemon, '--status'), /volume:/);
        run(daemon, '--stop');
        run(app, '--restore-daemon');
        assert.equal(read().RemoteLibraryConnectLocal, false);
        assert.match(run(daemon, '--running'), /is NOT running/);
    } finally {
        run(daemon, '--stop');
        rmSync(root, { recursive: true, force: true });
    }
}
check().catch(error => { console.error(error); process.exitCode = 1; });
