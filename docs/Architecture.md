# CyTexyr architecture

CyTexyr is a standalone C++20 library (MIT) covering the whole life of a texture: image files,
color management, mipmaps, GPU block compression, the `.cytex` streaming container, mip streaming
and Sparse Virtual Texturing. It never includes a GPU API header (no Vulkan / DX12 / Metal / GL):
it produces and consumes CPU bytes that are ready to upload.

## Targets

| Target | Contents | Dependencies |
| --- | --- | --- |
| `CyTexyr::Runtime` | `core/` (CPU dispatch, XXH64, job system, pixel formats, half floats), `shared/` (C++ <-> Slang SVT structs), `runtime/` (`IReadSource`, `CytexReader`, `Ktx2DdsReader`, `MipStreamer`, `SvtPageTable`), SIMD kernels | C++20 standard library only |
| `CyTexyr::ImageIo` | `Image`, format conversion, PNG / JPG / TGA / BMP / HDR (stb), EXR (tinyexr + miniz), DDS / KTX2 writers, `.cytex` loading | Runtime + vendored stb, tinyexr, miniz (private) |
| `CyTexyr::Cook` | `process/` (ColorSpace, ChannelPacker, CubemapTools, MipGenerator), `cook/` (BlockEncoder, BC6H encoder, SvtBaker, CytexWriter, TextureCooker) | ImageIo + vendored bc7enc_rdo, bcdec, optional astc-encoder (private) |
| `CyTexyr::CyTexyr` | Umbrella interface | all of the above |
| `cytexyr_cli` | `cook`, `inspect`, `pack-orm`, `hdri-to-cubemap`, `export-png`, `psnr`, `synth` | CyTexyr::Cook |

A shipping game links only `CyTexyr::Runtime`: it reads cooked `.cytex` / KTX2 / DDS files and
plans residency, with zero third-party code.

`CYTEXYR_TRACE=ON` optionally links one shared CyInsightLib runtime to the three
library layers and CLI. Its macros occur only in CyTexyr implementation files;
the libraries leave session ownership to the host application. The default OFF
build has no CyInsightLib dependency. See the [profiling guide](../Documentation/Documentation.html#/en/tracing).

## Data flow

```text
 PNG/JPG/TGA/BMP/HDR/EXR/DDS/KTX2 --loadImage--> Image (any format, any color space)
        |
        v  toRgba32f + convertColorSpace (strict linear float32 working space)
   ChannelPacker (ORM) / CubemapTools (equirect <-> cube) / resize
        |
        v  generateMipmaps: Box | Triangle | Kaiser | Lanczos3, normal renormalization,
        |                   Toksvig roughness AA, alpha-coverage preservation, cube seam fix
        v  encode transfer (sRGB / Display P3) for 8-bit color targets
   BlockEncoder: BC1 BC3 BC4 BC5 BC6H BC7 (+ ASTC)   -- multi-threaded, deterministic
        |                          \
        v                           SvtBaker: 128/256 tiles + 4/8 texel borders
   CytexWriter (.cytex, ITileCompressor)  |  saveImage (KTX2 / DDS)
        |
        v  game runtime
   CytexReader (2 reads to open, 1 read for the tail, 1 read per mip / tile)
   MipStreamer (budgeted mip residency)  |  SvtPageTable (feedback -> tiles -> page table)
        |
        v  Cyveyl: upload blocks, bind GpuSvtTextureDesc + page table, include CyTexyrShared.slang
```

## Design rules

* **Linear light**: every filter (mips, resize, cubemap projection) runs on linear float32;
  sRGB sources are decoded first and re-encoded last. Non-color data (`ColorSpace::data`:
  normals, masks, ORM) is never color-converted.
* **Determinism**: work is split into tasks that write disjoint outputs (block rows, tiles,
  payloads); SIMD kernels are bit-identical to the scalar reference (no FMA, identical operation
  order, `/fp:strict` / `-ffp-contract=off`). Cooking with 1 or N threads gives identical bytes.
* **SIMD portability**: kernels are compiled per translation unit with their ISA flag
  (`src/simd/{Scalar,Sse2,Avx2,Avx512,Neon,Sve}.cpp`); there is no global `-march=native` and no
  fast-math. `resolveBackend()` picks the best backend at runtime (CPUID + XGETBV / HWCAP).
* **Errors**: every fallible API returns `cytexyr::Status`; readers validate every header field
  and range (fuzzed) and never read past the source.
* **I/O abstraction**: readers use `IReadSource::read(offset, dst, bytes)`, mapping 1:1 onto
  `CyPakyr::ReadRange`, memory buffers or files.

## Source tree

```text
include/cytexyr/{core,shared,runtime,imageio,process,cook}/   public headers
src/{core,runtime,imageio,process,cook,simd,detail}/         implementation
shaders/cytexyr/CyTexyrShared.slang                          SVT helpers for Cyveyl
third_party/                                                 vendored, see manifest.json
tests/  examples/  cli/  scripts/  docs/
```
