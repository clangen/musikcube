// Check the PE imports of a staged native Windows app and its bundled plugins.
const { spawnSync } = require('child_process');
const { existsSync, readdirSync } = require('fs');
const { dirname, extname, join, relative, resolve } = require('path');

const systemDlls = [
  'advapi32.dll',
  'bcrypt.dll',
  'bcryptprimitives.dll',
  'combase.dll',
  'comctl32.dll',
  'comdlg32.dll',
  'coremessaging.dll',
  'crypt32.dll',
  'd3d9.dll',
  'd3d11.dll',
  'dsound.dll',
  'dwmapi.dll',
  'dwrite.dll',
  'dxgi.dll',
  'gdi32.dll',
  'gdiplus.dll',
  'imm32.dll',
  'kernel32.dll',
  'msimg32.dll',
  'msvcrt.dll',
  'mswsock.dll',
  'ntdll.dll',
  'ole32.dll',
  'oleaut32.dll',
  'opengl32.dll',
  'pdh.dll',
  'psapi.dll',
  'secur32.dll',
  'setupapi.dll',
  'shell32.dll',
  'shlwapi.dll',
  'ucrtbase.dll',
  'uiautomationcore.dll',
  'user32.dll',
  'usp10.dll',
  'uxtheme.dll',
  'version.dll',
  'winhttp.dll',
  'winmm.dll',
  'wldap32.dll',
  'ws2_32.dll',
];

const systemApiSet =
  /^api-ms-win-(?:core|ntuser|shcore)-[a-z0-9-]+-l[0-9]+-[0-9]+-[0-9]+\.dll$/;

// A bundled copy would still introduce a dependency on the redistributable.
const redistributable =
  /^(?:vcruntime|msvcp|msvcr(?=\d)|concrt|vcomp|vcamp|vccorlib|mfc\d|api-ms-win-crt-)/;

function dumpbinPath() {
  if (process.env.DUMPBIN) return process.env.DUMPBIN;
  const tools = process.env.VCToolsInstallDir;
  if (tools) {
    const path = join(tools, 'bin', 'Hostx64', 'x64', 'dumpbin.exe');
    if (existsSync(path)) return path;
  }
  const programFiles = process.env['ProgramFiles(x86)'];
  if (programFiles) {
    const vswhere = join(
      programFiles,
      'Microsoft Visual Studio',
      'Installer',
      'vswhere.exe',
    );
    const result = spawnSync(
      vswhere,
      [
        '-latest',
        '-products',
        '*',
        '-requires',
        'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
        '-find',
        'VC\\Tools\\MSVC\\**\\bin\\Hostx64\\x64\\dumpbin.exe',
      ],
      { encoding: 'utf8' },
    );
    const path = (result.stdout || '').trim().split(/\r?\n/).find(Boolean);
    if (path) return path;
  }
  return 'dumpbin.exe';
}

const roots = process.argv.slice(2);
if (!roots.length) {
  console.error(
    'Usage: node script/windows/scan-standalone.js <staged runtime directory> [...]',
  );
  process.exit(1);
}

function binariesIn(directory) {
  return readdirSync(directory, { withFileTypes: true }).flatMap((entry) => {
    const path = join(directory, entry.name);
    if (entry.isDirectory()) return binariesIn(path);
    return entry.isFile() && /^(?:\.exe|\.dll)$/i.test(extname(entry.name))
      ? [path]
      : [];
  });
}

try {
  const dumpbin = dumpbinPath();
  for (const argument of roots) {
    const root = resolve(argument);
    const binaries = binariesIn(root);
    if (!binaries.length)
      throw new Error(`No Windows binaries found in ${root}`);
    const packaged = new Set(binaries.map((path) => path.toLowerCase()));
    const failures = [];
    for (const binary of binaries) {
      const result = spawnSync(dumpbin, ['/nologo', '/dependents', binary], {
        encoding: 'utf8',
      });
      if (
        result.error ||
        result.status !== 0 ||
        !/^\s*Summary\s*$/im.test(result.stdout)
      ) {
        throw new Error(
          `dumpbin could not inspect ${binary}: ${result.error || result.stderr || result.stdout}`,
        );
      }
      // /DEPENDENTS lists both regular and delay-load DLLs as indented names.
      for (const match of result.stdout.matchAll(
        /^[ \t]+([^\s]+\.dll)[ \t]*\r?$/gim,
      )) {
        const dll = match[1].toLowerCase();
        if (redistributable.test(dll)) {
          failures.push(
            `${relative(root, binary)} imports redistributable DLL ${dll}`,
          );
        } else if (
          !systemDlls.includes(dll) &&
          !systemApiSet.test(dll) &&
          !packaged.has(join(dirname(binary), dll).toLowerCase()) &&
          !packaged.has(join(root, dll).toLowerCase())
        ) {
          failures.push(`${relative(root, binary)} imports missing DLL ${dll}`);
        }
      }
    }
    if (failures.length) throw new Error(failures.join('\n'));
    console.log(
      `Verified Windows DLL imports for ${binaries.length} binaries in ${root}`,
    );
  }
} catch (error) {
  console.error(error.message);
  process.exitCode = 1;
}
