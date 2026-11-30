# Motor Raid / Manx TT Superbike for Windows

This builds native Windows versions of two Sega Model 2 arcade racing games:

- **Motor Raid** (1997)
- **Manx TT Superbike** (1995)

It does not emulate the arcade boards. A static recompiler translates each game's own program code into C, and
that C is compiled into a normal Windows `.exe`. The translated code covers:

- the main CPU (i960);
- the geometry processor;
- the sound CPU (68000);
- the Manx TT sound board.

The hardware around that code (video, sound chips, I/O and cabinet) is written in `src/`.

You need your own ROMs. None are included.

## What you can build

Each game builds as either cabinet type. Each one becomes its own exe, so you can have all four side by side:

| Exe | Game | Cabinet |
|---|---|---|
| `motoraid_twin.exe` | Motor Raid | Twin (two-seat cabinet) |
| `motoraid_dx.exe` | Motor Raid | Deluxe |
| `manx_twin.exe` | Manx TT Superbike (Rev D) | Twin |
| `manx_dx.exe` | Manx TT Superbike (Rev D) | Deluxe |

In the Deluxe versions, your steering moves a simulated cabinet bike, and the game's force feedback plays as
controller rumble.

### Extras that need both games' ROMs

If you import the ROMs for both games, these are built in automatically:

- **Motor Raid Twin:** the Manx TT soundtrack, played on a second, Manx TT sound board.
- **Motor Raid DX:** the Deluxe cabinet's extra sound board, which plays the bike engine using Manx TT's sound
  board ROMs. Without them, the engine plays on the normal sound board.
- **Manx TT:** Motor Raid's slide fade and chase camera.

## Installing

1. Install [Python 3.8 or newer](https://www.python.org/downloads/) and tick "Add python.exe to PATH".
2. Run **`install.bat`**. It asks you:
   - which game to build: Motor Raid, Manx TT or both;
   - which cabinet, Twin or DX, for each game;
   - where the ROMs are. You can give zip files or folders, several at once separated by `;`. Files are matched
     by checksum, so their names don't matter. Use the MAME sets:
     - `motoraid.zip` for Motor Raid;
     - `motoraiddx.zip` and `motoraid.zip` for Motor Raid DX;
     - `manxtt.zip` (Revision D) for Manx TT.

     Checked ROMs are copied into `roms\` (Motor Raid) and `roms\manxtt\` (Manx TT).
   - whether you have the other game's ROMs too, for the extras.
3. If there is no compiler or SDL3 in `tools\`, the installer offers to download them into `tools\`. It shows the
   size and asks before each download:
   - [llvm-mingw](https://github.com/mstorsjo/llvm-mingw), a self-contained LLVM/clang that doesn't need Visual
     Studio;
   - [SDL3](https://github.com/libsdl-org/SDL).
4. It builds each choice into the project folder. This takes a few minutes per game.

To build another version later, run `install.bat` again. Existing exes are kept.

### Building by hand

`tools/build.py` does the work behind the installer:

```
python tools/build.py import motoraid|manxtt <zip or folder> ...
python tools/build.py check  <variant>
python tools/build.py build  <variant>
```

`<variant>` is one of `motoraid_twin`, `motoraid_dx`, `manx_twin` or `manx_dx`.

To use a clang you already have, set `CLANG_DIR` to its `bin` folder. Build files go in `work\build\<variant>\`.

## Playing

Run the exe from the project folder. It reads the ROMs from `roms\` and saves settings and the game's EEPROM in
`nvram\`, one set per exe. If the game stops, the reason is written to `work\<name>_log.txt`.

### Controls

| Action | Keyboard | Xbox controller |
|---|---|---|
| Throttle | Up / W | Right trigger |
| Brake | Down / S | Left trigger |
| Lean / steer | Left, Right / A, D | Left stick or d-pad |
| Punch (Motor Raid) | Z / J | X |
| Kick (Motor Raid) | X / K | A |
| Start | Enter / 1 | Start |
| Coin | 5 | Back |
| Settings menu (pauses the game) | F1 | Back + Start |
| Arcade Test / Service buttons | F2 / F3 | |
| Fullscreen | Alt+Enter | |

### Settings menu (F1)

In Motor Raid, the menu has the arcade operator settings, so you don't need the test menu for them:

- language (region)
- difficulty
- race mode / laps
- enemy level
- engine volume
- attract sound
- free play

It also has two port options:

- **SEGAL:** unlocks the bonus course.
- **BIKE COLOR:** your bike in the CPU racers' colours.

There is also **RESTORE DEFAULTS**.

Under **GRAPHICS**:

| Setting | What it does |
|---|---|
| DETAIL | MAXIMUM: every racer at full detail |
| DRAW DISTANCE | INFINITE: the whole course every frame |
| DITHER | Translucent polygons: OFF, ORIGINAL or SCALED |
| TEXTURE FILTER | Bilinear filtering on or off |
| SHALLOW ROAD | FILLED: no gaps where the road is seen nearly edge-on |
| SHADING | FLAT (arcade) or SMOOTH |

In Manx TT, the menu has its own arcade test-menu settings:

- country
- race mode (RACE or T.T.)
- number of laps, difficulty and revise mode, each set separately for the Laxey and TT courses
- attract sound
- bike colour
- start switch
- free play

It also has **GRAPHICS** (the same settings as above) and **RESTORE DEFAULTS**. Cabinet type and link type are left
out, because the build sets the cabinet. The banner shows MANX TT TWIN or MANX TT DX.

### Command-line options

| Option | Effect |
|---|---|
| `--aspect W:H` | Widescreen, e.g. `16:9`. The picture is widened at the sides, and in Motor Raid the race HUD moves out to the screen edges. |
| `--scale N` | Window size: N × 384 lines (default 2) |
| `--res N\|auto` | Internal resolution: N × 384 lines, or `auto` to match the window (default 1) |
| `--max-detail` | Both DETAIL and DRAW DISTANCE at maximum for this run |
| `--no-gamma` | Turns off gamma correction |
| `--m1vol P` | DX builds: volume of the extra sound board, in percent (default 15) |
| `--motor light\|medium\|heavy` | Manx TT DX: strength of the cabinet bike's motor (default medium) |
| a folder name | ROM folder to use instead of the default |

## Known limitations

- The Manx TT course in Motor Raid (stage 7) needs files captured from a Manx TT run, which the installer can't
  make. Builds made by the installer don't have it.
- In Manx TT, the race HUD isn't widened.
- In Motor Raid DX, the "STAGE n" label isn't moved out for widescreen.
- Manx TT Twin is forced to Twin cabinet mode in code, because a fresh Manx TT save defaults to Deluxe.

## Layout

| Folder | Contents |
|---|---|
| `src/` | Hardware and platform code: video, sound, I/O, cabinet, menu |
| `tools/` | Recompilers (`i960recomp.py`, `m68krecomp.py`, `tgprecomp.py`), `build.py`, `install.ps1` |
| `docs/` | Notes on the game's model format |
