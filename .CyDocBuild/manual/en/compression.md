---
id: compression
title: Block compression
description: Select GPU formats and balance encoding time, quality and platform support.
section: Texture tools
parent: cooking
order: 4
revision: 1
---

## Choose a format {#formats}

| Format | Block | Use and automatic PC policy |
| --- | --- | --- |
| BC1 | 4×4, 8 bytes | Compact color; explicit selection |
| BC3 | 4×4, 16 bytes | Color with alpha; explicit selection |
| BC4 UNORM | 4×4, 8 bytes | Mask or roughness |
| BC5 UNORM | 4×4, 16 bytes | Normal X/Y |
| BC6H UF16 / SF16 | 4×4, 16 bytes | HDR; automatic selection uses unsigned |
| BC7 | 4×4, 16 bytes | Albedo/UI sRGB; ORM/generic UNORM |
| ASTC | 4×4, 5×5, 6×6 or 8×8, 16 bytes | Optional LDR/sRGB/HDR mobile formats |

GPU support belongs to the consuming platform. `selectTextureFormat` chooses a
policy, not a graphics-driver capability query. Android/Apple use ASTC 4×4 when
the backend is built; otherwise the policy falls back to uncompressed RGBA8 or
RGBA16F. A 3D LUT uses RGBA16F on PC.

## Quality and determinism {#quality}

`EncodeQuality::fast`, `normal` and `high` adjust effort. Increase effort when
artifacts matter, then decode the result and compare it with the original.
`encodeSurface` splits independent block rows across an `IJobSystem`; identical
inputs and settings produce identical output for serial or parallel execution.

BC1/3/4/5 use rgbcx; BC7 uses bc7enc. The original BC6H encoder supports signed
and unsigned HDR. Decoding uses bcdec, with astc-encoder for ASTC when enabled.
BC2 and signed BC4/BC5 cannot be encoded; supported signed data can still be read.

## Enable ASTC {#astc}

```sh
cmake --preset windows-x64-astc
cmake --build --preset windows-x64-astc
ctest --preset windows-x64-astc
```

Or set `CYTEXYR_ENABLE_ASTC=ON` in your own build. Check
`isAstcEncoderAvailable()` or the exported `CyTexyr_ASTC_ENABLED` CMake variable.
An explicit ASTC request without its backend returns an error. Use KTX2 or
`.cytex` for ASTC output; DDS does not represent it. Redistribute the Apache-2.0
notice when shipping binaries containing the optional backend.

## Additional payload compression {#payloads}

GPU block encoding and container payload compression are different stages.
The shipped `.cytex` codec is `storedRaw`: payloads are GPU blocks, ready for upload.
`ITileCompressor` and `ITileDecompressor` allow custom independent mip/tile codecs.
The CyFold identifier is reserved; a CyFold implementation is not bundled.
