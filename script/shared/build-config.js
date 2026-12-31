/* desktop commands select a host once. mobile commands select their target explicitly. */
switch (process.platform) {
  case 'win32':
    module.exports = require('../windows/build-config');
    break;
  case 'linux':
    module.exports = require('../linux/build-config');
    break;
  case 'darwin':
    module.exports = require('../macos/build-config');
    break;
  default:
    /* other Unix hosts support regular CMake builds only. */
    module.exports = { apps: { tui: 'musikcube', daemon: 'musikcubed' }, modes: [] };
}
