/* build egui beside the native players, or package it with an installed SDK. */
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { spawnSync } = require('node:child_process');

const workspace = require('./shared/root');

/* native builds on each host use the same layout and preserve Rust unwinding:
strip symbols through Cargo rather than changing panic behavior or stripping
exported symbols from the shared library. */
function platformPlan(platform) {
    const plans = {
        darwin: { name: 'macos', executable: 'musikcube-egui', library: 'libmusikcore.dylib', archive: '.tar.gz' },
        linux: { name: 'linux', executable: 'musikcube-egui', library: 'libmusikcore.so', archive: '.tar.gz' },
        win32: { name: 'windows', executable: 'musikcube-egui.exe', library: 'musikcore.dll', archive: '.zip' },
    };
    if (!plans[platform]) {
        throw new Error(`Unsupported packaging platform: ${platform}`);
    }
    return plans[platform];
}

function hasRuntime(directory, plan) {
    return fs.statSync(path.join(directory, plan.library), { throwIfNoEntry: false })?.isFile()
        && fs.statSync(path.join(directory, 'plugins'), { throwIfNoEntry: false })?.isDirectory();
}

function playerDirectory(root, configuration = 'Release') {
    return path.join(root, 'bin', configuration.toLowerCase());
}

/* a local build shares the native players' core, plugins and vendor libraries.
only Windows needs a separate import library from the CMake build tree. */
function localBuild(root, plan, configuration = 'Release') {
    const runtime = playerDirectory(root, configuration);
    if (!hasRuntime(runtime, plan)) {
        throw new Error(`Build musikcube first. Expected ${plan.library} and plugins/ in ${runtime}`);
    }
    if (plan.name !== 'windows') {
        return { runtime, link: runtime };
    }

    for (const build of ['windows-x64', 'windows-x64-ninja', 'sdk-windows']) {
        const link = path.join(root, 'build', build, 'lib', configuration);
        if (fs.statSync(path.join(link, 'musikcore.lib'), { throwIfNoEntry: false })?.isFile()) {
            return { runtime, link };
        }
    }
    throw new Error(`Missing musikcore.lib. Build the windows-${configuration.toLowerCase()} preset.`);
}

/* accept installed SDK runtime layouts without copying
headers, build caches, or another application's executables into the archive. */
function findRuntime(sdk, plan) {
    const bin = path.join(sdk, 'bin');
    const candidates = plan.name === 'windows' ? [bin] : [path.join(sdk, 'share', 'musikcube'), bin, sdk];
    for (const runtime of candidates) {
        if (hasRuntime(runtime, plan)) {
            return runtime;
        }
    }
    throw new Error(`SDK runtime must contain ${plan.library} and plugins/: ${sdk}`);
}

/* the Windows loader resolves the core and its vendor DLLs beside the EXE.
the frontend discovers plugins relative to that exact loaded core. */
function stageWindowsRuntime(runtime, stage) {
    for (const entry of fs.readdirSync(runtime, { withFileTypes: true })) {
        const source = path.join(runtime, entry.name);
        if (path.extname(entry.name).toLowerCase() === '.dll' && fs.statSync(source).isFile()) {
            fs.copyFileSync(source, path.join(stage, entry.name));
        }
    }
    copyRuntime(path.join(runtime, 'plugins'), path.join(stage, 'plugins'));
}

/* only publish runnable files. other players share bin/ and the Windows runtime. */
function stagePlayer(root, stage, plan) {
    const windows = plan.name === 'windows';
    const bin = playerDirectory(root);
    fs.mkdirSync(bin, { recursive: true });
    if (windows) {
        if (!fs.existsSync(path.join(bin, 'musikcube.exe')) || !fs.existsSync(path.join(bin, plan.library))) {
            stageWindowsRuntime(stage, bin);
        }
    } else {
        copyRuntime(path.join(stage, 'musikcore'), path.join(bin, 'musikcore'));
    }
    fs.copyFileSync(path.join(stage, plan.executable), path.join(bin, plan.executable));
    return bin;
}

/* preserve relative soname aliases. Node's default symlink copying can turn
relative links into build-machine paths, which would break a relocated archive. */
function copyRuntime(source, destination) {
    fs.cpSync(source, destination, {
        recursive: true,
        dereference: false,
        verbatimSymlinks: true,
        filter: file => path.basename(file) !== '.DS_Store',
    });
    for (const file of walk(destination)) {
        if (fs.lstatSync(file).isSymbolicLink()) {
            const target = fs.readlinkSync(file);
            const resolved = path.resolve(path.dirname(file), target);
            if (path.isAbsolute(target) || !resolved.startsWith(`${path.resolve(destination)}${path.sep}`)) {
                throw new Error(`Runtime has a non-relocatable symlink: ${file} -> ${target}`);
            }
        }
    }
}

