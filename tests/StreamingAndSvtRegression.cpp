// Jalon 4: mip streaming (MipTail-only load without touching mip 0, exact single-mip range reads,
// budgeted MipStreamer), SVT baking (128/256 tiles + 4/8 texel borders, border integrity), SVT
// `.cytex` I/O and the SvtPageTable (feedback, coarse-first requests, LRU, page entries and the
// CPU mirror of the shader translation, validated against a simulated physical cache).

#include "cytexyr/CyTexyr.h"
#include "cytexyr/cook/SvtBaker.h"
#include "TestHarness.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <new>
#include <random>
#include <utility>
#include <vector>

using namespace cytexyr;

namespace {

std::atomic<std::size_t> gLargestAllocation{0};

} // namespace

// Replaced to see what a lying file makes the readers allocate.
void* operator new(std::size_t size) {
    std::size_t largest = gLargestAllocation.load();
    while (size > largest && !gLargestAllocation.compare_exchange_weak(largest, size)) {
    }
    if (void* p = std::malloc(size == 0 ? 1 : size)) {
        return p;
    }
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {

Image makeSource(const ImageDesc& desc) {
    Image image(desc);
    for (std::uint32_t layer = 0; layer < image.layers(); ++layer) {
        std::uint32_t value = layer * 31;
        for (std::uint8_t& byte : image.data(layer)) {
            byte = static_cast<std::uint8_t>(value += 7);
        }
    }
    return image;
}

Image makeAlbedo(std::uint32_t w, std::uint32_t h, std::uint32_t seed) {
    ImageDesc d;
    d.width = w;
    d.height = h;
    d.format = PixelFormat::rgba32Float;
    d.colorSpace = ColorSpace::srgb;
    d.usage = TextureUsage::albedo;
    Image img(d);
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> n(-0.04f, 0.04f);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            float* p = img.pixelsF() + (static_cast<std::size_t>(y) * w + x) * 4;
            const float u = static_cast<float>(x) / static_cast<float>(w);
            const float v = static_cast<float>(y) / static_cast<float>(h);
            p[0] = std::clamp(0.2f + 0.6f * u + n(rng), 0.0f, 1.0f);
            p[1] = std::clamp(0.3f + 0.5f * v + n(rng), 0.0f, 1.0f);
            p[2] = std::clamp(0.5f + 0.4f * std::sin(u * 17.0f + v * 9.0f), 0.0f, 1.0f);
            p[3] = 1.0f;
        }
    }
    return img;
}

void testMipTailStreaming() {
    TexCookSettings s;
    s.format = PixelFormat::bc1RgbaSrgb;
    s.quality = EncodeQuality::fast;
    std::vector<std::uint8_t> file;
    CYTEXYR_CHECK(cookToCytex(makeAlbedo(2048, 1024, 1), s, file).ok());
    MemoryReadSource mem(file.data(), file.size());
    CountingReadSource counting(mem);
    CytexReader reader;
    CYTEXYR_CHECK(reader.open(counting).ok());
    const TextureAsset& a = reader.asset();
    std::vector<std::uint8_t> tail;
    CYTEXYR_CHECK(reader.readMipTail(tail).ok());
    // Header + directory + mip tail: 3 requests, a few KiB, never past the end of the tail.
    const std::uint64_t mip0Offset = a.mipEntry(0, 0).offset;
    std::printf("  mip tail load: %llu calls, %llu bytes of %zu (mip 0 starts at %llu)\n",
                static_cast<unsigned long long>(counting.readCalls()),
                static_cast<unsigned long long>(counting.bytesRead()), file.size(),
                static_cast<unsigned long long>(mip0Offset));
    CYTEXYR_CHECK(counting.readCalls() == 3);
    CYTEXYR_CHECK(counting.highWaterMark() == a.mipTailOffset + a.mipTailSize);
    CYTEXYR_CHECK(counting.highWaterMark() <= mip0Offset);
    CYTEXYR_CHECK(counting.bytesRead() * 50 < file.size());
    CYTEXYR_CHECK(a.mipTailFirstLevel == 5); // 64x32
    // One mip = one exact request.
    for (std::uint32_t m : {0u, 2u, 4u}) {
        counting.resetCounters();
        std::vector<std::uint8_t> mip;
        CYTEXYR_CHECK(reader.readMip(0, m, mip).ok());
        CYTEXYR_CHECK(counting.readCalls() == 1);
        CYTEXYR_CHECK(counting.bytesRead() == surfaceByteSize(PixelFormat::bc1RgbaSrgb, 2048u >> m, 1024u >> m));
    }
}

void testMipStreamer() {
    // Three textures with different sizes; budget holds tails + a few detail levels.
    TexCookSettings s;
    s.format = PixelFormat::bc1RgbaUnorm;
    s.quality = EncodeQuality::fast;
    std::vector<std::vector<std::uint8_t>> files(3);
    std::vector<TextureAsset> assets(3);
    const std::uint32_t sizes[3] = {1024, 512, 256};
    for (int i = 0; i < 3; ++i) {
        CYTEXYR_CHECK(cookToCytex(makeAlbedo(sizes[i], sizes[i], 10u + static_cast<std::uint32_t>(i)), s, files[i]).ok());
        MemoryReadSource src(files[i].data(), files[i].size());
        CYTEXYR_CHECK(readCytexAsset(src, assets[i]).ok());
    }
    MipStreamerConfig cfg;
    cfg.budgetBytes = 768 * 1024; // 768 KiB
    cfg.maxLoadsPerUpdate = 2;
    MipStreamer streamer(cfg);
    StreamHandle h[3];
    std::uint64_t tails = 0;
    for (int i = 0; i < 3; ++i) {
        h[i] = streamer.addTexture(assets[i]);
        CYTEXYR_CHECK(streamer.residentFirstMip(h[i]) == assets[i].mipTailFirstLevel);
        for (std::uint32_t m = assets[i].mipTailFirstLevel; m < assets[i].mipCount; ++m) {
            tails += assets[i].mipEntry(0, m).rawSize;
        }
    }
    CYTEXYR_CHECK(streamer.residentBytes() == tails);
    CYTEXYR_CHECK_NEAR(MipStreamer::computeDesiredMip(1024, 1024, 256.0f, 256.0f), 2.0, 1e-6);
    CYTEXYR_CHECK(MipStreamer::computeDesiredMip(1024, 1024, 4096.0f, 4096.0f) == 0.0f);

    streamer.setDesiredMip(h[0], 0.0f, 1.0f);
    streamer.setDesiredMip(h[1], 0.0f, 2.0f); // most important
    streamer.setDesiredMip(h[2], 1.4f, 1.0f); // -> mip 1
    std::vector<MipLoadRequest> loads;
    std::vector<MipEviction> evictions;
    std::map<StreamHandle, std::vector<std::uint32_t>> order;
    bool budgetOk = true;
    bool rangesOk = true;
    for (int iter = 0; iter < 64; ++iter) {
        streamer.update(loads, evictions);
        budgetOk = budgetOk && streamer.residentBytes() + streamer.pendingBytes() <= cfg.budgetBytes;
        for (const MipLoadRequest& r : loads) {
            order[r.texture].push_back(r.mip);
            const TextureAsset& a = assets[r.texture];
            rangesOk = rangesOk && r.ranges.size() == 1 && r.ranges[0].offset == a.mipEntry(0, r.mip).offset &&
                       r.ranges[0].size == a.mipEntry(0, r.mip).storedSize;
            streamer.onMipLoaded(r.texture, r.mip);
        }
        budgetOk = budgetOk && streamer.residentBytes() <= cfg.budgetBytes;
        if (loads.empty() && evictions.empty()) {
            break;
        }
    }
    CYTEXYR_CHECK(budgetOk);
    CYTEXYR_CHECK(rangesOk);
    // Coarse to fine, one level at a time.
    for (const auto& [tex, mips] : order) {
        for (std::size_t i = 1; i < mips.size(); ++i) {
            CYTEXYR_CHECK(mips[i] + 1 == mips[i - 1]);
        }
    }
    CYTEXYR_CHECK(streamer.residentFirstMip(h[1]) == 0); // high priority got everything
    CYTEXYR_CHECK(streamer.residentFirstMip(h[2]) == 1);
    // 1024^2 BC1 full chain (~683 KiB) + the 512^2 chain (~171 KiB) exceed 768 KiB: the
    // lower-priority texture cannot reach mip 0.
    CYTEXYR_CHECK(streamer.residentFirstMip(h[0]) >= 1);
    std::printf("  streamer: resident %llu / %llu bytes, mips: %u %u %u\n",
                static_cast<unsigned long long>(streamer.residentBytes()),
                static_cast<unsigned long long>(cfg.budgetBytes), streamer.residentFirstMip(h[0]),
                streamer.residentFirstMip(h[1]), streamer.residentFirstMip(h[2]));

    // Moving away: detail is released, tails stay.
    streamer.setDesiredMip(h[1], 20.0f, 2.0f);
    streamer.update(loads, evictions);
    CYTEXYR_CHECK(!evictions.empty());
    CYTEXYR_CHECK(streamer.residentFirstMip(h[1]) == assets[1].mipTailFirstLevel);
    for (const MipEviction& e : evictions) {
        CYTEXYR_CHECK(e.mip < assets[e.texture].mipTailFirstLevel);
    }
    // Removing all textures returns to zero.
    for (StreamHandle x : h) {
        streamer.removeTexture(x);
    }
    CYTEXYR_CHECK(streamer.residentBytes() == 0 && streamer.pendingBytes() == 0);
}

