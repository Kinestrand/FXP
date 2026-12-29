@echo off
setlocal enabledelayedexpansion
rem Builds and runs the offline FXP tests.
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
cd /d "%~dp0.."
if not exist build mkdir build
cl.exe /nologo /EHsc /std:c++20 /utf-8 /W3 tests\aigen_test.cpp /Fo:build\ /Fe:build\aigen_test.exe || exit /b 1
build\aigen_test.exe || exit /b 1
cl.exe /nologo /EHsc /std:c++20 /utf-8 /W3 tests\ico_test.cpp /Fo:build\ /Fe:build\ico_test.exe || exit /b 1
build\ico_test.exe %1 || exit /b 1
for %%t in (tab_strip type_filter typeahead compare batchrename linkedbrowse collections newfolder_rename right_drag async_delete fastcopy folderwatch zipview address feedback findit) do (
    cl.exe /nologo /EHsc /std:c++20 /utf-8 /W3 tests\%%t_test.cpp /Fo:build\ /Fe:build\%%t_test.exe /link /SUBSYSTEM:CONSOLE || exit /b 1
    build\%%t_test.exe || exit /b 1
)
exit /b 0
