#!/usr/bin/env bash
# Build a relocatable per-user bundle from the Qt build on this distribution.
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"
build=${1:-build-auto-linux}
stage=$(mktemp -d "$build/package.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
app="$stage/willow"
mkdir -p "$app/tools/mcp" "$app/doc"
cp "$build/qt/mgba-qt" "$app/"
cp -L "$build"/libmgba.so.0.11 "$app/"
patchelf --set-rpath '$ORIGIN' "$app/mgba-qt"
cp LICENSE AGENTS.md "$app/"
cp doc/willow-{control,mobile}.md "$app/doc/"
cp -R tools/mcp/{*.mjs,package*.json,mobile} "$app/tools/mcp/"
(cd "$app/tools/mcp" && npm ci --omit=dev --ignore-scripts --no-audit --no-fund)
cat >"$app/Willow" <<'START'
#!/usr/bin/env bash
set -eu
base=$(cd -- "$(dirname -- "$(readlink -f -- "$0")")" && pwd)
export WILLOW_MOBILE_SCRIPT="$base/tools/mcp/mobile-launch.mjs"
export WILLOW_AUTOPLAY_SCRIPT="$base/tools/mcp/autoplay.mjs"
export WILLOW_PLAY_DIRECTORY="${XDG_DATA_HOME:-$HOME/.local/share}/mgba-willow/adventure"
mkdir -p "$WILLOW_PLAY_DIRECTORY/doc"
cp "$base/AGENTS.md" "$WILLOW_PLAY_DIRECTORY/"
cp "$base/doc/willow-control.md" "$WILLOW_PLAY_DIRECTORY/doc/"
for note in CURRENT_HANDOFF POKEMON_EMERALD_OBJECTIVES STORY_PROGRESS_NOTES; do
  if [[ ! -e "$WILLOW_PLAY_DIRECTORY/$note.md" ]]; then
    printf '# %s\n' "$note" >"$WILLOW_PLAY_DIRECTORY/$note.md"
  fi
done
exec "$base/mgba-qt" "$@"
START
cat >"$app/install.sh" <<'INSTALL'
#!/usr/bin/env bash
set -eu
cd -- "$(dirname -- "$0")"
dest="${XDG_DATA_HOME:-$HOME/.local/share}"
mkdir -p "$dest/applications" "$dest/mgba-willow/app" "$HOME/.local/bin"
cp -a Willow mgba-qt libmgba.so.0.11 LICENSE tools doc "$dest/mgba-willow/app/"
ln -sfn "$dest/mgba-willow/app/Willow" "$HOME/.local/bin/mgba-willow"
cat > "$dest/applications/mgba-willow.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=mGBA Willow
Exec="$HOME/.local/bin/mgba-willow" %f
Icon=$dest/mgba-willow/app/tools/mcp/mobile/willow.svg
Categories=Game;Emulator;
DESKTOP
INSTALL
chmod +x "$app/Willow" "$app/install.sh"
tar -C "$stage" -czf "$build/willow-linux-$(uname -m).tar.gz" willow