/// Directory of a square BC7 texture, without any file behind it.
TextureAsset plannedAsset(std::uint32_t size, std::uint32_t tail) {
    TextureAsset a;
    a.width = a.height = size;
    a.mipCount = fullMipCount(size, size);
    a.format = PixelFormat::bc7Unorm;
    a.mipTailFirstLevel = tail;
    for (std::uint32_t m = 0; m < a.mipCount; ++m) {
        CytexMipEntry e;
        e.mip = static_cast<std::uint16_t>(m);
        e.width = e.height = mipExtent(size, m);
        e.rawSize = e.storedSize = surfaceByteSize(a.format, e.width, e.height);
        a.mips.push_back(e);
    }
    return a;
}

// An important texture whose next mip cannot fit must not cost the others their detail: they were
// evicted for nothing, then loaded and evicted again at every frame.
void testMipStreamerDoesNotThrash() {
    MipStreamerConfig cfg;
    cfg.budgetBytes = 10ull << 20;
    MipStreamer streamer(cfg);
    const StreamHandle big = streamer.addTexture(plannedAsset(8192, 7));
    streamer.setDesiredMip(big, 0.0f, 2.0f);
    std::vector<StreamHandle> small;
    for (int i = 0; i < 6; ++i) {
        small.push_back(streamer.addTexture(plannedAsset(1024, 4)));
        streamer.setDesiredMip(small.back(), 0.0f, 1.0f);
    }
    std::vector<MipLoadRequest> loads;
    std::vector<MipEviction> evictions;
    std::size_t lateLoads = 0;
    std::size_t lateEvictions = 0;
    for (int frame = 0; frame < 200; ++frame) {
        streamer.update(loads, evictions);
        CYTEXYR_CHECK(streamer.residentBytes() + streamer.pendingBytes() <= cfg.budgetBytes);
        for (const MipLoadRequest& r : loads) {
            streamer.onMipLoaded(r.texture, r.mip);
        }
        if (frame >= 100) {
            lateLoads += loads.size();
            lateEvictions += evictions.size();
        }
    }
    std::printf("  still scene, frames 100-199: %zu loads, %zu evictions; big texture at mip %u\n", lateLoads, lateEvictions,
                streamer.residentFirstMip(big));
    CYTEXYR_CHECK(lateLoads == 0 && lateEvictions == 0);
    // The big texture took what it could (2048 + 1024 + 512 + 256 + tail), the others share the rest.
    CYTEXYR_CHECK(streamer.residentFirstMip(big) == 2);
    std::size_t detailed = 0;
    for (StreamHandle h : small) {
        detailed += streamer.residentFirstMip(h) < 4 ? 1u : 0u;
    }
    CYTEXYR_CHECK(detailed == small.size());

    // Room that suffices is still taken from the less important ones, and no more than needed.
    streamer.setBudget(24ull << 20);
    std::uint64_t evicted = 0;
    for (int frame = 0; frame < 8; ++frame) {
        streamer.update(loads, evictions);
        for (const MipEviction& e : evictions) {
            CYTEXYR_CHECK(e.texture != big);
            evicted += e.gpuBytes;
        }
        for (const MipLoadRequest& r : loads) {
            streamer.onMipLoaded(r.texture, r.mip);
        }
        CYTEXYR_CHECK(streamer.residentBytes() <= streamer.budgetBytes());
    }
    CYTEXYR_CHECK(streamer.residentFirstMip(big) == 1);
    CYTEXYR_CHECK(evicted > 0 && streamer.residentBytes() + (4ull << 20) > streamer.budgetBytes());
}

