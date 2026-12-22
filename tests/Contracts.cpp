// Jalon 0 contracts: pixel-format/block-size math, C++ <-> Slang struct layout, XXH64,
// half floats, CPU dispatch and job-system determinism.

#include "cytexyr/CyTexyr.h"
#include "simd/SimdDispatch.h"
#include "TestHarness.h"

#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <vector>

using namespace cytexyr;

// --- Compile-time contracts --------------------------------------------------------------------
static_assert(std::is_trivially_copyable_v<gpu::GpuSvtFeedbackEntry>);
static_assert(std::is_trivially_copyable_v<gpu::GpuSvtTileCoord>);
static_assert(std::is_trivially_copyable_v<gpu::GpuSvtMipInfo>);
static_assert(std::is_trivially_copyable_v<gpu::GpuSvtTextureDesc>);
static_assert(std::is_standard_layout_v<gpu::GpuSvtTextureDesc>);
static_assert(offsetof(gpu::GpuSvtTextureDesc, virtualWidth) == 0);
static_assert(offsetof(gpu::GpuSvtTextureDesc, tileSize) == 16);
static_assert(offsetof(gpu::GpuSvtTextureDesc, physicalTilesX) == 32);
static_assert(offsetof(gpu::GpuSvtTextureDesc, invPhysicalWidth) == 48);
static_assert(offsetof(gpu::GpuSvtTextureDesc, tailHeight) == 60);
static_assert(offsetof(gpu::GpuSvtMipInfo, entryOffset) == 8);
static_assert(offsetof(gpu::GpuSvtFeedbackEntry, textureId) == 12);

static_assert(surfaceByteSize(PixelFormat::bc1RgbaUnorm, 4, 4) == 8);
static_assert(surfaceByteSize(PixelFormat::bc7Unorm, 1, 1) == 16);
static_assert(pixelFormatInfo(PixelFormat::bc5Unorm).bytesPerBlock == 16);
static_assert(gpu::svtPageEntryMip(gpu::svtPackPageEntry(1, 2, 3, 1)) == 3);
static_assert(fullMipCount(4096, 2048) == 13);
static_assert(floatToHalf(1.0f) == 0x3C00);
static_assert(halfToFloat(0x3C00) == 1.0f);

