# Clickteam Fusion / MMF2 iOS (`.cci` / `.ccn`) Binary Format Reference

## 1. Root Container (`PAME` / `PAMU`)
- Bytes `0..3`: Magic `"PAME"` (CP1252 strings) or `"PAMU"` (UTF-16LE strings).
- Bytes `4..5`: `uint16 runtime_version`
- Bytes `12..15`: `uint32 product_build`
- Bytes `16..EOF`: Sequence of tagged chunks until `0x7F7F` (`CH_LAST`):
  - `uint16 chunk_id`
  - `uint16 flags` (`bit 0 = zlib compressed`, `bit 1 = encrypted`)
  - `uint32 size`
  - If `flags & 1`: first `uint32` = uncompressed size, second `uint32` = compressed size, followed by zlib deflate payload.

### Major Chunk IDs
| Chunk ID | Constant | Contents |
|---|---|---|
| `0x2223` | `CH_APPHEADER` | Logical resolution, FPS, initial lives & score (bitwise-inverted `~v`), frame count |
| `0x222B` | `CH_FRAMEHANDLES` | Runtime frame handle mapping table |
| `0x2229` | `CH_FRAMEITEMS` | Object bank (`CH_OBJHEADER=0x4444`, `CH_OBJNAME=0x4445`, `CH_OBJPROPS=0x4446`) |
| `0x2231` | `CH_OTHEREXT` | Movement extensions (`clickteam-vector`, `clickteam-simple_ellipse`, etc.) |
| `0x2232` | `CH_GLOBALVALUES` | Initial `int32` array of Global Values (`GV0..GVn`) |
| `0x2233` | `CH_GLOBALSTRINGS` | Initial Global Strings (`GS0..GSn`) |
| `0x2234` | `CH_EXTLIST` | Object extensions (`.mfx`) |
| `0x3333` | `CH_FRAME` | Frame sub-container (`0x3334` header, `0x3335` name, `0x3338` instances, `0x333D` events, `0x3341` layers, `0x3342` virtual rect, `0x3347` movement timer base) |
| `0x6666` | `CH_IMAGES` | iOS image bank |
| `0x6667` | `CH_FONTS` | Font definitions |
| `0x6668` | `CH_SOUNDS` | Embedded audio bank |
| `0x7F7F` | `CH_LAST` | End-of-chunk-list sentinel |

## 2. iOS Image Bank (`CH_IMAGES`)
Header: `uint16 reserved`, `uint16 count`. Each image record contains:
- `uint16 handle`, `uint16 format`, `uint16 flags`
- `uint16 width`, `uint16 height`
- `int16 hot_x`, `int16 hot_y`, `int16 act_x`, `int16 act_y`
- `uint32 compressed_size`, followed by zlib stream inflating to `stride * height` bytes (`stride = (width * bpp + 3) & ~3`):
  - `format 0`: 4 bpp RGBA8888
  - `format 1`: 2 bpp RGBA4444 (`(v>>12)&15`, `(v>>8)&15`, `(v>>4)&15`, `v&15` scaled `* 17`)
  - `format 2`: 2 bpp RGBA5551 (`R:5, G:5, B:5, A:1`)
  - `format 3`: 3 bpp RGB888 (opaque `A=255`)
  - `format 4`: 2 bpp RGB565 (`R:5, G:6, B:5`, opaque `A=255`)

## 3. Colors, Layers, and Ink Effects
- **COLORREF**: Windows chunks (`FrameDef.background`, counter colors, text colors) store `0x00BBGGRR`. Convert to `#RRGGBB` by swapping low/high bytes.
- **Layer Parallax (`CH_LAYERS`)**: iOS exports encode `x_coef` / `y_coef` as `16.16` fixed-point values when exponent bits `(raw & 0x7F800000) == 0` (`raw / 65536.0`); Windows exports use IEEE-754 `float`.
- **Ink Effects (`CH_OBJHEADER`)**:
  - `ink_effect & 0x1000`: RGBA coefficient tint (`ink_param = 0xAARRGGBB`, transparency `255 - A`, RGB tint `ink_param & 0xFFFFFF`).
  - `mode = ink_effect & 0xFFF`: `1` = Semi-Transparent (`alpha = param * 2`), `2` = Invert, `9` = Additive Blend, `10` = Monochrome (`0.3125*R + 0.5625*G + 0.125*B`), `13` = Alpha Coefficient.

## 4. Apple `CgBI` PNG Format
Xcode iOS asset compilation prepends a proprietary `CgBI` chunk, strips the 2-byte zlib header & 4-byte Adler32 checksum from `IDAT` payloads, swaps `R <-> B`, and premultiplies RGB by alpha. `pb::uncrush_apple_png` concatenates `IDAT`s, inflates with raw deflate (`flags=0`), applies PNG scanline unfiltering (`None`/`Sub`/`Up`/`Average`/`Paeth`), un-premultiplies `BGRA -> RGBA`, and writes a standard `IHDR` PNG.
