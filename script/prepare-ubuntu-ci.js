const { spawnSync } = require('node:child_process');

/* The standalone build stages its target libraries separately. */
const packages = [
  'build-essential',
  'clang',
  'binutils',
  'cmake',
  'ninja-build',
  'pkg-config',
  'patchelf',
  'libexpat1-dev',
  'libsndio7.0',
  'perl',
  'patch',
  'git',
  'wget',
  'ca-certificates',
  'tar',
  'gzip',
  'bzip2',
  'xz-utils',
  'rpm',
];

function aptGet(args) {
  const root = process.getuid() === 0;
  const command = root ? 'env' : 'sudo';
  const prefix = root ? [] : ['-n', 'env'];
  const result = spawnSync(command, [
    ...prefix, 'DEBIAN_FRONTEND=noninteractive', 'apt-get', ...args,
  ], { stdio: 'inherit' });

  if (result.error) {
    throw result.error;
  }
  if (result.status !== 0) {
    throw new Error(`apt-get ${args[0]} failed (${result.signal || result.status}). Run as root or with passwordless sudo.`);
  }
}

try {
  aptGet(['update']);
  aptGet(['install', '--yes', '--no-install-recommends', ...packages]);
} catch (error) {
  console.error(error.message);
  process.exitCode = 1;
}
