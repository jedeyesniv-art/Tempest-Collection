@echo off
rem CrossOver installer, run by "Install in CrossOver.tie" (res\crossover). Copies the release folder this script
rem sits under into C:\Tempest Collection. xcopy merges into the folders an earlier install left, so a newer release
rem updates in place; userdata\ and the player's game files are kept (the release ships none of them).
echo Copying Tempest Collection to C:\Tempest Collection ...
xcopy "%~dp0..\*" "C:\Tempest Collection\" /E /I /Y /Q
if errorlevel 1 exit /b %ERRORLEVEL%
rem A second launcher in the bottle for the TxK PC beta (txk_pc_beta.cmd): it needs CrossOver's DXMT graphics, which
rem only the macOS side can choose, so it is a "raw" menu entry whose command passes --env to CrossOver's wine. Added
rem to the bottle's cxmenu.conf (CrossOver gives us the bottle's path and name); once, kept by later updates. CrossOver
rem only shows it after a cxmenu --install from the macOS side (its sync installs only .lnk launchers): README "Mac".
if not defined CX_BOTTLE exit /b 0
set "MENU=Z:%WINEPREFIX:/=\%\cxmenu.conf"
findstr /b /c:"[StartMenu/TxK PC beta]" "%MENU%" >nul 2>&1 && exit /b 0
(
  echo.
  echo [StartMenu/TxK PC beta]
  echo "Type" = "raw"
  echo "Description" = "TxK 2015 PC beta, DXMT graphics"
  echo "Command" = "\"${CX_ROOT}/bin/wine\" --bottle \"%CX_BOTTLE%\" --env CX_GRAPHICS_BACKEND=dxmt --wait-children cmd /c \"C:\\Tempest Collection\\crossover\\txk_pc_beta.cmd\""
  echo "Icon" = "${WINEPREFIX}/drive_c/Tempest Collection/art/txk_pc.png"
  echo "Mode" = "install"
) >> "%MENU%"
exit /b 0
