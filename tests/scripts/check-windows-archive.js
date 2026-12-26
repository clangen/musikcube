/* check the actual release ZIP so staging and archive path mistakes are both visible. */
const { execFileSync } = require('node:child_process');
const { existsSync } = require('node:fs');
const { join, resolve } = require('node:path');

const sevenZip = join(process.env.ProgramFiles || 'C:/Program Files', '7-Zip', '7z.exe');
const archive = resolve(process.argv[2]);
const required = [
    'musikcube.exe',
    'musikcube-cmd.exe',
    'musikcube-wtl.exe',
    'musikcore.dll',
    'plugins/ffmpegdecoder.dll',
    'plugins/wasapiout.dll',
    'resources/tui/locales/en_US.json',
    'resources/wtl/locales/en_US.json',
    'resources/wtl/themes/dark/theme.json',
    'resources/wtl/themes/dark/icons/equalizer.ico',
];

/* limit the listing to these files so a large set of visualizer presets cannot overflow the output buffer. */
const listing = execFileSync(existsSync(sevenZip) ? sevenZip : '7z',
    ['l', '-slt', '-ba', archive, ...required], { encoding: 'utf8' });
const paths = new Set(Array.from(listing.matchAll(/^Path = (.+)$/gm), match => match[1].replaceAll('\\', '/')));

for (const file of required) {
    if (!paths.has(file)) {
        throw new Error(`${archive} is missing ${file}`);
    }
}

console.log(`Verified terminal and WTL applications in ${archive}`);
