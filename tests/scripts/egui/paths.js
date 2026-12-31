/* keep native fixtures and Cargo artifacts outside either source package. */
const path = require('node:path');
const workspace = path.resolve(__dirname, '../../..');
const project = path.join(workspace, 'src/musikcube/egui');
const build = path.join(workspace, 'build');
const binary = path.join(
  build,
  'cargo/debug',
  process.platform === 'win32' ? 'musikcube-egui.exe' : 'musikcube-egui',
);
module.exports = { project, build, binary };
