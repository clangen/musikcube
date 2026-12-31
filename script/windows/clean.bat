@echo off
pushd "%~dp0..\.."
if exist "build\windows-x64\CMakeCache.txt" (
  cmake --build --preset windows-release --target clean || (popd & exit /b 1)
  cmake --build --preset windows-debug --target clean || (popd & exit /b 1)
)
if exist "build\third-party" (
  rmdir /s /q "build\third-party" || (popd & exit /b 1)
)
for %%C in (release debug) do (
  node -e "const fs = require('node:fs'); const output = require('node:path').join(fs.realpathSync('.'), 'bin', '%%C'); if (fs.existsSync(output)) { if (fs.realpathSync(output).toLowerCase() !== output.toLowerCase()) throw new Error('Unexpected bin path'); fs.rmSync(output, { recursive: true }); }" || (popd & exit /b 1)
)
popd
