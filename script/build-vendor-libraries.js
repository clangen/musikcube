/* keep the Windows toolchain probe importable without starting a vendor build. */
const platform = process.platform === 'win32' ? 'windows' : 'unix';
const { main } = require('./build-vendor-libraries-' + platform);

Promise.resolve().then(main).catch(error => {
  console.error(error.message);
  process.exitCode = 1;
});
