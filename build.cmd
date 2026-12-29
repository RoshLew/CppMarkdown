@echo off
rem Builds CppMark and its tests. Usage: build.cmd [Release^|Debug] [test]
setlocal
set "CONFIG=Release"
if /i "%~1"=="Debug" set "CONFIG=Debug"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" echo Visual Studio with the C++ workload is needed.& exit /b 1
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find MSBuild\**\Bin\MSBuild.exe`) do set "MSBUILD=%%i"
if not defined MSBUILD echo Visual Studio with the C++ workload is needed.& exit /b 1
"%MSBUILD%" "%~dp0CppMark.sln" -m -nologo -v:minimal -p:Configuration=%CONFIG% -p:Platform=x64 || exit /b 1
if /i "%~1"=="test" goto test
if /i "%~2"=="test" goto test
exit /b 0
:test
"%~dp0bin\%CONFIG%\Tests.exe" || exit /b 1
rem "start /wait" because a windowed program does not hold up the prompt.
start "" /wait "%~dp0bin\%CONFIG%\CppMark.exe" --selftest "%~dp0bin\%CONFIG%\selftest.txt"
set "RESULT=%ERRORLEVEL%"
type "%~dp0bin\%CONFIG%\selftest.txt"
exit /b %RESULT%
