const { spawn } = require('node:child_process');
const { once } = require('node:events');
const { writeFileSync } = require('node:fs');
const { join } = require('node:path');
const { randomUUID } = require('node:crypto');
const { createInterface } = require('node:readline');
const { daemonPorts } = require('../ui/scenarios/local-daemon');

const [serverRoot, clientRoot, plugins, c, cpp] = process.argv.slice(2);

async function run() {
    const [port] = await daemonPorts();
    const password = randomUUID();
    writeFileSync(join(serverRoot, 'musikcube', 'plugin_remoteserver.json'), JSON.stringify({
        websocket_server_enabled: true,
        websocket_server_port: port,
        http_server_enabled: false,
        use_ipv6: false,
        password,
    }));

    const children = new Set();
    function start(executable, args, root) {
        const child = spawn(executable, args, {
            env: { ...process.env, HOME: root, XDG_CONFIG_HOME: root, APPDATA: root, MUSIKCORE_REMOTE_PASSWORD: password },
            stdio: ['pipe', 'pipe', 'inherit'],
        });
        children.add(child);
        const closed = once(child, 'close').then(([code, signal]) => {
            children.delete(child);
            if (code !== 0) {
                throw new Error(`${executable} ${args.join(' ')} failed with ${signal || code}`);
            }
        });
        return { child, closed };
    }

    const host = start(cpp, ['--serve', plugins], serverRoot);
    const lines = createInterface({ input: host.child.stdout });
    const timeout = setTimeout(() => {
        console.error('Installed remote playback timed out');
        for (const child of children) {
            child.kill('SIGKILL');
        }
    }, 30000);
    try {
        const controllers = async () => {
            const [line] = await once(lines, 'line');
            if (line !== 'ready') {
                throw new Error('Unexpected playback host output ' + line);
            }
            for (const executable of [c, cpp]) {
                const client = start(executable, [String(port)], clientRoot);
                client.child.stdin.end();
                await client.closed;
            }
        };
        await Promise.race([controllers(), host.closed.then(() => {
            throw new Error('Playback host exited early');
        })]);
        host.child.stdin.end();
        await host.closed;
    }
    finally {
        clearTimeout(timeout);
        for (const child of children) {
            child.kill();
        }
    }
}

run().catch(error => {
    console.error(error.message);
    process.exitCode = 1;
});