namespace {

void testVersion() {
    const LibraryVersion v = libraryVersion();
    CYTEXYR_CHECK(v.major == CYTEXYR_VERSION_MAJOR);
    CYTEXYR_CHECK(v.minor == CYTEXYR_VERSION_MINOR);
    CYTEXYR_CHECK(v.formatMajor == 1);
    CYTEXYR_CHECK(std::strcmp(versionString(), "0.1.2") == 0);
}

void testBlockSizes() {
    struct Expect {
        PixelFormat f;
        unsigned bw, bh, bytes;
    };
    const Expect table[] = {
        {PixelFormat::bc1RgbaUnorm, 4, 4, 8}, {PixelFormat::bc1RgbaSrgb, 4, 4, 8},
        {PixelFormat::bc3Unorm, 4, 4, 16},    {PixelFormat::bc4Unorm, 4, 4, 8},
        {PixelFormat::bc4Snorm, 4, 4, 8},     {PixelFormat::bc5Unorm, 4, 4, 16},
        {PixelFormat::bc5Snorm, 4, 4, 16},    {PixelFormat::bc6hUfloat, 4, 4, 16},
        {PixelFormat::bc6hSfloat, 4, 4, 16},  {PixelFormat::bc7Unorm, 4, 4, 16},
        {PixelFormat::bc7Srgb, 4, 4, 16},     {PixelFormat::astc4x4Unorm, 4, 4, 16},
        {PixelFormat::astc5x5Srgb, 5, 5, 16}, {PixelFormat::astc6x6Unorm, 6, 6, 16},
        {PixelFormat::astc8x8Float, 8, 8, 16}, {PixelFormat::rgba8Unorm, 1, 1, 4},
        {PixelFormat::rgba16Float, 1, 1, 8},  {PixelFormat::rgba32Float, 1, 1, 16},
        {PixelFormat::r8Unorm, 1, 1, 1},      {PixelFormat::rg16Float, 1, 1, 4},
    };
    for (const Expect& e : table) {
        const PixelFormatInfo& info = pixelFormatInfo(e.f);
        CYTEXYR_CHECK(info.format == e.f);
        CYTEXYR_CHECK(info.blockWidth == e.bw);
        CYTEXYR_CHECK(info.blockHeight == e.bh);
        CYTEXYR_CHECK(info.bytesPerBlock == e.bytes);
        CYTEXYR_CHECK(info.compressed == (e.bw > 1));
    }

    // Exact surface sizes, including partial blocks.
    CYTEXYR_CHECK(surfaceByteSize(PixelFormat::bc1RgbaUnorm, 1, 1) == 8);
    CYTEXYR_CHECK(surfaceByteSize(PixelFormat::bc1RgbaUnorm, 5, 5) == 4 * 8);
    CYTEXYR_CHECK(surfaceByteSize(PixelFormat::bc1RgbaUnorm, 256, 256) == 64 * 64 * 8);
    CYTEXYR_CHECK(surfaceByteSize(PixelFormat::bc4Unorm, 4096, 4096) == 1024ull * 1024 * 8);
    CYTEXYR_CHECK(surfaceByteSize(PixelFormat::bc7Unorm, 13, 7) == 4 * 2 * 16);
    CYTEXYR_CHECK(surfaceByteSize(PixelFormat::bc6hUfloat, 2, 2) == 16);
    CYTEXYR_CHECK(surfaceByteSize(PixelFormat::astc6x6Unorm, 13, 13) == 3 * 3 * 16);
    CYTEXYR_CHECK(surfaceByteSize(PixelFormat::astc8x8Unorm, 1920, 1080) == 240ull * 135 * 16);
    CYTEXYR_CHECK(surfaceByteSize(PixelFormat::astc5x5Unorm, 1, 1) == 16);
    CYTEXYR_CHECK(surfaceByteSize(PixelFormat::rgba32Float, 3, 3, 2) == 3 * 3 * 2 * 16);
    CYTEXYR_CHECK(surfaceByteSize(PixelFormat::bc7Unorm, 8192, 8192) == 2048ull * 2048 * 16);
    CYTEXYR_CHECK(surfaceRowPitch(PixelFormat::bc5Unorm, 9) == 3 * 16);
    CYTEXYR_CHECK(surfaceRowPitch(PixelFormat::rgba16Float, 9) == 9 * 8);

    // Full BC7 mip chain of a 1024^2 texture: sum over levels.
    std::uint64_t chain = 0;
    for (std::uint32_t m = 0; m < fullMipCount(1024, 1024); ++m) {
        chain += surfaceByteSize(PixelFormat::bc7Unorm, mipExtent(1024, m), mipExtent(1024, m));
    }
    // 1024..4 : (256^2+128^2+...+1)*16 ; 2x2 and 1x1 levels each take one block.
    std::uint64_t expected = 0;
    for (std::uint32_t s = 256; s >= 1; s /= 2) {
        expected += static_cast<std::uint64_t>(s) * s * 16;
    }
    expected += 2 * 16;
    CYTEXYR_CHECK(chain == expected);

    CYTEXYR_CHECK(fullMipCount(1, 1) == 1);
    CYTEXYR_CHECK(fullMipCount(5, 3) == 3);
    CYTEXYR_CHECK(fullMipCount(1, 1, 64) == 7);
    CYTEXYR_CHECK(mipExtent(300, 1) == 150);
    CYTEXYR_CHECK(mipExtent(300, 9) == 1);
    CYTEXYR_CHECK(mipExtent(7, 40) == 1);
}

void testFormatMappings() {
    for (std::size_t i = 1; i < pixelFormatCount(); ++i) {
        const PixelFormatInfo& info = pixelFormatInfoAt(i);
        CYTEXYR_CHECK(isKnownPixelFormat(info.format));
        CYTEXYR_CHECK(pixelFormatFromName(info.name) == info.format);
        if (info.vkFormat != 0) {
            CYTEXYR_CHECK(pixelFormatFromVkFormat(info.vkFormat) == info.format);
        }
        if (info.dxgiFormat != 0) {
            CYTEXYR_CHECK(pixelFormatFromDxgiFormat(info.dxgiFormat) == info.format);
        }
        CYTEXYR_CHECK(toLinearFormat(toSrgbFormat(info.format)) == toLinearFormat(info.format));
        if (info.srgb) {
            CYTEXYR_CHECK(!isSrgbFormat(toLinearFormat(info.format)));
        }
    }
    CYTEXYR_CHECK(pixelFormatFromVkFormat(131) == PixelFormat::bc1RgbaUnorm);
    CYTEXYR_CHECK(pixelFormatFromVkFormat(145) == PixelFormat::bc7Unorm);
    CYTEXYR_CHECK(pixelFormatFromDxgiFormat(95) == PixelFormat::bc6hUfloat);
    CYTEXYR_CHECK(pixelFormatFromVkFormat(424242) == PixelFormat::unknown);
    CYTEXYR_CHECK(uncompressedFormat(ChannelType::float16, 4) == PixelFormat::rgba16Float);
    CYTEXYR_CHECK(uncompressedFormat(ChannelType::unorm8, 3) == PixelFormat::unknown);
}

void testSharedSvtPacking() {
    const std::uint32_t e = gpu::svtPackPageEntry(4095, 17, 13, 1);
    CYTEXYR_CHECK(gpu::svtPageEntrySlotX(e) == 4095);
    CYTEXYR_CHECK(gpu::svtPageEntrySlotY(e) == 17);
    CYTEXYR_CHECK(gpu::svtPageEntryMip(e) == 13);
    CYTEXYR_CHECK(gpu::svtPageEntryResident(e) == 1);
    CYTEXYR_CHECK(gpu::svtPageEntryResident(gpu::svtPackPageEntry(1, 1, 1, 0)) == 0);
    for (std::uint32_t mip = 0; mip < 16; ++mip) {
        const std::uint32_t w = gpu::svtPackFeedback(mip * 100 + 7, 4095 - mip, mip, mip & 15u);
        CYTEXYR_CHECK(w != CYTEXYR_SVT_FEEDBACK_EMPTY);
        CYTEXYR_CHECK(gpu::svtFeedbackTileX(w) == mip * 100 + 7);
        CYTEXYR_CHECK(gpu::svtFeedbackTileY(w) == 4095 - mip);
        CYTEXYR_CHECK(gpu::svtFeedbackMip(w) == mip);
        CYTEXYR_CHECK(gpu::svtFeedbackTextureSlot(w) == (mip & 15u));
    }
    CYTEXYR_CHECK(gpu::svtTileCount(300, 128) == 3);
    CYTEXYR_CHECK(gpu::svtTileCount(256, 128) == 2);
    CYTEXYR_CHECK(sizeof(gpu::GpuSvtTextureDesc) == 64);
    CYTEXYR_CHECK(alignof(gpu::GpuSvtMipInfo) == 16);
}

void testXxh64() {
    struct Vec {
        const char* s;
        std::uint64_t seed0;
        std::uint64_t seed42;
    };
    // Reference values produced by the official xxHash implementation.
    const Vec vecs[] = {
        {"", 0xef46db3751d8e999ull, 0x98b1582b0977e704ull},
        {"a", 0xd24ec4f1a98c6e5bull, 0x88e4fe59adf7b0ccull},
        {"abc", 0x44bc2cf5ad770999ull, 0x13c1d910702770e6ull},
        {"CyTexyr", 0x89c349ffc28ad8afull, 0xb7b1232114cd0895ull},
        {"The quick brown fox jumps over the lazy dog", 0x0b242d361fda71bcull,
         0xaa9f288a8baa3d3full},
    };
    for (const Vec& v : vecs) {
        CYTEXYR_CHECK(xxh64(v.s, std::strlen(v.s), 0) == v.seed0);
        CYTEXYR_CHECK(xxh64(v.s, std::strlen(v.s), 42) == v.seed42);
    }
    unsigned char buf[1000];
    for (int i = 0; i < 1000; ++i) {
        buf[i] = static_cast<unsigned char>(i * 31 + 7);
    }
    CYTEXYR_CHECK(xxh64(buf, 1000, 0) == 0x99594f4828043d35ull);
    CYTEXYR_CHECK(xxh64(buf, 1000, 7) == 0x1d35abeb1c5b7a8cull);
    CYTEXYR_CHECK(xxh64(buf, 37, 0) == 0x5d71d9fc4b676d9full);

    // Streaming with arbitrary chunk sizes is identical to one-shot.
    for (std::size_t chunk : {std::size_t(1), std::size_t(3), std::size_t(31), std::size_t(32),
                              std::size_t(33), std::size_t(999)}) {
        Xxh64State st(7);
        for (std::size_t off = 0; off < 1000; off += chunk) {
            st.update(buf + off, std::min(chunk, std::size_t(1000) - off));
        }
        CYTEXYR_CHECK(st.digest() == 0x1d35abeb1c5b7a8cull);
    }
}

void testHalf() {
    CYTEXYR_CHECK(floatToHalf(0.0f) == 0x0000);
    CYTEXYR_CHECK(floatToHalf(-0.0f) == 0x8000);
    CYTEXYR_CHECK(floatToHalf(1.0f) == 0x3C00);
    CYTEXYR_CHECK(floatToHalf(-2.0f) == 0xC000);
    CYTEXYR_CHECK(floatToHalf(65504.0f) == 0x7BFF);
    CYTEXYR_CHECK(floatToHalf(65519.0f) == 0x7BFF);
    CYTEXYR_CHECK(floatToHalf(65520.0f) == 0x7C00);
    CYTEXYR_CHECK(floatToHalf(1e10f) == 0x7C00);
    CYTEXYR_CHECK(floatToHalf(std::ldexp(1.0f, -24)) == 0x0001);
    CYTEXYR_CHECK(floatToHalf(std::ldexp(1.0f, -25)) == 0x0000);       // tie -> even (0)
    CYTEXYR_CHECK(floatToHalf(std::ldexp(3.0f, -25)) == 0x0002);       // 1.5 ulp tie -> 2
    CYTEXYR_CHECK(floatToHalf(std::ldexp(1.0f, -14)) == 0x0400);       // smallest normal
    CYTEXYR_CHECK(floatToHalf(1.0f + std::ldexp(1.0f, -11)) == 0x3C00); // tie -> even
    CYTEXYR_CHECK(floatToHalf(1.0f + std::ldexp(3.0f, -11)) == 0x3C02); // tie -> even (up)
    const std::uint16_t nanHalf = floatToHalf(std::bit_cast<float>(0x7FC00000u));
    CYTEXYR_CHECK((nanHalf & 0x7C00u) == 0x7C00u && (nanHalf & 0x3FFu) != 0u);
    // Every finite half survives half -> float -> half exactly.
    int mismatches = 0;
    for (std::uint32_t h = 0; h < 65536u; ++h) {
        const auto hh = static_cast<std::uint16_t>(h);
        if ((hh & 0x7C00u) == 0x7C00u && (hh & 0x3FFu) != 0u) {
            continue; // NaN payloads
        }
        if (floatToHalf(halfToFloat(hh)) != hh) {
            ++mismatches;
        }
    }
    CYTEXYR_CHECK(mismatches == 0);
}

void testCpuDispatch() {
    CYTEXYR_CHECK(isBackendAvailable(CpuBackend::scalar));
    const CpuBackend best = resolveBackend(CpuBackend::automatic);
    CYTEXYR_CHECK(best != CpuBackend::automatic);
    CYTEXYR_CHECK(isBackendAvailable(best));
    CpuBackend parsed{};
    CYTEXYR_CHECK(parseBackendName("avx2", parsed) && parsed == CpuBackend::avx2);
    CYTEXYR_CHECK(parseBackendName("auto", parsed) && parsed == CpuBackend::automatic);
    CYTEXYR_CHECK(!parseBackendName("mmx", parsed));
    std::printf("  cpu backend: %s (sse2=%d avx2=%d avx512=%d neon=%d sve=%d)\n", backendName(best),
                isBackendAvailable(CpuBackend::sse2), isBackendAvailable(CpuBackend::avx2),
                isBackendAvailable(CpuBackend::avx512), isBackendAvailable(CpuBackend::neon),
                isBackendAvailable(CpuBackend::sve));

    // Unavailable backends silently resolve to scalar.
#if defined(_M_X64) || defined(__x86_64__)
    CYTEXYR_CHECK(resolveBackend(CpuBackend::neon) == CpuBackend::scalar);
#else
    CYTEXYR_CHECK(resolveBackend(CpuBackend::avx2) == CpuBackend::scalar);
#endif

    // Parity: every available backend is bit-identical to scalar.
    std::vector<float> ref(4 * 37);
    for (std::size_t i = 0; i < ref.size(); ++i) {
        ref[i] = static_cast<float>(i) * 0.37f - 3.0f;
    }
    const float scale[4] = {0.5f, 1.25f, -3.0f, 1.0f / 3.0f};
    std::vector<float> expected = ref;
    simd::kernels(CpuBackend::scalar).scaleRgba(expected.data(), 37, scale);
    for (CpuBackend b : {CpuBackend::sse2, CpuBackend::avx2, CpuBackend::avx512, CpuBackend::neon,
                         CpuBackend::sve}) {
        if (!isBackendAvailable(b)) {
            continue;
        }
        std::vector<float> got = ref;
        const simd::KernelTable& k = simd::kernels(b);
        CYTEXYR_CHECK(k.backend == b);
        k.scaleRgba(got.data(), 37, scale);
        CYTEXYR_CHECK(std::memcmp(got.data(), expected.data(), got.size() * sizeof(float)) == 0);
    }
}

void testJobSystem() {
    ThreadPoolJobSystem pool(8);
    CYTEXYR_CHECK(pool.concurrency() == 8);
    constexpr std::uint32_t kCount = 10007;
    std::vector<std::atomic<int>> hits(kCount);
    std::vector<std::uint64_t> out(kCount, 0);
    for (int round = 0; round < 5; ++round) {
        pool.parallelFor(kCount, [&](std::uint32_t i) {
            hits[i].fetch_add(1);
            out[i] = xxh64(&i, sizeof(i), 3);
        });
    }
    bool allFive = true;
    for (std::uint32_t i = 0; i < kCount; ++i) {
        allFive = allFive && hits[i].load() == 5 && out[i] == xxh64(&i, sizeof(i), 3);
    }
    CYTEXYR_CHECK(allFive);

    // Nested submission runs inline instead of deadlocking.
    std::atomic<int> nested{0};
    pool.parallelFor(16, [&](std::uint32_t) {
        pool.parallelFor(4, [&](std::uint32_t) { nested.fetch_add(1); });
    });
    CYTEXYR_CHECK(nested.load() == 64);

    // Exceptions propagate after the batch completed.
    bool caught = false;
    try {
        pool.parallelFor(100, [](std::uint32_t i) {
            if (i == 42) {
                throw std::runtime_error("boom");
            }
        });
    } catch (const std::runtime_error&) {
        caught = true;
    }
    CYTEXYR_CHECK(caught);

    // parallelForRange covers every item exactly once, serial == pool.
    std::vector<std::uint32_t> a(1000, 0), b(1000, 0);
    parallelForRange(nullptr, 1000, 64, [&](std::uint32_t s, std::uint32_t e) {
        for (std::uint32_t i = s; i < e; ++i) {
            a[i] = i * 2654435761u;
        }
    });
    parallelForRange(&pool, 1000, 7, [&](std::uint32_t s, std::uint32_t e) {
        for (std::uint32_t i = s; i < e; ++i) {
            b[i] = i * 2654435761u;
        }
    });
    CYTEXYR_CHECK(a == b);

    SerialJobSystem serial;
    CYTEXYR_CHECK(serial.concurrency() == 1);
    ThreadPoolJobSystem single(1);
    CYTEXYR_CHECK(single.concurrency() == 1);
    int seq = 0;
    single.parallelFor(10, [&](std::uint32_t i) { seq += static_cast<int>(i); });
    CYTEXYR_CHECK(seq == 45);
}

// Batches of different sizes in quick succession: a worker that wakes up after the end of its batch
// must not take part in the next one with a stale index (a task run twice, then an endless wait).
void testJobSystemShortBatches() {
    std::atomic<std::uint64_t> batches{0};
    std::atomic<bool> over{false};
    std::thread watchdog([&] { // a hang would block the whole suite: report it instead
        std::uint64_t last = 0;
        auto since = std::chrono::steady_clock::now();
        while (!over.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            const std::uint64_t now = batches.load();
            if (now != last) {
                last = now;
                since = std::chrono::steady_clock::now();
            } else if (std::chrono::steady_clock::now() - since > std::chrono::seconds(20)) {
                std::printf("[FAIL] parallelFor never returned (batch %llu)\n", static_cast<unsigned long long>(now));
                std::fflush(stdout);
                std::_Exit(1);
            }
        }
    });
    bool once = true;
    for (std::uint32_t threads : {8u, 16u, 24u}) {
        ThreadPoolJobSystem pool(threads);
        std::vector<std::atomic<std::uint32_t>> hits(60);
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(700);
        for (std::uint32_t round = 0; std::chrono::steady_clock::now() < end; ++round) {
            const std::uint32_t count = round % 2 == 0 ? 2u : 60u;
            pool.parallelFor(count, [&](std::uint32_t i) { hits[i].fetch_add(1, std::memory_order_relaxed); });
            for (std::uint32_t i = 0; i < 60; ++i) {
                once = once && hits[i].exchange(0, std::memory_order_relaxed) == (i < count ? 1u : 0u);
            }
            batches.fetch_add(1);
        }
    }
    over.store(true);
    watchdog.join();
    std::printf("  %llu short batches on 8 / 16 / 24 threads\n", static_cast<unsigned long long>(batches.load()));
    CYTEXYR_CHECK(once);
}

} // namespace

int main() {
    testVersion();
    testBlockSizes();
    testFormatMappings();
    testSharedSvtPacking();
    testXxh64();
    testHalf();
    testCpuDispatch();
    testJobSystem();
    testJobSystemShortBatches();
    return cytexyr::test::finish("cytexyr_contracts");
}
