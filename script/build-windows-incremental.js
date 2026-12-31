const run = require('./run');

const configuration = process.argv[2] ?? 'release';
if (process.argv.length > 3 || !['release', 'debug'].includes(configuration)) {
  console.error('Usage: node script/build-windows-incremental.js [release|debug]');
  process.exit(1);
}

try {
  run('cmake', [
    '--build',
    '--preset',
    `windows-${configuration}`,
    '--parallel',
    '--target',
    'musikcube',
    'musikcube-cmd',
    'musikcube-winapi',
    'musikcube-egui',
  ]);
} catch (error) {
  console.error(error.message);
  process.exitCode = error.status ?? 1;
}
