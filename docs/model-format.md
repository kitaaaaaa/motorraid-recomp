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
- 199 motions (table 0x45250..0x4556C), 15 parts each, block sizes consistent per motion: 20 to 160 frames.
  All 201,345 matrices are rotation + translation (column lengths 1 +- 0.00008, dot products < 0.00015).
- Playback (measured, punch = motion 86): 1.2 motion frames per 57.52 Hz game frame (6 per 5) = 69.0 per second.
- Race motions are shared: GUNZ and I-O both used motion 1, ROBIN motion 2 (40 frames, shown at frame 39).
  Selection-screen pose: motion `prog[0x8CB10 + 4n]` (ROBIN n=0 189, GUNZ n=1 190, GEILA n=2 191, I-O n=3 192),
  frame 0 (the platform turns, the pose does not).
- Rider root = bike body x scale 0.1 (riders are modelled at 10x), plus a small speed-driven lift (0.3 x a speed
  value, 0.0029 in the traced frame).
- Joints (measured over all 199 motions, 4,552 frames): for each pair of parts, the point fixed in both parts'
  frames solved by least squares stays fixed to 0.001 or better for 11 pairs (others: 3 to 17 units off):
  parts 8-3-0 and 9-4-1 (legs), 2 (head) and 5-13-11 / 6-14-12 (arms) on 10; part 7 meets 8, 9 and 10 with
  0.9 to 1.2 of play, so it is the free root. tools/m2chars.py `--racers` exports each racer rigged: one
  skinned mesh on an armature (bike, front wheel, swing arm, rear wheel, rider root, 15 rider bones at those
  pivots), all motions as bone animations; re-posed from the file it matches the game's part matrices to 9e-5.

## 10. Bikes (verified on racers 0, 1, 3)

- Bike row: `prog[0xCF050 + 4n]` -> 12 model numbers (23 rows exist; `0xCF090` holds a second set, which the
  game uses when: **open**). Slots 0-4 are the body at decreasing detail (e.g. 192, 110, 98, 64, 10 polygons).
- Drawn in a race (verified, attract race frame 1360, racer 0: matrices relative to the body): slot 0 at the
  body origin; slot 5, the front wheel, at the floats `prog[0xE650 + 12n]`, turned about x (spin); slot 11,
  the swing arm, at `prog[0xE6D0 + 12n]`, not turned; slot 7, the rear wheel (53 polygons, geometrizer mode 2,
  no stored normals used), at the swing arm plus `prog[0xE750 + 12n]` (racer 0: (0, 0.1246, -1.0235) +
  (0, -0.0633, -0.7514) = the sent (0, 0.0613, -1.7749)), turned about x (spin). Slots 8 and 9 are probably
  lower-detail rear wheels (same polygon counts as 7; **open**). Rider root offset table `prog[0xE850 + 12n]`.
- Selection screen (routine 0x8DEB0 / 0x8DA44): the bike is whole high-detail models drawn with one matrix,
  e.g. ROBIN 0x119E + 0x119F (+ floor 0x11C6); GUNZ 0x11A0/0x11A1, GEILA 0x11A2/0x11A3, I-O 0x11AB/0x11AC.
  Only these four characters can be selected; the other part lists are computer racers.
- Selection screen windows: bike/rider (focal 500, centre 256, 282), stat icons (model 0x12B6), helmet portrait
  (models 0x120E/0x120F, light (0.1, 0.1, 0.99)). All drawn in geometrizer mode 0 (no specular); the selection
  frame also rewrites texture-parameter entry 28 (diffuse 255, ambient 0x40).
- Layering: model 0x119F is drawn over 0x119E with the same matrix; its lettering sits up to 0.006 off the body
  surface. Which of two overlapping polygons the hardware shows follows their sort keys (mode 1 nearest point is
  drawn after mode 2 farthest point), not the list order. Checked by ray casts from the game's camera: the
  lettering is in front of its base polygon and nothing else covers it. The body quads are not flat (corners off
  their plane by ~0.002), so the exporter measures a base polygon from its frontmost corner before placing a
  layer in front of it (tools/m2export.py parse_model); with that, ROBIN's "Jacinth" and I-O's "JUPITER" export
  whole, as in the game.

