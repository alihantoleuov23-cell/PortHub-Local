@echo off
rem Builds shaderxlat with Visual Studio's CMake. usage: build.bat <HLSLcc clone>
setlocal
if "%~1"=="" (echo usage: build.bat ^<HLSLcc clone^> & exit /b 2)
cmake -S "%~dp0." -B "%~dp0build" -DHLSLCC_DIR="%~1" || exit /b 1
cmake --build "%~dp0build" --config Release || exit /b 1
echo built %~dp0build\Release\shaderxlat.exe
