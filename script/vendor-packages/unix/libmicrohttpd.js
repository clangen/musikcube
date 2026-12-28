exports.packages = require('../sources').packages('libmicrohttpd');

const configureOptions = [
  '--enable-shared',
  '--with-pic',
  '--enable-https=no',
  '--disable-curl',
];
const makeOptions = ['-j8'];

exports.build = function({ sources, out, config, run }) {
  const { env } = config;
  const prefix = '--prefix=' + out;

  console.log('Building libmicrohttpd');
  run('./configure', [
    ...configureOptions,
    prefix,
    ...config.configure
  ], { cwd: sources.libmicrohttpd, env });
  run('make', makeOptions, { cwd: sources.libmicrohttpd, env });
  run('make', ['install'], { cwd: sources.libmicrohttpd, env });
};
