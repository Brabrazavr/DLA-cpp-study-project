@echo off
setlocal
set "DLA_PORT=%~2"
if not defined DLA_PORT set "DLA_PORT=8765"
set "DLA_BINARY=%~f1"

set "DLA_NODE=node.exe"
where /q node.exe
if errorlevel 1 (
    if exist "%LOCALAPPDATA%\Programs\Microsoft VS Code\Code.exe" (
        set "DLA_NODE=%LOCALAPPDATA%\Programs\Microsoft VS Code\Code.exe"
    ) else if exist "%ProgramFiles%\Microsoft VS Code\Code.exe" (
        set "DLA_NODE=%ProgramFiles%\Microsoft VS Code\Code.exe"
    ) else (
        echo Node.js or VS Code is needed for the optional web interface.
        exit /b 1
    )
    set "ELECTRON_RUN_AS_NODE=1"
)

pushd "%~dp0.." || exit /b 1
if not defined DLA_BINARY (
    where /q g++.exe
    if errorlevel 1 (
        echo GCC is unavailable. Pass the path to a built dla.exe as the first argument.
        popd
        exit /b 1
    )
    if not exist build-web mkdir build-web
    g++ -std=c++20 -O3 -Wall -Wextra -Wpedantic -Iinclude src/model.cpp src/io.cpp src/main.cpp -o build-web\dla.exe
    if errorlevel 1 (
        popd
        exit /b 1
    )
    set "DLA_BINARY=build-web\dla.exe"
)

"%DLA_NODE%" web\server.cjs "--dla=%DLA_BINARY%" "--port=%DLA_PORT%"
set "DLA_EXIT=%ERRORLEVEL%"
popd
exit /b %DLA_EXIT%
