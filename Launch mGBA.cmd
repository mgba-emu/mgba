@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem Use Windows PowerShell without inheriting modules from a developer terminal.
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
if /i "%~1"=="--install-terminal-command" goto install_terminal_command
if /i "%~1"=="--install-startup" goto install_startup
if /i "%~1"=="--remove-startup" goto remove_startup
title mGBA Willow - Game Library + Multi-Agent MCP
rem Resolve all launcher paths from this checkout, not the caller's directory.
cd /d "%~dp0"
if errorlevel 1 (
    echo Could not open the mGBA checkout directory.
    pause
    exit /b 1
)
if not exist "%~dp0tools\launch-windows.ps1" (
    echo Missing tools\launch-windows.ps1. Restore the launcher files and retry.
    pause
    exit /b 1
)
echo Opening mGBA Willow. Choose Library, Deck, or Shelf in the layout picker.
echo Choose your ROM folder once; Willow remembers it for future launches.
echo The library scans subfolders and loads ZIP/7z games without manual extraction.
echo Recognized games show their own title splash on the cartridge; artwork is cached after download.
echo Select a game and click Play game, or double-click its cover or row.
echo You can launch a game from your phone while the PC library stays hidden. Choose game speed, rotation lock and joystick position in the library. Tap Fullscreen for browser fullscreen or iPhone Home Screen instructions.
echo Save in-game before selecting Games to return to the library.
echo The windowed player uses Willow Mobile controls. Press Alt+Enter for the fullscreen display.
echo Multi-agent MCP support remains available during gameplay.
echo For CLI-Anything controls, see agent-harness\cli_anything\mgba_willow\README.md.
echo Changed emulator sources will be rebuilt automatically, using every CPU core the machine's memory allows.
echo To enable mgba in your terminal, run "Launch mGBA.cmd" --install-terminal-command.
echo The mGBA Willow system tray icon shows when the iPhone link is ready.
echo To serve Willow Mobile at sign-in without the emulator window, run "Launch mGBA.cmd" --install-startup.
echo Sign-in uses tray + Tailscale Serve only (last build). Open the GUI later from the tray or this launcher.
echo Run --remove-startup to undo.
echo To pair an iPhone, connect it to Tailscale and click Pair iPhone on the PC.
echo Scan the QR code, or click Copy Link below the code and open the link on your phone.
echo Tap Auto Play on the phone to let a local Ollama model play (default), or Stop Auto Play to stop.
echo Local Auto Play needs Ollama (ollama pull qwen3-vl:8b-instruct). Codex/Pi models still need their CLIs and sign-in.
echo Tap Speed beside Pause to change speed while playing. Choose PC speed to return control to the desktop. Settings adjusts layout, Auto Play, video and buttons.
echo Settings on the PC is one page: Willow options first, then the emulator; use the sidebar or Ctrl+F to find a setting.
echo Willow checks the PC connection to Tailscale before showing the QR code. Phone access stays inside your Tailscale tailnet, and Reset access requires a new pairing link.
echo Auto video tries NVIDIA NVENC HEVC when the browser supports it, with H.264 and PNG fallbacks.
echo If the phone cannot get a picture, check Settings / Video on the phone for the stream status.
echo GBA games render on the GPU with OpenGL; Willow uses the software renderer while an AI agent has control.
echo After opening a ROM, multiple agents can connect; button actions run one at a time.
echo Connected agents can update the Objective box with the set_objective MCP tool.
echo After an update, restart the MCP server so agents discover the latest tools.
echo If mGBA is already running, save and close it before rebuilding changed sources.
echo On Ubuntu or other Linux desktops, use "Launch mGBA.sh" instead; run it with --install-desktop for a double-click icon.
echo.
if exist "%~dp0POKEMON_EMERALD_OBJECTIVES.md" (
    echo Pokemon Emerald source of truth: "%~dp0POKEMON_EMERALD_OBJECTIVES.md"
    echo Goal: become Champion, enter the Hall of Fame, and save.
    echo Consult the checklist before gameplay and update it after verified milestones.
) else (
    echo Pokemon Emerald objectives file is missing: "%~dp0POKEMON_EMERALD_OBJECTIVES.md"
)
echo.
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\launch-windows.ps1" %*
if not errorlevel 1 exit /b 0
echo.
echo Setup or launch did not finish. Double-click this launcher to retry.
pause
exit /b 1

:install_terminal_command
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\install-terminal-command.ps1"
exit /b %errorlevel%

:install_startup
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\install-startup.ps1"
exit /b %errorlevel%

:remove_startup
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\install-startup.ps1" -Remove
exit /b %errorlevel%
