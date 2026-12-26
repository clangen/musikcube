/* Package the Windows applications with independent copies of the SDK runtime. */
const run = require('./run');
const { cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, renameSync, rmSync } = require('node:fs');
const { join, resolve } = require('node:path');

function copyContents(source, destination) {
    for (const name of readdirSync(source)) {
        cpSync(join(source, name), join(destination, name), { recursive: true });
    }
}

function packageApps(sdk, tui, winapi, egui, output) {
    for (const name of ['musikcore.dll', 'plugins']) {
        if (!existsSync(join(sdk, name))) throw new Error('SDK runtime is missing ' + name);
    }
    const archiver = join(process.env.ProgramFiles || 'C:/Program Files', '7-Zip', '7z.exe');
    const zip = existsSync(archiver) ? archiver : '7z';
    const terminal = { root: tui, files: ['musikcube.exe', 'musikcube-cmd.exe', 'resources/tui'] };
    const wtl = { root: winapi, files: ['musikcube-wtl.exe', 'resources/wtl'] };
    const apps = {
        tui: [terminal],
        wtl: [terminal, wtl],
        egui: [{ root: egui, files: ['musikcube-egui.exe', 'Fluent-Icons-LICENSE.txt'] }],
    };

    mkdirSync(output, { recursive: true });
    const scratch = mkdtempSync(join(output, '.stage-'));
    try {
        for (const [app, sources] of Object.entries(apps)) {
            const stage = join(scratch, app);
            mkdirSync(stage);
            copyContents(sdk, stage);
            for (const { root, files } of sources) {
                for (const entry of files) {
                    cpSync(join(root, entry), join(stage, entry), { recursive: true });
                }
            }
            run(process.execPath, [join(__dirname, 'scan-standalone-windows.js'), stage]);
            const name = 'musikcube-' + app + '-windows-x64.zip';
            const temporary = join(scratch, name);
            run(zip, ['a', '-tzip', '-mx=5', '-bso0', '-bsp0', temporary, '.'], { cwd: stage });
            if (app === 'tui' || app === 'wtl') {
                run(process.execPath, [join(__dirname, '../tests/scripts/check-windows-archive.js'), temporary, app]);
            }

            const archive = join(output, name);
            renameSync(temporary, archive);
            console.log(archive);
        }
    }
    finally {
        rmSync(scratch, { recursive: true, force: true });
    }
}

const args = process.argv.slice(2);
if (process.platform !== 'win32' || args.length !== 5) {
    console.error('Usage (Windows): node script/package-windows-clients.js <sdk-bin> <tui-bin> <winapi-bin> <egui-bin> <output>');
    process.exitCode = 1;
}
else {
    try {
        packageApps(...args.map(path => resolve(path)));
    }
    catch (error) {
        console.error(error.message);
        process.exitCode = 1;
    }
}
