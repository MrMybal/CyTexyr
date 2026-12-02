// Equirectangular HDRI -> cubemap with seam-fixed Kaiser mips -> BC6H (UF16) `.cytex` + KTX2.
//   cytexyr_example_HdriToCubemapBc6h [environment.hdr|.exr]   (synthetic sky without argument)

#include "cytexyr/CyTexyr.h"

#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace cytexyr;

int main(int argc, char** argv) {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "cytexyr_examples";
    std::filesystem::create_directories(dir);
    Image equirect;
    if (argc > 1) {
        if (const Status s = loadImage(argv[1], equirect); !s.ok()) {
            std::fprintf(stderr, "load failed: %s\n", s.message().c_str());
            return 1;
        }
    } else {
        ImageDesc d;
        d.width = 1024;
        d.height = 512;
        d.format = PixelFormat::rgba32Float;
        d.colorSpace = ColorSpace::linear;
        d.usage = TextureUsage::hdrEnvironment;
        equirect = Image(d);
        for (std::uint32_t y = 0; y < d.height; ++y) {
            for (std::uint32_t x = 0; x < d.width; ++x) {
                const Direction dir3 = equirectToDirection((x + 0.5f) / d.width, (y + 0.5f) / d.height);
                const float sky = std::max(0.0f, dir3.y);
                const float sun = std::pow(std::max(0.0f, 0.3f * dir3.x + 0.95f * dir3.y), 512.0f) * 5000.0f;
                float* p = equirect.pixelsF() + (static_cast<std::size_t>(y) * d.width + x) * 4;
                p[0] = 0.05f + 0.4f * sky + sun;
                p[1] = 0.07f + 0.6f * sky + sun;
                p[2] = 0.10f + 1.2f * sky + 0.9f * sun;
                p[3] = 1.0f;
            }
        }
    }
    ThreadPoolJobSystem jobs;
    CubemapConversionOptions co;
    co.jobs = &jobs;
    Image cube;
    Status s = equirectToCubemap(equirect, 256, cube, co);
    if (!s.ok()) {
        std::fprintf(stderr, "convert failed: %s\n", s.message().c_str());
        return 1;
    }
    TexCookSettings cook;
    cook.jobs = &jobs;
    cook.mips.filter = MipFilter::kaiser; // cubemapEdgeFix is on by default
    CookedTexture cooked;
    s = cookTexture(cube, cook, cooked);
    std::vector<std::uint8_t> cytex;
    std::vector<std::uint8_t> ktx2;
    if (s.ok()) {
        s = writeCookedCytex(cooked, cook, cytex);
    }
    if (s.ok()) {
        s = saveImageToMemory(cooked.image, ImageFileFormat::ktx2, ktx2);
    }
    if (s.ok()) {
        s = writeFileBytes(dir / "sky_bc6h.cytex", cytex);
    }
    if (s.ok()) {
        s = writeFileBytes(dir / "sky_bc6h.ktx2", ktx2);
    }
    if (!s.ok()) {
        std::fprintf(stderr, "cook failed: %s\n", s.message().c_str());
        return 1;
    }
    Image decoded;
    s = decodeImage(cooked.image, decoded);
    if (!s.ok()) {
        return 1;
    }
    std::printf("cubemap %ux%u x6, %u mips, %s: %zu bytes (.cytex), %zu bytes (.ktx2)\n", cooked.image.width(),
                cooked.image.height(), cooked.image.mipLevels(), pixelFormatName(cooked.image.format()), cytex.size(),
                ktx2.size());
    std::printf("+Y face center radiance after BC6H: %.3f %.3f %.3f\n",
                decoded.pixelsF(2)[(128 * 256 + 128) * 4 + 0], decoded.pixelsF(2)[(128 * 256 + 128) * 4 + 1],
                decoded.pixelsF(2)[(128 * 256 + 128) * 4 + 2]);
    return 0;
}
