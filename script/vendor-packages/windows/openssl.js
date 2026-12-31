const { mkdirSync } = require('node:fs');
const { join } = require('node:path');

module.exports = function buildOpenSSL({ root, env, source, prefix, execute }) {
  const out = prefix('Release');
  const cwd = join(root, 'Release', 'openssl');
  mkdirSync(cwd, { recursive: true });
  const perl = join(source('perl'), 'perl', 'bin');
  const jom = join(source('jom'), 'jom.exe');
  /* shared OpenSSL defaults to /MD. MSVC appends _CL_ after makefile flags. */
  const options = {
    cwd,
    env: { ...env, PATH: [perl, source('nasm'), env.PATH].join(';'), _CL_: '/MT /FS', LC_ALL: 'C' },
  };
  console.log('Building OpenSSL');
  execute(
    'openssl-configure',
    'perl.exe',
    [
      join(source('openssl'), 'Configure'),
      'VC-WIN64A',
      'shared',
      'no-tests',
      'no-docs',
      'no-apps',
      'no-module',
      '--prefix=' + out,
      '--libdir=lib',
    ],
    options,
  );
  execute('openssl', jom, ['build_libs'], options);
  execute('openssl-install', 'nmake.exe', ['install_dev', 'install_runtime_libs'], options);
};
