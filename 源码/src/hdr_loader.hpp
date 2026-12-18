#pragma once

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

struct HdrImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<float> rgba;
};

inline float rgbeChannel(uint8_t value, uint8_t exponent) {
    if (exponent == 0) return 0.0f;
    return std::ldexp((static_cast<float>(value) + 0.5f) / 256.0f, static_cast<int>(exponent) - 128);
}

// Minimal Radiance RGBE reader. It handles the scanline RLE encoding emitted by
// common HDR tools and keeps the renderer independent from a third-party image
// library. For KTX2/BasisU production assets, replace only this loader boundary.
inline bool loadRadianceHdr(const std::string& path, HdrImage& image) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;

    std::string line;
    if (!std::getline(file, line)) return false;
    if (line.rfind("#?", 0) != 0) return false;
    bool formatOk = false;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) break;
        if (line == "FORMAT=32-bit_rle_rgbe") formatOk = true;
    }
    if (!formatOk || !std::getline(file, line)) return false;
    if (!line.empty() && line.back() == '\r') line.pop_back();

    // Radiance resolution lines look like "-Y 1024 +X 1024". The orientation
    // tokens are two characters each ("-Y", "+X"); reading them with %c would
    // consume only the sign and leave the axis letter for %d, which fails.
    // Use %2s so both the sign and the axis letter are captured correctly.
    char orientY[3] = {}, orientX[3] = {};
    int signedHeight = 0, signedWidth = 0;
    if (std::sscanf(line.c_str(), "%2s %d %2s %d", orientY, &signedHeight, orientX, &signedWidth) != 4) return false;
    char axisY = orientY[0], axisX = orientX[0];
    if ((axisY != '-' && axisY != '+') || (axisX != '-' && axisX != '+')) return false;
    if (signedWidth <= 0 || signedHeight <= 0) return false;
    const uint32_t width = static_cast<uint32_t>(signedWidth);
    const uint32_t height = static_cast<uint32_t>(signedHeight);
    image.width = width;
    image.height = height;
    image.rgba.assign(static_cast<size_t>(width) * height * 4, 0.0f);

    auto storePixel = [&](uint32_t x, uint32_t y, const uint8_t* rgbe) {
        const uint32_t dstX = axisX == '+' ? x : width - 1 - x;
        const uint32_t dstY = axisY == '-' ? y : height - 1 - y;
        const size_t index = (static_cast<size_t>(dstY) * width + dstX) * 4;
        image.rgba[index + 0] = rgbeChannel(rgbe[0], rgbe[3]);
        image.rgba[index + 1] = rgbeChannel(rgbe[1], rgbe[3]);
        image.rgba[index + 2] = rgbeChannel(rgbe[2], rgbe[3]);
        image.rgba[index + 3] = 1.0f;
    };

    std::vector<uint8_t> scanline(static_cast<size_t>(width) * 4);
    for (uint32_t y = 0; y < height; ++y) {
        uint8_t header[4]{};
        file.read(reinterpret_cast<char*>(header), 4);
        if (!file) return false;
        if (header[0] != 2 || header[1] != 2 || (header[2] & 0x80) != 0 || ((uint32_t(header[2]) << 8) | header[3]) != width) {
            storePixel(0, y, header);
            for (uint32_t x = 1; x < width; ++x) {
                uint8_t pixel[4]{};
                file.read(reinterpret_cast<char*>(pixel), 4);
                if (!file) return false;
                storePixel(x, y, pixel);
            }
            continue;
        }
        for (uint32_t channel = 0; channel < 4; ++channel) {
            uint32_t x = 0;
            while (x < width) {
                uint8_t count = 0;
                file.read(reinterpret_cast<char*>(&count), 1);
                if (!file || count == 0) return false;
                if (count > 128) {
                    const uint32_t run = count - 128;
                    uint8_t value = 0;
                    file.read(reinterpret_cast<char*>(&value), 1);
                    if (!file || x + run > width) return false;
                    for (uint32_t i = 0; i < run; ++i) {
                        scanline[static_cast<size_t>(channel) * width + x + i] = value;
                    }
                    x += run;
                } else {
                    if (x + count > width) return false;
                    file.read(reinterpret_cast<char*>(scanline.data() + static_cast<size_t>(channel) * width + x), count);
                    if (!file) return false;
                    x += count;
                }
            }
        }
        for (uint32_t x = 0; x < width; ++x) {
            uint8_t pixel[4]{
                scanline[x], scanline[width + x], scanline[2 * width + x], scanline[3 * width + x]
            };
            storePixel(x, y, pixel);
        }
    }
    return true;
}

inline bool loadHdrCubemap(const std::array<std::string, 6>& paths, std::vector<float>& rgba,
                           uint32_t& width, uint32_t& height) {
    std::array<HdrImage, 6> faces;
    for (size_t i = 0; i < paths.size(); ++i) {
        if (!loadRadianceHdr(paths[i], faces[i])) return false;
        if (i > 0 && (faces[i].width != faces[0].width || faces[i].height != faces[0].height)) return false;
    }
    width = faces[0].width;
    height = faces[0].height;
    rgba.clear();
    rgba.reserve(static_cast<size_t>(width) * height * 4 * faces.size());
    for (const auto& face : faces) rgba.insert(rgba.end(), face.rgba.begin(), face.rgba.end());
    return true;
}

