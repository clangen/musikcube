const buildCmake = require('./build-with-cmake');

exports.packages = require('../sources').packages('taglib');

exports.build = function (context) {
  console.log('Building taglib');
  buildCmake(context, 'taglib');
};
