const { createInterface } = require('node:readline');

function ask(question, fallback) {
  const input = createInterface({ input: process.stdin, output: process.stdout });
  return new Promise((resolve) => {
    input.once('close', () => resolve(fallback));
    input.question(question, (answer) => {
      resolve(answer.trim() || fallback);
      input.close();
    });
  });
}

function takeOption(args, name) {
  const prefix = name + '=';
  const matches = (arg) => arg === name || arg.startsWith(prefix);
  const index = args.findIndex(matches);
  if (index === -1) {
    return undefined;
  }

  const [option] = args.splice(index, 1);
  const value = option === name ? args.splice(index, 1)[0] : option.slice(prefix.length);
  if (!value || value.startsWith('--')) {
    throw new Error(name + ' requires a value.');
  }
  if (args.some(matches)) {
    throw new Error(name + ' can only be specified once.');
  }
  return value;
}

module.exports = { ask, takeOption };
