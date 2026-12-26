/* build commands inherit the terminal unless their output is an input to
another step. keep arguments separate so paths with spaces survive unchanged. */
const { writeFileSync } = require('fs');
const { dirname } = require('path');
const { execFileSync } = require('child_process');

module.exports = function run(command, args, { capture = false, log, ...options } = {}) {
  if (log !== undefined) {
    writeFileSync(log, command + ' ' + args.join(' ') + '\n');
  }
  const output = log ?? 'inherit';
  return execFileSync(command, args, {
    cwd: dirname(__dirname),
    encoding: 'utf8',
    stdio: [capture || log !== undefined ? 'ignore' : 'inherit', capture ? 'pipe' : output, output],
    maxBuffer: 32 * 1024 * 1024,
    ...options,
  });
};
