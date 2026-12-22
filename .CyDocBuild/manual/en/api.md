---
id: api
title: Public API reference
description: Locate public modules, key signatures, return values and ownership rules.
section: Reference
kind: api
order: 8
revision: 2
---

## Modules and headers {#modules}

All public names are in `cytexyr`, except shared GPU records in `cytexyr::gpu`.
Include `<cytexyr/CyTexyr.h>` in full-feature tools, or individual headers for Runtime.

| Header under `cytexyr/` | Main interfaces |
| --- | --- |
| `core/Status.h`, `PixelFormat.h`, `Types.h` | Status, format descriptions and serialized enums |
| `core/Cpu.h`, `JobSystem.h` | CPU backend selection, serial/thread-pool work |
| `imageio/Image.h`, `ImageCodec.h` | Image ownership, file/memory I/O and options |
| `process/ColorSpace.h`, `MipGenerator.h` | Transfer/primary conversion, mips, resizing |
| `process/ChannelPacker.h`, `CubemapTools.h` | Channel composition and cubemap projection |
| `cook/TextureCooker.h`, `BlockEncoder.h` | High-level cooking and surface encoding/decoding |
| `cook/CytexWriter.h`, `SvtBaker.h` | Container serialization, payload codecs and tiled baking |
| `runtime/ReadSource.h`, `CytexReader.h` | Byte sources, `.cytex` metadata and payload reads |
| `runtime/Ktx2DdsReader.h` | Container metadata and exact subresource reads |
| `runtime/MipStreamer.h`, `SvtPageTable.h` | Residency planning and virtual pages |
| `shared/GpuSvtDesc.h` | Shared C++/Slang data layouts |

## Core entry points {#signatures}

```cpp
Status loadImage(const std::filesystem::path& path, Image& out,
                 const ImageLoadOptions& options = {});
Status loadImageFromMemory(std::span<const std::uint8_t> bytes, Image& out,
                           const ImageLoadOptions& options = {});
Status saveImage(const std::filesystem::path& path, const Image& image,
                 const ImageSaveOptions& options = {});
Status generateMipmaps(Image& image, const MipSettings& settings = {});
Status resizeImage(const Image& src, std::uint32_t width, std::uint32_t height,
                   const MipSettings& settings, Image& out);
Status cookTexture(const Image& source, const TexCookSettings& settings,
                   CookedTexture& out);
Status cookToCytex(const Image& source, const TexCookSettings& settings,
                   std::vector<std::uint8_t>& out);
Status readCytexAsset(IReadSource& source, TextureAsset& out);
```

`path` is an input/output file path. Loading and cooking populate `out`; cooking
does not mutate the source. `generateMipmaps` mutates an RGBA32F image and keeps
mip 0. Save options choose the format from the extension by default. LDR saves
quantize stored values; apply the intended transfer before saving linear data.
Container saves retain layers/mips; ordinary images save base-level 2D content.

## Reader methods {#reader}

```cpp
Status CytexReader::open(IReadSource& source, ITileDecompressor* decompressor = nullptr);
Status CytexReader::readMipTail(std::vector<std::uint8_t>& tailBlob);
Status CytexReader::readMip(std::uint32_t layer, std::uint32_t mip,
                            std::vector<std::uint8_t>& out);
Status CytexReader::readSvtTile(std::uint32_t tileIndex, std::vector<std::uint8_t>& out);
Status CytexReader::verifyContentHash();
```

The source and optional decompressor are borrowed. `asset()` returns reader-owned
metadata. `readMip` indices use layer first, mip second; `findSvtTile` uses mip,
layer, X, Y and returns `UINT32_MAX` when absent. Check before reading.

## Errors and lifetimes {#errors}

Fallible operations return `Status`; test `ok()` or its explicit boolean conversion.
`code()` classifies the error and `message()` gives detail. Codes include
`invalidArgument`, `unsupported`, `ioError`, `corruptData`, `outOfRange`,
`outOfMemory`, `notFound` and `internalError`. `CYTEXYR_RETURN_IF_ERROR` propagates
a failure from a function returning `Status`. Data errors use status returns.

Images/vectors own their bytes. Spans, memory sources and settings pointers borrow
storage; keep it alive throughout use. Job systems and Toksvig input images must
outlive the processing call. A renderer must retain upload buffers until its GPU
copy finishes. See [runtime ownership](doc:runtime#sources).
