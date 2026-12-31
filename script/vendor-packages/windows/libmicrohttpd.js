const { copyFileSync } = require('node:fs');
const { join } = require('node:path');

module.exports = function buildMicrohttpd(config, { source, prefix, execute }) {
  const cwd = join(source('libmicrohttpd'), 'w32', 'VS-Any-Version');
  console.log('Building libmicrohttpd (' + config + ')');
  execute(
    'libmicrohttpd-' + config,
    'msbuild.exe',
    [
      'libmicrohttpd.vcxproj',
      '/nologo',
      '/v:minimal',
      '/p:SolutionDir=' + cwd + '/',
      '/p:Platform=x64',
      '/p:Configuration=' + config + '-static',
      '/p:WholeProgramOptimization=false',
    ],
    { cwd },
  );
  const out = join(cwd, 'Output', 'x64');
  const file = config === 'Debug' ? 'libmicrohttpd_d.lib' : 'libmicrohttpd.lib';
  copyFileSync(join(out, file), join(prefix(config), 'lib', 'libmicrohttpd.lib'));
  copyFileSync(join(out, 'microhttpd.h'), join(prefix(config), 'include', 'microhttpd.h'));
};
