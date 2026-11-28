# Motor Raid model data: notes

Status labels: **verified** = checked against ROM bytes and/or a traced race frame (2026-11-28); **port** = how
this port's geometrizer (`src/video/m2geo.c`, a port of MAME's Model 2 geometrizer) reads it, which renders the
game correctly; **open** = not decoded yet.

Addresses: `prog` = i960 program ROM image (epr-20007/20008, 16-bit halves interleaved into 32-bit words,
little-endian, mapped at 0); `data` = data ROMs at 0x2000000; `poly` = polygon ROM; `tex` = texture ROM.
`tools/m2rom.py <rom dir> <out dir>` builds these images exactly as `src/board/model2.c` loads them (keep the
images out of the repository).

## 1. Model table (verified)

- prog `0x4F500` .. `0x6D470`: 7,671 entries of 16 bytes (the first two are empty: `0, 6, 0x800000, 0`).
- Entry: `{u32 texture points address, u32 texture headers address, u32 polygon address, u32 polygon count}`.
  These are the same four words the game sends with the geometrizer's object command (op 0x01).
- Polygon address: bit 23 set = polygon ROM, word index in the low bits (`0x0097870F` = poly word 0x17870F).
  Entries are in ascending polygon ROM order (one step back in the whole table).
- The code loads the table base with `lda 0x4F500` (literal at prog 0x52F4, 0x534C, 0x5390, 0x5408, 0x8050,
  0x8404, 0xA7A4, 0xBE38). How it indexes the table: **open**.
- Directly after the table, prog `0x6D480` .. `0x74C4C`: 7,667 pointers into data ROM (0x2906794 .. 0x293B03C),
  close to one per model. Content: **open**.

## 2. Polygon data (port)

Polygon ROM, 32-bit little-endian words, coordinates as IEEE floats:

- Two starting points `p0`, `p1` (3 floats each).
- Then up to `count` records of 10 words: `attr`, normal (3 floats), point `p2` (3 floats), point `p3` (3 floats).
  - `attr & 3 == 0`: end of object. `attr & 1`: quad (uses `p3`); otherwise triangle (`p3` words skipped).
  - `attr >> 8 & 3`: how the next polygon reuses this one's points (strips): 0 or 2 = `p0,p1 = p2,p3`;
    1 = `p1 = p2`; 3 = `p0 = p3`.
  - `attr >> 12`, 5-bit signed: step of the texture header address after this polygon, in 4-word headers.
  - `attr >> 27`: index of the level-of-detail distance coefficient.
  - Lighting and the remaining attr bits are handled as MAME `geo_parse_nn_*`; not needed for export.
- Track sections are stored in world coordinates (verified: in a race frame the course objects are drawn under
  the camera matrix only).

## 3. Texture points and headers (port)

