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

## 5. Open

- Stage tables: which model entries make each course (walk the 0x9B68C routine).
- Bike and rider part hierarchies (joint order, parent links).
- Motion data format and where it lives; to be checked by rebuilding part matrices from the data and comparing
  them with the matrices the game sends (as Moongate's `motverify.py` did).
- Texture sources per stage, and the per-model data behind the pointer run at prog 0x6D480.
