@echo off
setlocal
pushd "%~dp0"

if exist "%USERPROFILE%\Documents\Portable Apps\_SCRIPTS\msvc.bat" call "%USERPROFILE%\Documents\Portable Apps\_SCRIPTS\msvc.bat"
if exist "%USERPROFILE%\Documents\Portable Apps\_SCRIPTS\llvm.bat" call "%USERPROFILE%\Documents\Portable Apps\_SCRIPTS\llvm.bat"
if exist "%USERPROFILE%\Documents\Portable Apps\_SCRIPTS\cmake.bat" call "%USERPROFILE%\Documents\Portable Apps\_SCRIPTS\cmake.bat"
if exist "%USERPROFILE%\Documents\Portable Apps\_SCRIPTS\ninja.bat" call "%USERPROFILE%\Documents\Portable Apps\_SCRIPTS\ninja.bat"

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DCMAKE_LINKER=lld-link -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
if errorlevel 1 goto :fail
cmake --build build --parallel %*
if errorlevel 1 goto :fail

popd
endlocal
exit /b 0

:fail
popd
endlocal
exit /b 1
