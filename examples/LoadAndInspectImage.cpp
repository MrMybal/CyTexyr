// Loads any supported image (PNG/JPG/TGA/BMP/HDR/EXR/DDS/KTX2/.cytex), prints its metadata and
// statistics, converts it to linear ACEScg and saves a half-float EXR copy.
//   cytexyr_example_LoadAndInspectImage [image]   (without argument a synthetic PNG is used)

#include "cytexyr/CyTexyr.h"

#include <cstdio>
#include <filesystem>

using namespace cytexyr;

int main(int argc, char** argv) {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "cytexyr_examples";
    std::filesystem::create_directories(dir);
    std::filesystem::path input = argc > 1 ? argv[1] : dir / "synthetic.png";
    if (argc <= 1) {
        ImageDesc d;
        d.width = 64;
        d.height = 32;
        Image img(d);
        for (std::size_t i = 0; i < img.data().size(); ++i) {
            img.data()[i] = static_cast<std::uint8_t>((i * 7) & 0xFF);
        }
        if (const Status s = saveImage(input, img); !s.ok()) {
            std::fprintf(stderr, "save failed: %s\n", s.message().c_str());
            return 1;
        }
    }
    Image image;
    if (const Status s = loadImage(input, image); !s.ok()) {
        std::fprintf(stderr, "load failed: %s\n", s.message().c_str());
        return 1;
    }
    std::printf("%s: %ux%ux%u, %u layer(s), %u mip(s), %s, %s, %s\n", input.string().c_str(), image.width(),
                image.height(), image.depth(), image.layers(), image.mipLevels(), pixelFormatName(image.format()),
                colorSpaceName(image.colorSpace()), textureDimensionName(image.dimension()));
    Image linear;
    Status s = isCompressedFormat(image.format()) ? decodeImage(image, linear) : toRgba32f(image, linear);
    if (s.ok()) {
        s = convertColorSpace(linear, ColorSpace::acesCg);
    }
    if (!s.ok()) {
        std::fprintf(stderr, "conversion failed: %s\n", s.message().c_str());
        return 1;
    }
    double mean[4] = {0, 0, 0, 0};
    const std::size_t texels = static_cast<std::size_t>(linear.width()) * linear.height();
    for (std::size_t i = 0; i < texels; ++i) {
        for (int c = 0; c < 4; ++c) {
            mean[c] += linear.pixelsF()[4 * i + static_cast<std::size_t>(c)];
        }
    }
    std::printf("mean ACEScg RGBA: %.4f %.4f %.4f %.4f\n", mean[0] / texels, mean[1] / texels, mean[2] / texels,
                mean[3] / texels);
    const std::filesystem::path exr = dir / "inspected_acescg.exr";
    if (const Status w = saveImage(exr, linear); !w.ok()) {
        std::fprintf(stderr, "EXR save failed: %s\n", w.message().c_str());
        return 1;
    }
    std::printf("wrote %s\n", exr.string().c_str());
    return 0;
}
