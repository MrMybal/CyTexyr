# `.cytex` binary format (v1.0) and KTX2 / DDS mapping

All integers are little-endian. Offsets are absolute file offsets. The writer is deterministic:
the same `Image` + options always produce the same bytes (independent of the job system).

## File layout

```text
offset 0     CytexHeader                64 B
offset 64    CytexLayout                32 B
offset 96    CytexMipEntry[layers*mips] 40 B each   (index = layer * mipCount + mip)
             CytexSvtTileEntry[N]       32 B each   (sorted by layer, mip, tileY, tileX)
align 16     MIP TAIL: every mip >= mipTailFirstLevel of every layer, contiguous,
             each subresource 16 B aligned                         -> ONE read at load time
align 4096   HIGH MIPS: one 4 KiB aligned range per (mip < mipTailFirstLevel, layer),
             written coarse to fine                                  -> ONE read per mip
align 4096   SVT TILES: one 4 KiB aligned range per tile             -> ONE read per tile
```

A runtime opens a texture with **two** reads (64 B header, then `directoryBytes`), makes it drawable
with **one** more read (the mip tail), then streams any mip or tile with exactly one range read
(`CyPakyr::ReadRange` compatible). `CountingReadSource` lets tests prove it.

## CytexHeader (64 bytes)

| Offset | Type | Field | Notes |
| --- | --- | --- | --- |
| 0 | char[8] | magic | `C Y T E X Y R \x01` |
| 8 | u16 | versionMajor | 1 (readers reject other majors) |
| 10 | u16 | versionMinor | 0 |
| 12 | u32 | width | texels, >= 1 |
| 16 | u32 | height | |
| 20 | u32 | depth | > 1 only for 3D |
| 24 | u32 | arrayLayers | total 2D layers (6 per cube, face order +X -X +Y -Y +Z -Z) |
| 28 | u16 | mipCount | |
| 30 | u16 | mipTailFirstLevel | first mip stored in the tail (`== mipCount` -> empty tail) |
| 32 | u32 | pixelFormat | `cytexyr::PixelFormat` value |
| 36 | u8 | colorSpace | `cytexyr::ColorSpace` (linear, srgb, acescg, rec2020, display_p3, display_p3_linear, data) |
| 37 | u8 | dimension | 2d, cube, 2d_array, cube_array, 3d |
| 38 | u8 | usage | albedo, normal, orm, hdr_environment, mask, ui, lut3d, roughness, generic |
| 39 | u8 | payloadCodec | 0 storedRaw, 1 cyFold (reserved), 255 custom |
| 40 | u16 | svtTileSize | 0 = classic texture, 128 / 256 = SVT |
| 42 | u16 | svtBorder | 4 / 8 texels per side |
| 44 | u32 | svtTileCount | |
| 48 | u64 | contentHashXxh64 | XXH64 (seed 0) of bytes [0, 48) followed by [56, end) |
| 56 | u32 | directoryBytes | `32 + 40 * layers * mips + 32 * svtTileCount` |
| 60 | u32 | flags | bit 0: SVT |

## CytexLayout (32 bytes)

`u64 mipTailOffset, u64 mipTailSize, u64 fileSize, u32 mipEntryCount, u32 svtEntryCount`.

## CytexMipEntry (40 bytes)

`u64 offset, u64 storedSize, u64 rawSize, u32 width, u32 height, u32 depth, u16 mip, u16 flags`

* flags bit 0 `inTail`: the payload lies inside the mip tail range.
* flags bit 1 `tiled`: SVT level, no payload (offset = sizes = 0); data lives in tiles.
* `rawSize` is the exact GPU upload size (`surfaceByteSize(format, w, h, d)`); with `storedRaw`,
  `storedSize == rawSize` and bytes are directly uploadable (BCn / ASTC blocks, row-major).

## CytexSvtTileEntry (32 bytes)

`u64 offset, u32 storedSize, u32 rawSize, u16 mip, u16 layer, u16 tileX, u16 tileY, u32 flags, u32 reserved`

Each tile payload is `(svtTileSize + 2 * svtBorder)^2` texels of `pixelFormat`. Border texels are
copied from the neighbouring texels of the same mip (clamped, or wrapped for tiling textures), so
the interior of tile `(x, y)` covers virtual texels `[x*T, x*T+T) x [y*T, y*T+T)`. Tile and border
sizes are multiples of the block size: re-assembling tile interiors reproduces the classic block
encoding bit for bit. Mips `[0, mipTailFirstLevel)` are tiled (`max(w, h) > svtTileSize`); the rest
is the always-resident tail.

## Payload codecs (`ITileCompressor` / `ITileDecompressor`)

Every mip and tile is compressed independently so single-range reads remain possible.
`storedRaw` is the only codec shipped today. A future `CyFold::Texture` backend implements
`ITileCompressor` (cook side) and `ITileDecompressor` (runtime side) with `PayloadCodec::cyFold`,
without any format change.

## Validation performed by readers

Magic, major version, extents (<= 65536), mip count (<= 17 and <= full chain), enum ranges,
dimension consistent with layers, depth and faces (a cube has six square ones), tiled mips only with
a tile size,
directory size, every entry range inside the file, entry extents / raw sizes consistent with the
format, tail entries inside the tail range, SVT tiles inside the tiled mips. Hostile files fail with
`StatusCode::corruptData` instead of reading out of bounds (fuzzed in the regression tests).
`loadImage` also checks that the file is large enough for the image it announces before allocating it.

## KTX2 mapping (`saveImage(..., ktx2)` / `readKtx2Info`)

* vkFormat from `PixelFormatInfo::vkFormat`; no supercompression.
* Basic DFD with the exact sample layout; transfer = sRGB for sRGB formats or sRGB color spaces;
  primaries BT.709 / BT.2020 / Display P3 / ACEScc-AP1 (ACEScg) / unspecified (data).
  On reading, an `_SRGB` format counts as an sRGB transfer, and unspecified primaries with an sRGB
  transfer mean `srgb` (`data` only without the curve).
* Key/values: `CyTexyr.colorSpace`, `CyTexyr.usage`, `KTXwriter`.
* Levels stored smallest first, aligned to `lcm(texel block size, 4)`; layers then faces per level.

## DDS mapping

Always written with the DX10 extension header (DXGI format, cube flag, array size, volume
dimension). Readers also accept legacy FourCC `DXT1`, `DXT5`, `ATI1`/`BC4U`/`BC4S`,
`ATI2`/`BC5U`/`BC5S`, D3DFMT float codes and RGBA8 / BGRA8 / L8 / L16 / A8 masks. DDS cannot hold
ASTC.

* 32-bit masks without alpha (`X8R8G8B8`, `X8B8G8R8`): the fourth byte is unused and often 0. It reads
  as 255 (`ContainerInfo::opaqueAlpha`).
* A file without DX10 header does not state its color space (`ContainerInfo::colorSpaceStated` is
  false, `colorSpace` is `linear`). `loadImage` assumes sRGB for the usages `albedo` and `ui` only,
  except in float, BC4 and BC5 formats; `ImageLoadOptions::overrideColorSpace` decides otherwise.
* The DXGI format is written as is and is the only trace of the color space: an sRGB image stored as
  `rgba8Unorm` reads back as linear. Give it an sRGB format (the cooker does) or use KTX2.
