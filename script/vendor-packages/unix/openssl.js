const openssl = 'openssl-3.5.9';

exports.packages = {
  openssl: [
    openssl,
    openssl + '.tar.gz',
    `https://github.com/openssl/openssl/releases/download/${openssl}/${openssl}.tar.gz`
  ],
};

const configureOptions = [
  '--libdir=lib',
  'no-ssl3',
  'no-ssl3-method',
  'no-zlib',
];
const installOptions = ['install_sw'];

exports.build = function({ sources, out, config, run }) {
  const { env, jobs, opensslMake = [] } = config;
  const prefix = '--prefix=' + out;

  console.log('Building OpenSSL');
  run('perl', [
    './Configure',
    prefix,
    ...configureOptions,
    ...config.openssl
  ], { cwd: sources.openssl, env });
  run('make', [jobs, ...opensslMake], { cwd: sources.openssl, env });
  run('make', [...installOptions, ...opensslMake], { cwd: sources.openssl, env });
};
