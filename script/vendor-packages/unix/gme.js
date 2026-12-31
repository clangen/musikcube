const buildCmake = require('./build-with-cmake');

exports.packages = require('../sources').packages('gme');

const configureOptions = [
  '-DGME_ENABLE_UBSAN=OFF',
  '-DGME_BUILD_SHARED=ON',
  '-DCMAKE_POLICY_VERSION_MINIMUM=3.5',
];

exports.build = function (context) {
  console.log('Building gme');
  buildCmake(context, 'gme', configureOptions);
};
