# CyTexyr consumer handoff — Cyveyl, CyPakyr, Shaderixel, CyImgView

CyTexyr 0.1.2, `.cytex` format 1.0. This page is the integration contract for the Cyngine
consumers. Everything below is available from the installed package
(`cmake --install <build> --prefix <prefix>`).

## 1. Package

```cmake
find_package(CyTexyr 0.1 CONFIG REQUIRED)   # CMAKE_PREFIX_PATH=<prefix>
# Imported targets
#   CyTexyr::Runtime   - .cytex / KTX2 / DDS readers, MipStreamer, SvtPageTable (STL only)
#   CyTexyr::ImageIo   - Image + PNG/JPG/TGA/BMP/HDR/EXR/DDS/KTX2 codecs
#   CyTexyr::Cook      - color, mips, BCn/ASTC encoders, SVT baker, .cytex writer, cooker
#   CyTexyr::CyTexyr   - all of the above
# Variables
#   CyTexyr_INCLUDE_DIR, CyTexyr_SHARED_HEADERS_DIR (= <prefix>/include/cytexyr/shared),
#   CyTexyr_SHADERS_DIR (= <prefix>/share/CyTexyr/shaders), CyTexyr_ASTC_ENABLED
```

Installed layout: `include/cytexyr/**`, `lib/CyTexyr{Runtime,ImageIo,Cook}.lib|.a`,
`lib/cmake/CyTexyr/`, `bin/cytexyr_cli`, `share/CyTexyr/{shaders/cytexyr/CyTexyrShared.slang,
licenses/, docs/, manifest.json, LICENSE}`. Debug libraries carry a `d` postfix. Requires C++20 and
`Threads` (found automatically). No GPU API, no network access, no third-party code in Runtime.

Shared rules for every consumer:

* Errors are `cytexyr::Status` values (never exceptions for data errors).
* All readers take an `IReadSource` (`size()`, `read(offset, dst, bytes)`, thread-safe).
* Cooking is deterministic: same inputs + `TexCookSettings` -> identical bytes for any thread count.
* `PixelFormat` maps to Vulkan / DXGI through `pixelFormatInfo(f).vkFormat / .dxgiFormat`.

## 2. Cyveyl (Vulkan renderer)

Link `CyTexyr::Runtime` (the engine never needs ImageIo / Cook at runtime).

**Classic textures**

```cpp
cytexyr::CytexReader reader;
reader.open(source);                         // 2 reads: header (64 B) + directory
const cytexyr::TextureAsset& a = reader.asset();
// VkImage: format = pixelFormatInfo(a.format).vkFormat, extent a.width/height/depth,
// arrayLayers = a.layers (cube: flags CUBE_COMPATIBLE, layers = 6 * n), mipLevels = a.mipCount.
std::vector<std::uint8_t> tail;
reader.readMipTail(tail);                    // 1 read; upload mips >= a.mipTailFirstLevel now
for (layer, mip >= tail) upload(reader.tailSubresource(tail, layer, mip));
// set VkImageView minLod / sampler minLod = a.mipTailFirstLevel until finer mips arrive
```

`MipStreamer` decides which finer mips to fetch under a VRAM budget
(`setDesiredMip(handle, MipStreamer::computeDesiredMip(w, h, screenW, screenH), priority)`,
`update(loads, evictions)`, `onMipLoaded`). Each `MipLoadRequest` lists exact byte ranges per
layer; after upload, lower the image view's min LOD to `residentFirstMip(handle)`. Evictions
mean: raise min LOD first, then reuse the memory. When a texture is removed during a load, still
report the end of that load with `onMipLoaded` or `onMipLoadFailed`: its handle is only given again
afterwards. Payload bytes are GPU-ready blocks
(row-major blocks, tightly packed, `bufferRowLength = 0`).

**Sparse Virtual Texturing**

* Shader: `#include "CyTexyrShared.slang"` with `-I ${CyTexyr_SHARED_HEADERS_DIR}`
  (`${CyTexyr_SHADERS_DIR}/cytexyr/CyTexyrShared.slang`). Use `svtComputeMipFromGradients`,
  `svtTranslate` (physical UV or tail fallback) and `svtMakeFeedbackWord` (R32_UINT feedback,
  clear value `0xFFFFFFFF`).
* Bindings: `GpuSvtTextureDesc` (64 B constant buffer, `SvtPageTable::gpuDesc()`),
  `StructuredBuffer<GpuSvtMipInfo>` (`mipInfos()`), `StructuredBuffer<uint>` page table
  (`pageEntries()`; partial updates via `takeDirtyEntries()`), physical cache texture of
  `physicalWidth x physicalHeight` texels in the asset format, and a regular texture holding the
  mip tail (`tailWidth x tailHeight`, mips `>= tiledMipCount`).
