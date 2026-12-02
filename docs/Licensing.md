# Licensing

CyTexyr is distributed under the **MIT License** — Copyright (c) 2026 MrMybal CyberAlien.
See [LICENSE](../LICENSE).

## Third-party components

Every third-party component is **vendored** in `third_party/` (no download happens at CMake
configure time). The authoritative list, with upstream revisions and per-file SHA-256 hashes, is
[`third_party/manifest.json`](../third_party/manifest.json). License texts are copied to
`third_party/licenses/` and installed to `<prefix>/share/CyTexyr/licenses/`.

| Component | Version / revision | License | Used by | Purpose |
| --- | --- | --- | --- | --- |
| stb (`stb_image.h`, `stb_image_write.h`) | 2.32 / 1.18 (`9600522`) | MIT or public domain | `CyTexyr::ImageIo` | PNG, JPG, TGA, BMP, Radiance HDR read/write |
| tinyexr (`tinyexr.h`) | basis_universal 3rdparty copy (`9bebe16`) | BSD-3-Clause (+ OpenEXR notice) | `CyTexyr::ImageIo` | OpenEXR half/float read/write |
| miniz | 3.1.0 | MIT | `CyTexyr::ImageIo` | Deflate backend of tinyexr (archive APIs disabled) |
| bc7enc_rdo (`bc7enc.cpp`, `rgbcx.cpp`) | `b943862` | MIT or Unlicense | `CyTexyr::Cook` | BC1/BC3/BC4/BC5/BC7 block encoders |
| bcdec (`bcdec.h`) | 0.985 (`80859ed`) | MIT or Unlicense | `CyTexyr::Cook` | Reference BC1–BC7/BC6H decoders (previews, PSNR) |
| astc-encoder | 5.3.0 | Apache-2.0 | `CyTexyr::Cook`, **only when `CYTEXYR_ENABLE_ASTC=ON`** | ASTC LDR/HDR encode/decode |

Notes:

- **`CyTexyr::Runtime` links no third-party code at all** (C++20 standard library only). Games that
  only read cooked `.cytex` / KTX2 / DDS files ship no third-party license obligation from CyTexyr.
- The BC6H encoder, the DDS/KTX2/`.cytex` readers and writers, XXH64, the color pipeline, the mip
  generator and the SVT baker are original CyTexyr code (MIT).
- From bc7enc_rdo, only the MIT/Unlicense files are vendored; the Apache-2.0 `bc7e.ispc` and the
  LodePNG files are excluded.
- astc-encoder is Apache-2.0: when you enable `CYTEXYR_ENABLE_ASTC`, binaries that contain
  `CyTexyr::Cook` must carry `third_party/licenses/astcenc.LICENSE.txt`.
- When redistributing `CyTexyr::ImageIo` / `CyTexyr::Cook` in binary form (tools, editors), include
  the notices from `third_party/licenses/`.

## Optional profiling runtime

With `CYTEXYR_TRACE=ON`, CyTexyr links a common **CyInsightLib 0.1.0** runtime
(MIT, Copyright (c) 2026 Cyberalien). The private upstream revision is pinned in
`cmake/Tracing.cmake`; normal builds do not acquire or link it. Preserve its license
when redistributing the runtime. A fetched package installs the notice to
`share/CyInsightLib/LICENSE`; a copy also accompanies the manual in
`Documentation/DocData/assets/licenses/CyInsightLib.LICENSE.txt`.

## Documentation reader and tooling

The HTML manual uses **CyDoc 0.2.0** (MIT). Its license is distributed in
[`Documentation/DocData/assets/licenses/CyDoc.LICENSE.txt`](../Documentation/DocData/assets/licenses/CyDoc.LICENSE.txt).
Keep the full `Documentation/` folder when redistributing the reader. No optional media
module is enabled. CyDoc is separate from the C++ libraries.

The documentation generator is pinned to a local archive in `.CyDocBuild/vendor/`.
Its development dependencies are recorded in `.CyDocBuild/package-lock.json`:
CyDoc (MIT), esbuild and its platform packages (MIT), marked (MIT), PrismJS (MIT).
Their complete license texts remain inside the installed generator packages; the
CyDoc archive includes its own license. These are generation dependencies, not
dependencies linked into `CyTexyr::Runtime`, `ImageIo` or `Cook`.
