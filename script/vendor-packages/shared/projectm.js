const { cpSync, writeFileSync } = require('node:fs');
const { join } = require('node:path');
const { source } = require('../sources');
const sanitizePresets = require('./sanitize-projectm-presets');

/* these patches come from https://github.com/johnneerdael/ProjectM-Android.
apply them to fresh vendor sources in this order: transition/shader state, float
parsing, translation cache, shapes. 0003 omits a change already present in
projectM 4.1.8. */
exports.patchFiles = [
  'projectm-4.1.8-0002-render-target-resize-program-cache-shader-state.patch',
  'projectm-4.1.8-0003-hlslparser-classic-locale.patch',
  'projectm-4.1.8-0005-cache-translated-preset-shaders.patch',
  'projectm-4.1.8-custom-shapes.patch',
  'projectm-4.1.8-animate-outgoing-snapshot.patch',
].map(name => join(__dirname, 'patches', name));

exports.stagePresets = function (directory, presets) {
  const presetsRevision = source('projectm_presets').version;
  cpSync(join(directory, 'resources/Milkdrop2/presets'), presets, { recursive: true });
  sanitizePresets(presets);
  writeFileSync(
    join(presets, 'README.md'),
    `Milkdrop2 presets from https://github.com/clangen/milkdrop2-musikcube, revision ${presetsRevision}.\n`,
  );
};
