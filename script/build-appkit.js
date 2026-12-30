/* include the launcher and terminal player when the full distribution is available. */
const { existsSync, accessSync, constants, copyFileSync, cpSync, mkdirSync, rmSync, statSync } = require('node:fs');
const { join, resolve } = require('node:path');
const { parseArgs } = require('node:util');
const run = require('./run');

const root = resolve(__dirname, '..');
const source = join(root, 'src/musikcube/appkit');
const build = join(root, 'build/appkit');
const out = join(build, 'bin');
const themes = join(root, 'src/musikcube/shared/themes');
const icon = join(build, 'resources/musikcube.icns');
const executable = join(out, 'musikcube-appkit');

function sign(file) {
    run('codesign', ['--force', '--sign', '-', file]);
}

function stageBundle(runtime, launcher) {
    const app = join(out, 'musikcube.app');
    const contents = join(app, 'Contents');
    const binaries = join(contents, 'MacOS');
    const resources = join(contents, 'Resources');
    const plist = join(contents, 'Info.plist');

    /* a removed plugin must not survive a rebuild. */
    rmSync(app, { recursive: true, force: true });
    mkdirSync(binaries, { recursive: true });
    const files = ['libmusikcore.dylib', 'lib', 'plugins'];
    if (launcher) {
        files.push('musikcube', 'musikcubed', 'themes', 'locales', 'share/terminfo');
    }
    for (const file of files) {
        cpSync(join(runtime, file), join(resources, 'musikcore', file), { recursive: true, verbatimSymlinks: true });
    }
    cpSync(themes, join(resources, 'themes'), { recursive: true });
    copyFileSync(icon, join(resources, 'musikcube.icns'));
    copyFileSync(executable, join(binaries, 'musikcube'));
    copyFileSync(join(source, 'Info.plist'), plist);

    if (launcher) {
        const name = 'musikcube-launcher';
        run('strip', ['-o', join(binaries, name), join(build, name)]);
    } else {
        /* the SDK alone has no terminal player to offer. */
        run('plutil', ['-replace', 'CFBundleExecutable', '-string', 'musikcube', plist]);
        run('plutil', ['-replace', 'CFBundleIdentifier', '-string', 'io.musikcube.carbon', plist]);
    }
    sign(app);
    run('codesign', ['--verify', '--deep', '--strict', app]);
    console.log('Staged ' + app);
}

function buildAppKit(args) {
    const { values } = parseArgs({ args, options: { sdk: { type: 'string' }, standalone: { type: 'string' } } });
    /* use the same build tree as a regular developer build. keep SDK builds isolated. */
    if (!values.sdk && !process.env.MUSIKCORE_SDK && !values.standalone) {
        const directory = existsSync(join(root, 'CMakeCache.txt')) ? root : join(root, 'build/native');
        run('cmake', ['-S', root, '-B', directory, '-DMUSIKCUBE_BUILD_NATIVE_APP=ON']);
        run('cmake', ['--build', directory, '--target', 'musikcube-appkit', '--parallel']);
        return;
    }

    const sdk = resolve(values.sdk || process.env.MUSIKCORE_SDK || join(root, 'build/sdk'));
    const runtime = join(sdk, 'share/musikcube');
    const standalone = values.standalone && resolve(values.standalone);
    if (standalone) {
        for (const name of ['musikcube', 'musikcubed']) {
            const file = join(standalone, name);
            if (!statSync(file, { throwIfNoEntry: false })?.isFile()) {
                throw new Error(`--standalone requires an extracted macOS distribution. Missing ${file}`);
            }
            accessSync(file, constants.X_OK);
        }
    }

    run('cmake', ['-S', source, '-B', build, '-DCMAKE_BUILD_TYPE=Release', '-DMUSIKCORE_SDK=' + sdk]);
    run('cmake', ['--build', build, '--config', 'Release', '--parallel']);
    run('cmake', ['-E', 'copy_directory', runtime, join(out, 'musikcore')]);
    run('strip', ['-o', executable, join(build, 'musikcube-appkit')]);
    sign(executable);
    cpSync(themes, join(out, 'resources/wtl/themes'), { recursive: true });
    copyFileSync(icon, join(out, 'resources/musikcube.icns'));
    console.log('Staged ' + executable);

    stageBundle(standalone || runtime, Boolean(standalone));
}

buildAppKit(process.argv.slice(2));
