/* build shared libraries for the device and Simulator variants of arm64. */
const {
  existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync,
} = require('node:fs');
const { dirname, join } = require('node:path');
const { relinkLibraries } = require('./relink-dynamic-libraries');
const { takeOption } = require('./unix-build-config');
const { iosBuildConfiguration, iosSDKs } = require('./ios-build-config');
const { cacheKey, digestFiles, filesIn, iosProfile } = require('./vendor-cache-key');

const source = join(__dirname, '..');
const root = join(source, 'build', 'ios');

/* reuse a populated desktop download cache while keeping the extracted
sources, build logs and installed binaries under the iOS build root. */
const { cleanLibraries, extractPackages, installDirectory, resolvePackages, run, scratch } =
  require('./vendor-packages/unix/build-tools')(root, [
    join(source, 'vendor'),
    join(source, '..', '.vendor-cache', 'downloads'),
  ]);

function contents(directory) {
  return digestFiles(directory, filesIn(directory, 'include').concat(filesIn(directory, 'lib')));
}

function prepare(config, skip = false) {
  mkdirSync(scratch, { recursive: true });
  const profile = iosProfile(source, config);
  const destination = profile.outputRoot;
  const marker = join(destination, '.build-key');

  /* --skip-vendor is useful offline. it still verifies the compiler, recipes
  and installed files, but does not resolve or download source archives. */
  const key = cacheKey(source, profile);
  const packages = skip ? [] : resolvePackages(config.recipes);

  /* identical source archives can move between the download cache and a local mirror. */
  const archives = JSON.stringify(packages.map(pkg => digestFiles(dirname(pkg.archive), [pkg.file])));
  const [previous, inputs, outputs] = existsSync(marker) ? readFileSync(marker, 'utf8').split('\n') : [];

  /* a missing versioned library leaves a dangling linker symlink. check the
  actual files before following those symlinks to hash the installation. */
  if (previous === key && (skip || inputs === archives) &&
      existsSync(join(destination, 'include')) &&
      config.libraries.every(({ file }) => existsSync(join(destination, 'lib', file))) &&
      outputs === contents(destination)) {
    console.log('Using cached dependencies for ' + config.target);
    return destination;
  }

  if (skip) {
    throw new Error('Missing, stale or damaged dependencies for ' + config.variant + '. Rebuild without --skip-vendor.');
  }

  console.log('Building dependencies for ' + config.target);
  const directory = dirname(destination);
  mkdirSync(directory, { recursive: true });

  /* build into a sibling directory so failed installs leave the working
  dependency set available for the next incremental SDK build. */
  const work = mkdtempSync(join(directory, '.vendor-'));
  const vendor = join(work, 'vendor');
  const out = join(vendor, 'bin');
  const lib = join(out, 'lib');

  try {
    mkdirSync(vendor);
    const sources = extractPackages(vendor, packages);

    for (const recipe of config.recipes) {
      recipe.build({ sources, out, config, run });
    }

    /* audit the original dylibs before the SDK maps them to frameworks. */
    cleanLibraries(lib, config.versionedLibraries);
    relinkLibraries(lib, config.libraries.map(library => library.file), []);
    run(process.execPath, [join(__dirname, 'scan-standalone.js'), '--vendor', lib]);

    /* the CMake build consumes only headers and relocatable libraries. */
    for (const path of ['bin', 'share', 'lib/pkgconfig', 'lib/cmake']) {
      rmSync(join(out, path), { recursive: true, force: true });
    }

    writeFileSync(join(out, '.build-key'), [key, archives, contents(out)].join('\n'));
    installDirectory(out, destination, work);
    console.log('Installed dependencies in ' + destination);
    return destination;
  } finally {
    rmSync(work, { recursive: true, force: true, maxRetries: 3 });
  }
}

function main() {
  const args = process.argv.slice(2).filter(arg => arg !== '--verbose');
  if (args.includes('--help') || args.includes('-h')) {
    console.log('Usage: node script/build-vendor-libraries-ios.js [--sdk iphoneos|iphonesimulator] [--verbose]');
    return;
  }

  const selected = takeOption(args, '--sdk');
  if (args.length) {
    throw new Error('Unknown iOS vendor build argument: ' + args[0]);
  }

  for (const sdk of selected ? [selected] : iosSDKs) {
    prepare(iosBuildConfiguration(sdk, root));
  }
}

module.exports = { prepare };

if (require.main === module) {
  try {
    main();
  } catch (error) {
    console.error(error.message);
    process.exitCode = 1;
  }
}
