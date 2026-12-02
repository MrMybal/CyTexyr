// Reproducible CyTexyr benchmarks: block encoding throughput (MPix/s, 1 thread vs all threads),
// Kaiser mip generation per SIMD backend, sRGB transfer throughput, `.cytex` open + MipTail read
// latency, SVT page-table update cost. Prints a Markdown table (paste into docs/Validation.md).

#include "cytexyr/CyTexyr.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <vector>

using namespace cytexyr;
using Clock = std::chrono::steady_clock;

namespace {

double seconds(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double>(b - a).count();
}

Image makeImage(std::uint32_t w, std::uint32_t h, TextureUsage usage) {
    ImageDesc d;
    d.width = w;
    d.height = h;
    d.format = PixelFormat::rgba32Float;
    d.colorSpace = usage == TextureUsage::hdrEnvironment ? ColorSpace::linear
                   : usage == TextureUsage::albedo       ? ColorSpace::srgb
                                                         : ColorSpace::data;
    d.usage = usage;
    Image img(d);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            float* p = img.pixelsF() + (static_cast<std::size_t>(y) * w + x) * 4;
            const float u = static_cast<float>(x) / static_cast<float>(w);
            const float v = static_cast<float>(y) / static_cast<float>(h);
            const float s = 0.5f + 0.5f * std::sin(u * 37.0f) * std::cos(v * 23.0f);
            if (usage == TextureUsage::hdrEnvironment) {
                p[0] = std::exp2(-4.0f + 10.0f * s);
                p[1] = std::exp2(-4.0f + 9.0f * v);
                p[2] = std::exp2(-3.0f + 8.0f * u);
            } else {
                p[0] = s;
                p[1] = 0.3f + 0.6f * v;
                p[2] = 0.2f + 0.7f * u * s;
            }
            p[3] = 1.0f;
        }
    }
    return img;
}

void benchEncode(const char* label, const Image& img, PixelFormat f, EncodeQuality q, IJobSystem* pool) {
    std::vector<std::uint8_t> out;
    double best1 = 1e9;
    double bestN = 1e9;
    for (int rep = 0; rep < 2; ++rep) {
        BlockEncodeSettings s;
        s.quality = q;
        auto t0 = Clock::now();
        (void)encodeSurface(img.pixelsF(), img.width(), img.height(), f, s, out);
        auto t1 = Clock::now();
        s.jobs = pool;
        (void)encodeSurface(img.pixelsF(), img.width(), img.height(), f, s, out);
        auto t2 = Clock::now();
        best1 = std::min(best1, seconds(t0, t1));
        bestN = std::min(bestN, seconds(t1, t2));
    }
    const double mpix = static_cast<double>(img.width()) * img.height() / 1e6;
    std::printf("| encode %-26s | %8.2f MPix/s | %8.2f MPix/s |\n", label, mpix / best1, mpix / bestN);
}

} // namespace