Both addresses are u16 indexes into the texture ROM (or into the geometrizer's texture RAM when bit 23 is set).

- Texture points: per polygon, 2 u16 per vertex in the order `v`, `u`, in texels x 8; the address advances by
  `vertices * 2` per polygon.
- Texture header: 4 u16 per polygon (`th0..th3`):
  - `th0`: bits 0-2 width (32 << n), 3-5 height (32 << n), 6/7 wrap x/y, 8/9 mirror x/y, 10-11 microtexture
    minimum level, 12 microtexture on, 13-14 renderer (bit 14 textured, bit 13 transparent), 15 checkerboard.
  - `th1`: low byte = luma table row.
  - `th2`: bits 0-5 x * 32, bits 6-10 y * 32 (texels in the 2048 x 1024 sheet), bit 12 which sheet,
    bit 13 microtexture x / 128, bits 14-15 microtexture y / 128.
  - `th3 >> 6`: colour base (polygon palette entry, 0x1000 + base in palette RAM).
- Texture pixels live in texture RAM (two 4-bit sheets), which the game fills at run time. Where each stage's
  texture data comes from: **open**.

## 4. What draws what (verified, race frame, writers by return address)

| Content | Written from | Table rows | Polygon ROM |
|---|---|---|---|
| Track | routine called at 0x9B68C | from prog 0x5AE30 | 0x978000 .. |
| Player bike parts | 0x200CF0 | around prog 0x50F80 | 0x8138C0 .. |
| Rider body parts (~15, own matrix each) | 0x200E18 (one matrix via 0x207950) | around prog 0x4F760 | 0x801646 .. |
| Two further player parts | 0x200F34 | 0x801434 .. | |
| Other bikes (low detail) | 0x201A90, 0x2032C4, 0x203ACC | 0x817E69 .. | |

Code at 0x200000+ is the game's RAM copy of prog 0xB0000 .. 0xD0000.

## 5. Stages (verified)

- Stage number: `0x517AE0`. The course routine (prog 0x9B660) loads `{count, list}` from the data ROM table at
  `0x2990840 + stage * 4` and calls the stage draw routine 0x216A70 with it.
- Each stage's static course is a contiguous run of model numbers (index into the model table):

  | Stage | Models | Count | Polygons |
  |---|---|---|---|
  | 0 | 0x908-0x94C | 69 | 11,994 |
  | 1 | 0xB93-0xBB8 | 38 | 6,677 |
  | 2 | 0xC22-0xC5D | 60 | 11,698 |
  | 3 | 0xDD9-0xE0E | 54 | 13,384 |
  | 4 | 0xFFC-0x104A | 79 | 7,200 |
  | 5 | 0x14CF-0x14E1 | 19 | 1,571 |
  | 6 | 0x1CA4-0x1D0F | 108 | 11,762 |

- Stage 5 is the tutorial (How to Play) course.
- In a frame the game draws only part of the list (stage 1, race frame: 0xB93-0xBA0); how it picks: **open**.
- Models 0xBDF-0xC04 are stage 1's minimap pieces (drawn in the minimap window).

## 6. Texture pixels (verified)

- Texture RAM is filled from 1 MB blocks of the data ROM by prog 0x2F990 (block, slot): slot 0 -> 0x12200000,
  slot 1 -> 0x12600000, through the rectangle copy 0x2F330, followed by the reduced mip levels.
- Boot (0x2FB00): block 0x2000000 into slot 0, 0x2100000 into slot 1.
- Per stage (0x21C9B0): `block = prog[0xCC910 + stage * 4]` into slot 1: stage 0 0x2100000, 1 0x2200000,
  2 0x2400000, 3 0x2500000, 4 0x2600000, 5 0x2700000, 6 0x6700000, 7 0x2300000.
- Luma RAM is loaded once at boot (0x2F1F8, from the data ROM around 0x2985AE1). The polygon palette is in the
  data ROM in several pieces (loader not decoded: **open**); tools/m2export.py takes palette, luma, colour tables
  and texture RAM from a state dump of the running stage for now.

## 7. Shading (verified from the display list and the geometrizer)

- Light: op 0x0A sends `(0, 0, 1)` in camera space every frame (a headlight along the view).
- Texture parameters: op 0x06 sends 32 entries from prog `0x2F010`: `{diffuse | ambient << 8 | specular scale
  << 16 | specular control << 24, LOD coefficient}`; a polygon uses entry `attr >> 18 & 31`. Entry 29 is also
  rewritten every frame by the game (animated).
- The course is drawn in mode 0 (stored normals, no specular).
- Brightness = `ambient + diffuse * (|dotl| if dotl * dotp >= 0 else 0)`, clamped to 255, with `dotl` =
  camera-space normal z and `dotp` = normal . third vertex (camera space). Textured: `luma = min(luma_ram[th1 *
  128 + blended texel value / 2] * brightness / 256, 63)`; untextured: `luma = brightness >> 2`; colour from the
  colour tables at the polygon colour and luma, then MAME's gamma.
- Facing: the geometrizer culls a single-sided polygon (attr bit 17 clear) when `normal . point < 0`, so a
  polygon's visible side is the one its stored normal points away from. Vertex order says nothing about facing.
- Not drawn: polygons with attr bits 8-9 = 0 (geometrizer) and texture renderer type 1 (th0 bits 13-14 = 01).
- Layers: the hardware sorts polygons instead of depth-testing. A polygon with z-sort mode 0 (attr bits 10-11)
  shares the previous polygon's sort depth and is drawn after it; polygons on exactly the same corners as an
  earlier one (same sort key, later in the list) are also drawn over it (e.g. the chevrons over their dark base).

## 8. Sky (verified by measurement, all 7 stages)

- The sky is not geometry: it is tile layers 2 and 3 in split mode, one 1024 x 512 strip (layer 2 then layer 3),
  scrolled by the routine at 0x90C50 from the camera yaw / pitch (0x577E2C / 0x577E38) and focal length.
- Screen pixel (x, y) shows strip column `(x - h) & 1023` and row `(y + v) & 511`, with h = layer 2 horizontal
  scroll & 0x3FF and v = its vertical scroll & 0x1FF (h bit 9 does not change which layer a column comes from).
- Measured against the course camera of the previous frame: h = -341.4 .. -342.6 px per radian of heading
  (2,145.6 px per turn, the strip repeats about 2.1 times) plus a stage offset, exact to 2 px over 700 frames.
  The game scrolls by its own accumulated yaw, so since a turn is not a whole number of strips the sky shifts by
  97.6 px per full turn: no world-fixed sky matches every lap; tools/m2sky.py matches the turn the race starts in.
- v follows the game's own pitch value, not exactly the camera's elevation: the best straight-line fit against
  the elevation is off by up to 11-13 px on every stage.
- tools/m2sky.py renders the strip (tile shader rules: colour table column 0x40, MAME gamma) and fits the mapping
  per stage; tools/m2blend.py --sky makes it the world background.

## 9. Riders and motions (verified, race frame, by ROM-read trace and matrix check)

- Rider draw routine: F_00200B20 (RAM code); parts are drawn through 0x2078D0, each after its own matrix.
- Part model lists: `prog[0x35460 + 4 * n]` -> list of model numbers (index into the model table), 15 parts and
  a 0 per list. n = 0..9 (8 and 9 share 0x33D60); n = 12..15 point 0x40 further on, at models 0x15AD.. (another
  set: **open** which). A second set of lists at `prog[0x354C0 + 4 * n]` differs in 5 of the 15 parts (parts 2, 5,
  6, 11, 12): **open** what selects it.
- Motion table: prog 0x45250, one data-ROM pointer per motion; each points to 16 per-part block pointers
  (0x40 bytes, 0 = no block). A block is a run of 3 x 4 matrices, 48 bytes each, in the geometrizer layout
  (`x' = m0 x + m3 y + m6 z + m9`, ...). The first race motion's blocks are 0x780 bytes (40 frames).
- Check: for a rider part, the matrix the game sends = root matrix (sent through 0x207950) x the block's matrix
  for the current frame, to 0.000000 in two consecutive frames. So the motion data is baked: a matrix per part
  per frame, in the rider's root space.
- **Open:** frame counts per motion, the motion list per situation, bike parts (0x200CF0), the selection screen.

## 10. Open

- Which part of a stage list the game draws per frame.
- Bike and rider part hierarchies (joint order, parent links).
- Motion data format and where it lives; to be checked by rebuilding part matrices from the data and comparing
  them with the matrices the game sends (as Moongate's `motverify.py` did).
- The polygon palette loader, and the per-model data behind the pointer run at prog 0x6D480.
