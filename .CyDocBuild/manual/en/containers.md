---
id: containers
title: Containers and binary format
description: Understand .cytex 1.0, DDS and KTX2 layouts and metadata.
section: Runtime
parent: runtime
order: 6
revision: 2
---

## .cytex layout {#layout}

Integers are little-endian; offsets are absolute file offsets. The 64-byte header
is followed by a 32-byte layout record, 40-byte mip entries and 32-byte SVT entries.
Mip entries use index `layer * mipCount + mip`. Tiles are ordered by layer, mip,
tile Y, tile X.

```text
0            64-byte header
64           32-byte layout record
96           mip directory, then optional tile directory
align 16     contiguous mip tail, 16-byte aligned subresources
align 4096   higher-resolution mips, coarse to fine
align 4096   optional SVT tile payloads
```

The resident tail groups small mips from all layers for one initial range read.
Every higher mip/layer and each SVT tile has an independent 4 KiB aligned range.

## Header fields {#header}

| Offset | Type | Field |
| --- | --- | --- |
| 0 | char[8] | Magic `CYTEXYR\x01` |
| 8 / 10 | u16 / u16 | Major 1 / minor 0 |
| 12 / 16 / 20 / 24 | u32 each | Width, height, depth, total array layers |
| 28 / 30 | u16 / u16 | Mip count, first tail mip |
| 32 | u32 | `PixelFormat` |
| 36 / 37 / 38 / 39 | u8 each | Color space, dimension, usage, payload codec |
| 40 / 42 | u16 / u16 | Tile size, border size |
| 44 | u32 | Tile count |
| 48 | u64 | XXH64 content hash |
| 56 / 60 | u32 / u32 | Directory size, flags (bit 0 = SVT) |

Directory bytes equal `32 + 40 * layers * mips + 32 * tileCount`. The layout
record contains `u64 mipTailOffset, mipTailSize, fileSize` and
`u32 mipEntryCount, svtEntryCount`.

Each mip entry contains `u64 offset, storedSize, rawSize`, `u32 width, height,
depth`, `u16 mip, flags`. Flag bit 0 means tail; bit 1 means tiled (no whole-mip
payload). Each tile entry contains `u64 offset`, `u32 storedSize, rawSize`,
`u16 mip, layer, tileX, tileY`, `u32 flags, reserved`.

## Integrity and compatibility {#integrity}

The content hash is XXH64, seed 0, over `[0,48)` followed by `[56,end)`, excluding
the hash field. Readers check magic, major, extents, mip counts, enums, directory
sizes, payload bounds and the agreement of the dimension with layers, depth and
faces. They reject incompatible majors or inconsistent data
with an error `Status`. Serialized enum values are stable; new values append.

`storedRaw` uses equal stored and raw byte counts. Custom codecs retain an
independent payload per mip/tile. See [payload compression](doc:compression#payloads).

## DDS and KTX2 {#interchange}

DDS output uses the DX10 extension and DXGI format identifiers. Readers also
accept supported legacy FourCC and channel-mask layouts. DDS cannot store ASTC.
Legacy files do not state a color space (`ContainerInfo::colorSpaceStated` is
false): `loadImage` takes them as sRGB for albedo and UI usage and as linear
otherwise. Legacy layouts without an alpha mask load with an opaque alpha.

KTX2 uses the Vulkan format identifier, a data format descriptor and keys
`CyTexyr.colorSpace`, `CyTexyr.usage`, `KTXwriter`. Levels are stored smallest first,
aligned to `lcm(block bytes, 4)`, with layers and faces within each level.
An sRGB format or transfer without stated primaries is read as `srgb`.
Supercompression, including Basis and Zstd, is unsupported. Runtime container
readers provide metadata and exact subresource ranges without decoding images.
