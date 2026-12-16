# Validation

Every milestone of [ExecutionPlan.md](ExecutionPlan.md) was closed only after its build was free of
critical warnings (`/W4 /permissive- /fp:strict` on MSVC, `-Wall -Wextra -Wpedantic
-ffp-contract=off` on clang/GCC; third-party sources are compiled separately as `SYSTEM`) and 100 %
of its tests passed.

## 0.1.2 with the Cyngine toolchain (2026-12-16)

Built with the toolchain file Cyngine generates (`toolchain-Win64.cmake`, `toolchain-Linux64.cmake`),
`-DCMAKE_COMPILE_WARNING_AS_ERROR=ON`, `-DFETCHCONTENT_FULLY_DISCONNECTED=ON`, tests and examples on.

| Platform | Compiler | Configurations | Result |
| --- | --- | --- | --- |
| Windows 10 x64 (Zen 4, AVX-512) | Clang 23.1.7 `clang-cl`, MSVC STL 14.44, SDK 10.0.26100, Ninja 1.13.2, CMake 4.5.1 | Debug; `/O2` with asserts; `/O2 /DNDEBUG`; `-O3 -flto=thin /DNDEBUG` | 13/13 each, 0 warnings with `/W4 /WX` |
| Windows 10 x64 | same, `CYTEXYR_TRACE=ON` with CyInsightLib 0.1.1 (`bc84472`, local source) | `/O2 /DNDEBUG` | 10/10 |
| Ubuntu 24.04 x64 (WSL 2) | Clang 23.1.7 `clang++`, libstdc++ | Debug; `-O2` with asserts; `-O2 -DNDEBUG` | 13/13 each, 0 warnings with `-Werror` |

