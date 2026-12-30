@echo off
rem Builds CppMark and its tests. Usage: build.cmd [Release^|Debug] [test]
setlocal
set "CONFIG=Release"
if /i "%~1"=="Debug" set "CONFIG=Debug"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "MSBUILD="
if exist "%VSWHERE%" for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find MSBuild\**\Bin\MSBuild.exe`) do set "MSBUILD=%%i"
if not defined MSBUILD goto mingw
"%MSBUILD%" "%~dp0CppMark.sln" -m -nologo -v:minimal -p:Configuration=%CONFIG% -p:Platform=x64 || exit /b 1
goto built
:mingw
rem No Visual Studio: use MinGW-w64 from the PATH or the usual MSYS2 folders.
set "MINGW="
for %%i in (g++.exe) do if not "%%~$PATH:i"=="" set "MINGW=%%~dp$PATH:i"
for %%d in (C D) do if not defined MINGW if exist "%%d:\msys64\ucrt64\bin\g++.exe" set "MINGW=%%d:\msys64\ucrt64\bin\"
if not defined MINGW echo Visual Studio with the C++ workload, or MSYS2 UCRT64 g++, is needed.& exit /b 1
set "PATH=%MINGW%;%PATH%"
mingw32-make -C "%~dp0." -j %NUMBER_OF_PROCESSORS% --no-print-directory CONFIG=%CONFIG% || exit /b 1
:built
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
