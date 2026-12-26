/* captures are opt-in and use an isolated profile populated by check.js. egui's
GPU screenshot feature writes a frame and exits; normal builds do neither. */
const fs = require('node:fs');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const { project: root, build, binary } = require('./paths');
const profile = process.argv[2];
if (!profile) {
    throw new Error('Usage: node tests/scripts/egui/capture.js /absolute/fixture-profile');
}
const output = path.join(build, process.env.MUSIKCUBE_CAPTURE_SIZE === 'minimum' ? 'captures-minimum' : 'captures');
fs.mkdirSync(output, { recursive: true });
for (const view of ['library', 'search', 'selected-playing', 'queue', 'new-playlist', 'smart-playlist', 'folders', 'equalizer', 'visualizers', 'settings', 'connections', 'remove-connection', 'server', 'long-metadata']) {
    fs.rmSync(path.join(output, `${view}.png`), { force: true });
    const result = spawnSync(binary, ['--library'], {
        cwd: root,
        env: {
            ...process.env,
            XDG_CONFIG_HOME: path.resolve(profile),
            MUSIKCUBE_GUI_CONFIG: path.resolve(profile),
            MUSIKCUBE_CAPTURE_TO: path.join(output, `${view}.png`),
            MUSIKCUBE_CAPTURE_VIEW: view,
        },
        encoding: 'utf8',
        timeout: 30000,
    });
    if (result.status !== 0 || !fs.existsSync(path.join(output, `${view}.png`))) {
        throw new Error(`${view}: ${result.stderr || result.error}`);
    }
    console.log(`${view}: ${path.join(output, `${view}.png`)}`);
}
