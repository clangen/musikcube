/* Package the Windows applications with independent copies of the SDK runtime. */
const { spawnSync } = require('node:child_process');
const { copyFileSync, cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, renameSync, rmSync } = require('node:fs');
const { join, resolve } = require('node:path');

function run(command, args, options = {}) {
    const result = spawnSync(command, args, { stdio: 'inherit', ...options });
    if (result.error) throw result.error;
    if (result.status !== 0) throw new Error(command + ' failed with status ' + (result.signal || result.status));
    return result.stdout;
}

function cppRuntime() {
    const vswhere = join(process.env['ProgramFiles(x86)'] || 'C:/Program Files (x86)',
        'Microsoft Visual Studio', 'Installer', 'vswhere.exe');
    const installation = run(vswhere, [
        '-latest', '-version', '[18.0,19.0)', '-products', '*',
        '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath',
    ], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'inherit'] }).trim();
    if (!installation) throw new Error('Visual Studio 2026 C++ build tools are required.');
    const version = readFileSync(join(installation, 'VC/Auxiliary/Build/Microsoft.VCRedistVersion.default.txt'), 'utf8')
        .trim();
    const root = join(installation, 'VC/Redist/MSVC', version, 'x64');
    const crt = readdirSync(root).find(name => /^Microsoft\.VC\d+\.CRT$/i.test(name));
    if (!crt) throw new Error('Visual C++ runtime files not found under ' + root);
    return join(root, crt);
}

function copyContents(source, destination) {
    for (const name of readdirSync(source)) {
        cpSync(join(source, name), join(destination, name), { recursive: true });
    }
}

function packageApps(sdk, tui, bindings, output) {
    for (const name of ['musikcore.dll', 'plugins']) {
        if (!existsSync(join(sdk, name))) throw new Error('SDK runtime is missing ' + name);
    }
    const crt = cppRuntime();
    const archiver = join(process.env.ProgramFiles || 'C:/Program Files', '7-Zip', '7z.exe');
    const zip = existsSync(archiver) ? archiver : '7z';
    const terminal = { root: tui, files: ['musikcube.exe', 'musikcube-cmd.exe', 'resources/tui'] };
    const wtl = { root: bindings, files: ['musikcube-wtl.exe', 'resources/wtl'] };
    const apps = {
        tui: [terminal, wtl],
        wtl: [wtl],
        egui: [{ root: bindings, files: ['musikcube-egui.exe'] }],
        ratatui: [{ root: bindings, files: ['musikcube-ratatui.exe'] }],
        dotnet: [{ root: bindings, files: ['musikcube-winui.exe', 'musikcore-dotnet.dll', 'winui'] }],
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
            if (app === 'dotnet') {
                copyContents(crt, stage);
                // The launcher starts a separate executable inside winui/.
                copyContents(crt, join(stage, 'winui'));
            } else {
                run(process.execPath, [join(__dirname, 'scan-standalone-windows.js'), stage]);
            }
            const name = 'musikcube-' + app + '-windows-x64.zip';
            const temporary = join(scratch, name);
            run(zip, ['a', '-tzip', '-mx=5', '-bso0', '-bsp0', temporary, '.'], { cwd: stage });
            if (app === 'tui') {
                run(process.execPath, [join(__dirname, '../tests/scripts/check-windows-archive.js'), temporary]);

                /* keep the existing combined download name without compressing the same package twice. */
                const combined = 'musikcube-tui-wtl-windows-x64.zip';
                copyFileSync(temporary, join(scratch, combined));
                renameSync(join(scratch, combined), join(output, combined));
                console.log(join(output, combined));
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
if (process.platform !== 'win32' || args.length !== 4) {
    console.error('Usage (Windows): node script/package-windows-clients.js <sdk-bin> <tui-bin> <bindings-bin> <output>');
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