// A desired level that hovers around an integer must not release a mip and read it again each time,
// yet the mips kept for that are the first to leave when memory is needed.
void testMipStreamerReleaseMargin() {
    std::vector<MipLoadRequest> loads;
    std::vector<MipEviction> evictions;
    const auto step = [&](MipStreamer& streamer) {
        std::uint64_t read = 0;
        streamer.update(loads, evictions);
        for (const MipLoadRequest& r : loads) {
            read += r.gpuBytes;
            streamer.onMipLoaded(r.texture, r.mip);
        }
        return read;
    };
    {
        MipStreamer streamer; // 256 MiB for one texture of 21 MiB
        const StreamHandle h = streamer.addTexture(plannedAsset(4096, 6));
        std::uint64_t read = 0;
        for (int frame = 0; frame < 200; ++frame) {
            streamer.setDesiredMip(h, ((frame / 10) & 1) != 0 ? 1.02f : 0.98f);
            const std::uint64_t bytes = step(streamer);
            read += frame >= 100 ? bytes : 0u;
        }
        std::printf("  desired level 0.98 <-> 1.02: %.0f MiB read again in 100 frames\n", static_cast<double>(read) / 1048576.0);
        CYTEXYR_CHECK(read == 0 && streamer.residentFirstMip(h) == 0);
        // Clearly coarser, or an integral level (the host has decided): released.
        streamer.setDesiredMip(h, 1.5f);
        CYTEXYR_CHECK(step(streamer) == 0 && streamer.residentFirstMip(h) == 1);
        streamer.setDesiredMip(h, 2.0f);
        CYTEXYR_CHECK(step(streamer) == 0 && streamer.residentFirstMip(h) == 2);
        // The margin keeps, it does not load.
        streamer.setDesiredMip(h, 1.02f);
        for (int i = 0; i < 4; ++i) {
            step(streamer);
        }
        CYTEXYR_CHECK(streamer.residentFirstMip(h) == 1);
        // Any float is a valid level.
        streamer.setDesiredMip(h, std::numeric_limits<float>::infinity());
        step(streamer);
        CYTEXYR_CHECK(streamer.residentFirstMip(h) == 6);
        streamer.setDesiredMip(h, std::numeric_limits<float>::quiet_NaN());
        streamer.setDesiredMip(h, -3.0f);
        for (int i = 0; i < 8; ++i) {
            step(streamer);
        }
        CYTEXYR_CHECK(streamer.residentFirstMip(h) == 0);
    }
    {
        // 1024 BC7: 1 MiB for mip 0, 1.33 MiB in all. Room for one and a half.
        MipStreamerConfig cfg;
        cfg.budgetBytes = 2ull << 20;
        MipStreamer streamer(cfg);
        const StreamHandle a = streamer.addTexture(plannedAsset(1024, 4));
        const StreamHandle b = streamer.addTexture(plannedAsset(1024, 4));
        streamer.setDesiredMip(a, 0.9f, 2.0f);
        streamer.setDesiredMip(b, 5.0f, 1.0f);
        for (int i = 0; i < 6; ++i) {
            step(streamer);
        }
        CYTEXYR_CHECK(streamer.residentFirstMip(a) == 0);
        streamer.setDesiredMip(a, 1.1f, 2.0f);
        step(streamer);
        CYTEXYR_CHECK(streamer.residentFirstMip(a) == 0); // nobody needs its memory
        streamer.setDesiredMip(b, 0.0f, 1.0f);            // less important, but it does want its mip 0
        for (int i = 0; i < 6; ++i) {
            step(streamer);
            CYTEXYR_CHECK(streamer.residentBytes() <= cfg.budgetBytes);
        }
        CYTEXYR_CHECK(streamer.residentFirstMip(a) == 1 && streamer.residentFirstMip(b) == 0);
        // A lower budget takes back what is only kept by the margin.
        streamer.setDesiredMip(b, 1.1f, 1.0f);
        step(streamer);
        CYTEXYR_CHECK(streamer.residentFirstMip(b) == 0);
        streamer.setBudget(1ull << 20);
        step(streamer);
        CYTEXYR_CHECK(streamer.residentFirstMip(b) == 1 && streamer.residentFirstMip(a) == 1);
        // Without margin, a mip leaves as soon as it is not wanted.
        cfg.releaseMargin = 0.0f;
        MipStreamer strict(cfg);
        const StreamHandle c = strict.addTexture(plannedAsset(1024, 4));
        strict.setDesiredMip(c, 0.98f);
        for (int i = 0; i < 6; ++i) {
            step(strict);
        }
        CYTEXYR_CHECK(strict.residentFirstMip(c) == 0);
        strict.setDesiredMip(c, 1.02f);
        step(strict);
        CYTEXYR_CHECK(strict.residentFirstMip(c) == 1);
    }
}

// The end of a read asked for a removed texture must not count for the one that came after it: that
// one was reported resident down to a mip nobody uploaded, and the mip was never asked for again.
void testMipStreamerLateLoads() {
    std::vector<MipLoadRequest> loads;
    std::vector<MipEviction> evictions;
    for (bool success : {true, false}) {
        MipStreamer streamer;
        const StreamHandle first = streamer.addTexture(plannedAsset(1024, 4));
        streamer.setDesiredMip(first, 0.0f);
        streamer.update(loads, evictions);
        CYTEXYR_CHECK(loads.size() == 1 && loads[0].texture == first && loads[0].mip == 3);
        streamer.removeTexture(first); // its read is still running
        CYTEXYR_CHECK(streamer.residentBytes() == 0 && streamer.pendingBytes() == 0);
        const StreamHandle second = streamer.addTexture(plannedAsset(1024, 4));
        streamer.setDesiredMip(second, 0.0f);
        streamer.update(loads, evictions);
        CYTEXYR_CHECK(loads.size() == 1 && loads[0].texture == second && loads[0].mip == 3);
        const std::uint64_t resident = streamer.residentBytes();
        if (success) {
            streamer.onMipLoaded(first, 3);
        } else {
            streamer.onMipLoadFailed(first, 3);
        }
        CYTEXYR_CHECK(streamer.residentFirstMip(second) == 4 && streamer.isLoadPending(second));
        CYTEXYR_CHECK(streamer.residentBytes() == resident && streamer.pendingBytes() == loads[0].gpuBytes);
        streamer.onMipLoaded(second, 3);
        CYTEXYR_CHECK(streamer.residentFirstMip(second) == 3 && !streamer.isLoadPending(second));
        // Once the late read is reported the handle serves again: handles stay small and dense.
        const StreamHandle third = streamer.addTexture(plannedAsset(256, 2));
        CYTEXYR_CHECK(third == first && streamer.residentFirstMip(third) == 2);
        streamer.onMipLoaded(third, 1); // never asked for
        CYTEXYR_CHECK(streamer.residentFirstMip(third) == 2);
        // Without a read in flight, a handle is reused at once.
        streamer.removeTexture(second);
        CYTEXYR_CHECK(streamer.addTexture(plannedAsset(256, 2)) == second);
    }
}

/// Directory of an SVT texture, without any file behind it.
TextureAsset plannedSvtAsset(std::uint32_t w, std::uint32_t h, std::uint32_t tileSize, std::uint32_t border = 4) {
    TextureAsset a;
    a.width = w;
    a.height = h;
    a.mipCount = fullMipCount(w, h);
    a.format = PixelFormat::bc7Unorm;
    a.svtTileSize = tileSize;
    a.svtBorder = border;
    while (std::max(mipExtent(w, a.mipTailFirstLevel), mipExtent(h, a.mipTailFirstLevel)) > tileSize) {
        ++a.mipTailFirstLevel;
    }
    for (std::uint32_t m = 0; m < a.mipTailFirstLevel; ++m) {
        for (std::uint32_t y = 0; y < (mipExtent(h, m) + tileSize - 1) / tileSize; ++y) {
            for (std::uint32_t x = 0; x < (mipExtent(w, m) + tileSize - 1) / tileSize; ++x) {
                CytexSvtTileEntry e;
                e.mip = static_cast<std::uint16_t>(m);
                e.tileX = static_cast<std::uint16_t>(x);
                e.tileY = static_cast<std::uint16_t>(y);
                e.offset = a.tiles.size() * 4096;
                e.storedSize = e.rawSize = 4096;
                a.tiles.push_back(e);
            }
        }
    }
    return a;
}

// Same with a page table: a request of the texture it served before (same size, so same tiles,
// slots and offsets) must not mark a tile of the new one resident.
void testSvtPageTableLateLoads() {
    const TextureAsset asset = plannedSvtAsset(1024, 1024, 128);
    const TextureAsset smaller = plannedSvtAsset(256, 256, 128);
    std::vector<SvtTileRequest> stale;
    std::vector<SvtTileRequest> fresh;
    SvtPageTable table;
    CYTEXYR_CHECK(table.init(asset).ok());
    table.beginFrame();
    table.requestTile(0, 7, 7);
    table.update(stale);
    CYTEXYR_CHECK(stale.size() == 3);
    // Another texture in the same object, or in a new object that takes its place.
    SvtPageTable other;
    for (SvtPageTable* reused : {&table, &other}) {
        CYTEXYR_CHECK(reused->init(asset).ok());
        reused->beginFrame();
        reused->requestTile(0, 7, 7);
        reused->update(fresh);
        CYTEXYR_CHECK(fresh.size() == 3);
        for (const SvtTileRequest& r : stale) {
            reused->onTileLoaded(r);
        }
        CYTEXYR_CHECK(reused->residentTileCount() == 0 && !reused->isResident(0, 7, 7));
        for (const SvtTileRequest& r : stale) {
            reused->onTileLoadFailed(r);
        }
        for (const SvtTileRequest& r : fresh) {
            reused->onTileLoaded(r);
        }
        CYTEXYR_CHECK(reused->residentTileCount() == 3 && reused->isResident(0, 7, 7));
    }
    // A smaller texture has no such tile at all.
    CYTEXYR_CHECK(table.init(smaller).ok());
    for (SvtTileRequest r : stale) {
        table.onTileLoaded(r);
        table.onTileLoadFailed(r);
        r.tileX = r.tileY = 0xFFFFFFu;
        table.onTileLoaded(r);
        table.onTileLoadFailed(r);
    }
    CYTEXYR_CHECK(table.residentTileCount() == 0);
    // A host that rebuilds the request from the tile coordinates alone is still served.
    table.beginFrame();
    table.requestTile(0, 1, 1);
    table.update(fresh);
    CYTEXYR_CHECK(fresh.size() == 1);
    SvtTileRequest rebuilt;
    rebuilt.mip = fresh[0].mip;
    rebuilt.tileX = fresh[0].tileX;
    rebuilt.tileY = fresh[0].tileY;
    table.onTileLoaded(rebuilt);
    CYTEXYR_CHECK(table.isResident(0, 1, 1));
}

