# Willow Mobile

Use the iPhone as a touch controller and game screen for mGBA running on Windows or Linux.
The phone connects through Tailscale. The game and its saves stay on the PC.
Audio plays on the PC. Tap **Willow → Enable audio** in the player to hear a
stereo copy on your phone. This requires a working Qt or SDL audio output on
the PC. Tap **Mute audio** to stop the copy. Use the browser’s Add to Home
Screen command to launch Willow in standalone mode where supported.

## Pair an iPhone

1. Install Tailscale on the PC and iPhone and sign both in to the same tailnet.
   Pairing also needs Node.js 20 or newer on the PC. On Linux, let your user
   run Tailscale Serve once with
   `sudo tailscale set --operator=$USER`.
2. Double-click **Launch mGBA.cmd** (Windows) or the **mGBA Willow** desktop
   icon (Linux, added by `./"Launch mGBA.sh" --install-desktop`). Willow starts
   serving the phone link in the background when Tailscale is already connected.
   Click **Pair iPhone** in the game library or **Tools → Pair iPhone** during
   gameplay. Willow checks Tailscale first and attempts to connect a stopped
   client. Open Tailscale on the PC if it needs you to sign in. The QR code
   appears when the link is ready.

   Run `"Launch mGBA.cmd" --install-startup` to add or update **mGBA Willow
   Mobile** in Windows Startup apps. At sign-in Willow starts in **serve-only**
   mode: Tailscale Serve and the tray icon only — no library or emulator
   window. It uses the last build; the next normal launch still rebuilds
   changed sources. `"Launch mGBA.cmd" --remove-startup` removes the startup
   entry. On Linux, `./"Launch mGBA.sh" --install-startup` and
   `--remove-startup` do the same through `~/.config/autostart`. You can also
   start serve-only by hand with `./"Launch mGBA.sh" --background` (or
   `--serve`).

   After login, Hermes `/pair` (or `python3 ~/.hermes/skills/pair/links.py mgba`)
   can resolve the **private** Willow Mobile URL while no GUI is open. Serve-only
   defaults to Tailscale IP HTTP (`WILLOW_MOBILE_ACCESS=http`) so the PC can
   discover the page even when MagicDNS is off; set `WILLOW_MOBILE_ACCESS=tailnet`
   to use Serve HTTPS instead. Open the full app later with the normal launcher
   or **Open mGBA Willow** in the tray; a second launch raises the existing
   process instead of starting another.

   The **mGBA Willow** system tray icon turns green and shows a notification
   when Willow Mobile is ready. Hover over the icon to check the server
   status, or right-click it to copy the pairing link, pair an iPhone, open
   the library, or quit. Windows may place the icon in the hidden icons menu
   next to the clock. In serve-only mode, closing the library returns to the
   tray and keeps the phone link up.
3. Scan the QR code with the iPhone Camera and open the link in any browser.
   You can also click **Copy Link** under the QR code (or **Copy Pairing
   Link** in the tray menu) and send the link to the phone or another device
   in a message. The link includes the pairing code, so send it only to
   yourself.
4. Pick a game. The phone opens on your Willow game library, with the same
   games and cover art as the PC. Choose a game to start it on the PC and open the
   player. In **Shelf**, tap a title to preview it, then tap **Play game**.

If a game is already running on the PC, it appears at the top under **Playing
on PC**. Tap **Continue** to control it. To change games, save in-game, stop Auto Play, disconnect AI controllers and
choose another title from Games or Deck’s shelf. Confirm the switch. Willow
checks the current session and creates a recovery checkpoint before closing
the game. Multiplayer sessions cannot be switched remotely.

**Home** lists the last 12 games opened on this browser. Use the stars on
library cards to build **Favourites**. While playing, tap **Willow** for
round-trip latency, displayed FPS, audio, fullscreen, checkpoints and missions.
Rotate the phone sideways for a larger game screen with controls on either
side. All three layouts use the same landscape player. Use Games to browse
the shelf while horizontal. **Rotation lock** on the library screen or in Willow remembers Auto,
Landscape or Portrait on this device. The lock rotates the player and maps
touches to the game axes even when the browser stays upright. The menus
follow the browser.

