/* release and SDK options are single values. reject ambiguous invocations
before cleaning a build or replacing a staged directory. */
const { parseArgs } = require('node:util');

module.exports = function buildOptions(usage, options) {
  const { values, tokens } = parseArgs({
    options: { help: { type: 'boolean', short: 'h' }, clean: { type: 'boolean' }, ...options },
    tokens: true,
  });
  const seen = new Set();
  for (const { name, value } of tokens) {
    if (seen.has(name)) {
      throw new Error(`--${name} can only be specified once.`);
    }
    if (value === '') {
      throw new Error(`--${name} requires a value.`);
    }
    seen.add(name);
  }

  if (values.help) {
    console.log(usage);
  }
  return values;
};