void testSvtBakeAndBorders() {
    for (std::uint32_t tile : {128u, 256u}) {
        for (std::uint32_t border : {4u, 8u}) {
            // Uncompressed RGBA8 tiles make border checks exact.
            TexCookSettings s;
            s.format = PixelFormat::rgba8Unorm;
            s.svtTileSize = tile;
            s.svtBorder = border;
            Image src = makeAlbedo(1000, 600, 3); // NPOT, partial edge tiles
            src.setUsage(TextureUsage::generic);
            CookedTexture cooked;
            CYTEXYR_CHECK(cookTexture(src, s, cooked).ok());
            const CytexSvtPayload& svt = cooked.svt;
            CYTEXYR_CHECK(svt.tileSize == tile && svt.border == border);
            CYTEXYR_CHECK(svt.tiledMipCount == svtTiledMipCount(1000, 600, cooked.image.mipLevels(), tile));
            const std::uint32_t payload = tile + 2 * border;
            std::size_t expectedTiles = 0;
            for (std::uint32_t m = 0; m < svt.tiledMipCount; ++m) {
                expectedTiles += static_cast<std::size_t>(gpu::svtTileCount(mipExtent(1000, m), tile)) *
                                 gpu::svtTileCount(mipExtent(600, m), tile);
            }
            CYTEXYR_CHECK(svt.tiles.size() == expectedTiles);
            int borderErrors = 0;
            for (const CytexSvtTileData& t : svt.tiles) {
                CYTEXYR_CHECK(t.bytes.size() == static_cast<std::size_t>(payload) * payload * 4);
                const Extent3D e = cooked.image.mipExtent(t.mip);
                const std::uint8_t* mip = cooked.image.data(0, t.mip).data();
                for (std::uint32_t py = 0; py < payload; ++py) {
                    for (std::uint32_t px = 0; px < payload; ++px) {
                        const long long vx = static_cast<long long>(t.tileX) * tile + px - border;
                        const long long vy = static_cast<long long>(t.tileY) * tile + py - border;
                        const auto sx = static_cast<std::uint32_t>(std::clamp<long long>(vx, 0, e.width - 1));
                        const auto sy = static_cast<std::uint32_t>(std::clamp<long long>(vy, 0, e.height - 1));
                        if (std::memcmp(t.bytes.data() + (static_cast<std::size_t>(py) * payload + px) * 4,
                                        mip + (static_cast<std::size_t>(sy) * e.width + sx) * 4, 4) != 0) {
                            ++borderErrors;
                        }
                    }
                }
            }
            CYTEXYR_CHECK(borderErrors == 0);
            // Neighboring tiles agree on the shared seam: the right border of tile x is the left
            // interior of tile x+1 (anisotropic filtering never sees a discontinuity).
            int seamErrors = 0;
            for (const CytexSvtTileData& a : svt.tiles) {
                for (const CytexSvtTileData& b : svt.tiles) {
                    if (b.mip != a.mip || b.tileY != a.tileY || b.tileX != a.tileX + 1) {
                        continue;
                    }
                    for (std::uint32_t y = 0; y < payload; ++y) {
                        for (std::uint32_t k = 0; k < border; ++k) {
                            const std::uint8_t* pa = a.bytes.data() + (static_cast<std::size_t>(y) * payload + border + tile + k) * 4;
                            const std::uint8_t* pb = b.bytes.data() + (static_cast<std::size_t>(y) * payload + border + k) * 4;
                            if (std::memcmp(pa, pb, 4) != 0) {
                                ++seamErrors;
                            }
                        }
                    }
                }
            }
            CYTEXYR_CHECK(seamErrors == 0);
        }
    }
    // Wrap mode borders come from the opposite edge.
    ImageDesc d;
    d.width = d.height = 512;
    d.format = PixelFormat::rgba32Float;
    d.colorSpace = ColorSpace::data;
    d.usage = TextureUsage::generic;
    Image chain = makeAlbedo(512, 512, 8);
    chain.setColorSpace(ColorSpace::data);
    CYTEXYR_CHECK(generateMipmaps(chain).ok());
    SvtBakeSettings ws;
    ws.wrapBorders = true;
    CytexSvtPayload wrapped;
    CYTEXYR_CHECK(bakeSvtTiles(chain, PixelFormat::rgba32Float, ws, wrapped).ok());
    const CytexSvtTileData& first = wrapped.tiles[0];
    const std::uint32_t payload = 136;
    float texel[4];
    std::memcpy(texel, first.bytes.data(), 16); // (-4, -4) -> (508, 508)
    CYTEXYR_CHECK(std::memcmp(texel, chain.pixelsF(0, 0) + (508 * 512 + 508) * 4, 16) == 0);
    (void)payload;
    // Invalid parameters.
    SvtBakeSettings bad;
    bad.tileSize = 100;
    CYTEXYR_CHECK(!bakeSvtTiles(chain, PixelFormat::rgba8Unorm, bad, wrapped).ok());
    bad.tileSize = 128;
    CYTEXYR_CHECK(bakeSvtTiles(chain, PixelFormat::astc6x6Unorm, bad, wrapped).code() == StatusCode::unsupported);
}

