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

In Manx TT DX it also has a **SIMULATION VALUES** submenu with the cabinet bike's settings:

- **MOTOR TORQUE:** the most the motor holds against your lean, 8–25 N·m (default 8).
- **RIDER WEIGHT:** your weight, 90–265 lb in 5 lb steps (default 145 lb).
- **GYRO STABILIZATION:** the wheels' gyroscopic pull at the game's speed, on or off (default off).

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
| `--motor N` | Manx TT DX: the cabinet bike motor's torque setting in N·m, 8–25. It overrides MOTOR TORQUE for this run. |
| a folder name | ROM folder to use instead of the default |

## DX cabinet visualizer

The visualizer (`src/viz/dx_cabinet/`) shows a Deluxe cabinet in 3D: the bike you sit on, the rider, the screen
and the rest of the cabinet. It moves the way the simulated cabinet bike in the DX builds moves. There is one for
each game: `cabviz_mr.exe` (Motor Raid DX) and `cabviz_manx.exe` (Manx TT DX).

### How it works

- **The cabinet and rider** are the game's own. Each DX game draws its cabinet and rider in its "ACTIVE MOTION
  SLIDER" start sequence. Those frames were captured from the DX builds, and the visualizer draws them with the
  port's own renderer, so they look exactly as the game drew them.
- **The lean** comes from the same physics as the DX builds:
  - Manx TT DX: the motorised bike in `src/board/cabinet.c`;
  - Motor Raid DX: the centring-force model in `src/platform/input_win.c`.

  The visualizer runs the physics every drawn frame. It then blends between the two recorded frames whose cabinet
  tilt is either side of the current lean. Full lean is 22.9° each way.
- **The rest of the cabinet** (monitor, billboard, front cabinet, coin tower and rear base) is built from the
  drawings in the owner's manuals. It is scaled so that the drawing's handlebar grips land on the game model's
  grips. The colours, logos and sponsor decals are taken from the game's own palette, 2D-layer pictures and
  textures. Where each stripe and logo sits was read off cabinet photos, so those positions are approximate.
- **The cabinet's screen** shows the game itself, live:
  - Each frame, `motoraid_dx.exe` or `manx_dx.exe` hands its picture to the visualizer through shared memory. The
    screen shows the middle 4:3 part of a widescreen picture.
  - If the game isn't running when the visualizer starts, the visualizer starts it with its window hidden
    (`--hidden`), and closes it when the visualizer closes.

### The cabinet physics

The DX builds and the visualizer use the same simulation. It moves only the lean, the one way the real cabinet bike
moves.

**Dimensions.** These are measured from the games' own cabinet models. Real sizes come from the Manx TT DX manual's
cabinet height of 82".

- **Lean.** The bike leans up to 22.9° each way, then stops hard. Lean is counted from −1 to +1, where ±1 is the end
  stop.
- **Pivot.** The bike doesn't turn about one fixed point, because the games' models also shift the bike as it
  leans.
  - Motor Raid: the body turns about an axis through the base and slides sideways. The slide was measured at every
    recorded tilt.
  - Manx TT: the bike turns about its measured axis and shifts by an amount measured at every recorded tilt.
- **The rest of the cabinet** gets its sizes from the manual drawings, scaled to the game model's handlebars.

**Manx TT DX forces.** These use the real cabinet's parts and the rider's body as the game moves it.

- **The mechanism**, from the Manx TT DX manual's parts lists:
  - a 500 W servo motor drives a 20-tooth pinion on a rack;
  - a ROSTA DR 27×60 rubber spring sits between the drive and the bike frame;
  - safety rubbers on the rear guide stop the bike at full lean.
- **Spring and motor.** The bike twists the spring. ROSTA's table gives 7.0 N·m at 5° of twist, rising to 85.5 N·m
  at 30°. The motor holds its side of the spring only up to its torque setting (8–25 N·m); past that, the push turns
  the drive itself.
- **Motor level.** The game's level (0–14) sets the share of the torque setting the motor has: (level + 1) ÷ 15.
  The drive board's own program has never been dumped, so this rule is a choice, not a measurement. In the air the
  game sends "no force", and the motor lets go.
- **Rider's weight.** The weight comes from the game's 32 recorded tilt frames: its 15 rider parts, weighted with
  standard body-segment masses (Winter).
  - The bike's back end pivots about a 45° axis, and the bars slide the other way. The rider's centre of mass
    drops only about 1.5 cm over the full lean.
  - So the weight tips the bike outward gently: for 65 kg, about 24 N·m at 10° and 46 N·m at full lean.
  - The rider weight setting scales it.
