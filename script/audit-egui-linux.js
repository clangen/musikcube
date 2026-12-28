/* package lookups may use bundled libraries or the documented Linux runtimes. */
const fs = require('node:fs');
const path = require('node:path');

const systemLibraries = new Set([
    'libc.so.6', 'libdl.so.2', 'libgcc_s.so.1', 'libm.so.6', 'libpthread.so.0',
    'librt.so.1', 'libutil.so.1', 'ld-linux-x86-64.so.2', 'ld-linux-aarch64.so.1',
]);
const desktopLibraries = new Set([
    'libEGL.so.1', 'libGL.so.1', 'libGLESv2.so.2', 'libX11.so.6', 'libX11-xcb.so.1',
    'libXcursor.so.1', 'libXi.so.6', 'libXrandr.so.2', 'libxcb.so.1',
    'libwayland-client.so.0', 'libxkbcommon.so.0', 'libxkbcommon-x11.so.0',
]);
const optionalLibraries = new Map([
    ['libalsaout.so', 'libasound.so.2'],
    ['libmpris.so', 'libsystemd.so.0'],
    ['libpipewireout.so', 'libpipewire-0.3.so.0'],
    ['libportaudioout.so', 'libportaudio.so.2'],
    ['libprojectm.so', 'libGL.so.1'],
    ['libpulseout.so', 'libpulse.so.0'],
    ['libsndioout.so', 'libsndio.so.7.0'],
]);

const versionPattern = /^\d+\.\d+(?:\.\d+)?$/;

function compareVersions(left, right) {
    const a = left.split('.').map(Number);
    const b = right.split('.').map(Number);
    return (a[0] - b[0]) || (a[1] - b[1]) || ((a[2] || 0) - (b[2] || 0));
}

function within(root, file) {
    const relative = path.relative(root, file);
    return relative !== '..' && !relative.startsWith('..' + path.sep) && !path.isAbsolute(relative);
}

function resolves(root, search, name) {
    if (path.basename(name) !== name) return false;
    return search.some(directory => {
        const candidate = path.join(directory, name);
        return fs.statSync(candidate, { throwIfNoEntry: false })?.isFile() &&
            within(root, fs.realpathSync(candidate));
    });
}

function auditLinuxRuntime(stage, executable, libraries, maxGlibc, run) {
    const runtime = path.join(stage, 'musikcore');
    const plugins = path.join(runtime, 'plugins');
    const runtimeLib = path.join(runtime, 'lib');
    const hostLibraries = new Set();
    let glibc = '0.0';

    /* strip only staged copies, leaving the development SDK's symbols intact. */
    for (const library of libraries) {
        run('strip', ['--strip-unneeded', library]);
    }

    for (const file of [executable, ...libraries]) {
        /* each object resolves its own direct dependencies with DT_RUNPATH. */
        const origin = path.dirname(file);
        /* match plugin discovery when the packaged player is staged beside the TUI. */
        const search = file === executable ? [origin, runtime] : [...new Set([origin, runtime, runtimeLib])];
        const runpath = search.map(directory => {
            const relative = path.relative(origin, directory);
            return relative ? '$ORIGIN/' + relative : '$ORIGIN';
        });
        run('patchelf', ['--set-rpath', runpath.join(':'), file]);

        const dynamic = run('readelf', ['-d', file], { LC_ALL: 'C' });
        for (const [, name] of dynamic.matchAll(/\(NEEDED\).*?\[([^\]]+)\]/g)) {
            if (resolves(stage, search, name)) continue;
            const optional = origin === plugins && optionalLibraries.get(path.basename(file)) === name;
            const desktop = file === executable && desktopLibraries.has(name);
            if (!systemLibraries.has(name) && !desktop && !optional) {
                throw new Error(`${path.relative(stage, file)} needs unbundled library ${name}`);
            }
            hostLibraries.add(name);
        }

        const versions = run('readelf', ['--version-info', file], { LC_ALL: 'C' });
        const needs = versions.split('Version needs section')[1] || '';
        for (const [, version] of needs.matchAll(/Name: GLIBC_(\S+)/g)) {
            if (!versionPattern.test(version)) {
                throw new Error(`${path.relative(stage, file)} requires unsupported GLIBC_${version}`);
            }
            if (maxGlibc && compareVersions(version, maxGlibc) > 0) {
                throw new Error(`${path.relative(stage, file)} requires GLIBC_${version} above ${maxGlibc}`);
            }
            if (compareVersions(version, glibc) > 0) glibc = version;
        }
    }

    return { glibc, hostLibraries: [...hostLibraries].sort() };
}

module.exports = { auditLinuxRuntime, versionPattern };