void testSvtCytex(std::vector<std::uint8_t>& fileOut, CookedTexture& cookedOut) {
    ThreadPoolJobSystem pool(8);
    TexCookSettings s;
    s.format = PixelFormat::bc7Srgb;
    s.quality = EncodeQuality::fast;
    s.svtTileSize = 128;
    s.svtBorder = 4;
    s.jobs = &pool;
    CYTEXYR_CHECK(cookTexture(makeAlbedo(1024, 1024, 5), s, cookedOut).ok());
    CYTEXYR_CHECK(writeCookedCytex(cookedOut, s, fileOut).ok());
    // Deterministic across thread counts.
    TexCookSettings serial = s;
    serial.jobs = nullptr;
    std::vector<std::uint8_t> serialFile;
    CYTEXYR_CHECK(cookToCytex(makeAlbedo(1024, 1024, 5), serial, serialFile).ok());
    CYTEXYR_CHECK(serialFile == fileOut);

    MemoryReadSource mem(fileOut.data(), fileOut.size());
    CountingReadSource counting(mem);
    CytexReader reader;
    CYTEXYR_CHECK(reader.open(counting).ok());
    const TextureAsset& a = reader.asset();
    CYTEXYR_CHECK(a.isSvt() && a.svtTileSize == 128 && a.svtBorder == 4 && a.svtTilePayloadSize() == 136);
    CYTEXYR_CHECK(a.svtTiledMipCount() == 3); // 1024, 512, 256 tiled; <= 128 in the tail
    CYTEXYR_CHECK(a.tiles.size() == 64 + 16 + 4);
    CYTEXYR_CHECK((a.mipEntry(0, 0).flags & kCytexEntryTiled) != 0 && a.mipEntry(0, 0).storedSize == 0);
    CYTEXYR_CHECK(reader.verifyContentHash().ok());
    const std::uint64_t tileBytes = surfaceByteSize(PixelFormat::bc7Srgb, 136, 136);
    for (std::uint32_t i = 0; i < a.tiles.size(); ++i) {
        CYTEXYR_CHECK(a.tiles[i].offset % kCytexPageAlignment == 0);
        CYTEXYR_CHECK(reader.findSvtTile(a.tiles[i].mip, 0, a.tiles[i].tileX, a.tiles[i].tileY) == i);
    }
    CYTEXYR_CHECK(reader.findSvtTile(0, 0, 8, 0) == 0xFFFFFFFFu);
    counting.resetCounters();
    std::vector<std::uint8_t> tileData;
    const std::uint32_t idx = reader.findSvtTile(1, 0, 2, 3);
    CYTEXYR_CHECK(reader.readSvtTile(idx, tileData).ok());
    CYTEXYR_CHECK(counting.readCalls() == 1 && counting.bytesRead() == tileBytes);
    const auto it = std::find_if(cookedOut.svt.tiles.begin(), cookedOut.svt.tiles.end(), [](const CytexSvtTileData& t) {
        return t.mip == 1 && t.tileX == 2 && t.tileY == 3;
    });
    CYTEXYR_CHECK(it != cookedOut.svt.tiles.end() && it->bytes == tileData);
    std::vector<std::uint8_t> mip0;
    CYTEXYR_CHECK(reader.readMip(0, 0, mip0).code() == StatusCode::invalidArgument);

    // Re-assembling tiled mips from their interiors reproduces the classic encoding bit for bit
    // (blocks are 4x4 aligned and independent).
    Image loaded;
    CYTEXYR_CHECK(loadImageFromMemory(fileOut, loaded).ok());
    CYTEXYR_CHECK(loaded.desc() == cookedOut.image.desc());
    bool same = true;
    for (std::uint32_t m = 0; m < loaded.mipLevels(); ++m) {
        same = same && std::memcmp(loaded.data(0, m).data(), cookedOut.image.data(0, m).data(), loaded.data(0, m).size()) == 0;
    }
    CYTEXYR_CHECK(same);
}

/// Forwards to a serial loop and keeps the size of every batch.
class RecordingJobSystem final : public IJobSystem {
public:
    void parallelFor(std::uint32_t taskCount, const std::function<void(std::uint32_t)>& task) override {
        batches.push_back(taskCount);
        for (std::uint32_t i = 0; i < taskCount; ++i) {
            task(i);
        }
    }
    [[nodiscard]] std::uint32_t concurrency() const noexcept override {
        return 1;
    }
    std::vector<std::uint32_t> batches;
};

// The tiled mips are encoded once, as tiles, and `CookedTexture::image` still holds every mip, byte
// for byte what a cook without SVT gives.
void testSvtCookEncodesOnce() {
    struct Case {
        PixelFormat format;
        std::uint32_t width, height;
        MipWrap wrap;
    };
    std::vector<Case> cases = {{PixelFormat::bc7Srgb, 1024, 1024, MipWrap::clamp}, {PixelFormat::bc1RgbaSrgb, 1024, 512, MipWrap::wrap},
                               {PixelFormat::bc7Unorm, 1003, 517, MipWrap::clamp}, {PixelFormat::bc1RgbaSrgb, 1003, 517, MipWrap::wrap},
                               {PixelFormat::rgba8Srgb, 700, 300, MipWrap::wrap}};
    if (isAstcEncoderAvailable()) {
        cases.push_back({PixelFormat::astc4x4Srgb, 515, 300, MipWrap::clamp});
        cases.push_back({PixelFormat::astc8x8Srgb, 515, 300, MipWrap::clamp});
    }
    for (const Case& c : cases) {
        const Image source = makeAlbedo(c.width, c.height, 21);
        TexCookSettings s;
        s.format = c.format;
        s.quality = EncodeQuality::fast;
        s.mips.wrap = c.wrap;
        RecordingJobSystem classicJobs;
        s.jobs = &classicJobs;
        CookedTexture classic;
        CYTEXYR_CHECK(cookTexture(source, s, classic).ok());
        s.svtTileSize = 128;
        s.svtBorder = pixelFormatInfo(c.format).blockWidth == 8 ? 8 : 4;
        RecordingJobSystem svtJobs;
        s.jobs = &svtJobs;
        CookedTexture tiled;
        CYTEXYR_CHECK(cookTexture(source, s, tiled).ok());
        bool same = classic.image.desc() == tiled.image.desc() && !tiled.svt.tiles.empty();
        for (std::uint32_t m = 0; same && m < classic.image.mipLevels(); ++m) {
            same = std::ranges::equal(classic.image.data(0, m), tiled.image.data(0, m));
        }
        CYTEXYR_CHECK(same);
        // The rows of blocks of a mip are one batch: those of mip 0 are no longer encoded as such,
        // unless wrapped borders fill its last, incomplete blocks with other texels.
        const PixelFormatInfo& info = pixelFormatInfo(c.format);
        if (info.compressed && info.family != BlockFamily::astc) {
            const std::uint32_t rows = blockCount(c.height, info.blockHeight);
            const bool reused = c.wrap == MipWrap::clamp || (c.width % 4 == 0 && c.height % 4 == 0);
            CYTEXYR_CHECK(std::ranges::count(classicJobs.batches, rows) == 1);
            CYTEXYR_CHECK(std::ranges::count(svtJobs.batches, rows) == (reused ? 0 : 1));
        }
    }
}

