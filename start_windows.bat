@echo off
rem start_windows.bat: opens the converter's window on Windows 10/11 x64. The first start downloads a portable Python (48 MB) and two
rem Python packages into the folder windows_python beside this file. Nothing is installed; delete the folder to remove it.
setlocal
cd /d "%~dp0"
set "PY=windows_python\python\python.exe"
if exist windows_python\complete goto start
set "URL=https://github.com/astral-sh/python-build-standalone/releases/download/20261215/cpython-3.13.18%%2B20261215-x86_64-pc-windows-msvc-install_only.tar.gz"
set "SUM=92289fa6f7d1a60d0f2d16518af4e18061a6a2f9408876ff8b74a7c7e87c212b"
if exist windows_python rmdir /s /q windows_python
mkdir windows_python || goto failed
echo Downloading Python ...
curl.exe -fL -o windows_python\python.tar.gz "%URL%" || goto failed
certutil -hashfile windows_python\python.tar.gz SHA256 | findstr /i /c:"%SUM%" >nul || (echo The download is not the expected file. & goto failed)
tar.exe -xzf windows_python\python.tar.gz -C windows_python || goto failed
del windows_python\python.tar.gz
"%PY%" -I -m pip install --disable-pip-version-check --no-warn-script-location --only-binary :all: --require-hashes -r tools\windows_requirements.txt || goto failed
echo done> windows_python\complete
:start
"%PY%" -I -X utf8 tools\convert_gui.py
if errorlevel 1 goto failed
exit /b 0
:failed
echo.
echo It did not work, see the lines above.
pause
exit /b 1
