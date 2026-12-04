#include "cytexyr/CyTexyr.h"
#include "TestHarness.h"
#include <CyInsightLib/Trace.hpp>

#include <algorithm>
#include <barrier>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace cytexyr;

namespace {
struct Capture final : cyi::TraceVisitor {
    std::map<std::uint64_t, cyi::SiteInfo> sites;
    std::set<std::string> scopes;
    std::set<std::uint32_t> workerThreads;
    std::set<std::string> metrics;
    bool errorLog = false;

    void Site(const cyi::SiteInfo& site) override {
        sites.emplace(site.id, site);
        std::string file = site.file;
        std::replace(file.begin(), file.end(), '\\', '/');
        CYTEXYR_CHECK(file.find("third_party/") == std::string::npos);
    }
    void Event(const cyi::TraceEvent& event) override {
        const auto site = sites.find(event.site);
        if (site == sites.end()) {
            return;
        }
        const std::string& name = site->second.name;
        if (event.kind == cyi::Kind::Scope) {
            CYTEXYR_CHECK(event.end_ns >= event.timestamp_ns);
            scopes.insert(name);
            if (name == "CyTexyr.Worker.Batch") {
                workerThreads.insert(event.thread);
            }
        }
        if (event.kind == cyi::Kind::CounterAdd || event.kind == cyi::Kind::Value) {
            metrics.insert(name);
        }
        errorLog |= event.kind == cyi::Kind::Log && event.level == cyi::Level::Error;
    }
};

Capture readCapture(const std::string& file) {
    Capture capture;
    cyi::TraceSummary summary;
    std::string error;
    CYTEXYR_CHECK(cyi::ReadTrace(file, capture, summary, error, false));
    CYTEXYR_CHECK(error.empty());
    CYTEXYR_CHECK(summary.complete);
    CYTEXYR_CHECK(summary.events > 0);
    CYTEXYR_CHECK(summary.dropped == 0);
    CYTEXYR_CHECK(summary.oversized == 0);
    CYTEXYR_CHECK(summary.version_minor >= 1); // CyInsightLib 0.1.1 writes trace format 1.1
    CYTEXYR_CHECK(summary.scope_errors == 0);  // CyTexyr only uses balanced lexical scopes
    return capture;
}

void exerciseLibraries() {
    CYI_THREAD_NAME("CyTexyr integration test");
    CYI_FRAME_BEGIN(1);
    {
        ThreadPoolJobSystem pool(4);
        std::barrier workers(4);
        pool.parallelFor(4, [&](std::uint32_t) { workers.arrive_and_wait(); });

        ImageDesc desc;
        desc.width = desc.height = 256;
        desc.format = PixelFormat::rgba32Float;
        Image input(desc);
        std::fill_n(input.pixelsF(), 256u * 256u * 4u, 0.5f);
        std::vector<std::uint8_t> png;
        CYTEXYR_CHECK(saveImageToMemory(input, ImageFileFormat::png, png).ok());
        Image decoded;
        CYTEXYR_CHECK(loadImageFromMemory(png, decoded).ok());

        TexCookSettings settings;
        settings.format = PixelFormat::bc1RgbaSrgb;
        settings.quality = EncodeQuality::fast;
        std::vector<std::uint8_t> serial, parallel;
        CYTEXYR_CHECK(cookToCytex(decoded, settings, serial).ok());
        settings.jobs = &pool;
        CYTEXYR_CHECK(cookToCytex(decoded, settings, parallel).ok());
        CYTEXYR_CHECK(serial == parallel);
        MemoryReadSource source(parallel.data(), parallel.size());
        CytexReader reader;
        CYTEXYR_CHECK(reader.open(source).ok());
        std::vector<std::uint8_t> bytes;
        CYTEXYR_CHECK(reader.readMipTail(bytes).ok());
        MipStreamer streamer;
        const auto handle = streamer.addTexture(reader.asset());
        streamer.setDesiredMip(handle, 0);
        std::vector<MipLoadRequest> loads;
        std::vector<MipEviction> evictions;
        streamer.update(loads, evictions);
        CYTEXYR_CHECK(!loads.empty());

        settings.svtTileSize = 128;
        std::vector<std::uint8_t> tiled;
        CYTEXYR_CHECK(cookToCytex(decoded, settings, tiled).ok());
        MemoryReadSource tiledSource(tiled.data(), tiled.size());
        CytexReader tiledReader;
        CYTEXYR_CHECK(tiledReader.open(tiledSource).ok());
        SvtPageTable table;
        CYTEXYR_CHECK(table.init(tiledReader.asset()).ok());
        table.beginFrame();
        table.requestTile(0, 0, 0);
        std::vector<SvtTileRequest> requests;
        table.update(requests);
        CYTEXYR_CHECK(!requests.empty());

        std::vector<std::uint8_t> badHeader(64);
        MemoryReadSource bad(badHeader.data(), badHeader.size());
        TextureAsset invalid;
        CYTEXYR_CHECK(!readCytexAsset(bad, invalid).ok());
    } // Join producers before closing the frame and stopping the host session.
    CYI_FRAME_END();
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2) {
        const Capture capture = readCapture(argv[1]);
        CYTEXYR_CHECK(capture.scopes.contains("CyTexyr.CLI.Command"));
        CYTEXYR_CHECK(capture.scopes.contains("CyTexyr::cookTexture"));
        CYTEXYR_CHECK(capture.scopes.contains("CyTexyr::loadImage"));
        CYTEXYR_CHECK(capture.scopes.contains("CyTexyr::writeCytex"));
        return test::finish("CLI trace");
    }
    cyi::Session session;
    cyi::Config config;
    config.file = "cytexyr-integration.cytrace";
    config.events_per_thread = 8192;
    config.background_thread = false;
    std::string error;
    if (!session.Start(config, error)) {
        CYTEXYR_CHECK(false);
        return test::finish("trace startup");
    }
    exerciseLibraries();
    session.Stop();
    CYTEXYR_CHECK(session.Read().error.empty());
    const Capture capture = readCapture(config.file);
    for (const char* scope : {"CyTexyr::cookTexture", "CyTexyr::generateMipmaps",
                             "CyTexyr::encodeSurface", "CyTexyr::loadImageFromMemory",
                             "CyTexyr::CytexReader::readMipTail", "CyTexyr::MipStreamer::update",
                             "CyTexyr::SvtPageTable::update"}) {
        CYTEXYR_CHECK(capture.scopes.contains(scope));
    }
    CYTEXYR_CHECK(capture.workerThreads.size() == 4);
    CYTEXYR_CHECK(capture.metrics.contains("CyTexyr.IO.ReadBytes"));
    CYTEXYR_CHECK(capture.metrics.contains("CyTexyr.Cook.OutputBytes"));
    CYTEXYR_CHECK(capture.metrics.contains("CyTexyr.Stream.MipRequests"));
    CYTEXYR_CHECK(capture.metrics.contains("CyTexyr.SVT.TileRequests"));
    CYTEXYR_CHECK(capture.errorLog);
    return test::finish("CyInsightLib integration");
}
