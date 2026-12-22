# mvsc2-recomp

[![Join the Discord](https://img.shields.io/badge/Discord-Join%20the%20community-5865F2?logo=discord&logoColor=white)](https://discord.gg/3PEbG27wYU)

A static recompilation of **Marvel vs. Capcom 2 (Original Xbox, NTSC-U)** to a native Windows x64 program.

The game's Xbox executable is disassembled and translated to C, then built with MSVC against a small runtime that stands in for the Xbox kernel, the NV2A GPU, the sound hardware and the USB pads. It is not an emulator: the game's code runs directly on your CPU.

> **Status: version 1.0.0.** The game plays from the title screen through the menus and character select into fights. A full Arcade run, two-player play and saves across sessions have not been fully tested.

**This repo has no game data.** It holds only the project's own source code and what is needed to build it. It does not contain the disc image, the game's files, `default.xbe`, the C code generated from the game, or a built game. You need your own copy of the game, serial CC-007.

## Features

- Direct3D 11 rendering, with three render scales: Original, Medium and High.
- An upscaler (Lanczos resampling and contrast-adaptive sharpening) for when the picture is shown larger than it is drawn.
- Sprite filters for the characters: xBR, OmniScale or ScaleFX, with optional smoothing and sharpening. Stages are left alone.
- An optional hi-res texture pack for stages and menus, installed by Setup or by its own addon (see Installing). The game also reads DDS or PNG files named by hashes of their colors and transparency from `texture_pack` beside the game or in `data\texture_pack`.
- Custom music: your own `.ogg`, `.mp3`, `.wav` or `.adx` songs in place of any of the game's tracks (see Custom music).
- Borderless fullscreen, windowed, and a choice of 4:3 or stretched picture.
- Original 60 Hz game updates. macOS and Android can render at a lower FPS to preserve game speed on slower hardware.
- Controllers through SDL3: Xbox, PlayStation 3/4/5, Switch Pro and most other pads work natively, with no Steam Input or DS4Windows needed. Up to 4 players, hot-plug, rumble and analog triggers.
- A Setup that copies the game files from your own disc image or folder, a settings program (`config.exe`) with Video, Controls, Textures and Extras tabs, [RecompLauncher](https://recomplauncher.com/sdk) support up to Level 3, and [Decomp Buddy](https://decompbuddy.com) support.

## Installing

Download from [Releases](https://github.com/dalves408/mvsc2-recomp/releases):

- **`MvC2-Setup-<version>.exe`** installs the game (to `C:\Games\Marvel vs. Capcom 2` by default) and copies the game files from your own disc image (`.iso` or `.xiso`) or folder. Pointed at a folder that already has the game, it updates or repairs the program files and keeps your game files, saves and settings. Its optional **hi-res texture pack** task downloads the pack (634 MB) and installs it.
- **`MvC2-HiRes-Textures-<n>-Setup.exe`**, on the `textures-<n>` release, adds the hi-res texture pack to an installed game.
- **`MvC2-v<version>-Windows-x64.zip`** is the portable game for RecompLauncher, Decomp Buddy, or unzipping yourself. RecompLauncher sets the game up from your disc itself; otherwise the game does it on its first start (see Decomp Buddy).

The game is **portable**: everything it needs and everything it saves stays in its own folder. Your saves, settings and logs are in `data` inside it, and there is no uninstaller, no entry in Windows' Apps list and nothing in the registry. To move the game, move the folder; to remove it, delete the folder and its Start menu and desktop shortcuts. Choose a folder you can write to (Setup refuses Program Files). Saves from 1.0.0 to 1.0.2, kept in `%LOCALAPPDATA%\MvC2Recomp`, aren't carried over.

Both Setups use a `texture-01.bin` placed beside them instead of downloading it, resume an interrupted download, and check the file's size and SHA-256 before installing. After a successful install they delete the download unless you choose to keep it for repairs (`/KEEPTEXTUREBIN=1` when installing silently).

## Decomp Buddy

[![Install With Decomp Buddy](https://decompbuddy.com/install-button.svg)](https://decompbuddy.com/games)

[Decomp Buddy](https://decompbuddy.com) installs the Windows ZIP, `MvC2-v<version>-Windows-x64.zip` from the newest release (not the Setup), and starts `mvc2_recomp.exe` in the folder it unpacked it to. The ZIP is the same one RecompLauncher uses.

The game needs one file from your own copy of the game: the Original Xbox disc image of Marvel vs. Capcom 2, NTSC-U, serial CC-007 (`.iso` or `.xiso`; a full Redump image or a plain XISO), or a folder with the disc's files (the one that holds `default.xbe`). No BIOS or other system file is needed.

1. Give the disc image to Decomp Buddy, which puts it in the `Game Files` folder beside the game. (Unzipping by hand, put it in `Game Files` or beside `mvc2_recomp.exe`.)
2. Start `mvc2_recomp.exe`. On the first start it finds the image there, or, with none, asks for it with a file picker (choose the image, or `default.xbe` in a folder with the game's files).
3. It copies and checks the game files, with a progress window, into `game_files`, then the game starts. Your image is not changed and is not needed again.

If the image is not the supported version or is damaged, the game says why and lets you choose another file. Settings, saves and logs are in `data` beside the game; F1 opens the settings menu.

## Controls

| Key | In the game | | Key | In the game |
|---|---|---|---|---|
| Arrow keys | D-pad | | Q / E | White / Black |
| Enter | Start | | 1 / 3 | Left / Right trigger |
| Backspace | Back | | W A S D | Left stick |
| Z / X / C / V | A / B / X / Y | | Left Shift / Left Ctrl | Left / Right thumb click |

The keyboard always counts as player 1, alongside any controller. The keys above are the defaults: the Controls tab of the settings program (`config.exe`, "Marvel vs. Capcom 2 Settings" in the Start menu) gives each Xbox control a key and an alternate key. The game's own CONFIG menu rebinds its buttons.

Controllers are read through SDL3, so Xbox, PlayStation, Switch and most other USB or Bluetooth pads work as they are. Up to 4 take players 1-4 in the order they are connected; one that is unplugged frees its slot for the next. Buttons go by position, as on an Xbox pad:

| Controller | In the game |
|---|---|
| Bottom / right / left / top face button (Xbox A B X Y, PlayStation Cross Circle Square Triangle, Switch B A Y X) | A / B / X / Y |
| Left / right bumper (L1 / R1, L / R) | Black / White |
| Left / right trigger (L2 / R2, ZL / ZR) | Left / right trigger, analog |
| Sticks, stick clicks, D-pad | The same; the left stick also works as the D-pad |
| Start / Back (Options / Share or Create, + / -) | Start / Back |

The PlayStation touchpad, the Guide or PS button and other extra buttons do nothing, and the mouse pointer is hidden over the game window.

| Key | What it does |
|---|---|
| F1, or Back + Start on controller 1 | Settings menu |
| Esc | "Do you want to quit?" |
| F11 or Alt+Enter | Switch fullscreen; the choice is remembered |

The game pauses while a menu is open. In a menu, Up/Down chooses, Left/Right changes, Enter or A confirms, and Esc or B closes. Render scale and hi-res textures apply when the menu closes.

Settings are saved in `data\settings.ini` in the game's folder: the video options and the hi-res texture switch in `[display]`, your keys in `[keys]`, Unlock everything in `[game]`. Saves are in `SaveData` beside it. `RECOMPLAUNCHER_MODE=bigpicture` starts fullscreen without changing the saved setting; `desktop` uses the saved setting.

## Unlock everything

Normally 24 characters are playable at first, and the other 32, the extra colors, the stages and the gallery artworks are bought with points in the Secret Factor shop. **Unlock everything** makes all of them available at once, including the three-of-the-same-character teams that open up once every character and color is unlocked. Switch it on in the Extras tab of `config.exe`, the F1 menu, or RecompLauncher's settings. It takes effect the next time the game starts; the F1 menu says when a restart is needed.

Your save isn't changed. The game still records only what you've bought yourself, and switching the option off brings back exactly your own unlocks and points.

## Custom music

Put songs in the `music` folder beside the game, each named after the track it replaces (`menu.ogg`, `select.mp3`, `stage_01.wav` and so on); `music\README.txt` lists the names. To find a track's name, open the F1 menu while it plays: the red strip at the top shows it (for example `MUSIC: STAGE_05`).

Songs can be any sample rate, mono or stereo. At start the game converts them to ADX, the format of its own tracks, and plays them in place of the originals; your game files are not changed. A song loops when the track it replaces loops, from its start or from `loop_start` in `music\music.ini` (or an `.ogg` file's `LOOPSTART` tag). The converted songs are kept in `data\music_cache`, so only the first start after you add or change a song takes longer.

## Reporting a problem

Each run writes a log to `data\logs` in the game's folder (the last three runs are kept). If the game freezes for 10 seconds or crashes, the log also records where each part of the game was at that moment, which is usually enough to find the cause. Logging runs in the background and doesn't affect the game's speed. Your Windows user name is blanked out in the log.

- **RecompLauncher:** its report button sends the newest log for you.
- **Otherwise:** click **Report a problem** in the settings program (`config.exe`). It opens the logs folder with the newest log selected, and a new [GitHub issue](https://github.com/dalves408/mvsc2-recomp/issues) already filled in with the game version and your PC details. Say what happened, drag the log onto the page and submit it. GitHub needs a free account.

Report right after the problem, before starting the game again three more times, or the log will be gone.

## Building

You need Windows 10 or 11 x64, Visual Studio 2022 C++ Build Tools, CMake, Python 3.12 with `capstone`, [SDL3](https://github.com/libsdl-org/SDL/releases) (the `SDL3-devel-<version>-VC.zip` package, 3.4.20 or later), and your own copy of the game. To build the installer you also need Inno Setup 6 and Pillow.

The scripts assume this layout. If yours differs, edit the paths in `scripts/regen.ps1`.

```
C:\Recomp\mvc2_pc              this repo
C:\Recomp\tools\xboxrecomp     the toolkit
C:\Recomp\tools\SDL3-3.4.20    SDL3-devel-3.4.20-VC.zip unpacked (or pass -DSDL3_DIR=<its cmake folder>)
C:\Recomp\MvsC2\extracted      your extracted game files (default.xbe and data)
```

1. **Toolkit.** Clone [sp00nznet/xboxrecomp](https://github.com/sp00nznet/xboxrecomp), check out commit `f0f8a46`, and apply every file in `patches/` in order. There is no 0006.

   ```powershell
   git -C C:\Recomp\tools\xboxrecomp checkout f0f8a46
   Get-ChildItem C:\Recomp\mvc2_pc\patches\*.patch | Sort-Object Name | ForEach-Object { git -C C:\Recomp\tools\xboxrecomp apply --ignore-whitespace --whitespace=nowarn $_.FullName }
   ```

2. **Game files.** Extract your own copy of the game to `C:\Recomp\MvsC2\extracted`.
3. **Generate the code.** Run `.\scripts\regen.ps1`, which takes about 15 minutes. It translates the game into `src/recomp/gen/`, which stays out of git, and stops with `FATAL` if a step fails.
4. **Build.**

   ```powershell
   cmake -S . -B build -G "Visual Studio 17 2022" -A x64
   cmake --build build --config Release -j 12
   ```

5. **Run.** Put a folder or junction named `game` next to `build\Release\mvc2_recomp.exe`, pointing at your extracted files. This developer build needs the Visual C++ runtime and shows FPS in the title bar.

### macOS (Apple silicon)

A developer build runs on macOS through the toolkit's SDL2 path, drawing on the GPU with OpenGL
(`src/gpu_backend_gl.c`, the counterpart of the D3D11 renderer, at the original render scale). The F1 and Esc menus,
lobby rooms, LAN search, borders, the texture pack, sprite filters and custom music are Windows-only for now and are
switched off. `RECOMP_GPU=0` draws on the CPU instead, which is too slow to play.

You need the Xcode command line tools, CMake, Homebrew's `sdl2` (or `sdl2-compat`) and `libepoxy`, Python 3 with
`capstone`, and your own copy of the game. The layout is the same as on Windows, beside this repo:
`../tools/xboxrecomp` and `../MvsC2/extracted`.

```sh
brew install cmake sdl2 libepoxy
python3 -m venv ../tools/venv && ../tools/venv/bin/pip install capstone
git clone https://github.com/sp00nznet/xboxrecomp ../tools/xboxrecomp
git -C ../tools/xboxrecomp checkout f0f8a46
for p in patches/*.patch; do git -C ../tools/xboxrecomp apply --ignore-whitespace --whitespace=nowarn "$PWD/$p"; done
PYTHON=../tools/venv/bin/python scripts/regen.sh      # about 5 minutes
cmake -S . -B build_mac -DCMAKE_BUILD_TYPE=Release
cmake --build build_mac -j
ln -s "$PWD/../MvsC2/extracted" build_mac/game
build_mac/mvc2_recomp
```

Settings and saves go to `~/Library/Application Support/MvC2Recomp`.

The window opens on the Space you are on and comes to the front. To start it beside other work without it taking
focus (test runs), add `RECOMP_WINDOW_BACKGROUND=1 SDL_MAC_BACKGROUND_APP=1`.

The disc has one empty folder, `media/sounds`, and the game's sound engine does not start without it: no sound
effects or voices, only the music. Some extraction tools leave it out or write it as an empty file; on macOS and
Android the game puts the folder back itself when it starts.

### Android (64-bit ARM)

`scripts/build-android.sh` builds a sideloadable APK for Android 5.1 (API 22) and later, with the same OpenGL renderer
on OpenGL ES 3.0. The APK carries no game files (about 10 MB). Copy your game folder (the one with `default.xbe`)
anywhere on the device, an SD card included, e.g. `MvC2/game`. On its first start the app asks for Android's "All
files access" and then for that folder, with the system's folder picker; it remembers it, and keeps settings and saves
in `data/` beside it, so they survive reinstalling the app. On older Android devices that restrict direct writes to an
SD card, the game reads the selected folder and keeps writable data in the app's files folder. DEBUG > *Game folder* in the launcher menu makes the next
start ask again (after moving the folder to an SD card, say); so does the folder going missing. `--embed-game` builds
the old way instead: the APK carries your copy of the game and copies it to the app's own files folder on the first
start, so such an APK is for your own devices only: never share it. It is 64-bit only: the game needs the
whole 4 GB Xbox address space, which a 32-bit process cannot hold, so 32-bit devices (older Fire TV Sticks among them)
cannot run it.

You need what the macOS build needs (the patched toolkit and a regenerated `src/recomp/gen`), plus the Android SDK
and NDK (`ANDROID_HOME`, or `~/Library/Android/sdk`), Android Studio's JDK (or `JAVA_HOME`), and the SDL2 2.32 source in `../tools/SDL2`
(or `SDL2_SOURCE_DIR`). Gradle is downloaded if `GRADLE` does not name one.

```sh
scripts/build-android.sh                  # build_android/MvC2Recomp.apk; --debuggable for LLDB
                                          # --embed-game [--game-dir DIR]: put the game in the APK
adb install -r build_android/MvC2Recomp.apk
```

A touchscreen gets on-screen controls (a floating d-pad and the pad's buttons); a TV remote's center, back, play and
menu buttons are A, B, Start and Back. Developer switches go in `env.txt` beside the game folder (in the app's
files folder with `--embed-game`), one `KEY=VALUE` a line, and the log goes to logcat with the
tag `MvC2`. The top-left corner shows rendered FPS and the game's update rate (`MVC2_FPS=0` hides it).

**Launcher menu (macOS and Android).** Hold Start for a second (on any controller, Enter on a keyboard, or the touch
START button) and a menu opens over the paused game: Up/Down choose, Left/Right change, A/Enter confirms, B/Esc/Back
closes. It works the same with a controller, the keyboard, a TV remote or the touch buttons, and lists every
gamepad connected (they are picked up as they are plugged in, up to four; one SDL has no mapping for gets the
common layout). Android motion sensors and the Fire TV remote do not occupy gamepad slots. A quick tap of Start
still reaches the game, when it is let go. Settings, kept in
`data/launcher.ini`:
- *Resolution*: 100, 75, 50 or 25% of the game's 640x480, stretched to the screen. It only saves GPU work and the
  copy of each frame back to the CPU: on a Galaxy A53 most of a frame's cost is on the CPU, so it gains a few fps at
  best; a cool phone already runs at 55-60 at 100%.
- *Frame skip*: Auto (up to 60), or shortcuts for 30, 20 and 15 rendered FPS at normal game speed. Off during netplay.
- *Target FPS*: select any render rate from 1 to 60 FPS with Left/Right, or cycle the frame-skip presets with A.
  The offline game updates against an absolute 60 Hz clock and skips extra draws if it falls behind. This prioritizes
  the original game speed even when the device cannot render every frame. Applies on resume and is disabled during
  netplay. `MVC2_REALTIME=0` restores the original offline vblank wait for comparison.
- *Team 1 / Team 2 fighters*: 3, 2 or 1 a side (3v3, 2v3, 2v2, 1v1...). Everyone still picks three; the picks past
  the team's size start the fight knocked out and sit it out. Applies from the next fight.
- *Controllers*: one per team (as always), or **one per fighter**: each fighter has its own player. By default the
  players go in order over the fighters that play, team 1's first (3v1: players 1-3 against player 4 or the CPU; 2v2:
  1 and 2 against 3 and 4; a fighter left over shares its team's first player); the *Fighter players* page sets any
  fighter (in pick order) to any player. Whoever's fighter is on point plays; when a
  partner is tagged in, its player takes over. A player whose fighter is off screen calls it in as an assist with
  L1 (the assist itself plays on its own), and tags it in with R1; *Partner assist* and *Partner tag* choose other
  buttons (L1 and R1 are the Xbox pad's Black and White: BK and W on the touch overlay). During a hyper combo the
  next fighter's player can enter their own hyper combo command to perform a Delayed Hyper Combo (DHC), using the
  normal timing and meter requirements. The game reads an assist
  together with the point fighter's stick (quarter circle forward + assist is a snapback, toward + assist while
  guarding a Variable Counter, each costing a meter level), so for the moment a partner's assist is sent the point's
  stick is held neutral. On character select, only the player assigned to the current fighter controls the team's
  cursor and chooses its assist type. Control passes to the next fighter's player after both choices. In other
  menus both of a team's controllers work as that team.

- *Player inputs* (a page of its own): what plays each player: Auto (gamepad n plays player n, and the keyboard and touch buttons
  player 1, as before), Keyboard (the keyboard and the touch buttons), Gamepad 1-4 (as the menu lists them) or None.
  Highlight a player, press A or Enter, then press a button on the gamepad you want to bind. Left/Right still selects
  input sources manually. Bindings follow the selected controller through hot-plugging and are saved by device identity.
  Identical controllers without unique serial numbers use their saved slot to distinguish them. The list under it
  shows which players each connected gamepad plays.

- *Debug* (a page of its own): *Unlock all characters*, the same switch as the Windows F1 menu's "Unlock everything"
  (every character, extra colour, stage and gallery artwork, without changing the save). Here it applies at once.
  *Vertex shaders* selects GPU translation or the original CPU interpreter when you resume.
- *Quit game*: saves the launcher settings and closes the game.

`MVC2_TEAM_SIZE=<team 1>,<team 2>` and `MVC2_PAD_PER_FIGHTER=1` set the same two on any platform (the Windows F1 menu
does not have them yet). Neither applies in a netplay session.

`MVC2_RESOLUTION` (percent), `MVC2_FRAMESKIP` (0–3) and `MVC2_TARGET_FPS` (1–60, takes precedence over frame skip) override the file.

The GL renderer translates NV2A vertex programs into GLSL and caches them, so the GPU performs the vertex arithmetic
as well as rasterization. Unsupported programs and interpreter diagnostics automatically use the CPU interpreter.
The GPU path is the default everywhere. MvC2 changes the vertex constants between most of its small draws, so each
draw carries many sets of them, only the registers its program reads, in a uniform buffer used as a ring; batches
merge whatever their constants. In a fight on a Galaxy A53 that holds 60 fps against 54 with the CPU interpreter.
(A first version gave each set of constants its own draw, and phones and the Fire TV ran slower with it, so the
CPU path was the Android default; the Fire TV has not been measured since.) `MVC2_GPU_VSH=1` and
`MVC2_GPU_VSH=0` choose the GPU or the CPU path. `MVC2_GPU_VSH_VERIFY=1` checks sampled GPU outputs against the interpreter.

On macOS and Android the game's threads run on several cores at once, which the console never did. The CRI
middleware that streams the game's files and music counts on that for its locking, so its lock is made real there
(`src/mvc2_cri_lock.c`, applied by `scripts/patch_gen.ps1`); without it the game froze within a minute or so.

### Installer

```powershell
python installer\gen_manifest.py C:\Recomp\MvsC2\extracted
python scripts\build_texture_pack.py --source <folder of .dds files> --revision 1
python scripts\build_installer.py --version 1.0.0
```

This builds the player version in `build_release`, with the C runtime linked in and developer switches ignored. It also keeps that build's `mvc2_recomp.exe` and `.pdb` in `out\symbols\<version>`. They are never shipped, but `python scripts\symbolize_log.py <log>` uses them to turn the code offsets in a player's freeze or crash report into function names. `build_texture_pack.py` packs the hi-res textures into 7z `.bin` parts under 2 GB each and writes their sizes, SHA-256 and download links to `installer\texture_payload.iss`. `build_installer.py` then writes `MvC2-Setup-<version>.exe`, the texture addon `MvC2-HiRes-Textures-<n>-Setup.exe`, the portable ZIP (RecompLauncher and Decomp Buddy) and the `.bin` parts to `installer\Output`. They contain code or art from the game, so they must not be committed: the `.bin` parts go on a `textures-<n>` release, the rest on the game's release.

Keep the ZIP named `MvC2-v<version>-Windows-x64.zip`: RecompLauncher reads its `recomplauncher.json`, and Decomp Buddy picks the download for Windows by the `windows` in its name (it does not run installers, so it must not pick the Setup). `.decompbuddy.json` holds the game's Decomp Buddy page text and art. After publishing a release, tell Decomp Buddy so it checks now instead of within a day (it sends only the project link):

```powershell
curl.exe -fsS -X POST https://tanookistudios.com/api/decomp-ping -d "repo=https://github.com/dalves408/mvsc2-recomp"
```

## How it works

1. The [xboxrecomp](https://github.com/sp00nznet/xboxrecomp) toolkit parses the XBE, finds its functions and translates them to C.
2. The game writes NV2A pushbuffers directly. The toolkit's executor decodes them on its own thread and runs the game's vertex programs, and `src/gpu_backend.c` draws the result with Direct3D 11.
3. The window presents each frame on its own thread, so the display cannot hold up the game.
4. Input is an emulated Xbox USB gamepad, fed from SDL3 controllers and the keyboard.
5. Guest threads share one host core, like the console's one CPU, and code that relied on that is handled explicitly: raised IRQL exclusion, thread priorities, and read-modify-write instructions as one atomic step.

| Path | Contents |
|---|---|
| `src/` | Entry point, renderer, ESC and F1 overlays, hand-written overrides |
| `patches/` | Changes to the xboxrecomp toolkit, applied in order |
| `config/` | Extra function entry points for the recompiler |
| `installer/` | Setup scripts, disc importer, texture downloader, settings program |
| `scripts/` | Code generation and release build |
| `resources/` | Icon and version information |

## Known issues

- **Not fully tested:** a full Arcade run, two-player Versus, saves across sessions, memory units, and AMD or Intel GPUs on the current build.
- **Slow PCs:** an i7-2860QM with a GTX 560M runs fights at about 58 FPS at Original. Higher render scales may drop below 60, and the game then runs slower, because its speed is tied to its frame rate.
- **Renderer gaps:** no register combiners, and texture stages 1-3 are missing.
- **Crashes:** rare crashes and freezes stopped reproducing in repeated scripted runs after the threading fixes, but their exact cause was not proven.
- **Windows N** may need the Media Feature Pack.

## Credits and legal

- [sp00nznet/xboxrecomp](https://github.com/sp00nznet/xboxrecomp) provides the recompilation toolkit, under the MIT license.
- [SDL3](https://libsdl.org/) reads the controllers; `SDL3.dll` ships beside the game, under the zlib license.
- The sprite filters are ports of OmniScale by Lior Halphon, ScaleFX by Sp00kyFox and xBR by Hyllian, from [libretro/slang-shaders](https://github.com/libretro/slang-shaders), each under MIT; their notices are in `src/sprite_filter.c`.
- Custom music reads `.wav` and `.mp3` with [dr_wav and dr_mp3](https://github.com/mackron/dr_libs) by David Reid and `.ogg` with [stb_vorbis](https://github.com/nothings/stb) by Sean Barrett, both public domain (or MIT No Attribution); versions in `third_party/AUDIO_DECODERS.txt`.
- This project's own code is under the [MIT license](LICENSE). That license does not cover the game or anything generated from it.
- Marvel vs. Capcom 2 is the property of Capcom and Marvel. This project is unofficial and is not affiliated with either company.
