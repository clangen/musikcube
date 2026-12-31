/* build and stage the Unix dependencies used by build-for-distribution.js. */
const { mkdirSync, mkdtempSync, rmSync, writeFileSync } = require('node:fs');
const { dirname, join } = require('node:path');
const { checkUnixVendor } = require('../doctor');
const { takeOption } = require('../shared/cli');
const platform = require('../shared/build-config');

const ffmpeg = require('../vendor-packages/unix/ffmpeg');
const commonRecipes = [
  /* curl links against the OpenSSL built in this tree. */
  require('../vendor-packages/unix/openssl'),
  require('../vendor-packages/unix/curl'),
  require('../vendor-packages/unix/libopenmpt'),
  require('../vendor-packages/unix/libmicrohttpd'),
  require('../vendor-packages/unix/lame'),
  require('../vendor-packages/unix/taglib'),
  require('../vendor-packages/unix/gme'),
];

const projectm = require('../vendor-packages/unix/projectm');
const buildDirectory = dirname(require('../shared/root'));
const {
  cleanLibraries,
  download,
  resolvePackages,
  extractPackages,
  installDirectory,
  run,
  scratch,
} = require('../vendor-packages/unix/build-tools')(buildDirectory);

function printConfiguration(config) {
  const { env, makefileEnv, prerequisites, ...options } = config;
  /* report build settings without dumping unrelated inherited variables. */
  const tools = ['CC', 'CXX', 'CPP', 'LD', 'AR', 'RANLIB', 'NM', 'STRIP', 'PKG_CONFIG'];
  const flags = ['CFLAGS', 'CXXFLAGS', 'CPPFLAGS', 'LDFLAGS', 'LIBS', 'ARFLAGS'];
  const variables = [
    'CPATH',
    'C_INCLUDE_PATH',
    'CPLUS_INCLUDE_PATH',
    'LIBRARY_PATH',
    'LD_LIBRARY_PATH',
    'PKG_CONFIG_PATH',
    'PKG_CONFIG_LIBDIR',
    'PKG_CONFIG_SYSROOT_DIR',
    'CMAKE_TOOLCHAIN_FILE',
    'CMAKE_PREFIX_PATH',
    'PATH',
    'TMPDIR',
  ];
  const environment = Object.fromEntries([
    ...tools.map(name => [name, env[name] ?? '(build system default)']),
    ...flags.map(name => [name, env[name] ?? '']),
    ...variables.filter(name => env[name] !== undefined).map(name => [name, env[name]]),
  ]);
  const makefileEnvironmentOverrides = Object.fromEntries(
    Object.entries(makefileEnv).filter(([name, value]) => value !== env[name]),
  );

  console.log('Build configuration');
  console.log(
    JSON.stringify(
      {
        environment,
        makefileEnvironmentOverrides,
        ...options,
        prerequisitePackages: prerequisites.flatMap(recipe => Object.keys(recipe.packages)),
      },
      null,
      2,
    ),
  );
}

async function main(argv) {
  const { compilerNames, glibcVersion, selectCompiler, buildConfiguration, vendorConfiguration } =
    platform;
  if (!vendorConfiguration || !compilerNames) {
    throw new Error('Unix vendor builds require Linux or macOS.');
  }
  const args = argv.filter(arg => arg !== '--verbose');

  if (args.includes('--help') || args.includes('-h')) {
    console.log(
      'Usage: node script/build-vendor-libraries.js [--verbose] [--compiler=<name>]' +
        (glibcVersion ? ' [--sysroot <path>]' : '') +
        '\nDesktop vendor libraries and .vendor-cache are stored beside the checkout.\n' +
        '  --verbose   Stream build command output\n' +
        '  --compiler  ' +
        compilerNames.join(', '),
    );
    if (glibcVersion) {
      console.log(
        '              zig targets Linux x86-64 with glibc ' +
          glibcVersion +
          '\n' +
          '  --sysroot   Use a prepared Zig sysroot instead of building one',
      );
    }
    return;
  }

  const selectedCompiler = takeOption(args, '--compiler');
  let sysroot = takeOption(args, '--sysroot');
  if (args.length) {
    throw new Error('Unknown Unix vendor build argument: ' + args[0]);
  }

  const compiler = selectedCompiler ?? (await selectCompiler?.()) ?? 'default';
  const config = buildConfiguration(compiler, buildDirectory);
  if (sysroot) {
    if (!config.resolveSysroot) {
      throw new Error('--sysroot requires --compiler zig.');
    }
    sysroot = config.resolveSysroot(sysroot);
  }
  const { pkgConfig, missing } = checkUnixVendor(compiler);
  if (missing.length) {
    throw new Error(['Vendor build prerequisite check failed.', ...missing].join('\n'));
  }

  mkdirSync(scratch, { recursive: true });
  const work = mkdtempSync(join(buildDirectory, '.vendor-build-'));

  try {
    const vendor = join(work, 'vendor');
    const out = join(vendor, 'bin');
    const lib = join(out, 'lib');
    await vendorConfiguration(config, {
      root: buildDirectory,
      out,
      pkgConfig,
      sysroot,
      download,
      run,
    });
    /* select the toolchain before the build type. */
    config.cmake.push('-DCMAKE_BUILD_TYPE=Release');
    const destination = join(buildDirectory, 'vendor-' + config.variant);

    mkdirSync(vendor);
    writeFileSync(join(vendor, `.config-${config.arch}-${config.marker}`), '');

    console.log(`Building vendors for ${config.variant} (${config.jobs})`);
    printConfiguration(config);

    config.stageSysroot?.();

    const recipes = [ffmpeg, ...config.prerequisites, ...commonRecipes];
    const visualizer = projectm(config);
    const sources = extractPackages(vendor, resolvePackages([...recipes, visualizer]));
    /* build the static prerequisites before their consumers. */
    for (const recipe of recipes) {
      recipe.build({ sources, out, config, run });
    }
    /* normalize the runtime libraries before the dependency audit. */
    cleanLibraries(lib, config.versionedLibraries);
    config.prepareForRelocation?.(lib);

    console.log('Checking vendor library dependencies');
    for (const directory of [lib, ...config.auditDirectories]) {
      run(
        process.execPath,
        [join(__dirname, 'scan-standalone.js'), '--vendor', directory, ...config.audit],
        { cwd: vendor },
      );
    }

    /* these linker inputs are supplied by the host at runtime. */
    config.stagePluginDependencies?.(work);
    /* projectM needs the staged X11 and Wayland headers and pkg-config files. */
    visualizer.build({ sources, out, config: config.configureProjectm?.(config) ?? config, run });

    installDirectory(vendor, destination, work);

    console.log('Vendor libraries installed in ' + destination);
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
}

module.exports = { main };
