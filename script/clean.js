const run = require('./shared/run');

const usage = 'Usage: node script/clean.js';
if (process.argv.length > 2) {
  if (process.argv.length === 3 && ['--help', '-h'].includes(process.argv[2])) {
    console.log(usage);
  } else {
    console.error(usage);
    process.exitCode = 1;
  }
  return;
}

try {
  if (process.platform === 'win32') {
    run('cmd.exe', ['/d', '/c', 'script\\windows\\clean.bat']);
  } else {
    run('sh', ['script/unix/clean.sh']);
  }
} catch (error) {
  console.error(error.message);
  process.exitCode = error.status ?? 1;
}
