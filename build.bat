@echo off
setlocal
set "ROOT=%~dp0"
set "COMMAND=build"
if /i "%~1"=="build" goto read_command
if /i "%~1"=="generate" goto read_command
if /i "%~1"=="test" goto read_command
goto read_configuration
:read_command
set "COMMAND=%~1"
shift
:read_configuration
set "CONFIGURATION=%~1"
if not defined CONFIGURATION set "CONFIGURATION=Debug"
set "BUILD_DIR=%GORILLA_BUILD_DIR%"
if not defined BUILD_DIR set "BUILD_DIR=%ROOT%build\%CONFIGURATION%"

cmake -S "%ROOT%." -B "%BUILD_DIR%" -DCMAKE_BUILD_TYPE="%CONFIGURATION%" -DCMAKE_INSTALL_PREFIX="%ROOT%install"
if errorlevel 1 exit /b %errorlevel%
if /i "%COMMAND%"=="generate" exit /b 0
if /i "%COMMAND%"=="test" goto test
cmake --build "%BUILD_DIR%" --config "%CONFIGURATION%"
exit /b %errorlevel%

:test
cmake --build "%BUILD_DIR%" --config "%CONFIGURATION%" --target unit-tests
if errorlevel 1 exit /b %errorlevel%
ctest --test-dir "%BUILD_DIR%" --build-config "%CONFIGURATION%" --output-on-failure
exit /b %errorlevel%
