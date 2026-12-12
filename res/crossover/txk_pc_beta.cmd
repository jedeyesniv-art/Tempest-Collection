@echo off
rem The TxK 2015 PC beta started without the collection's launcher, for CrossOver: there the beta needs the DXMT
rem graphics backend, which only the macOS side can choose (a CrossOver launcher with CX_GRAPHICS_BACKEND=dxmt, see
rem the README), and the collection's launcher itself does not start on DXMT. Does what the launcher does for the
rem PC beta (src\launcher.cpp): our helper into the game copy, Wine's DLL override for it, Frogacuda's TxKLauncher.
setlocal
set "ROOT=%~dp0.."
set "BETA=%ROOT%\game\TxK VR Demo"
if not exist "%BETA%\TxK-DK2.exe" set "BETA=%ROOT%\TxK VR Demo"
if not exist "%BETA%\TxK-DK2.exe" (echo TxK PC beta not found in "%ROOT%\game" & exit /b 1)
set "DATA=%ROOT%\userdata\txk_pc"
if not exist "%DATA%\Game" mkdir "%DATA%\Game"
copy /y "%ROOT%\txkpc\xinput1_3.dll" "%DATA%\Game\xinput1_3.dll" >nul
for %%e in (TxK-Desktop.exe TxK-Desktop.fixed.exe TxK-Stereo-Capture.exe) do reg add "HKCU\Software\Wine\AppDefaults\%%e\DllOverrides" /v xinput1_3 /d native,builtin /f >nul
set "OPTS="
findstr /r /c:"^halo *= *original" "%ROOT%\userdata\txkpc_settings.txt" >nul 2>&1 && if exist "%BETA%\Assets\TheDot64.dds" set OPTS=--halo "%BETA%\Assets\TheDot64.dds"
findstr /r /c:"^gameplay_hz *= *75" "%ROOT%\userdata\txkpc_settings.txt" >nul 2>&1 && set OPTS=%OPTS% --gameplay-hz 75
"%BETA%\TxKLauncher.exe" --launch monitor --source "%BETA%" --data-dir "%DATA%" %OPTS%
