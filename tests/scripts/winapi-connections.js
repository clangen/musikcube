// Run each server and each launch with an isolated Windows settings directory.
const { spawn, spawnSync } = require('node:child_process');
const { once } = require('node:events');
const { createInterface } = require('node:readline');
const fs = require('node:fs');
const net = require('node:net');
const os = require('node:os');
const path = require('node:path');

const [program, plugins] = process.argv.slice(2);
const root = fs.mkdtempSync(path.join(os.tmpdir(), 'wtl-connections-'));
const servers = new Map();

function environment(name, port) {
    const directory = path.join(root, name);
    const settings = path.join(directory, 'musikcube');
    fs.mkdirSync(settings, { recursive: true });
    fs.writeFileSync(path.join(settings, 'plugin_remoteserver.json'), JSON.stringify({
        websocket_server_enabled: !!port,
        websocket_server_port: port || 7905,
        http_server_enabled: false,
        use_ipv6: false,
        password: 'fixture-' + port,
    }));
    return { ...process.env, WTL_CONNECTION_TEST: '1', MUSIKCUBE_GUI_CONFIG: '', APPDATA: directory, LOCALAPPDATA: directory, USERPROFILE: directory, HOME: directory };
}

async function serve(name, port) {
    if (!port) {
        const listener = net.createServer();
        listener.listen(0, '127.0.0.1');
        await once(listener, 'listening');
        port = listener.address().port;
        await new Promise(resolve => listener.close(resolve));
    }

    const child = spawn(program, ['serve', plugins], {
        env: environment(name, port),
        stdio: ['pipe', 'pipe', 'inherit'],
        windowsHide: true,
    });
    servers.set(name, child);
    await new Promise((resolve, reject) => {
        child.once('error', reject);
        child.once('exit', () => reject(new Error(name + ' failed to start')));
        child.stdout.once('data', resolve);
    });
    return String(port);
}

async function run() {
    try {
        const studio = await serve('studio');
        const home = await serve('home');
        const env = environment('client');

        for (const mode of ['setup', 'remote', 'local']) {
            const result = spawnSync(program, [mode, plugins, studio, home], {
                env, stdio: 'inherit', windowsHide: true, timeout: 15000,
            });
            if (result.error || result.status !== 0) {
                throw result.error || new Error(mode + ' failed with exit code ' + result.status);
            }
        }

        // Wait until both tabs are connected before disconnecting the background server.
        const client = spawn(program, ['disconnected', plugins, studio, home], {
            env, stdio: ['ignore', 'pipe', 'inherit'], windowsHide: true, timeout: 15000,
        });
        const commands = createInterface({ input: client.stdout });
        commands.on('line', line => {
            if (line.startsWith('restart ')) {
                const name = line.slice(8);
                const child = servers.get(name);
                child.once('exit', () => {
                    serve(name, Number(name === 'home' ? home : studio)).catch(error => {
                        console.error(error);
                        client.kill();
                    });
                });
                child.stdin.end();
            }
        });
        const [status] = await once(client, 'exit');
        if (status !== 0) {
            throw new Error('disconnected client exited with code ' + status);
        }
    }
    finally {
        for (const child of servers.values()) {
            if (child.exitCode === null) {
                child.stdin.end();
                await once(child, 'exit');
            }
        }
        fs.rmSync(root, { recursive: true, force: true, maxRetries: 3 });
    }
}

run().catch(error => {
    console.error(error);
    process.exitCode = 1;
});