- **Rider's hang-off.** The simulated rider shifts their body sideways on the seat, up to 20 cm.
  - Small balancing shifts happen at 2 m/s.
  - The part that pushes against the motor and spring grows at 0.2 m/s, the full 20 cm in 1 s. So a long push
    beats any motor setting.
  - The rider aims for the stick's lean and settles in about 0.2 s.
- **Gyro (optional).** The wheels spin at the game's own speed. The speed is in metres a second; the game multiplies
  it by 3.6 for km/h.
  - The radii come from the game: the rear is 0.3109 m (from its drive-force code), and the front 0.288 m (the
    widest diameter of its wheel model, measured against the rear's).
  - The inertias are front 0.5 and rear 0.7 kg·m², from a published motorcycle dynamics paper.
  - Two effects are added: the righting moment of a steady turn, and damping that grows with speed. Both are at half their calculated strength, and the damping is halved again while the bike stands back up, so it slows corner changes less.
- **The bike frame** is treated as balanced on its pivot, because its own weight isn't in the manuals.
- **Kicks:** force-feedback kicks (walls, gravel, jumps, slides and hard braking) play as pad rumble. They are
  scaled by the priority the game gives each one, and don't move the lean.

**Motor Raid DX forces.** The bike is a rigid body on a pivot with an inertia of 1. Every force is given as a share
of the rider's full strength.

- The rider pulls the bike towards the stick's lean like a spring, up to their full strength, and the bike is
  critically damped, so it settles in about 0.2 s.
- The rider's weight tips the bike outward, up to 25% of the rider's strength at full lean.
- Motor Raid sends no motor level, so there's a constant centring force at half the rider's stiffness. Full stick
  settles at 80% lean.
- In attract mode and at the end of a race, full-strength centring holds the bike upright.

Both simulations step in 1 ms sub-steps.

### What you can do with it

- **Watch how the cabinet bike moves** as you lean. You can lean with the keyboard or a pad.
- **Play the game from it.** While the game shows on the cabinet screen, the game takes the visualizer window's
  keyboard and pad as its own. Leaning steers the game and moves the cabinet bike together. The game's settings
  menu (F1) shows on the cabinet screen too.
- **Ride on the bike:** the on-bike camera looks from the rider's head and rolls with the lean.
- **Look round** the cabinet from any side, and zoom.
- **Try the Manx TT cabinet physics:** set the motor torque (8–25 N·m), the rider's weight, the gyro, and the
  motor level the game sends in a race (0–14). The gyro uses the game's speed, so it needs the game on the screen. You can also lock the bike centred, as the game does in attract mode and at the end of a race.
- **Play back the recorded start sequence** as the game showed it.
- **Record it:** pick a plain background colour (black, grey, magenta, green or blue) to key it out of a video.

### Running it

Run `motoraid_dx_cabinet.bat` or `manxtt_dx_cabinet.bat` in `work\export\dx_cabinet\visualizer\`. They use the
ROMs in `roms\` and the DX exes in the project folder.

The visualizer needs its captured files next to it: `<game>.cab`, `.cab.video`, `_tilt.txt`, `_xform.txt`,
`_anchor.txt`, `_cabinet.txt` and `_art.raw`. These aren't in the repository, and the installer can't make them.

To build the two exes, run `sh src/viz/dx_cabinet/build.sh [output folder]`. It finds clang the same way as
`tools/build.py`. The default output folder is `work/export/dx_cabinet/visualizer`.

| Key | Effect |
|---|---|
| Left / Right, A / D, pad left stick | Lean |
| Mouse drag, pad right stick | Turn the view round the cabinet |
| Mouse wheel, + / −, pad LB / RB | Zoom. On the bike, this changes the field of view. |
| C | Camera: look round, or on the bike |
| V | Cabinet screen: the game's picture on or off |
| T | The game's 2D text layer on or off |
| B | Background: the game's own, black, grey, magenta, green or blue |
| L | Bike lock: the motor holds the bike centred |
| P | Play the recorded start sequence |
| Page Up / Page Down | Manx TT: motor level |
| 7 / 8 | Manx TT: motor torque down / up by 1 N·m |
| F6 | Options menu with all of the above. Use the arrows and Enter; F6 or Esc closes it. |
| Esc | Quit. While the game is on the cabinet screen, Esc belongs to the game, so use the window's close button. |

The visualizer's own keys stay off the game's keys, so you can play the game while it runs. The title bar shows the
stick, lean, tilt, motor torque, motor level, rider weight and the recorded frame being shown.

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
