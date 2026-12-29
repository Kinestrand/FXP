@echo off
setlocal enabledelayedexpansion
rem Builds bin\FXP.exe (native Win32/Direct2D, static CRT). Libraries are linked via #pragma in main.cpp.
where cl.exe >nul 2>&1
if errorlevel 1 (
  set "VCVARS="
  set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
  if exist "!VSWHERE!" (
    for /f "usebackq tokens=*" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
      if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
    )
  )
  if "!VCVARS!"=="" (
    for %%p in (
      "%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
      "%ProgramFiles%\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
      "%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
      "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    ) do (
      if "!VCVARS!"=="" if exist %%p set "VCVARS=%%~p"
    )
  )
  if "!VCVARS!"=="" (
    echo Visual Studio C++ build tools not found. Install Visual Studio 2022 or Build Tools with C++ workload.
    exit /b 1
  )
  call "!VCVARS!" >nul || exit /b 1
)
cd /d "%~dp0"
if not exist bin mkdir bin
if not exist build mkdir build
rc.exe /nologo /fo build\fxp.res src\fxp.rc || exit /b 1
cl.exe /nologo /O2 /MT /EHsc /std:c++20 /utf-8 /W3 src\main.cpp /Fo:build\ /Fe:bin\FXP.exe /link /SUBSYSTEM:WINDOWS build\fxp.res || exit /b 1
copy /y LICENSE bin\LICENSE >nul || exit /b 1
if exist THIRD-PARTY-LICENSES.txt copy /y THIRD-PARTY-LICENSES.txt bin\THIRD-PARTY-LICENSES.txt >nul
rem HDXP ships inside FXP\bin\plugins\HDXP\. Its source is in hdxp\.
if not exist "%~dp0hdxp\Cargo.toml" exit /b 0
where cargo >nul 2>&1 || (echo HDXP skipped: install Rust from rustup.rs to build it & exit /b 0)
set "CARGO_HOME_DIR=%CARGO_HOME%"
if "%CARGO_HOME_DIR%"=="" set "CARGO_HOME_DIR=%USERPROFILE%\.cargo"
set "FXP_SRC_DIR=%~dp0"
if "%FXP_SRC_DIR:~-1%"=="\" set "FXP_SRC_DIR=%FXP_SRC_DIR:~0,-1%"
set "CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_RUSTFLAGS=-C target-feature=+crt-static --remap-path-prefix=%CARGO_HOME_DIR%=/cargo --remap-path-prefix=%USERPROFILE%=/user --remap-path-prefix=%FXP_SRC_DIR%=/src"
if exist "%~dp0findit\Cargo.toml" (
  pushd "%~dp0findit"
  cargo build --release
  set "FINDIT_RC=!ERRORLEVEL!"
  popd
  if not "!FINDIT_RC!"=="0" exit /b !FINDIT_RC!
  copy /y findit\target\release\findit.exe bin\findit.exe >nul || (echo FindIt copy failed, is findit.exe running? & exit /b 1)
)
pushd "%~dp0hdxp"
cargo build --release
set "HDXP_RC=%ERRORLEVEL%"
popd
if not "%HDXP_RC%"=="0" exit /b %HDXP_RC%
if not exist bin\plugins\HDXP mkdir bin\plugins\HDXP
copy /y hdxp\target\release\hdxp.exe bin\plugins\HDXP\hdxp.exe >nul || (echo HDXP copy failed, is HDXP running? & exit /b 1)
> bin\plugins\hdxp.ini (
  echo [Plugin]
  echo name=Show usage in HDXP
  echo exe=HDXP\hdxp.exe
  echo args=scan "{path}"
)
exit /b 0