void testSvtPageTable() {
    // Uncompressed SVT so the physical cache can be simulated exactly on the CPU.
    TexCookSettings s;
    s.format = PixelFormat::rgba8Unorm;
    s.svtTileSize = 128;
    s.svtBorder = 4;
    Image src = makeAlbedo(1024, 512, 6);
    src.setUsage(TextureUsage::generic);
    CookedTexture cooked;
    CYTEXYR_CHECK(cookTexture(src, s, cooked).ok());
    std::vector<std::uint8_t> file;
    CYTEXYR_CHECK(writeCookedCytex(cooked, s, file).ok());
    MemoryReadSource mem(file.data(), file.size());
    CytexReader reader;
    CYTEXYR_CHECK(reader.open(mem).ok());
    const TextureAsset& a = reader.asset();

    SvtPageTableConfig cfg;
    cfg.physicalTilesX = 2;
    cfg.physicalTilesY = 2; // tiny cache: forces LRU
    cfg.maxRequestsPerUpdate = 8;
    SvtPageTable pt;
    CYTEXYR_CHECK(pt.init(a, cfg).ok());
    const gpu::GpuSvtTextureDesc& desc = pt.gpuDesc();
    CYTEXYR_CHECK(desc.virtualWidth == 1024 && desc.tiledMipCount == 3 && desc.tilePayloadSize == 136);
    CYTEXYR_CHECK(desc.physicalWidth == 272 && desc.tailWidth == 128 && desc.tailHeight == 64);
    CYTEXYR_CHECK(pt.mipInfos().size() == 3 && pt.mipInfos()[0].tilesX == 8 && pt.mipInfos()[0].tilesY == 4);
    CYTEXYR_CHECK(pt.mipInfos()[2].tilesX == 2 && pt.mipInfos()[2].tilesY == 1);
    CYTEXYR_CHECK(desc.pageEntryCount == 32 + 8 + 2);
    for (std::uint32_t e : pt.pageEntries()) {
        CYTEXYR_CHECK(gpu::svtPageEntryResident(e) == 0); // everything falls back to the tail
    }
    std::vector<std::uint32_t> dirty;
    pt.takeDirtyEntries(dirty);

    // Simulated physical cache (RGBA8).
    std::vector<std::uint8_t> cache(static_cast<std::size_t>(desc.physicalWidth) * desc.physicalHeight * 4, 0);
    const auto upload = [&](const SvtTileRequest& r) {
        std::vector<std::uint8_t> bytes;
        CYTEXYR_CHECK(reader.readSvtTile(r.tileIndex, bytes).ok());
        CYTEXYR_CHECK(r.offset == a.tiles[r.tileIndex].offset && r.storedSize == bytes.size());
        for (std::uint32_t y = 0; y < 136; ++y) {
            std::memcpy(cache.data() + ((static_cast<std::size_t>(r.slotY) * 136 + y) * desc.physicalWidth + r.slotX * 136) * 4,
                        bytes.data() + static_cast<std::size_t>(y) * 136 * 4, 136 * 4);
        }
        pt.onTileLoaded(r);
    };
    // Frame 1: the GPU wants mip 0 tile (5, 2) -> packed feedback words (+ junk).
    pt.beginFrame();
    const std::uint32_t words[] = {CYTEXYR_SVT_FEEDBACK_EMPTY, gpu::svtPackFeedback(5, 2, 0, 0),
                                   gpu::svtPackFeedback(5, 2, 0, 0), gpu::svtPackFeedback(1, 1, 0, 3) /* other slot */};
    pt.addFeedback(words);
    std::vector<SvtTileRequest> req;
    pt.update(req);
    // Coarse first: mip 2 (2,0)... ancestors of (5,2): mip1 (2,1), mip2 (1,0).
    CYTEXYR_CHECK(req.size() == 3);
    CYTEXYR_CHECK(req[0].mip == 2 && req[0].tileX == 1 && req[0].tileY == 0);
    CYTEXYR_CHECK(req[1].mip == 1 && req[1].tileX == 2 && req[1].tileY == 1);
    CYTEXYR_CHECK(req[2].mip == 0 && req[2].tileX == 5 && req[2].tileY == 2);
    // Only the coarse tile arrives this frame: the fine tile is mapped to it.
    upload(req[0]);
    {
        const std::uint32_t e = pt.pageEntries()[pt.mipInfos()[0].entryOffset + 2 * 8 + 5];
        CYTEXYR_CHECK(gpu::svtPageEntryResident(e) == 1 && gpu::svtPageEntryMip(e) == 2);
    }
    upload(req[1]);
    upload(req[2]);
    CYTEXYR_CHECK(pt.residentTileCount() == 3 && pt.isResident(0, 5, 2));
    pt.takeDirtyEntries(dirty);
    CYTEXYR_CHECK(!dirty.empty() && std::is_sorted(dirty.begin(), dirty.end()));

    // Translation through the simulated cache returns the virtual texel, at every mapped mip.
    std::mt19937 rng(9);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    int checked = 0;
    int mismatches = 0;
    for (int i = 0; i < 4000; ++i) {
        const float u = uni(rng);
        const float v = uni(rng);
        const std::uint32_t mip = static_cast<std::uint32_t>(rng() % 3);
        const SvtPageTable::Translation tr = pt.translate(u, v, mip);
        if (!tr.mapped) {
            continue;
        }
        const Extent3D e = cooked.image.mipExtent(tr.mappedMip);
        const auto vx = std::min(static_cast<std::uint32_t>(u * static_cast<float>(e.width)), e.width - 1);
        const auto vy = std::min(static_cast<std::uint32_t>(v * static_cast<float>(e.height)), e.height - 1);
        const auto px = static_cast<std::uint32_t>(tr.physicalU * static_cast<float>(desc.physicalWidth));
        const auto py = static_cast<std::uint32_t>(tr.physicalV * static_cast<float>(desc.physicalHeight));
        const std::uint8_t* virt = cooked.image.data(0, tr.mappedMip).data() + (static_cast<std::size_t>(vy) * e.width + vx) * 4;
        const std::uint8_t* phys = cache.data() + (static_cast<std::size_t>(py) * desc.physicalWidth + px) * 4;
        ++checked;
        if (std::memcmp(virt, phys, 4) != 0) {
            ++mismatches;
        }
    }
    std::printf("  page table translation: %d samples through the physical cache, %d mismatches\n", checked, mismatches);
    CYTEXYR_CHECK(checked > 300 && mismatches == 0);
    CYTEXYR_CHECK(!pt.translate(0.5f, 0.5f, 3).mapped); // tail mip: sampled from the tail texture

    // Frame 2: another region -> cache (4 slots) full: LRU evicts tiles not used this frame.
    pt.beginFrame();
    pt.requestTile(0, 0, 0); // needs mip2 (0,0), mip1 (0,0), mip0 (0,0)
    pt.update(req);
    CYTEXYR_CHECK(req.size() == 3);
    for (const SvtTileRequest& r : req) {
        upload(r);
    }
    CYTEXYR_CHECK(pt.evictionCount() == 2);
    CYTEXYR_CHECK(pt.isResident(0, 0, 0) && pt.residentTileCount() == 4);
    // Frame 3: everything wanted at once does not fit: tiles used this frame are never evicted.
    pt.beginFrame();
    for (std::uint32_t x = 0; x < 8; ++x) {
        pt.requestTile(0, x, 3);
    }
    pt.update(req);
    CYTEXYR_CHECK(pt.isResident(2, 0, 0)); // wanted this frame -> never evicted
    std::uint64_t before = pt.evictionCount();
    for (const SvtTileRequest& r : req) {
        upload(r);
    }
    pt.beginFrame();
    pt.requestTile(0, 0, 3);
    pt.update(req);
    CYTEXYR_CHECK(pt.evictionCount() >= before);
    // Wide feedback records.
    pt.beginFrame();
    const gpu::GpuSvtFeedbackEntry wide[] = {{7, 3, 0, 0}, {1, 1, 0, 9}};
    pt.addFeedback(std::span<const gpu::GpuSvtFeedbackEntry>(wide));
    pt.update(req);
    CYTEXYR_CHECK(!req.empty());
    // Mip selection from gradients: 1 texel per pixel -> 0, 4 texels per pixel -> 2.
    CYTEXYR_CHECK_NEAR(pt.computeMipLevel(1.0f / 1024.0f, 0.0f, 0.0f, 1.0f / 512.0f), 0.0, 1e-5);
    CYTEXYR_CHECK_NEAR(pt.computeMipLevel(4.0f / 1024.0f, 0.0f, 0.0f, 4.0f / 512.0f), 2.0, 1e-5);
    // Non-SVT assets are rejected.
    TextureAsset classic;
    SvtPageTable bad;
    CYTEXYR_CHECK(!bad.init(classic).ok());
}

