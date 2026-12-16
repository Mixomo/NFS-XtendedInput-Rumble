@echo off
setlocal EnableExtensions EnableDelayedExpansion
:: ============================================================================
::  Need for Speed - Xtended Input : one-click build
::
::  Finds a Visual Studio / Build Tools install able to build the plugins. If
::  none is found it can install the Visual Studio 2022 Build Tools (compiler,
::  MSBuild and Windows SDK only, no IDE) into .tools\BuildTools inside this
::  folder, then builds every game and puts ready to install packages in
::  ".Release Packages\".
::
::  Usage:  build.bat [games...] [options]
::    games    MW Carbon ProStreet UC World UG UG2   (default: all of them)
::    -win7    also build the Windows 7 variants (needs the v142 / v140 toolsets)
::    -debug   build the Debug configurations instead of Release
::    -yes     do not ask before installing the build tools
::    -clean   delete build outputs and packages, then exit
::  Example: build.bat Carbon UG2 -win7
:: ============================================================================

cd /d "%~dp0"
:: pause at the end when started with a double click
set "PAUSE_AT_END=0"
echo "%CMDCMDLINE%" | findstr /i /c:"%~nx0" >nul && set "PAUSE_AT_END=1"
if defined NOPAUSE set "PAUSE_AT_END=0"
set "ROOT=%~dp0"
set "TOOLS=%ROOT%.tools"
set "BT_DIR=%TOOLS%\BuildTools"
set "BT_URL=https://aka.ms/vs/17/release/vs_buildtools.exe"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"

set "GAMES="
set "WIN7=0"
set "BUILDTYPE=Release"
set "ASSUMEYES=0"
set "CLEAN=0"
for %%A in (%*) do (
  set "ARG=%%~A"
  if /i "!ARG!"=="-win7"  ( set "WIN7=1"
  ) else if /i "!ARG!"=="-debug" ( set "BUILDTYPE=Debug"
  ) else if /i "!ARG!"=="-yes"   ( set "ASSUMEYES=1"
  ) else if /i "!ARG!"=="-clean" ( set "CLEAN=1"
  ) else if /i "!ARG!"=="-h"     ( goto :usage
  ) else if /i "!ARG!"=="-help"  ( goto :usage
  ) else if /i "!ARG!"=="/?"     ( goto :usage
  ) else (
    set "OK=0"
    for %%G in (MW Carbon ProStreet UC World UG UG2) do if /i "!ARG!"=="%%G" ( set "GAMES=!GAMES! %%G" & set "OK=1" )
    if "!OK!"=="0" ( echo Unknown argument: !ARG! & goto :usage )
  )
)
if not defined GAMES set "GAMES=MW Carbon ProStreet UC World UG UG2"

if "%CLEAN%"=="1" goto :clean

echo.
echo === Need for Speed - Xtended Input build ===
echo Games: %GAMES%
if "%WIN7%"=="1" echo Windows 7 variants: yes
echo.

:: ---------------------------------------------------------------- toolchain
call :find_msbuild
if not defined MSBUILD (
  echo No Visual Studio / Build Tools with the required C++ components was found.
  call :install_buildtools || goto :fail
  call :find_msbuild
)
if not defined MSBUILD (
  echo ERROR: the build tools are still not usable. See the messages above.
  goto :fail
)
call :find_sdk || goto :fail
echo Using MSBuild: "%MSBUILD%"
echo.

:: ---------------------------------------------------------------- build
set "FAILED="
set "BUILT="
for %%G in (%GAMES%) do (
  call :build_game %%G ""
  if "%WIN7%"=="1" call :build_game %%G "-Win7"
)

echo.
echo ================================================================
if defined BUILT  echo Built:%BUILT%
if defined FAILED echo FAILED:%FAILED%
echo Packages: "%ROOT%.Release Packages\"
echo Copy the contents of a package into the game folder (an ASI loader is required).
echo ================================================================
if defined FAILED goto :fail
if "%PAUSE_AT_END%"=="1" pause
endlocal
exit /b 0

:: ============================================================================
:build_game
set "G=%~1"
set "CFG=%BUILDTYPE%-%~1%~2"
echo --- Building %CFG%
"%MSBUILD%" "%ROOT%NFS_XtendedInput.sln" -nologo -m -v:minimal -p:Configuration=%CFG% -p:Platform=x86
if errorlevel 1 (
  set "FAILED=%FAILED% %CFG%"
  exit /b 1
)
:: the MW..World project packages itself in its post-build step; package Underground here
if /i "%G%"=="UG"  call :package_ug "%CFG%" UG
if /i "%G%"=="UG2" call :package_ug "%CFG%" UG2
set "BUILT=%BUILT% %CFG%"
exit /b 0

:package_ug
set "PKG=%ROOT%.Release Packages\%~1"
if exist "%PKG%" rmdir /s /q "%PKG%"
mkdir "%PKG%\scripts"
copy /y "%ROOT%NFSU\%~1\NFSU_XtendedInput.asi"            "%PKG%\scripts\" >nul
copy /y "%ROOT%deps\SDL3\dll\SDL3.dll"                   "%PKG%\scripts\" >nul
copy /y "%ROOT%deps\SDL3\LICENSE.txt"                    "%PKG%\SDL3 LICENSE.txt" >nul
copy /y "%ROOT%NFSU\Config-%~2\NFSU_XtendedInput.ini"     "%PKG%\scripts\" >nul
copy /y "%ROOT%NFSU\Config-%~2\EventReference.txt"        "%PKG%\" >nul
copy /y "%ROOT%README.md"                                 "%PKG%\" >nul
exit /b 0

