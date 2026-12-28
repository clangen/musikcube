exports.packages = require('../sources').packages('libev');

const configureOptions = [
  '--prefix=/usr',
  '--disable-shared',
  '--enable-static',
  '--with-pic',
];

exports.build = function({ sources, config, run }) {
  console.log('Building libev');
  const build = { cwd: sources.libev, env: config.env };

  run('./configure', [...configureOptions, ...config.configure], build);
  run('make', [config.jobs], build);
  run('make', ['DESTDIR=' + config.staticSysroot, 'install'], build);
};
