async function main(args) {
  const targets = args.filter(arg => arg === '--macos' || arg === '--ios');
  if (targets.length > 1) {
    throw new Error('Choose one vendor target, either --macos or --ios.');
  }
  if (targets.length && process.platform !== 'darwin') {
    throw new Error(targets[0] + ' requires a Mac.');
  }

  if (process.platform === 'win32') {
    return require('./windows/build-vendor-libraries').main(args);
  }

  if (process.platform === 'darwin') {
    let target = 'macos';
    if (targets.length) {
      target = targets[0].slice(2);
      args.splice(args.indexOf(targets[0]), 1);
    } else if (args.includes('--help') || args.includes('-h')) {
      console.log('Choose --macos (default) or --ios. Use --ios --help for iOS options.');
    } else if (process.stdin.isTTY) {
      const { ask } = require('./unix/build-config');
      target = (await ask('Target (macOS or iOS) [macOS]: ', 'macos')).toLowerCase();
    }
    if (target === 'ios') {
      return require('./ios/build-vendor-libraries').main(args);
    }
    if (target !== 'macos') {
      throw new Error('Expected macOS or iOS.');
    }
  }
  return require('./unix/build-vendor-libraries').main(args);
}

main(process.argv.slice(2)).catch(error => {
  console.error(error.message);
  process.exitCode = 1;
});