Tap **Fullscreen** next to Pause to put the whole page, including the controller,
in browser fullscreen. Tap **Exit** to leave. Tapping the game separately toggles
Willow’s toolbar. If Safari blocks fullscreen on iPhone, use **Share → Add to Home
Screen**, enable **Open as Web App** if shown and tap **Add**. Close the Safari
tab and launch Willow from the new icon. Drag the joystick at the left edge to move in eight directions.
Lift your thumb or return to the centre to stop. You can hold action buttons at the same time.
The portrait readout shows network round-trip time and displayed FPS.
The same readings are available under Willow in either orientation. **Settings → Controller** adjusts button
opacity, joystick reach (left/right and height), button height and vibration. Standard Bluetooth gamepads use
the browser Gamepad API where available.

### Save timeline

Willow keeps 12 rolling five-minute checkpoints per ROM while a phone is
attached and the game is running. Manual, switch and pre-restore backups
are kept separately from this limit. The timeline shows the newest 40.
Tap a thumbnail to restore it. Willow first backs up the current game.
Restore uses the desktop screenshot and clock flags and does not request
a permanent overwrite of battery save data. Keep saving in-game.

Optional switch resume applies only to games launched from the phone whose
latest timeline entry is a switch checkpoint. It cannot tell whether you
made newer progress outside the timeline. Leave it off if you also play on
another device. Desktop **Periodically autosave state** and **Load last
state** use the emulator’s independent automatic state slot.

### Missions and companion

Choose **AI → Start mission** on desktop to type a game objective. On mobile,
choose a preset mission, style and optional timer. The timer includes pauses.
The agent reports completion from its observations. A timeout stops the
runner and does not guarantee an in-game save. **Take control** stops Auto Play.
The last 50 activity entries and occasional screenshots stay in browser storage.
Alerts require notification support and an active page. Closing the page ends
monitoring even if the PC continues playing.

