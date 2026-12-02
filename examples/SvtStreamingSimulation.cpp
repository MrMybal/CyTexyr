// Simulates a Cyveyl SVT frame loop on the CPU: cook a 4096^2 BC7 virtual texture into 128x128
// tiles (+4 texel borders), then for a moving camera emit GPU-style feedback words, let the
// SvtPageTable plan coarse-first tile loads (exact `.cytex` byte ranges, as CyPakyr::ReadRange
// would serve them) with LRU eviction, and report residency / bandwidth per frame.

#include "cytexyr/CyTexyr.h"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace cytexyr;

int main() {
    ImageDesc d;
    d.width = d.height = 4096;
    d.format = PixelFormat::rgba32Float;
    d.colorSpace = ColorSpace::srgb;
    d.usage = TextureUsage::albedo;
    Image src(d);
    for (std::uint32_t y = 0; y < d.height; ++y) {
        for (std::uint32_t x = 0; x < d.width; ++x) {
            float* p = src.pixelsF() + (static_cast<std::size_t>(y) * d.width + x) * 4;
            p[0] = static_cast<float>(x) / d.width;
            p[1] = static_cast<float>(y) / d.height;
            p[2] = (((x >> 6) ^ (y >> 6)) & 1u) != 0u ? 0.8f : 0.2f;
            p[3] = 1.0f;
        }
    }
    ThreadPoolJobSystem jobs;
    TexCookSettings cook;
    cook.jobs = &jobs;
    cook.quality = EncodeQuality::fast;
    cook.svtTileSize = 128;
    cook.svtBorder = 4;
    std::vector<std::uint8_t> file;
    if (const Status s = cookToCytex(src, cook, file); !s.ok()) {
        std::fprintf(stderr, "cook failed: %s\n", s.message().c_str());
        return 1;
    }
    MemoryReadSource memory(file.data(), file.size());
    CountingReadSource io(memory);
    CytexReader reader;
    if (!reader.open(io).ok()) {
        return 1;
    }
    std::vector<std::uint8_t> tail;
    (void)reader.readMipTail(tail);
    const TextureAsset& asset = reader.asset();
    std::printf("virtual texture %ux%u, %zu tiles in %u tiled mips, tail %zu bytes, file %.1f MiB\n", asset.width,
                asset.height, asset.tiles.size(), asset.svtTiledMipCount(), tail.size(), file.size() / 1048576.0);

    SvtPageTable table;
    SvtPageTableConfig cfg;
    cfg.physicalTilesX = cfg.physicalTilesY = 8; // 64 slots: ~1/5 of the tiles
    cfg.maxRequestsPerUpdate = 16;
    if (!table.init(asset, cfg).ok()) {
        return 1;
    }
    std::vector<SvtTileRequest> requests;
    std::vector<std::uint8_t> payload;
    std::vector<std::uint32_t> dirty;
    for (int frame = 0; frame < 24; ++frame) {
        table.beginFrame();
        io.resetCounters();
        // The camera pans across the texture; the "GPU" samples a 64x64 grid of screen pixels.
        const float cx = 0.15f + 0.03f * frame;
        std::vector<std::uint32_t> feedback;
        for (int sy = 0; sy < 64; ++sy) {
            for (int sx = 0; sx < 64; ++sx) {
                const float u = std::fmod(cx + sx * 0.004f, 1.0f);
                const float v = 0.3f + sy * 0.004f;
                const float mip = table.computeMipLevel(0.004f / 16.0f, 0.0f, 0.0f, 0.004f / 16.0f);
                const auto m = static_cast<std::uint32_t>(mip);
                const gpu::GpuSvtMipInfo& mi = table.mipInfos()[std::min<std::uint32_t>(m, asset.svtTiledMipCount() - 1)];
                const auto tx = std::min(static_cast<std::uint32_t>(u * mi.mipWidth / 128.0f), mi.tilesX - 1);
                const auto ty = std::min(static_cast<std::uint32_t>(v * mi.mipWidth / 128.0f), mi.tilesY - 1);
                feedback.push_back(gpu::svtPackFeedback(tx, ty, m, 0));
            }
        }
        table.addFeedback(feedback);
        table.update(requests);
        for (const SvtTileRequest& r : requests) {
            if (reader.readSvtTile(r.tileIndex, payload).ok()) { // upload payload into slot (r.slotX, r.slotY)
                table.onTileLoaded(r);
            }
        }
        table.takeDirtyEntries(dirty);
        if (frame % 4 == 0 || frame == 23) {
            std::printf("frame %2d: %2zu tile loads (%6.1f KiB read), %3u resident, %3llu evictions, %3zu page entries updated\n",
                        frame, requests.size(), io.bytesRead() / 1024.0, table.residentTileCount(),
                        static_cast<unsigned long long>(table.evictionCount()), dirty.size());
        }
    }
    const SvtPageTable::Translation t = table.translate(0.5f, 0.4f, 0);
    std::printf("translate(0.5, 0.4, mip 0): %s, held mip %u, physical uv (%.4f, %.4f)\n",
                t.mapped ? "mapped" : "tail fallback", t.mappedMip, t.physicalU, t.physicalV);
    return 0;
}
