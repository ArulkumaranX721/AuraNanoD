@echo off
setlocal
cd /d "%~dp0"
gcc -std=c17 -Wall -Wextra -Wpedantic -Isrc src\RecoveryManager.c src\StorageIntegrity.c src\Sprint13Test.c -o Sprint13Test.exe
if errorlevel 1 (
    echo Sprint 13 test build FAILED.
    exit /b 1
)
echo Sprint 13 test build completed.
Sprint13Test.exe
endlocal