// A texture of 2*k*tileSize + 1 pixels. A mip of an odd number of pixels is rounded down while its
// tile count is rounded up, so the last tile of a mip has no tile of its own in the next mip (513
// pixels are 5 tiles, the 256 of the next mip are 2, and 4 >> 1 is 2): its ancestors are the last
// tiles of their rows, never a tile of another row or past the end of the table.
void testSvtPageTableOddSizes() {
    TexCookSettings s;
    s.format = PixelFormat::rgba8Unorm;
    s.svtTileSize = 128;
    s.svtBorder = 4;
    Image src = makeAlbedo(513, 257, 9);
    src.setUsage(TextureUsage::generic);
    CookedTexture cooked;
    CYTEXYR_CHECK(cookTexture(src, s, cooked).ok());
    std::vector<std::uint8_t> file;
    CYTEXYR_CHECK(writeCookedCytex(cooked, s, file).ok());
    MemoryReadSource mem(file.data(), file.size());
    CytexReader reader;
    CYTEXYR_CHECK(reader.open(mem).ok());

    SvtPageTableConfig cfg;
    cfg.physicalTilesX = 8;
    cfg.physicalTilesY = 8;
    cfg.maxRequestsPerUpdate = 64;
    SvtPageTable pt;
    CYTEXYR_CHECK(pt.init(reader.asset(), cfg).ok());
    const auto& mips = pt.mipInfos();
    CYTEXYR_CHECK(mips.size() >= 2 && mips[0].tilesX == 5 && mips[0].tilesY == 3);
    CYTEXYR_CHECK(mips[1].tilesX == 2 && mips[1].tilesY == 1); // 256 x 128 pixels
    const std::uint32_t tiled = static_cast<std::uint32_t>(mips.size());

    // The last tile of mip 0 alone: one request per tiled mip, each the last tile of its grid
    // on the way up.
    pt.beginFrame();
    pt.requestTile(0, mips[0].tilesX - 1, mips[0].tilesY - 1);
    std::vector<SvtTileRequest> req;
    pt.update(req);
    CYTEXYR_CHECK(req.size() == tiled);
    std::uint32_t x = mips[0].tilesX - 1;
    std::uint32_t y = mips[0].tilesY - 1;
    for (std::uint32_t m = 0; m < tiled; ++m) {
        x = std::min(x, mips[m].tilesX - 1);
        y = std::min(y, mips[m].tilesY - 1);
        bool found = false;
        for (const SvtTileRequest& r : req) {
            CYTEXYR_CHECK(r.mip < tiled && r.tileX < mips[r.mip].tilesX && r.tileY < mips[r.mip].tilesY);
            found = found || (r.mip == m && r.tileX == x && r.tileY == y);
        }
        CYTEXYR_CHECK(found);
        x >>= 1;
        y >>= 1;
    }
    for (const SvtTileRequest& r : req) {
        pt.onTileLoaded(r);
    }
    CYTEXYR_CHECK(pt.isResident(0, mips[0].tilesX - 1, mips[0].tilesY - 1));
    CYTEXYR_CHECK(pt.residentTileCount() == tiled);
    CYTEXYR_CHECK(pt.translate(0.999f, 0.999f, 0).mapped);

    // Every tile of every mip, wanted and looked up: all inside the table.
    pt.beginFrame();
    for (std::uint32_t m = 0; m < tiled; ++m) {
        for (std::uint32_t ty = 0; ty < mips[m].tilesY; ++ty) {
            for (std::uint32_t tx = 0; tx < mips[m].tilesX; ++tx) {
                pt.requestTile(m, tx, ty);
            }
        }
    }
    pt.update(req);
    for (const SvtTileRequest& r : req) {
        CYTEXYR_CHECK(r.mip < tiled && r.tileX < mips[r.mip].tilesX && r.tileY < mips[r.mip].tilesY);
        pt.onTileLoaded(r);
    }
    CYTEXYR_CHECK(pt.pageEntries().size() == pt.gpuDesc().pageEntryCount);
}

// A tile served by a coarser one: the position is measured from the parent the page entry names. In
// a mip of odd size the UV can fall one texel before it, in the neighbor: the lookup went to the
// opposite edge of the slot, 128 texels away.
void testSvtTranslateFromCoarserTiles() {
    struct Size {
        std::uint32_t width, height;
    };
    for (const Size size : {Size{2048, 2048}, Size{3001, 3001}, Size{2047, 1001}, Size{1537, 517}, Size{257, 5003}}) {
        const TextureAsset asset = plannedSvtAsset(size.width, size.height, 128);
        const std::uint32_t tiled = asset.svtTiledMipCount();
        int samples = 0;
        int wrong = 0;
        float farthest = 0.0f;
        for (std::uint32_t held = 0; held < tiled; ++held) {
            SvtPageTable table;
            SvtPageTableConfig config;
            config.physicalTilesX = config.physicalTilesY = 32;
            config.maxRequestsPerUpdate = 2048;
            CYTEXYR_CHECK(table.init(asset, config).ok());
            table.beginFrame();
            const gpu::GpuSvtMipInfo mi = table.mipInfos()[held];
            for (std::uint32_t y = 0; y < mi.tilesY; ++y) {
                for (std::uint32_t x = 0; x < mi.tilesX; ++x) {
                    table.requestTile(held, x, y);
                }
            }
            std::vector<SvtTileRequest> requests;
            table.update(requests);
            std::map<std::pair<std::uint32_t, std::uint32_t>, SvtTileRequest> slots;
            for (const SvtTileRequest& r : requests) {
                if (r.mip == held) { // the coarser ones never arrive
                    table.onTileLoaded(r);
                    slots[{r.slotX, r.slotY}] = r;
                }
            }
            const gpu::GpuSvtTextureDesc& desc = table.gpuDesc();
            const float payload = static_cast<float>(desc.tilePayloadSize);
            const auto check = [&](float u, float v, std::uint32_t mip) {
                const SvtPageTable::Translation t = table.translate(u, v, mip);
                if (!t.mapped || t.mappedMip != held) {
                    ++wrong;
                    return;
                }
                const float px = t.physicalU * static_cast<float>(desc.physicalWidth);
                const float py = t.physicalV * static_cast<float>(desc.physicalHeight);
                const auto slotX = static_cast<std::uint32_t>(px / payload);
                const auto slotY = static_cast<std::uint32_t>(py / payload);
                const SvtTileRequest& tile = slots[{slotX, slotY}];
                const float inX = px - static_cast<float>(slotX) * payload - 4.0f;
                const float inY = py - static_cast<float>(slotY) * payload - 4.0f;
                const float gotX = static_cast<float>(tile.tileX) * 128.0f + inX;
                const float gotY = static_cast<float>(tile.tileY) * 128.0f + inY;
                const float error = std::max(std::fabs(gotX - u * static_cast<float>(mipExtent(size.width, held))),
                                             std::fabs(gotY - v * static_cast<float>(mipExtent(size.height, held))));
                // At most one texel into the border, which holds the texels of the neighbor.
                const float outside = std::max({-inX, -inY, inX - 128.0f, inY - 128.0f});
                farthest = std::max(farthest, outside);
                ++samples;
                wrong += error > 0.02f || outside > 1.01f ? 1 : 0;
            };
            for (std::uint32_t mip = 0; mip <= held; ++mip) {
                for (int i = 0; i < 20000; ++i) {
                    check((static_cast<float>(i) + 0.5f) / 20000.0f, static_cast<float>((i * 37) % 20000) / 20000.0f, mip);
                }
                check(1.0f, 1.0f, mip); // the last edge too, tile multiples included
                check(0.0f, 1.0f, mip);
            }
        }
        std::printf("  svt %u x %u from coarser tiles: %d wrong of %d, up to %.2f texel into the border\n", size.width,
                    size.height, wrong, samples, static_cast<double>(std::max(farthest, 0.0f)));
        CYTEXYR_CHECK(wrong == 0 && samples > 0);
    }
}

