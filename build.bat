@echo off
rem Builds the SKSE plugin. Run from a "Developer Command Prompt for VS" (VS 2022 or newer).
rem Set up _skse_deps first: see README.txt.
cmake -S "%~dp0EnchantmentForge\Plugin" -B "%~dp0build" -A x64
if errorlevel 1 exit /b 1
cmake --build "%~dp0build" --config Release