/* enumerate files and links without following directory links outside staging. */
function walk(directory) {
    return fs.readdirSync(directory).flatMap(name => {
        const file = path.join(directory, name);
        return fs.lstatSync(file).isDirectory() ? walk(file) : [file];
    });
}

function parseOptions(args, env = process.env) {
    if (args.includes('--debug') && args.length !== 1) {
        throw new Error('--debug selects a local build and cannot be combined with SDK packaging options.');
    }
    const debug = args[0] === '--debug';
    const local = debug || (!args.length && !env.MUSIKCORE_SDK);
    const options = {
        local,
        configuration: debug ? 'Debug' : 'Release',
        sdk: local ? workspace : path.resolve(env.MUSIKCORE_SDK || path.join(workspace, 'build/sdk')),
        output: path.join(workspace, 'build', 'dist'),
    };
    if (local) {
        return options;
    }

    for (let index = 0; index < args.length; ++index) {
        const option = args[index];
        if (option === '--package-only') {
            options.packageOnly = true;
            continue;
        }
        if (option === '--zig' || option === '--stage-only' || option === '--stage-bin') {
            if (option === '--zig') options.zig = true;
            else if (option === '--stage-only') options.stageOnly = true;
            else options.stageBin = true;
            continue;
        }
        const value = args[++index];
        if (!['--sdk', '--output', '--max-glibc'].includes(option) || !value || value.startsWith('--')) {
            throw new Error('Usage: node script/build-egui.js --debug | [--package-only] [--sdk PREFIX] [--output DIRECTORY] [--stage-only [--stage-bin]] [--zig] [--max-glibc VERSION]');
        }
        if (option === '--max-glibc') {
            const { versionPattern } = require('./linux/audit-egui');
            if (!versionPattern.test(value)) throw new Error('--max-glibc expects a version such as 2.34');
            options.maxGlibc = value;
        } else {
            options[option.slice(2)] = path.resolve(value);
        }
    }
    if (options.stageBin && !options.stageOnly) {
        throw new Error('--stage-bin requires --stage-only');
    }
    if (options.stageBin && options.packageOnly) {
        throw new Error('--stage-bin would overwrite the --package-only input in bin/release.');
    }
    return options;
}

