#!/usr/bin/env bash
# Linux launcher for mGBA Willow. Double-click the "mGBA Willow" desktop icon
# (run this script with --install-desktop once to add it) or run it from a terminal.
repo_root=$(cd -- "$(dirname -- "$(readlink -f -- "${BASH_SOURCE[0]}")")" && pwd) ||
	{ echo "Could not open the mGBA checkout directory." >&2; exit 1; }

pause_on_failure() {
	# The desktop icon runs in a terminal that closes on exit; keep errors visible.
	if [[ -t 0 ]]; then
		echo
		read -r -p "Setup or launch did not finish. Press Enter to close, then double-click the launcher to retry. " _
	fi
	exit 1
}

case "${1:-}" in
--install-desktop) exec /bin/sh "$repo_root/tools/install-desktop.sh" ;;
--install-terminal-command)
	mkdir -p "$HOME/.local/bin" || exit 1
	ln -sfnT "$repo_root/tools/terminal/mgba" "$HOME/.local/bin/mgba" || exit 1
	echo "Installed the mgba command in ~/.local/bin. Open a new terminal and run: mgba [ROM]"
	exit 0 ;;
--install-startup) exec /bin/sh "$repo_root/tools/install-startup.sh" ;;
--remove-startup) exec /bin/sh "$repo_root/tools/install-startup.sh" --remove ;;
esac

[[ -f $repo_root/tools/launch-linux.sh ]] || { echo "Missing tools/launch-linux.sh. Restore the launcher files and retry."; pause_on_failure; }
printf '\033]0;mGBA Willow - Game Library + Multi-Agent MCP\007'
echo "Opening mGBA Willow. Choose Library, Deck, or Shelf in the layout picker."
echo "Choose your ROM folder once; Willow remembers it for future launches."
echo "The library scans subfolders and loads ZIP/7z games without manual extraction."
echo "Recognized games show their own title splash on the cartridge; artwork is cached after download."
echo "Select a game and click Play game, or double-click its cover or row."
echo "You can launch a game from your phone while the PC library stays hidden. Choose game speed, rotation lock and joystick position in the library. Tap Fullscreen for browser fullscreen or iPhone Home Screen instructions."
echo "Save in-game before selecting Games to return to the library."
echo "The windowed player uses Willow Mobile controls. Press Ctrl+F for the fullscreen display."
echo "Multi-agent MCP support remains available during gameplay."
echo "For CLI-Anything controls, see agent-harness/cli_anything/mgba_willow/README.md."
echo "Changed emulator sources will be rebuilt automatically; the first run installs build packages with apt (sudo)."
echo "Builds use up to two jobs based on available memory and ccache when installed."
echo 'To add the double-click desktop icon and menu entry, run ./"Launch mGBA.sh" --install-desktop'
echo 'To enable mgba in your terminal, run ./"Launch mGBA.sh" --install-terminal-command'
echo "The mGBA Willow system tray icon shows when the iPhone link is ready."
echo 'To serve Willow Mobile at sign-in without the emulator window, run ./"Launch mGBA.sh" --install-startup'
echo 'Sign-in uses tray + Tailscale Serve only (last build). Open the GUI later from the tray or this launcher.'
echo 'To undo, run ./"Launch mGBA.sh" --remove-startup'
echo "To pair an iPhone, connect it to Tailscale and click Pair iPhone on the PC."
echo "Scan the QR code, or click Copy Link below the code and open the link on your phone."
echo "MCP agents and iPhone pairing need Node.js 20 or newer."
echo "iPhone pairing also needs Tailscale. Allow Willow to use it with: sudo tailscale set --operator=\$USER"
echo "Tap Auto Play on the phone to let a local Ollama model play (default), or Stop Auto Play to stop."
echo "Local Auto Play needs Ollama (ollama pull qwen3-vl:8b-instruct). Codex/Pi models still need their CLIs and sign-in."
echo "Tap Speed beside Pause to change speed while playing. Choose PC speed to return control to the desktop. Settings adjusts layout, Auto Play, video and buttons."
echo "Settings on the PC is one page: Willow options first, then the emulator; use the sidebar or Ctrl+F to find a setting."
echo "Willow checks the PC connection to Tailscale before showing the QR code. Phone access stays inside your Tailscale tailnet, and Reset access requires a new pairing link."
echo "Auto video tries NVIDIA NVENC HEVC when the browser supports it, then H.264 (NVENC, then x264), with a PNG fallback."
echo "If the phone cannot get a picture, check Settings / Video on the phone for the stream status."
echo "GBA games render on the GPU with OpenGL; Willow uses the software renderer while an AI agent has control."
echo "After opening a ROM, multiple agents can connect; button actions run one at a time."
echo "Connected agents can update the Objective box with the set_objective MCP tool."
echo "After an update, restart the MCP server so agents discover the latest tools."
echo "Linux does not lock the running app, so a rebuild can finish while mGBA is open; restart mGBA to use it."
echo
if [[ -f $repo_root/POKEMON_EMERALD_OBJECTIVES.md ]]; then
	echo "Pokemon Emerald source of truth: \"$repo_root/POKEMON_EMERALD_OBJECTIVES.md\""
	echo "Goal: become Champion, enter the Hall of Fame, and save."
	echo "Consult the checklist before gameplay and update it after verified milestones."
else
	echo "Pokemon Emerald objectives file is missing: \"$repo_root/POKEMON_EMERALD_OBJECTIVES.md\""
fi
echo
if (($#)); then
	set -- --caller-directory "$@"
fi
/bin/bash "$repo_root/tools/launch-linux.sh" "$@" || pause_on_failure
# Leave the launch messages on screen briefly when started from the desktop icon.
[[ -t 0 ]] && sleep 3
exit 0