Open **Adventure companion** for the Emerald regional markers, local terrain,
party, badge suggestions and Pokédex counts. With the section expanded Willow
samples every two seconds while visible, including after dismissing the panel.
Brief encounters can be missed. The original English revision 0 releases of
FireRed, LeafGreen, Ruby and Sapphire support read-only party data only.
The [party layout](https://bulbapedia.bulbagarden.net/wiki/Pok%C3%A9mon_data_structure_%28Generation_III%29),
[Emerald save fields](https://github.com/pret/pokeemerald/blob/master/include/global.h)
and [battle fields](https://github.com/pret/pokeemerald/blob/master/include/pokemon.h)
document the underlying game structures.

Tap **Pause** or **Resume** to control the running game. Tap **Auto Play** to start the selected model. It uses the model chosen in
**Settings → Auto Play → Model** on the phone. **PC default** (the starting
choice) follows the PC's **AI → Auto Play Model** setting. Tap **Stop Auto Play**
on the phone or PC to stop it. Auto Play waits
while the game is paused and keeps running on the PC if you return to **Games**
or close the mobile page.

You can close the pairing dialog after scanning. Mobile access stays on while
Willow is open. To turn it off, click **Stop** in **Pair iPhone** or quit
Willow. If Tailscale is not connected yet, or the link stops working, Willow
tries again after 30 seconds, then waits twice as long each time, up to five
minutes. Nothing runs between attempts, and while it waits for a phone, the
server only listens for connections. **Games** on the phone
releases control and returns to the game list. The game keeps running on the
PC. The pairing token is reused when mobile access starts again, so the phone
keeps working without a new QR code. Anyone with the current link can pair, so
keep the QR code private.

## Settings

Tap **Settings** at the top of the game list or the game screen. It opens a
full page; tap **Done** or swipe back to return. A game keeps running on the PC
while Settings is open.

- **Appearance → Layout** switches between **Library** covers, **Deck** with
  side controls on wide screens, and the compact **Shelf** with a game preview.
  Deck opens the player when the page first connects to a PC with a game running.
- Tap **Speed** beside **Pause** to change speed while playing. Tap the game
  to reveal the toolbar if hidden. The same options appear in the library and
  **Settings → Game**. Choose **PC speed**, **1×**, **2×**,
  **4×**, **8×**, or **Maximum** for manual play and Auto Play. The phone remembers
  the selection and applies it when you start or continue a game. **PC speed** follows
  Willow’s desktop settings. Desktop fast-forward controls take priority when
  active. Willow returns to **PC speed** when the phone disconnects or returns
  to **Games**.
- **Auto Play → Model** chooses the model for the next Auto Play run. **Pi ·**
  models use the Pi agent harness with your Codex sign-in.
  The list comes from the PC, so it fills in the first time a game opens.
- **Video → Video stream** picks the stream format (see below), and shows the
  codec and encoder in use.
- **Video → Screen scaling** chooses **Sharp pixels** (the default) or
  **Smooth**.
- **Controls → Button size** chooses **Standard** or **Large** buttons.
- **Controls → Keep screen awake** stops the phone from dimming while a game
  is open, for example while you watch Auto Play. It needs iOS 16.4 or newer.
- **Connection** shows the PC the phone is connected to. **Unpair this phone**
  forgets the stored link. Direct access can still work until the PC resets access.

The phone remembers the layout, Auto Play model, video, screen, button and
screen-awake choices.

## Video stream

**Settings → Video stream** defaults to **Auto (prefer NVIDIA HEVC)**. When the
browser reports HEVC decoding support, Willow tries encoding HEVC (H.265) on
the PC's NVIDIA GPU with NVENC. It falls back to H.264 if either side cannot
use the stream or a picture does not arrive.
For H.264, the PC tries NVENC, AMD AMF, Intel Quick Sync, and Windows Media
Foundation, then x264 on the CPU. Settings shows the active codec and encoder.
Frames are doubled with sharp pixel edges before encoding, so a GBA game
typically streams at 480×320.

You can also select **H.264** or **PNG** directly. Willow uses PNG stills at up
to about 60 frames per second when the browser or PC cannot use video.
The relay limits unacknowledged images to three so slower connections skip
frames instead of building up a queue. To force a
PC encoder for testing, set `WILLOW_MOBILE_ENCODER` before launching Willow,
for example `WILLOW_MOBILE_ENCODER=libx264`.

## GPU rendering on the PC

Willow renders GBA games with mGBA's OpenGL renderer by default (**Settings →
Enhancements → Video renderer: OpenGL**). While an AI agent controls a game,
Willow switches to the software renderer and switches back when the agent
disconnects. Only the software renderer's frames line up exactly with the game
state an agent reads (`atomic:true`). Game Boy games always use the software
renderer. The bridge's `session` reply shows the active `renderer`.

## Connection modes

Willow Mobile stays inside your Tailscale tailnet. It never uses Funnel, public
links or LAN addresses. Willow uses private Tailscale Serve HTTPS when the
tailnet has certificates. It falls back to the PC's numeric Tailscale IP when
certificates are unavailable. Set `WILLOW_MOBILE_ACCESS` before launching Willow
to choose a mode:

- `tailnet` (default): HTTPS on port 9444, reachable only from your tailnet. Turn on
  **Use Tailscale DNS** in the iPhone's Tailscale app to resolve the `ts.net` name.
- `http`: HTTP on the PC's numeric Tailscale IP, port 9444. Only tailnet devices can
  reach that address. WireGuard still encrypts traffic between the devices.

`WILLOW_MOBILE_ACCESS=funnel` is refused. If Tailscale Funnel is already enabled
for the Willow port, pairing stops until you run `tailscale funnel <port> off`.

The pairing stays valid after Willow or the PC restarts, so the iPhone does not
need a new QR code each time. Willow stores the pairing token in `pairing.json`
in its data folder (`%LOCALAPPDATA%\mgba-willow\mobile` on Windows,
`~/.local/share/mgba-willow/mobile` on Linux). By default, devices that reach Willow through
the local Tailscale forward may connect without a QR link. To disconnect the
current controller and invalidate all old links, choose **Pair iPhone → Reset
access**. This also disables direct access without a token. Keep the pairing
file to preserve this restriction across restarts. Removing it restores the
default direct access mode.

The token is 192 random bits and lives in the URL fragment, which browsers never
send to the server. Only one phone can control a game at a time. Connections
that do not pair within five seconds are closed. The oldest unpaired connection
is closed whenever more than eight are waiting, so other tailnet devices cannot
block the phone from pairing.

## Troubleshooting

- **The QR code never appears:** check that Tailscale is connected on the PC
  and retry, and that HTTPS certificates are enabled in the Tailscale admin console.
- **Port already in use:** set `WILLOW_MOBILE_PORT` to a free port from 1024 to 65535.
- **Page doesn't load in `tailnet` mode:** turn on **Use Tailscale DNS** on the
  iPhone, or set `WILLOW_MOBILE_ACCESS=http` before launching Willow.
- **The phone can't see the game:** keep **AI → MCP Enabled** checked in
  Willow and open a single-player game. Resume a paused game on the PC.
- **The game opens but the picture does not appear:** Rebuild and restart
  Willow from the double-click launcher, then reconnect the phone. Older
  builds could return no frames with the OpenGL renderer, including in PNG
  mode. Check **Settings → Video** on the phone for the current stream
  format and any capture or playback error.
