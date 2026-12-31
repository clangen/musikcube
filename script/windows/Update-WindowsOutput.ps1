param(
    [ValidateSet('wasapiout', 'directsoundout', 'nullout')]
    [string]$Output = 'wasapiout',
    [string]$CoreSource = (Join-Path $PSScriptRoot '../..'),
    [string]$BuildDirectory = (Join-Path $PSScriptRoot '../../build/windows-x64'),
    [string]$SdkPrefix = (Join-Path $PSScriptRoot '../../build/sdk'),
    [string]$ReleaseDirectory = (Join-Path $PSScriptRoot '../../build/package-stage/musikcube-egui-0.1.0-windows-x64')
)
$ErrorActionPreference = 'Stop'

$source = (Resolve-Path -LiteralPath $CoreSource).Path
$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$sdkPlugins = (Resolve-Path -LiteralPath (Join-Path $SdkPrefix 'bin/plugins')).Path
$releasePlugins = (Resolve-Path -LiteralPath (Join-Path $ReleaseDirectory 'plugins')).Path

$cmake = Get-Command cmake -ErrorAction SilentlyContinue
if (!$cmake) {
    $vswhere = Join-Path ([Environment]::GetEnvironmentVariable('ProgramFiles(x86)')) 'Microsoft Visual Studio/Installer/vswhere.exe'
    $vs = & $vswhere -latest -requires Microsoft.Component.MSBuild -property installationPath
    if (!$vs) { throw 'Visual Studio CMake is required to build the output plugin' }
    $cmake = Join-Path $vs 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
    if (!(Test-Path -LiteralPath $cmake -PathType Leaf)) { throw "CMake not found: $cmake" }
}
& $cmake --build $build --config Release --target $Output
if ($LASTEXITCODE -ne 0) { throw "Building $Output failed with exit code $LASTEXITCODE" }

$plugin = Join-Path $source "bin/release/plugins/$Output.dll"
if (!(Test-Path -LiteralPath $plugin -PathType Leaf)) { throw "Plugin DLL not found: $plugin" }
Copy-Item -LiteralPath $plugin -Destination (Join-Path $sdkPlugins "$Output.dll") -Force
Copy-Item -LiteralPath $plugin -Destination (Join-Path $releasePlugins "$Output.dll") -Force
Write-Host "Updated $Output in $sdkPlugins and $releasePlugins"