New in 0.1.2: `testSvtPageTableOddSizes` (a 513x257 SVT texture with 128-texel tiles: every
ancestor of the last tile stays inside its mip's grid; 522 checks in the suite),
`cytexyr_simd_linkage` (no kernel instance of `KernelsGeneric.h` with external linkage in the
SIMD objects; checked to fail on 0.1.1 objects, COFF and ELF) and `cytexyr_trace_follows_insight`.

## Environment (2026-11-29)

* Windows 10 x64, AMD Ryzen 9 7900X (Zen 4: SSE2, AVX2 and AVX-512 backends all exercised).
* MSVC 19.44 (VS 2022), CMake 3.31, Visual Studio generator; Release and Debug.
* Android NDK 27.2 clang (aarch64, API 26): full CMake + Ninja build with NEON and SVE kernels.
* Not available on the machine: Linux / macOS toolchains, `slangc`. Android binaries were built but
  not executed on a device.

## Test suites (`ctest`)

| Test | Scope | Checks |
| --- | --- | --- |
| `cytexyr_contracts` (J0) | pixel-format & block sizes, Vk/DXGI mappings, C++ <-> Slang struct layout and packing, XXH64 vectors from the reference xxHash, half floats (all 65536 values), CPU dispatch + parity, job system | 467 |
| `cytexyr_imageio_color_regression` (J1) | PNG/TGA/BMP exact, JPEG PSNR, HDR, EXR half/float exact, DDS/KTX2 round trips (2D, cube, cube array, array, 3D, BCn, ASTC, BGRA, 16-bit), range-exact container reads, fuzzed headers, sRGB accuracy, SIMD parity, gamut matrices, channel packing, cubemaps | 434 |
| `cytexyr_mipmap_toksvig_regression` (J2) | mean conservation per filter, linear-light checkerboard, NPOT, normal renormalization, Toksvig, alpha coverage, cube seams, volumes / arrays, SIMD + thread determinism | 178 |
| `cytexyr_block_encode_quality_regression` (J3) | PSNR / RMSE gates per format via bcdec, BC5 angular error, BC6H log error, 1 == 8 threads for every encoder and for whole `.cytex` files, cooker format selection, `.cytex` / KTX2 round trips, fuzzed directories, hash check, custom `ITileCompressor` | 245 (272 with ASTC) |
| `cytexyr_streaming_svt_regression` (J4) | MipTail-only open without touching mip 0, single-range mip reads, budgeted `MipStreamer`, SVT tile borders (128/256 x 4/8, clamp & wrap), seams, SVT `.cytex` determinism and re-assembly, `SvtPageTable` feedback / LRU / page entries / translation through a simulated cache | 490 |
| `cytexyr_cli_smoke` | synth -> cook (cytex/ktx2/dds) -> inspect -> hdri-to-cubemap -> pack-orm -> export-png -> psnr | end to end |
| `cytexyr_example_*` (J5) | the 4 examples run to completion | 4 |

Configurations run on the final code: `windows-x64-tests` Release (10/10) and Debug (10/10), both
with 0 compiler warnings; `windows-x64-scalar` (SIMD OFF, 6/6, 0 warnings); `windows-x64-astc`
(ASTC encoder test, 272 checks). The installed package (`build/install`) is consumed by an external
project through `find_package(CyTexyr 0.1)` (Runtime-only and full executables built and run).
`scripts/validate.py --skip-build` verifies the 61 vendored files against `manifest.json`, the
absence of third-party includes in `CyTexyr::Runtime` and of GPU API headers anywhere.

Key measured results: sRGB SIMD max relative error 7e-7; all SIMD backends bit-exact with scalar;
BC7 48.4 dB, BC5 normals 0.25 deg mean, BC6H log2 RMSE 0.010, ASTC 4x4 48.9 dB; alpha coverage
drift 0.6 % (10 % without preservation); Toksvig 0.30 -> 0.82; opening + MipTail of a 1.4 MB
`.cytex` reads 1976 bytes in 3 requests; 0 mismatches over 2016 SVT translations.

## Measurements (`cytexyr_measurements`, Release, 24 threads)

The machine was shared with other heavy applications during the runs (CPU load 100 %), so numbers
vary by up to ~2x between runs; they are indicative, not reference benchmarks.

| Benchmark | 1 thread | 24 threads |
| --- | --- | --- |
| encode BC1 (normal, 1024^2) | 4.7 MPix/s | 56.5 MPix/s |
| encode BC4 (normal, 1024^2) | 3.7 MPix/s | 45.1 MPix/s |
| encode BC5 (normal, 1024^2) | 3.0 MPix/s | 39.6 MPix/s |
| encode BC6H (normal, 1024x512) | 1.3 MPix/s | 14.8 MPix/s |
| encode BC7 (fast, 1024^2) | 4.1 MPix/s | 48.1 MPix/s |
| encode BC7 (normal, 1024^2) | 2.0 MPix/s | 24.6 MPix/s |

| sRGB decode, 16 MPix RGBA32F | GB/s |
| --- | --- |
| scalar | 0.20 |
| SSE2 | 1.07 |
| AVX2 | 2.89 |
| AVX-512 | 4.65 |

| Other | Time |
| --- | --- |
| Kaiser mip chain 2048^2 RGBA32F | 36-47 MPix/s single thread, 48-85 MPix/s threaded (memory bound: SIMD backends within noise of scalar) |
| `.cytex` 4096^2 BC1: open (2 reads) | ~107 us (includes `fopen`) |
| read MipTail (2.7 KiB, 1 read) | ~1 us |
| read mip 0 (8 MiB, 1 read) | ~2.7 ms |
| SVT 16384^2 (21845 pages, 1024 slots): 4096 feedback words + update + 64 loads | ~131 us / frame |

## Known gaps

* `CyTexyrShared.slang` has not been compiled (no `slangc`); its structs are the C++ headers
  themselves, guarded by `static_assert`s. `validate.py` compiles it when `slangc` is on `PATH`.
* macOS builds and ARM64 test execution were not run on this machine (Linux x64: see 0.1.2 above).
* Mip generation is memory bound; the SIMD filter kernels do not speed it up measurably yet.