async function main(args) {
    const options = parseOptions(args);
    const plan = platformPlan(process.platform);
    if (options.maxGlibc && process.platform !== 'linux') {
        throw new Error('--max-glibc is available on Linux');
    }
    if (options.zig && (process.platform !== 'linux' || process.arch !== 'x64')) {
        throw new Error('--zig requires Linux x86-64');
    }
    const local = options.local ? localBuild(workspace, plan, options.configuration) : null;
    const runtime = local?.runtime ?? findRuntime(options.sdk, plan);
    if (!fs.existsSync(path.join(options.sdk, 'include', 'musikcore', 'musikcore.h'))) {
        throw new Error(`SDK public headers are missing: ${options.sdk}`);
    }
    if (!local && !options.packageOnly && process.platform === 'win32' &&
        !fs.existsSync(path.join(options.sdk, 'lib', 'musikcore.lib')))
    {
        throw new Error(`Windows SDK import library is missing: ${path.join(options.sdk, 'lib', 'musikcore.lib')}`);
    }
    const log = path.join(workspace, 'build', 'distribution.log');
    fs.mkdirSync(path.dirname(log), { recursive: true });
    fs.writeFileSync(log, '');

    /* a shell may not include rustup's bin directory, and a locally staged
    toolchain needs its own homes to find the matching compiler. */
    const toolchainEnv = {};
    const cargoName = process.platform === 'win32' ? 'cargo.exe' : 'cargo';
    const localCargo = path.join(workspace, 'build', 'tooling', 'cargo');
    const localRustup = path.join(workspace, 'build', 'tooling', 'rustup');
    const localBin = path.join(localCargo, 'bin');
    const userBin = path.join(process.env.CARGO_HOME || path.join(os.homedir(), '.cargo'), 'bin');
    let cargo = 'cargo';
    const available = spawnSync(cargo, ['--version'], { encoding: 'utf8' });
    if (available.error?.code === 'ENOENT') {
        if (fs.existsSync(path.join(userBin, cargoName))) {
            cargo = path.join(userBin, cargoName);
        } else if (fs.existsSync(path.join(localBin, cargoName)) && fs.existsSync(localRustup)) {
            cargo = path.join(localBin, cargoName);
            toolchainEnv.CARGO_HOME = localCargo;
            toolchainEnv.RUSTUP_HOME = localRustup;
            toolchainEnv.PATH = `${localBin}${path.delimiter}${process.env.PATH || ''}`;
        } else {
            throw new Error('Cargo was not found. Install Rust with rustup, then restart the terminal.');
        }
    }
    const localClang = path.join(workspace, 'build', 'tooling', 'libclang', 'runtimes', 'win-x64', 'native');
    if (process.platform === 'win32' && !process.env.LIBCLANG_PATH && fs.existsSync(path.join(localClang, 'libclang.dll'))) {
        toolchainEnv.LIBCLANG_PATH = localClang;
    }

    /* retain compiler/loader diagnostics without flooding successful builds. */
    function run(command, arguments_, extraEnv = {}) {
        const result = spawnSync(command, arguments_, {
            cwd: workspace,
            env: { ...process.env, ...toolchainEnv, MUSIKCORE_SDK: options.sdk, ...extraEnv },
            encoding: 'utf8',
            maxBuffer: 64 * 1024 * 1024,
        });
        fs.appendFileSync(log, `${command} ${arguments_.join(' ')}\n${result.stdout || ''}${result.stderr || ''}`);
        if (result.error || result.status !== 0) {
            throw new Error(`${command} failed: ${result.error || result.stderr}\nSee ${log}`);
        }
        return result.stdout;
    }

    const metadata = JSON.parse(run(cargo, ['metadata', '--locked', '--no-deps', '--format-version=1']));
    const egui = 'musikcube-egui';
    const version = metadata.packages.find(package_ => package_.name === egui).version;
    const name = `${egui}-${version}-${plan.name}-${process.arch}`;
    const stageRoot = path.join(workspace, 'build', 'package-stage');
    const stage = path.resolve(stageRoot, name);
    if (path.dirname(stage) !== stageRoot) {
        throw new Error(`Invalid package directory: ${stage}`);
    }
    if (options.zig) {
        options.maxGlibc ??= require('./linux/stage-zig-toolchain').glibcVersion;
    }

    /* CI packages the executable from the same build that produced the SDK.
    keep all stripping, loader changes and signing confined to the staged copy. */
    let source;
    if (options.packageOnly) {
        source = path.join(playerDirectory(workspace), plan.executable);
        if (!fs.statSync(source, { throwIfNoEntry: false })?.isFile()) {
            throw new Error(`Missing ${source}. Build the musikcube-egui Release target first.`);
        }
    } else {
        const cargoEnv = {
            MUSIKCORE_RUNTIME_DIR: runtime,
            MUSIKCORE_LINK_DIR: local?.link ?? (plan.name === 'windows' ? path.join(options.sdk, 'lib') : runtime),
        };
        if (options.zig) {
            const zig = require('./linux/stage-zig-toolchain');
            const { wrappers } = await zig.stage(path.dirname(workspace));
            cargoEnv.CARGO_TARGET_X86_64_UNKNOWN_LINUX_GNU_LINKER = path.join(wrappers, 'cc');
        }

        console.log(`Building ${options.configuration} frontend...`);
        const profile = options.configuration === 'Release'
            ? ['--release', '--config', 'profile.release.strip="symbols"']
            : [];
        const messages = run(cargo, ['build', '--locked', ...profile, '-p', egui,
            '--message-format=json-render-diagnostics'], cargoEnv);
        const artifacts = messages.split('\n').filter(Boolean).map(line => JSON.parse(line))
            .filter(message => message.reason === 'compiler-artifact' && message.executable);
        source = artifacts.find(message => message.target.name === egui)?.executable;
        if (!source) {
            throw new Error('Cargo did not report the egui executable.');
        }
    }
    if (local) {
        const executable = path.join(runtime, plan.executable);
        fs.copyFileSync(source, executable);
        console.log(`Launch: ${executable}\nLog: ${log}`);
        return { stage: runtime };
    }

    fs.rmSync(stage, { recursive: true, force: true });
    fs.mkdirSync(stage, { recursive: true });
    fs.copyFileSync(path.join(workspace, 'LICENSE.txt'), path.join(stage, 'LICENSE.txt'));
    fs.copyFileSync(path.join(workspace, 'src/musikcube/shared/themes/LICENSE'), path.join(stage, 'Fluent-Icons-LICENSE.txt'));
    const executable = path.join(stage, plan.executable);
    fs.copyFileSync(source, executable);
    if (process.platform !== 'win32') fs.chmodSync(executable, 0o755);
    if (process.platform === 'win32') {
        stageWindowsRuntime(runtime, stage);
    } else {
        copyRuntime(runtime, path.join(stage, 'musikcore'));
    }
    let linuxRuntime;

    if (process.platform === 'darwin') {
        /* discard the absolute development SDK path. relative search paths
        remain, and the copied runtime keeps its audited loader-relative paths. */
        const commands = run('otool', ['-l', executable]);
        const rpaths = [...commands.matchAll(/cmd LC_RPATH\s+cmdsize \d+\s+path (.*?) \(offset \d+\)/g)].map(match => match[1]);
        for (const rpath of new Set(rpaths)) {
            if (path.isAbsolute(rpath)) run('install_name_tool', ['-delete_rpath', rpath, executable]);
        }
        const libraries = walk(path.join(stage, 'musikcore')).filter(file => fs.lstatSync(file).isFile() && file.endsWith('.dylib'));
        for (const file of [executable, ...libraries]) {
            const dependencies = run('otool', ['-L', file]).split('\n').slice(1)
                .map(line => line.trim().split(' (compatibility version')[0]).filter(Boolean);
            for (const dependency of dependencies) {
                if (path.isAbsolute(dependency) && !dependency.startsWith('/System/') && !dependency.startsWith('/usr/lib/')) {
                    throw new Error(`Unbundled dependency in ${file}: ${dependency}`);
                }
            }
            run('codesign', ['--force', '--sign=-', file]);
            run('codesign', ['--verify', '--strict', file]);
        }
        // TODO(macOS): Developer ID signing/notarization is required for a public signed release; ad hoc signing is for local distribution/testing.
    } else if (process.platform === 'linux') {
        const { auditLinuxRuntime } = require('./linux/audit-egui');
        const libraries = walk(path.join(stage, 'musikcore')).filter(file =>
            fs.lstatSync(file).isFile() && /\.so(?:\.[^/]+)?$/.test(file));
        linuxRuntime = auditLinuxRuntime(stage, executable, libraries, options.maxGlibc, run);
        console.log(`Linux runtime requires glibc ${linuxRuntime.glibc} or newer.`);
    }

    const provenance = path.join(options.sdk, 'build-info.json');
    fs.writeFileSync(path.join(stage, 'build-info.json'), `${JSON.stringify({
        applicationVersion: version,
        platform: plan.name,
        architecture: process.arch,
        ...(linuxRuntime ? { linuxRuntime } : {}),
        sdk: fs.existsSync(provenance) ? JSON.parse(fs.readFileSync(provenance, 'utf8')) : null,
    }, null, 2)}\n`);
    const launch = process.platform === 'win32'
        ? 'Launch musikcube-egui.exe with the supplied DLLs and plugins/ beside it.\n'
        : 'Launch musikcube-egui with musikcore/ beside the executable.\n';
    const prerequisites = linuxRuntime
        ? `Linux requires glibc ${linuxRuntime.glibc} or newer, an X11 or Wayland session with OpenGL drivers, and system CA certificates for HTTPS.\n`
        : process.platform === 'win32'
            ? 'Install the matching Microsoft Visual C++ Redistributable if VCRUNTIME140.dll is missing.\n'
            : '';
    fs.writeFileSync(path.join(stage, 'README.txt'), launch + prerequisites);

    if (options.stageOnly) {
        const output = options.stageBin ? stagePlayer(workspace, stage, plan) : stage;
        console.log(`Launch: ${path.join(output, plan.executable)}\nLog: ${log}`);
        return { stage: output };
    }

    fs.mkdirSync(options.output, { recursive: true });
    console.log(`Archiving ${name}...`);
    const archive = path.join(options.output, `${name}${plan.archive}`);
    const temporary = `${archive}.tmp${process.platform === 'win32' ? '.zip' : ''}`;
    try {
        if (process.platform === 'win32') {
            const compress = '$ErrorActionPreference = "Stop"; Compress-Archive -LiteralPath $env:MUSIKCUBE_PACKAGE_STAGE -DestinationPath $env:MUSIKCUBE_PACKAGE_ARCHIVE -Force';
            run('powershell.exe', ['-NoProfile', '-NonInteractive', '-EncodedCommand', Buffer.from(compress, 'utf16le').toString('base64')],
            { MUSIKCUBE_PACKAGE_STAGE: stage, MUSIKCUBE_PACKAGE_ARCHIVE: temporary });
        } else {
            run('tar', ['-czf', temporary, '-C', path.dirname(stage), name]);
        }
        fs.renameSync(temporary, archive);
    } finally {
        fs.rmSync(temporary, { force: true });
    }
    console.log(`Staged: ${stage}\nArchive: ${archive}\nLog: ${log}`);
    return { stage, archive };
}

module.exports = { platformPlan, findRuntime, localBuild, copyRuntime, stageWindowsRuntime, stagePlayer, parseOptions };
if (require.main === module) {
    main(process.argv.slice(2)).catch(error => {
        console.error(error.message);
        process.exitCode = 1;
    });
}
