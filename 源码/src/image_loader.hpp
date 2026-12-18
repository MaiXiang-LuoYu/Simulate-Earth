#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#endif

struct RgbaImage8 {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> pixels;
};

#if defined(_WIN32)
inline bool loadWicRgba8(const std::string& path, RgbaImage8& image) {
    HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitialize = SUCCEEDED(apartment);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) return false;

    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    bool ok = false;
    do {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory)))) break;
        std::wstring widePath(path.begin(), path.end());
        if (FAILED(factory->CreateDecoderFromFilename(widePath.c_str(), nullptr, GENERIC_READ,
                                                      WICDecodeMetadataCacheOnLoad, &decoder))) break;
        if (FAILED(decoder->GetFrame(0, &frame))) break;
        if (FAILED(factory->CreateFormatConverter(&converter))) break;
        if (FAILED(converter->Initialize(frame, GUID_WICPixelFormat32bppRGBA,
                                         WICBitmapDitherTypeNone, nullptr, 0.0,
                                         WICBitmapPaletteTypeCustom))) break;
        UINT width = 0, height = 0;
        if (FAILED(converter->GetSize(&width, &height)) || width == 0 || height == 0) break;
        image.width = static_cast<uint32_t>(width);
        image.height = static_cast<uint32_t>(height);
        image.pixels.resize(static_cast<size_t>(width) * height * 4);
        if (FAILED(converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(image.pixels.size()), image.pixels.data()))) {
            image = {};
            break;
        }
        ok = true;
    } while (false);
    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    if (uninitialize) CoUninitialize();
    return ok;
}
#else
inline bool loadWicRgba8(const std::string&, RgbaImage8&) { return false; }
#endif

struct Ktx2Image {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t depth = 1;
    uint32_t layers = 1;
    uint32_t vkFormat = 0;
    std::vector<uint8_t> pixels;
};

inline bool loadKtx2Uncompressed(const std::string& path, Ktx2Image& image) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return false;
    const auto end = file.tellg();
    if (end < 80) return false;
    const size_t fileSize = static_cast<size_t>(end);
    file.seekg(0);
    std::vector<uint8_t> bytes(fileSize);
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (static_cast<size_t>(file.gcount()) != fileSize) return false;

    static constexpr uint8_t identifier[12] = {
        0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A
    };
    if (std::memcmp(bytes.data(), identifier, sizeof(identifier)) != 0) return false;
    auto read32 = [&](size_t offset) {
        uint32_t value = 0;
        std::memcpy(&value, bytes.data() + offset, sizeof(value));
        return value;
    };
    auto read64 = [&](size_t offset) {
        uint64_t value = 0;
        std::memcpy(&value, bytes.data() + offset, sizeof(value));
        return value;
    };
    const uint32_t vkFormat = read32(12);
    const uint32_t typeSize = read32(16);
    const uint32_t width = read32(20);
    const uint32_t height = read32(24);
    const uint32_t depth = std::max(read32(28), 1u);
    const uint32_t layers = std::max(read32(32), 1u);
    const uint32_t faces = read32(36);
    const uint32_t levelCount = std::max(read32(40), 1u);
    const uint32_t supercompression = read32(44);
    if (typeSize != 1 || width == 0 || height == 0 || faces != 1 || supercompression != 0) return false;
    if (levelCount != 1 || 80ull + 24ull > bytes.size()) return false;
    const uint64_t offset = read64(80);
    const uint64_t length = read64(88);
    const uint64_t uncompressedLength = read64(96);
    if (offset > bytes.size() || length > bytes.size() - offset || length != uncompressedLength) return false;

    uint32_t bytesPerPixel = 0;
    if (vkFormat == 9u) bytesPerPixel = 1;          // VK_FORMAT_R8_UNORM
    if (vkFormat == 37u || vkFormat == 43u) bytesPerPixel = 4; // RGBA8 UNORM/SRGB
    if (bytesPerPixel == 0) return false;
    const uint64_t expected = uint64_t(width) * height * depth * layers * bytesPerPixel;
    if (expected != length || expected > std::numeric_limits<size_t>::max()) return false;

    image.width = width;
    image.height = height;
    image.depth = depth;
    image.layers = layers;
    image.vkFormat = vkFormat;
    image.pixels.assign(bytes.begin() + static_cast<size_t>(offset),
                        bytes.begin() + static_cast<size_t>(offset + length));
    return true;
}

inline bool loadRawVolume8(const std::string& path, uint32_t size, std::vector<uint8_t>& data) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return false;
    const auto length = file.tellg();
    const size_t expected = static_cast<size_t>(size) * size * size;
    if (length != static_cast<std::streamoff>(expected)) return false;
    file.seekg(0);
    data.resize(expected);
    file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return static_cast<size_t>(file.gcount()) == expected;
}
