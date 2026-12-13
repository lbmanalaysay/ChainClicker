# ChainClicker

A macro clicker for Windows with per-game profiles. Chains of key presses, clicks, cursor moves,
pixel checks and conditions run **only while the chosen program has focus**. Built with Vermintide 2 in mind,
but it works with any game or app.

![ChainClicker](docs/preview.png)

## Download

Get `ChainClicker-vX.Y.Z.exe` (or the `.zip`) from the [Releases](../../releases) page. It is a single portable
exe: no installer, nothing else to install. Settings are saved next to it in `profiles.txt`.

## Features

**Chains and triggers**
- Any number of chains per profile, each with its own trigger: a key, a mouse button, the wheel, or a combination of up to 4 keys (Ctrl+Q beats Q).
- Three modes: **loop while held**, **toggle on/off** (with an optional extra "off" key), and **play N times**.
- Chains that share a trigger run together and show the same Roman numeral.
- Optionally hide the trigger from the game.
- Drag chains in the sidebar to reorder them.

**Steps**
- Tap (with hold time), hold down, release, wait. Every time box can switch between ms and seconds.
- **Move cursor** to a screen position (pick it by clicking on the screen).
- **Wait for pixel colour**: poll a point or a small area (up to 65 x 65 px) until a colour appears (or disappears), with a timeout that can stop the chain, skip the step, or wait forever.
- **If / Else, While, Repeat N**, closed with End, nestable. Tests: pixel colour, key or button held, another chain running, loop counter. Combine two tests with AND / OR and invert any with NOT.
- Drag step numbers to reorder; the **+** button inserts a step below a row.

**Profiles**
- One profile per program (by exe name, several allowed). Switching is automatic by the focused window.
- A default profile covers every program without its own.
- Leaving a program pauses its chains and releases their keys; they resume when you return.

**In-game helpers**
- **Chat pause**: the chat key (default Enter) pauses macros until Enter/Esc.
- **On-screen list** of the active chains: click-through, faint when idle. Unlock it to move it and **drag the corner to resize**.
- **Control panel**: hold or press the backtick key to toggle chains and the master switch without leaving the game.
- **F8** (rebindable) turns every macro on or off.

## How to use

1. Run the exe. Pick your game in **Profile**, then set **Target exe** (or use *Pick running app* while the game is open).
2. Click **+ New chain**. Click **Trigger**, then press (or hold) the keys you want, and let go.
3. Choose a **Mode**. Edit the steps: set a key for each tap, plus hold and delay times.
4. Switch to the game and use the trigger. The on-screen list shows what is running.

A sample chain: *Light attack spam*, trigger Mouse 4, mode "Loop while held", one step: Tap Left click, hold 50 ms, delay 120 ms.

### Pixel checks and conditions
- In a step's **Details** click to edit. Use **Pick on screen**, then click the spot you want; its position and colour are filled in.
- Coordinates are measured from the top-left of the main screen. Use **Test** to check a match.
- A single point is cheapest; a small search area also catches a marker that moves a bit. The whole screen is never searched.
- Mouse movement is sent as absolute positioning. Games that read raw mouse input for the camera ignore it; menus and UI work.
- Screen reading needs **borderless or windowed** mode. Exclusive fullscreen may return black.
- An empty loop never freezes anything, but a loop costs at least 1 ms per pass.

## Notes and troubleshooting
- Nothing happens in game: try running ChainClicker as administrator (the game may run elevated).
- Attacks get skipped: raise *Hold* and *Delay after*.
- Windows SmartScreen or antivirus may warn about an unsigned macro tool that hooks input. Everything is built in the open by GitHub Actions from this source; compare the SHA-256 in the release notes.
- **Use at your own risk.** Vermintide 2 uses Easy Anti-Cheat, and macro rules vary by game. Do not use it in PvP or anywhere macros are banned.

## Building

```sh
sudo apt install gcc-mingw-w64-x86-64 g++-mingw-w64-x86-64
./build.sh v1.0.0        # produces ChainClicker-v1.0.0.exe
gcc -fsanitize=address,undefined -o /tmp/te tests/test_engine.c src/engine.c && /tmp/te   # engine tests
```

The engine (`src/engine.c`) is plain C with no Windows code and is fully unit tested; the Windows layer and the Dear ImGui interface are in `src/`.

## Releasing
Push a tag such as `v1.0.1`. The workflow in `.github/workflows/release.yml` runs the tests, builds the exe and publishes a GitHub release with the exe, a zip and checksums.

## License
GNU General Public License v3.0 or later. See [LICENSE](LICENSE). Third-party components are listed in [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