- Chrome (verified): the selection bikes are drawn with texture point / header addresses in the geometrizer's
  texture RAM (bit 23 set, e.g. ROBIN 0x808040 / 0x808E8A), not the model table's ROM ones. The game rewrites
  that RAM every frame with one op 0x04 (3,706 words for ROBIN; written by 0x240D0..0x24450 from a list at data
  0x28B4890): between consecutive frames about 1,600 bytes change, and the headers there select a reflection
  texture (e.g. 40D2/0085/1C08/0340 instead of the ROM's 40D3/0085/08B0/0340). So the chrome is a reflection
  mapping recomputed per frame. Race bikes use ROM addresses (no chrome).
- Chrome coordinates (verified word for word, all 4 selection bikes; ROBIN at frames 785/800/830/870):
  - Env records: `data[0x28B4890 + 4i]` (zero-terminated) -> `{model, vertices, corners, headers, corner->vertex
    (u32 each), positions (3 floats), normals x 16384 (3 floats), headers (2 words each)}`; e.g. ROBIN 0x119E:
    544 vertices, 1,829 corners, 12 headers. Requests (0x245C0 / 0x24770) keep an object slot (64 bytes at
    0x517AC0) with pointers to its three angles (selection: object +0x44, +0x40, +0x4C).
  - Each frame (task 0x24380 -> 0x23D00) the i960 calls TGP function 0x21 (write 0x2121 to 0x880210), sends
    `0x0A801515, angle(+0x44), 0x0A001414, angle(+0x40), 0x0B001616, angle(+0x4C)` (16-bit angles; on the
    selection screen only the first is non-zero) and then `0x0D001A1A, x, y, z` per env normal, reading back
    x', y', z'. With the other two angles 0: x' = cos a * x - sin a * z (float32 products and difference, with
    the TGP's own cos/sin, which differ from correctly rounded values by 1 ulp at ~466 of the 65,536 angles),
    y' = y exactly (checked for all 65,536 angles by running the TGP; capture build `M2_TGPCOS=<frame>`
    writes the table, tgpcos.bin).
  - The i960 stores `int(y' + 16384.0)` and `int(x' + 16384.0)`, then per corner (corner->vertex table) scales
    them by the env texture's size (table 0x28B4960: 128 -> >> 5, 256 -> >> 4, 32 -> >> 7, else * size >> 12,
    i.e. 0..8 * size) and sends corner k as the texture point (v from y', u from x') at texture RAM word
    0x8040 + 2k, followed by the headers. The geometrizer interpolates these per-corner points.
  - Selection screen: angle(+0x44) advances 64 per frame and equals 0x7C30 (174.6387 deg) minus the bike's yaw
    about its model y axis in the camera's frame. The camera does not enter the coordinates.
  - Exports: tools/m2chars.py (`--tgpcos`) finds each corner's env normal (env record vertex at the corner's
    position), recovers the draw's angle from the dumped texture points (checked on every corner) and writes the
    normals / 16384 as TEXCOORD_1/2/3 (u) plus node extras `env_angle`; tools/m2selblend.py builds a Blender scene
    whose Geometry Nodes repeat the game's steps per corner from the object's current yaw (verified: exported
    pose and 9 turned angles per bike, 0 corners differ; render identical to the dumped coordinates).
- Selection turntable (verified, ROBIN frames 785/800/830/870): the bike window (window 1: viewport x 8..506,
  y 154..474, centre 256, 282, focal 500; with the CRTC offset -8, 90 the centre is the screen centre and 3D ends
  at screen row 320) holds the bike, its lettering, the floor disc and the rider, all turning rigidly about the
  bike's y axis (each part's matrix relative to the bike is unchanged; the rider does not animate). One turn is
  65,536 / 64 = 1,024 frames (17.8 s at 57.52 Hz). tools/m2chars.py `--exact <state>:<trace>:<window>` writes the
  window in camera space with its shading data and env normals; tools/m2selspin.py animates it with the game's
  shading (tools/m2blend.py materials, normal and point in object space) and chrome.

## 12. Draw distance and levels of detail (verified, race frames on all 7 stages; `--max-detail`)

The game decides per frame what to draw; the port's `--max-detail` option overrides these decisions with patches
in the recompiled code (tools/i960recomp.py `_MAX_DETAIL`, flag `m2_max_detail`); without it the game is unchanged
(frames byte-identical).
- Course (0x216A70, from task 0x9B660 with the stage list 0x2990840[stage]): the course is a ring of sections
  (stage 1: 38, stage 0: 69, stage 6: 108). Starting at the player's section it draws forward and back in turn,
  adding each section's polygons and a per-section value, until the total reaches the task's limit (2000, 3000,
  1500 or 250, set by the task's setup) or a step limit (200, or 2 in some modes). It marks each drawn section in
  the table at 0x517A10; racers (0x203168) are only drawn on marked sections.
- Stage object ring (task 0x22110): objects (player's section + k) mod n for k = 0..F and -1..-B, n at
  0x21F5C + stage * 16 (= the section count), F and B at 0x21FC0[stage * 3 + mode] (stage 1: 3, 9 or 19).
- Racers (loop 0x20182C): only the player's racer takes the full path: body slot 0, front wheel 5, swing arm 11,
  rear wheel 7 (section 10), the 15-part rider with its motion. Every other racer goes to 0x202F60, which stores a level at racer
  +0x350: 1 within 20 units (40 on stage 12) while the frame is under 3,199 polygons (4,265) and few racers are
  near (body slot 1, slots 6 and 10, a 10-part rider of models 0x72/0x80-0x88), 2 within 40, 3 within 65,
  4 further (the 10-polygon slot 4, no rider). Off-screen racers are not drawn.
- Polygon budgets: the frame's polygon count (0x518F90) also stops the trackside rows at 0x216CD0 (5,000).
- `--max-detail`: every course section once (no limit; n / 2 steps forward, the rest back), the whole object
  ring once, every racer on the player's path, 0x202F60 at level 1 where it is still called, no polygon budget.
  Measured: stage 1 draws 38 of 38 sections and ring objects (normally 10-14 and 19), 10 full racers with riders;
  gameplay unchanged (same timer, positions and speed at frames 3000 and 5000). Off-screen culling stays.
- Not patched: two budget checks the game never reaches (0x2169E8, 0x4EC30); small per-racer markers (model 0x0C)
  drawn by task 0x22110 within a distance.

## 11. Open

- Which part of a stage list the game draws per frame.
- The polygon palette loader (the exports take palettes from state dumps), and the per-model data behind the
  pointer run at prog 0x6D480.
- What selects the second part lists (0x354C0), the second bike rows (0xCF090), part lists 12-15.
- Which motion is used in which situation (the motion table is shared by all racers).
