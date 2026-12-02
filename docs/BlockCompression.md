# Block compression (BC1 / BC3 / BC4 / BC5 / BC6H / BC7 / ASTC)

## Encoders

| Format | Encoder | Typical use (auto selection) |
| --- | --- | --- |
| BC1 (`bc1_rgba_unorm/srgb`) | rgbcx (bc7enc_rdo), level 4 / 10 / 18 | cheap opaque color (explicit) |
| BC3 (`bc3_unorm/srgb`) | rgbcx BC1 + BC4 alpha (hq) | legacy alpha (explicit) |
| BC4 (`bc4_unorm`) | rgbcx (hq) | masks, roughness, height |
| BC5 (`bc5_unorm`) | rgbcx (hq) | normal maps (X, Y) |
| BC6H (`bc6h_ufloat/sfloat`) | **CyTexyr encoder** (`src/cook/Bc6hEncoder.cpp`) | HDR environments, IBL, EXR |
| BC7 (`bc7_unorm/srgb`) | bc7enc (uber 0 / 1 / 4, perceptual for sRGB) | albedo, ORM, generic |
| ASTC 4x4 / 5x5 / 6x6 / 8x8 (LDR, sRGB, HDR) | astc-encoder 5.3 (`CYTEXYR_ENABLE_ASTC`) | Android / Apple |

`EncodeQuality::{fast, normal, high}` maps to the encoder effort levels. Snorm BC4 / BC5 are
readable but not encodable (no permissive encoder).

### BC6H encoder

Single-region modes 11-14 (10-bit plain endpoints; 11 / 12 / 16-bit base + 9 / 8 / 4-bit
deltas, including the reversed high-bit fields of modes 13 / 14). Endpoints come from a PCA fit
in the unquantized interpolation domain, refined by least squares on the chosen indices and a
quantized coordinate descent; the anchor-index MSB rule is enforced by endpoint swapping. The error
metric is the squared error of the decoded half-float bit patterns (log-like, appropriate for HDR).
Both UF16 and SF16 are supported. Bitstreams are verified by the independent bcdec decoder:
log2 RMSE 0.010 and 63 dB tonemapped PSNR on a 4-decade HDR sky with a sun.

## Determinism

Blocks are independent; `encodeSurface` splits block rows over the `IJobSystem` and writes each
block at its fixed offset. Encoders are seeded/state-free, so **1 thread == N threads bit for bit**
(tested for every format, and end-to-end on cooked `.cytex` files, including ASTC through
astc-encoder's per-thread compression).

## Measured quality (synthetic test images, normal quality)

| Format | Metric | Value | Gate |
| --- | --- | --- | --- |
| BC1 sRGB | PSNR RGB | 44.1 dB | >= 33 |
| BC3 | PSNR RGB / alpha | 44.1 / 51.3 dB | >= 33 / 40 |
| BC4 | PSNR R | 54.1 dB | >= 40 |
| BC5 normals | PSNR RG, mean / max angular error | 55.3 dB, 0.25 / 1.05 deg | >= 40, < 0.5 / 3 deg |
| BC6H UF16 / SF16 | log2 RMSE, tonemapped PSNR | 0.010 / 0.011, 63.1 / 62.1 dB | < 0.06, > 40 |
| BC7 sRGB / RGBA | PSNR | 48.4 / 47.9 dB | >= 40 / 38 |
| ASTC 4x4 / 6x6 / 8x8 | PSNR RGB | 48.9 / 41.0 / 38.0 dB | > 38 / 33 / 30 |
| ASTC 4x4 HDR | log2 RMSE | 0.020 | < 0.1 |

## Decoding

`decodeSurface` / `decodeImage` decode BC1-BC7 / BC6H through bcdec (and ASTC through
astc-encoder when enabled) for previews (`cytexyr_cli export-png`), PSNR (`cytexyr_cli psnr`) and
re-cooking already compressed sources.

## Link with `CyFold::Texture`

`.cytex` stores every mip / SVT tile as an independent payload behind `ITileCompressor`
(cook) / `ITileDecompressor` (runtime) with a `PayloadCodec` byte in the header. Today payloads are
`storedRaw` GPU blocks. A `CyFold::Texture` backend (GPU decompression in Cyveyl) only implements
these two interfaces with `PayloadCodec::cyFold`; ranges stay one read per mip / tile. The test
suite exercises a custom codec end to end.