:: ============================================================================
:: Sets MSBUILD to the MSBuild of the first Visual Studio instance that has the
:: toolsets needed (v143; with -win7 also v142 and v140).
:find_msbuild
set "MSBUILD="
set "VSW=%VSWHERE%"
if not exist "%VSW%" exit /b 0
for /f "usebackq delims=" %%P in (`"%VSW%" -all -products * -prerelease -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
  if not defined MSBUILD call :check_instance "%%P"
)
exit /b 0

:check_instance
set "VSP=%~1"
if not exist "%VSP%\VC\Auxiliary\Build\Microsoft.VCToolsVersion.v143.default.txt" exit /b 0
if "%WIN7%"=="1" (
  if not exist "%VSP%\VC\Auxiliary\Build\Microsoft.VCToolsVersion.v142.default.txt" exit /b 0
  if not exist "%ProgramFiles(x86)%\Microsoft Visual Studio 14.0\VC\bin\cl.exe" exit /b 0
)
if exist "%VSP%\MSBuild\Current\Bin\amd64\MSBuild.exe" (
  set "MSBUILD=%VSP%\MSBuild\Current\Bin\amd64\MSBuild.exe"
) else if exist "%VSP%\MSBuild\Current\Bin\MSBuild.exe" (
  set "MSBUILD=%VSP%\MSBuild\Current\Bin\MSBuild.exe"
)
exit /b 0

:find_sdk
set "SDKINC="
for /f "tokens=2,*" %%A in ('reg query "HKLM\SOFTWARE\WOW6432Node\Microsoft\Microsoft SDKs\Windows\v10.0" /v InstallationFolder 2^>nul') do set "SDKINC=%%B"
if not defined SDKINC set "SDKINC=%ProgramFiles(x86)%\Windows Kits\10\"
if exist "%SDKINC%Include\10.*" exit /b 0
dir /b /ad "%SDKINC%Include\10.*" >nul 2>&1 && exit /b 0
echo No Windows 10/11 SDK was found.
call :install_buildtools || exit /b 1
exit /b 0

:: ============================================================================
:: Installs (or completes) the Visual Studio 2022 Build Tools in .tools\BuildTools
:install_buildtools
echo.
echo The Visual Studio 2022 Build Tools can be installed into:
echo   "%BT_DIR%"
echo Components: MSVC v143 compiler, MSBuild, Windows 11 SDK
if "%WIN7%"=="1" echo             + MSVC v142 and v140 toolsets for the Windows 7 builds
echo Download about 2-4 GB, administrator rights are requested by the installer.
echo The Windows SDK is shared by the system and goes to "Program Files (x86)\Windows Kits".
if "%ASSUMEYES%"=="0" (
  choice /c YN /m "Install them now"
  if errorlevel 2 (
    echo.
    echo Install manually: https://visualstudio.microsoft.com/downloads/  ^(Build Tools for Visual Studio 2022,
    echo workload "Desktop development with C++"^), then run build.bat again.
    exit /b 1
  )
)
if not exist "%TOOLS%" mkdir "%TOOLS%"
set "BT_EXE=%TOOLS%\vs_buildtools.exe"
if not exist "%BT_EXE%" (
  echo Downloading the Build Tools bootstrapper...
  where curl >nul 2>&1
  if not errorlevel 1 (
    curl -L --fail -o "%BT_EXE%" "%BT_URL%"
  ) else (
    powershell -NoProfile -ExecutionPolicy Bypass -Command "Invoke-WebRequest -UseBasicParsing -Uri '%BT_URL%' -OutFile '%BT_EXE%'"
  )
  if not exist "%BT_EXE%" ( echo ERROR: download failed. & exit /b 1 )
)
set "COMPONENTS=--add Microsoft.VisualStudio.Component.VC.Tools.x86.x64 --add Microsoft.VisualStudio.Component.Windows11SDK.22621"
if "%WIN7%"=="1" set "COMPONENTS=%COMPONENTS% --add Microsoft.VisualStudio.Component.VC.v142.x86.x64 --add Microsoft.VisualStudio.Component.VC.140"
set "MODE="
if exist "%BT_DIR%\MSBuild" set "MODE=modify"
echo Running the installer (a progress window opens, this takes a while)...
"%BT_EXE%" %MODE% --installPath "%BT_DIR%" %COMPONENTS% --passive --wait --norestart --nocache
set "RC=%errorlevel%"
:: 3010 = success, reboot recommended
if "%RC%"=="3010" set "RC=0"
if not "%RC%"=="0" (
  echo ERROR: the Build Tools installer returned %RC%.
  exit /b 1
)
echo Build Tools installed.
exit /b 0

:: ============================================================================
:clean
echo Cleaning build outputs...
for %%D in (src NFSU) do (
  for /d %%O in ("%ROOT%%%D\Release-*" "%ROOT%%%D\Debug-*" "%ROOT%%%D\obj") do rmdir /s /q "%%~O" 2>nul
)
if exist "%ROOT%.Release Packages" rmdir /s /q "%ROOT%.Release Packages"
echo Done. (The installed build tools in .tools are kept; delete that folder to remove them.)
endlocal
exit /b 0

:usage
echo.
echo Usage: build.bat [MW] [Carbon] [ProStreet] [UC] [World] [UG] [UG2] [-win7] [-debug] [-yes] [-clean]
echo   no game given = build all games
echo   -win7  also build the Windows 7 variants
echo   -debug build Debug instead of Release
echo   -yes   install the build tools without asking
echo   -clean delete build outputs and packages
endlocal
exit /b 1

:fail
echo.
echo Build failed.
if "%PAUSE_AT_END%"=="1" pause
endlocal
exit /b 1