* Frame loop: read back feedback -> `beginFrame()` -> `addFeedback(words)` -> `update(requests)`
  -> fetch `request.offset / storedSize` -> copy the `(tile + 2*border)^2` payload to slot
  `(slotX, slotY)` (texel origin `slot * tilePayloadSize`) -> `onTileLoaded(request)` with the
  request unchanged (one of a previous `init` is ignored) -> upload dirty page entries. Sample the physical cache with linear filtering and anisotropy up to the
  border width (4 texels -> ~4x, 8 texels -> ~8-16x).
* Struct layouts are identical in C++ and Slang (`GpuCommon.h` macros, `static_assert` on sizes,
  16-byte alignment). `slangc` was not available when this was written: compile the include once
  in Cyveyl's shader build as the first integration step.

**Formats chosen by the cooker on PC**: albedo/UI BC7 sRGB, normal BC5 (reconstruct Z),
ORM BC7 UNORM (R AO, G roughness — already Toksvig-adjusted when cooked with the normal map —,
B metallic), HDR BC6H UF16 (linear Rec.709 unless overridden, e.g. ACEScg), masks BC4.
Color space is in `TextureAsset::colorSpace`; sRGB formats decode in hardware.

## 3. CyPakyr (pak files, async I/O)

* Implement `cytexyr::IReadSource` over a pak entry: `size()` = entry size,
  `read(offset, dst, bytes)` = `CyPakyr::ReadRange(entryOffset + offset, bytes)`. It must be
  thread-safe; CyTexyr only issues exact ranges and never reads past `size()`.
* Store `.cytex` entries **uncompressed** in the pak (payloads are already GPU blocks; a future
  `PayloadCodec::cyFold` handles compression per mip / tile). Keep the entry start 4 KiB aligned
  so CyTexyr's internal 4 KiB alignment of high mips / tiles is preserved on disk.
* Request sizes: header 64 B, then `TextureAsset::directoryBytes`, then the tail
  (`mipTailOffset`, `mipTailSize`), then `MipLoadRequest::ranges` / `SvtTileRequest`
  (`offset`, `storedSize`). Priorities: tails first (texture becomes drawable), then mips coarse
  to fine, then SVT tiles in the order returned by `update`.
* Integrity: `TextureAsset::contentHash` is the XXH64 (seed 0) of the file minus its hash field;
  `CytexReader::verifyContentHash()` or `computeCytexContentHash()` can run at pak build time.

## 4. Shaderixel (shader / material tooling)

* Use `CyTexyr::CyTexyr` for previews and baking: `loadImage` (any format), `decodeImage`
  (BC1-BC7, BC6H, ASTC when enabled) to RGBA32F, `convertColorSpace` (sRGB, linear, ACEScg,
  Rec.2020, Display P3), `packChannels` / `packOrm`, `equirectToCubemap`, `generateMipmaps`.
* The color conventions to mirror in shaders: `ColorSpace::data` textures are never
  color-managed; BC5 normals store X/Y in unorm (`n = xy * 2 - 1`, `z = sqrt(1 - dot(xy, xy))`);
  cube faces use the D3D/Vulkan order (+X, -X, +Y, -Y, +Z, -Z) and `cubeFaceToDirection`
  conventions; equirect `u = 0.5 + atan2(x, -z) / 2pi`, `v = acos(y) / pi`.
* `CyTexyrShared.slang` + `GpuSvtDesc.h` are the single source of truth for SVT structs; add
  `${CyTexyr_SHARED_HEADERS_DIR}` to the Slang include paths.

## 5. CyImgView (image / texture viewer)

* Open anything with `loadImage(path, image)`: PNG, JPG, TGA, BMP, HDR, EXR, DDS, KTX2, `.cytex`
  (SVT textures are re-assembled from their tiles). Use `image.layers()`, `mipLevels()`,
  `dimension()`, `colorSpace()`, `usage()` for the UI.
* Display: `decodeImage` -> RGBA32F; for linear / HDR content apply exposure then
  `convertColorSpace(img, ColorSpace::srgb)` (or Display P3 on wide-gamut screens); show sRGB and
  data as stored. `computeErrorMetrics` gives PSNR / RMSE for A/B comparisons.
* Metadata panel: `CytexReader::asset()` (format, tail level, per-mip offsets, SVT tiles, hash)
  or `readContainerInfo` for DDS / KTX2 — exactly what `cytexyr_cli inspect` prints.
* Export: `saveImage` to PNG/JPG/TGA/BMP (8-bit), HDR, EXR (half/float), DDS, KTX2; re-cook with
  `cookTexture` / `cookToCytex`.

## 6. Versioning and compatibility

* Package version 0.1.2 (`SameMinorVersion` compatibility). `.cytex` major 1: readers reject other
  majors; minor bumps stay backward compatible (new codecs / flags only).
* Enum values serialized in `.cytex` (`PixelFormat`, `ColorSpace`, `TextureDimension`,
  `TextureUsage`, `PayloadCodec`) are frozen; new values are appended.
* ASTC requires a build with `CYTEXYR_ENABLE_ASTC=ON` (Apache-2.0 notice must ship with tools
  that contain `CyTexyr::Cook`); `CyTexyr_ASTC_ENABLED` tells consumers which build they got.