/// Every call on a reader that was never opened, or failed to open, gives an error.
void testCytexReaderNotOpen() {
    CytexReader reader;
    std::vector<std::uint8_t> bytes;
    for (int k = 0; k < 2; ++k) {
        CYTEXYR_CHECK(!reader.isOpen());
        CYTEXYR_CHECK(!reader.readMip(0, 0, bytes).ok());
        CYTEXYR_CHECK(!reader.readMipTail(bytes).ok());
        CYTEXYR_CHECK(!reader.readSvtTile(0, bytes).ok());
        CYTEXYR_CHECK(!reader.verifyContentHash().ok());
        CYTEXYR_CHECK(reader.tailSubresource({}, 0, 0).empty());
        CYTEXYR_CHECK(reader.findSvtTile(0, 0, 0, 0) == 0xFFFFFFFFu);
        const std::vector<std::uint8_t> garbage(256, 7);
        MemoryReadSource source(garbage.data(), garbage.size());
        CYTEXYR_CHECK(!reader.open(source).ok());
    }
}

template <class T>
void patch(std::vector<std::uint8_t>& file, std::size_t offset, T value) {
    std::memcpy(file.data() + offset, &value, sizeof(value));
}

// Headers that promise more than the file holds, or contradict themselves.
void testLyingCytexHeaders() {
    // 176 bytes that announce 8192 x 8192 rgba32f in tiles, without a single tile: more than 1 GiB
    // was allocated and cleared before the error.
    constexpr std::uint16_t kMips = 2;
    constexpr std::uint32_t kDirectory = 32 + 40 * kMips;
    std::vector<std::uint8_t> liar(64 + kDirectory, 0);
    std::memcpy(liar.data(), kCytexMagic, 8);
    patch(liar, 8, std::uint16_t{1});
    patch(liar, 12, 8192u);
    patch(liar, 16, 8192u);
    patch(liar, 20, 1u);
    patch(liar, 24, 1u);
    patch(liar, 28, kMips);
    patch(liar, 30, kMips); // no mip in the tail
    patch(liar, 32, static_cast<std::uint32_t>(PixelFormat::rgba32Float));
    patch(liar, 40, std::uint16_t{128});
    patch(liar, 42, std::uint16_t{4});
    patch(liar, 56, kDirectory);
    patch(liar, 60, static_cast<std::uint32_t>(kCytexFlagSvt));
    patch(liar, 64, static_cast<std::uint64_t>(liar.size()));
    patch(liar, 80, static_cast<std::uint64_t>(liar.size()));
    patch(liar, 88, std::uint32_t{kMips});
    for (std::uint16_t m = 0; m < kMips; ++m) {
        const std::size_t entry = 96 + 40u * m;
        patch(liar, entry + 24, 8192u >> m);
        patch(liar, entry + 28, 8192u >> m);
        patch(liar, entry + 32, 1u);
        patch(liar, entry + 36, m);
        patch(liar, entry + 38, static_cast<std::uint16_t>(kCytexEntryTiled));
    }
    Image image;
    gLargestAllocation = 0;
    const Status status = loadImageFromMemory(liar, image);
    std::printf("  %zu bytes that announce 8192 x 8192: %s, largest allocation %zu bytes\n", liar.size(),
                status.message().c_str(), gLargestAllocation.load());
    CYTEXYR_CHECK(status.code() == StatusCode::corruptData && image.empty());
    CYTEXYR_CHECK(gLargestAllocation < 65536);

    // A mip said to be in tiles, in a file that has no tile size (it was divided by zero).
    ImageDesc d;
    d.format = PixelFormat::rgba8Unorm;
    d.width = d.height = 256;
    d.colorSpace = ColorSpace::data;
    d.usage = TextureUsage::generic;
    TexCookSettings raw;
    raw.format = PixelFormat::rgba8Unorm;
    const auto cookedFile = [&](const ImageDesc& desc) {
        CookedTexture cooked;
        CYTEXYR_CHECK(cookTexture(makeSource(desc), raw, cooked).ok());
        std::vector<std::uint8_t> file;
        CYTEXYR_CHECK(writeCookedCytex(cooked, raw, file).ok());
        return file;
    };
    const auto readable = [](const std::vector<std::uint8_t>& file) {
        MemoryReadSource source(file.data(), file.size());
        TextureAsset asset;
        return readCytexAsset(source, asset).ok();
    };
    const std::vector<std::uint8_t> good = cookedFile(d);
    CYTEXYR_CHECK(readable(good) && loadImageFromMemory(good, image).ok());
    std::vector<std::uint8_t> bad = good;
    patch(bad, 96 + 8, std::uint64_t{0});
    patch(bad, 96 + 16, std::uint64_t{0});
    patch(bad, 96 + 38, static_cast<std::uint16_t>(kCytexEntryTiled));
    CYTEXYR_CHECK(!readable(bad));
    CYTEXYR_CHECK(!loadImageFromMemory(bad, image).ok());

    // The dimension must agree with the layers, the depth and the shape of the faces.
    const auto asDimension = [](std::vector<std::uint8_t> file, TextureDimension dimension) {
        file[37] = static_cast<std::uint8_t>(dimension);
        return file;
    };
    CYTEXYR_CHECK(readable(asDimension(good, TextureDimension::texture2DArray)));
    CYTEXYR_CHECK(!readable(asDimension(good, TextureDimension::textureCube))); // a cube of one layer
    CYTEXYR_CHECK(!readable(asDimension(good, TextureDimension::textureCubeArray)));
    d.dimension = TextureDimension::texture2DArray;
    d.width = d.height = 16;
    d.layers = 12;
    const std::vector<std::uint8_t> twelve = cookedFile(d);
    CYTEXYR_CHECK(readable(twelve) && readable(asDimension(twelve, TextureDimension::textureCubeArray)));
    CYTEXYR_CHECK(!readable(asDimension(twelve, TextureDimension::textureCube)));
    CYTEXYR_CHECK(!readable(asDimension(twelve, TextureDimension::texture2D)));
    CYTEXYR_CHECK(!readable(asDimension(twelve, TextureDimension::texture3D)));
    d.height = 8;
    d.layers = 6;
    const std::vector<std::uint8_t> oblong = cookedFile(d);
    CYTEXYR_CHECK(readable(oblong) && !readable(asDimension(oblong, TextureDimension::textureCube)));

    // Same for the cubes of KTX2 files.
    d.dimension = TextureDimension::textureCube;
    d.height = 16;
    std::vector<std::uint8_t> cube;
    CYTEXYR_CHECK(saveImageToMemory(makeSource(d), ImageFileFormat::ktx2, cube).ok());
    for (std::uint32_t height : {16u, 8u}) {
        patch(cube, 24, height);
        MemoryReadSource source(cube.data(), cube.size());
        ContainerInfo info;
        CYTEXYR_CHECK(readKtx2Info(source, info).ok() == (height == 16));
    }
}

} // namespace

int main() {
    testMipTailStreaming();
    testMipStreamer();
    testMipStreamerDoesNotThrash();
    testMipStreamerReleaseMargin();
    testMipStreamerLateLoads();
    testSvtPageTableLateLoads();
    testSvtBakeAndBorders();
    std::vector<std::uint8_t> svtFile;
    CookedTexture svtCooked;
    testSvtCytex(svtFile, svtCooked);
    testSvtCookEncodesOnce();
    testSvtPageTable();
    testSvtPageTableOddSizes();
    testSvtTranslateFromCoarserTiles();
    testCytexReaderNotOpen();
    testLyingCytexHeaders();
    return cytexyr::test::finish("cytexyr_streaming_svt_regression");
}