int main() {
    const std::uint32_t threads = std::max(1u, std::thread::hardware_concurrency());
    ThreadPoolJobSystem pool(threads);
    std::printf("CyTexyr %s measurements - best SIMD backend: %s, %u threads\n\n", versionString(),
                backendName(resolveBackend()), threads);
    std::printf("| Benchmark | 1 thread | %u threads |\n| --- | --- | --- |\n", threads);
    const Image albedo = makeImage(1024, 1024, TextureUsage::albedo);
    const Image normal = makeImage(1024, 1024, TextureUsage::normalMap);
    const Image hdr = makeImage(1024, 512, TextureUsage::hdrEnvironment);
    benchEncode("BC1 (normal, 1024^2)", albedo, PixelFormat::bc1RgbaSrgb, EncodeQuality::normal, &pool);
    benchEncode("BC4 (normal, 1024^2)", albedo, PixelFormat::bc4Unorm, EncodeQuality::normal, &pool);
    benchEncode("BC5 (normal, 1024^2)", normal, PixelFormat::bc5Unorm, EncodeQuality::normal, &pool);
    benchEncode("BC6H (normal, 1024x512)", hdr, PixelFormat::bc6hUfloat, EncodeQuality::normal, &pool);
    benchEncode("BC7 (fast, 1024^2)", albedo, PixelFormat::bc7Srgb, EncodeQuality::fast, &pool);
    benchEncode("BC7 (normal, 1024^2)", albedo, PixelFormat::bc7Srgb, EncodeQuality::normal, &pool);
    if (isAstcEncoderAvailable()) {
        benchEncode("ASTC 4x4 (normal, 1024^2)", albedo, PixelFormat::astc4x4Srgb, EncodeQuality::normal, &pool);
    }

    std::printf("\n| Mip chain Kaiser 2048^2 RGBA32F (linear) | backend | MPix/s (level 0 texels) |\n| --- | --- | --- |\n");
    Image big = makeImage(2048, 2048, TextureUsage::generic);
    for (CpuBackend b : {CpuBackend::scalar, CpuBackend::sse2, CpuBackend::avx2, CpuBackend::avx512, CpuBackend::neon,
                         CpuBackend::sve}) {
        if (!isBackendAvailable(b)) {
            continue;
        }
        for (IJobSystem* js : {static_cast<IJobSystem*>(nullptr), static_cast<IJobSystem*>(&pool)}) {
            double best = 1e9;
            for (int rep = 0; rep < 2; ++rep) {
                Image img = big;
                MipSettings s;
                s.backend = b;
                s.jobs = js;
                auto t0 = Clock::now();
                (void)generateMipmaps(img, s);
                best = std::min(best, seconds(t0, Clock::now()));
            }
            std::printf("| mipmaps %s | %s | %.1f |\n", js == nullptr ? "1 thread" : "all threads", backendName(b),
                        2048.0 * 2048.0 / 1e6 / best);
        }
    }

    std::printf("\n| sRGB decode, 16 MPix RGBA32F | backend | GB/s |\n| --- | --- | --- |\n");
    std::vector<float> px(16u << 22);
    for (std::size_t i = 0; i < px.size(); ++i) {
        px[i] = static_cast<float>(i % 1000) / 1000.0f;
    }
    for (CpuBackend b : {CpuBackend::scalar, CpuBackend::sse2, CpuBackend::avx2, CpuBackend::avx512, CpuBackend::neon,
                         CpuBackend::sve}) {
        if (!isBackendAvailable(b)) {
            continue;
        }
        auto t0 = Clock::now();
        decodeTransfer(px.data(), px.size() / 4, TransferFunction::srgb, b);
        const double s = seconds(t0, Clock::now());
        std::printf("| srgb -> linear | %s | %.2f |\n", backendName(b), static_cast<double>(px.size()) * 4 / 1e9 / s);
    }

    // .cytex streaming latency (file on disk).
    TexCookSettings cs;
    cs.format = PixelFormat::bc1RgbaSrgb;
    cs.quality = EncodeQuality::fast;
    cs.jobs = &pool;
    std::vector<std::uint8_t> file;
    (void)cookToCytex(makeImage(4096, 4096, TextureUsage::albedo), cs, file);
    const auto path = std::filesystem::temp_directory_path() / "cytexyr_measure_4k.cytex";
    (void)writeFileBytes(path, file);
    double bestOpen = 1e9;
    double bestTail = 1e9;
    double bestMip0 = 1e9;
    std::uint64_t tailBytes = 0;
    for (int rep = 0; rep < 5; ++rep) {
        std::unique_ptr<FileReadSource> src;
        auto t0 = Clock::now();
        (void)FileReadSource::open(path, src);
        CytexReader reader;
        (void)reader.open(*src);
        auto t1 = Clock::now();
        std::vector<std::uint8_t> tail;
        (void)reader.readMipTail(tail);
        auto t2 = Clock::now();
        std::vector<std::uint8_t> mip0;
        (void)reader.readMip(0, 0, mip0);
        auto t3 = Clock::now();
        tailBytes = tail.size();
        bestOpen = std::min(bestOpen, seconds(t0, t1));
        bestTail = std::min(bestTail, seconds(t1, t2));
        bestMip0 = std::min(bestMip0, seconds(t2, t3));
    }
    std::printf("\n| .cytex 4096^2 BC1 (%.1f MiB) | time |\n| --- | --- |\n", static_cast<double>(file.size()) / 1048576.0);
    std::printf("| open (header + directory, 2 reads) | %.1f us |\n", bestOpen * 1e6);
    std::printf("| read MipTail (%llu bytes, 1 read) | %.1f us |\n", static_cast<unsigned long long>(tailBytes), bestTail * 1e6);
    std::printf("| read mip 0 (8 MiB, 1 read) | %.1f us |\n", bestMip0 * 1e6);
    std::filesystem::remove(path);

    // SVT page-table update cost: 16K virtual texture (128 tiles), 4096-entry feedback.
    TextureAsset a;
    a.width = a.height = 16384;
    a.mipCount = 15;
    a.mipTailFirstLevel = 7;
    a.format = PixelFormat::bc7Unorm;
    a.svtTileSize = 128;
    a.svtBorder = 4;
    a.flags = kCytexFlagSvt;
    for (std::uint32_t m = 0; m < 7; ++m) {
        const std::uint32_t n = gpu::svtTileCount(mipExtent(16384, m), 128);
        for (std::uint32_t y = 0; y < n; ++y) {
            for (std::uint32_t x = 0; x < n; ++x) {
                CytexSvtTileEntry e;
                e.mip = static_cast<std::uint16_t>(m);
                e.tileX = static_cast<std::uint16_t>(x);
                e.tileY = static_cast<std::uint16_t>(y);
                a.tiles.push_back(e);
            }
        }
    }
    SvtPageTable pt;
    SvtPageTableConfig pc;
    pc.physicalTilesX = pc.physicalTilesY = 32;
    pc.maxRequestsPerUpdate = 64;
    (void)pt.init(a, pc);
    std::vector<std::uint32_t> words(4096);
    std::vector<SvtTileRequest> req;
    double total = 0.0;
    const int frames = 30;
    for (int f = 0; f < frames; ++f) {
        pt.beginFrame();
        for (std::size_t i = 0; i < words.size(); ++i) {
            const std::uint32_t tx = static_cast<std::uint32_t>((i * 7 + static_cast<std::size_t>(f) * 3) % 128);
            const std::uint32_t ty = static_cast<std::uint32_t>((i / 64 + static_cast<std::size_t>(f)) % 128);
            words[i] = gpu::svtPackFeedback(tx, ty, static_cast<std::uint32_t>(i % 3), 0);
        }
        auto t0 = Clock::now();
        pt.addFeedback(words);
        pt.update(req);
        for (const SvtTileRequest& r : req) {
            pt.onTileLoaded(r);
        }
        total += seconds(t0, Clock::now());
    }
    std::printf("\n| SVT 16384^2, 21845 pages, 1024 slots | per frame |\n| --- | --- |\n");
    std::printf("| feedback (4096 words) + update + 64 loads | %.1f us |\n", total / frames * 1e6);
    std::printf("\nresident tiles %u, evictions %llu\n", pt.residentTileCount(),
                static_cast<unsigned long long>(pt.evictionCount()));
    return 0;
}
