/* check the actual release ZIP so staging and archive path mistakes are both visible. */
const { execFileSync } = require('node:child_process');
const { existsSync } = require('node:fs');
const { join, resolve } = require('node:path');

const sevenZip = join(process.env.ProgramFiles || 'C:/Program Files', '7-Zip', '7z.exe');
const [input, variant] = process.argv.slice(2);
if (!input || !['tui', 'winapi'].includes(variant)) {
    throw new Error('Usage: node check-windows-archive.js <archive> <tui|winapi>');
}
const archive = resolve(input);
const terminal = [
    'LICENSE.txt',
    'musikcube.exe',
    'musikcube-cmd.exe',
    'musikcore.dll',
    'plugins/ffmpegdecoder.dll',
    'plugins/wasapiout.dll',
    'resources/tui/locales/en_US.json',
];
const desktop = [
    'musikcube-winapi.exe',
    'resources/wtl/locales/en_US.json',
    'resources/wtl/themes/dark/theme.json',
    'resources/wtl/themes/dark/icons/equalizer.ico',
];

/* limit the listing to these files so a large set of visualizer presets cannot overflow the output buffer. */
const listing = execFileSync(existsSync(sevenZip) ? sevenZip : '7z',
    ['l', '-slt', '-ba', archive, ...terminal, ...desktop], { encoding: 'utf8' });
const paths = new Set(Array.from(listing.matchAll(/^Path = (.+)$/gm), match => match[1].replaceAll('\\', '/')));

for (const file of variant === 'winapi' ? [...terminal, ...desktop] : terminal) {
    if (!paths.has(file)) {
        throw new Error(`${archive} is missing ${file}`);
    }
}

if (variant === 'tui' && desktop.some(file => paths.has(file))) {
    throw new Error(`${archive} unexpectedly includes WinAPI`);
}
console.log(`Verified ${variant} package in ${archive}`);
