#include "earth_renderer.hpp"

#include "hdr_loader.hpp"
#include "image_loader.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <random>
#include <stdexcept>

namespace {

constexpr float kPi = 3.14159265358979323846f;

void check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(what) + " failed: " + std::to_string(result));
}

struct Vertex {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
};

Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float length(Vec3 a) { return std::sqrt(dot(a, a)); }
Vec3 normalize(Vec3 a) { const float l = std::max(length(a), 1.0e-8f); return a * (1.0f / l); }

float fractf(float x) { return x - std::floor(x); }

float hash3(Vec3 p) {
    return fractf(std::sin(dot(p, {127.1f, 311.7f, 74.7f})) * 43758.5453f);
}

float valueNoise3(Vec3 p) {
    const Vec3 cell{std::floor(p.x), std::floor(p.y), std::floor(p.z)};
    Vec3 f{fractf(p.x), fractf(p.y), fractf(p.z)};
    f = {f.x * f.x * (3.0f - 2.0f * f.x), f.y * f.y * (3.0f - 2.0f * f.y),
         f.z * f.z * (3.0f - 2.0f * f.z)};
    auto sample = [&](int x, int y, int z) {
        return hash3(cell + Vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)});
    };
    const float x00 = std::lerp(sample(0, 0, 0), sample(1, 0, 0), f.x);
    const float x10 = std::lerp(sample(0, 1, 0), sample(1, 1, 0), f.x);
    const float x01 = std::lerp(sample(0, 0, 1), sample(1, 0, 1), f.x);
    const float x11 = std::lerp(sample(0, 1, 1), sample(1, 1, 1), f.x);
    return std::lerp(std::lerp(x00, x10, f.y), std::lerp(x01, x11, f.y), f.z);
}

float fbm3(Vec3 p) {
    float result = 0.0f;
    float amplitude = 0.5f;
    float normalization = 0.0f;
    for (int octave = 0; octave < 5; ++octave) {
        result += valueNoise3(p) * amplitude;
        normalization += amplitude;
        p = p * 2.03f + Vec3{17.13f, 7.71f, 29.37f};
        amplitude *= 0.5f;
    }
    return result / normalization;
}

bool loadFirstRgba8(const std::vector<std::string>& candidates, RgbaImage8& image, std::string& loadedPath) {
    for (const auto& path : candidates) {
        if (!std::filesystem::exists(path)) continue;
        if (loadWicRgba8(path, image)) {
            loadedPath = path;
            return true;
        }
        std::cerr << "[assets] Cannot decode " << path << "\n";
    }
    return false;
}

bool loadFirstKtx2Rgba8(const std::vector<std::string>& candidates, RgbaImage8& image, std::string& loadedPath) {
    for (const auto& path : candidates) {
        if (!std::filesystem::exists(path)) continue;
        Ktx2Image ktx;
        if (loadKtx2Uncompressed(path, ktx) && ktx.depth == 1 && ktx.layers == 1 &&
            (ktx.vkFormat == 37u || ktx.vkFormat == 43u)) {
            image.width = ktx.width;
            image.height = ktx.height;
            image.pixels = std::move(ktx.pixels);
            loadedPath = path;
            return true;
        }
        std::cerr << "[assets] KTX2 must be an uncompressed RGBA8 image: " << path << "\n";
    }
    return false;
}

bool loadFirstKtx2Volume(const std::vector<std::string>& candidates, uint32_t& size,
                         std::vector<uint8_t>& data, std::string& loadedPath) {
    for (const auto& path : candidates) {
        if (!std::filesystem::exists(path)) continue;
        Ktx2Image ktx;
        if (loadKtx2Uncompressed(path, ktx) && ktx.vkFormat == 9u && ktx.width == ktx.height &&
            ktx.width == ktx.depth && ktx.layers == 1) {
            size = ktx.width;
            data = std::move(ktx.pixels);
            loadedPath = path;
            return true;
        }
        std::cerr << "[assets] Cloud KTX2 must be an uncompressed R8 NxNxN volume: " << path << "\n";
    }
    return false;
}

bool loadFirstRawVolume(const std::vector<std::string>& candidates, uint32_t& size,
                        std::vector<uint8_t>& data, std::string& loadedPath) {
    for (const auto& path : candidates) {
        if (!std::filesystem::exists(path)) continue;
        for (uint32_t candidateSize : {32u, 64u, 128u, 256u}) {
            if (loadRawVolume8(path, candidateSize, data)) {
                size = candidateSize;
                loadedPath = path;
                return true;
            }
        }
        std::cerr << "[assets] Raw volume must contain an exact NxNxN R8 cube: " << path << "\n";
    }
    return false;
}

float smoothStep(float edge0, float edge1, float x) {
    const float t = std::clamp((x - edge0) / std::max(edge1 - edge0, 1.0e-6f), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float wrapLongitude(float longitude) {
    while (longitude > kPi) longitude -= 2.0f * kPi;
    while (longitude < -kPi) longitude += 2.0f * kPi;
    return longitude;
}

float continentBlob(float longitude, float latitude, float centerLongitude, float centerLatitude,
                    float radiusLongitude, float radiusLatitude, float phase, Vec3 spherePosition) {
    const float dx = wrapLongitude(longitude - centerLongitude) / radiusLongitude;
    const float dy = (latitude - centerLatitude) / radiusLatitude;
    const float shapeNoise = 0.78f + 0.42f * fbm3(spherePosition * 3.4f + Vec3{phase, phase * 2.1f, phase * 0.7f});
    const float distanceSquared = (dx * dx + dy * dy) / shapeNoise;
    return 1.0f - smoothStep(0.56f, 1.18f, distanceSquared);
}

void makeFallbackEarthTextures(std::vector<uint8_t>& albedo, std::vector<uint8_t>& roughness,
                               std::vector<uint8_t>& normal, uint32_t width, uint32_t height) {
    albedo.resize(static_cast<size_t>(width) * height * 4);
    roughness.resize(static_cast<size_t>(width) * height * 4);
    normal.resize(static_cast<size_t>(width) * height * 4);
    auto toByte = [](float value) {
        return static_cast<uint8_t>(std::clamp(value * 255.0f + 0.5f, 0.0f, 255.0f));
    };
    for (uint32_t y = 0; y < height; ++y) {
        const float latitude = (0.5f - (static_cast<float>(y) + 0.5f) / height) * kPi;
        const float cosLatitude = std::cos(latitude);
        for (uint32_t x = 0; x < width; ++x) {
            const float longitude = ((static_cast<float>(x) + 0.5f) / width) * 2.0f * kPi - kPi;
            const Vec3 spherePosition{cosLatitude * std::cos(longitude), std::sin(latitude),
                                      cosLatitude * std::sin(longitude)};
            const float northAmerica = continentBlob(longitude, latitude, -1.85f, 0.62f, 0.78f, 0.43f, 1.0f, spherePosition);
            const float southAmerica = continentBlob(longitude, latitude, -1.02f, -0.36f, 0.36f, 0.72f, 2.0f, spherePosition);
            const float africa = continentBlob(longitude, latitude, 0.35f, -0.20f, 0.60f, 0.72f, 3.0f, spherePosition);
            const float eurasia = continentBlob(longitude, latitude, 1.00f, 0.63f, 1.80f, 0.50f, 4.0f, spherePosition);
            const float australia = continentBlob(longitude, latitude, 2.35f, -0.43f, 0.52f, 0.28f, 5.0f, spherePosition);
            const float greenland = continentBlob(longitude, latitude, -1.30f, 1.15f, 0.24f, 0.24f, 6.0f, spherePosition);
            const float shape = std::max({northAmerica, southAmerica, africa, eurasia, australia, greenland});
            const float coastNoise = fbm3(spherePosition * 7.5f + Vec3{23.0f, 9.0f, 31.0f});
            const float continental = std::clamp(shape * (0.82f + 0.32f * coastNoise) + 0.045f * (coastNoise - 0.5f), 0.0f, 1.0f);
            const float land = smoothStep(0.40f, 0.60f, continental);
            const float coast = smoothStep(0.34f, 0.49f, continental) * (1.0f - smoothStep(0.49f, 0.64f, continental));
            const float humidity = fbm3(spherePosition * 4.7f + Vec3{13.0f, 31.0f, 7.0f});
            const float elevation = fbm3(spherePosition * 12.0f + Vec3{5.0f, 23.0f, 37.0f});
            const float polarSnow = smoothStep(0.72f, 0.92f, std::abs(spherePosition.y));
            const float mountainSnow = smoothStep(0.72f, 0.88f, elevation) * land;
            const Vec3 oceanColor{0.008f + 0.012f * continental, 0.055f + 0.055f * continental, 0.17f + 0.20f * continental};
            const Vec3 dryLand{0.36f, 0.25f, 0.10f};
            const Vec3 greenLand{0.08f, 0.30f, 0.10f};
            const float vegetation = smoothStep(0.32f, 0.70f, humidity) * (1.0f - polarSnow);
            Vec3 landColor{std::lerp(dryLand.x, greenLand.x, vegetation), std::lerp(dryLand.y, greenLand.y, vegetation),
                           std::lerp(dryLand.z, greenLand.z, vegetation)};
            landColor = landColor * (0.70f + 0.50f * elevation);
            const float snow = std::clamp(polarSnow + mountainSnow, 0.0f, 1.0f);
            landColor = {std::lerp(landColor.x, 0.88f, snow), std::lerp(landColor.y, 0.90f, snow), std::lerp(landColor.z, 0.94f, snow)};
            Vec3 color{std::lerp(oceanColor.x, landColor.x, land), std::lerp(oceanColor.y, landColor.y, land),
                       std::lerp(oceanColor.z, landColor.z, land)};
            color = {std::lerp(color.x, 0.70f, coast * 0.28f), std::lerp(color.y, 0.56f, coast * 0.28f),
                     std::lerp(color.z, 0.23f, coast * 0.28f)};
            const float rough = std::lerp(0.055f, 0.62f + 0.18f * (1.0f - humidity), land);
            const size_t i = (static_cast<size_t>(y) * width + x) * 4;
            albedo[i + 0] = toByte(color.x); albedo[i + 1] = toByte(color.y); albedo[i + 2] = toByte(color.z); albedo[i + 3] = 255;
            roughness[i + 0] = toByte(rough); roughness[i + 1] = roughness[i + 0]; roughness[i + 2] = roughness[i + 0]; roughness[i + 3] = 255;
            normal[i + 0] = 128; normal[i + 1] = 128; normal[i + 2] = 255; normal[i + 3] = 255;
        }
    }
}

uint8_t toByteValue(float value) {
    return static_cast<uint8_t>(std::clamp(value * 255.0f + 0.5f, 0.0f, 255.0f));
}

// Shared-exponent HDR packed into 32 bits: 5-bit exponent, 9 bits per channel.
// The star cubemap only needs a few stops of headroom above 1.0, so this cuts
// its footprint from 16 to 4 bytes per texel without clipping the bright stars.
uint32_t packRgb9E5(float r, float g, float b) {
    constexpr float kMaxValue = 65408.0f;
    r = std::clamp(r, 0.0f, kMaxValue);
    g = std::clamp(g, 0.0f, kMaxValue);
    b = std::clamp(b, 0.0f, kMaxValue);
    const float maxChannel = std::max({r, g, b});
    if (maxChannel <= 0.0f) return 0u;
    int exponent = std::max(-16, static_cast<int>(std::floor(std::log2(maxChannel)))) + 1 + 15;
    float denom = std::ldexp(1.0f, exponent - 15 - 9);
    if (static_cast<int>(std::floor(maxChannel / denom + 0.5f)) == 512) { denom *= 2.0f; exponent += 1; }
    auto quantise = [denom](float value) {
        return static_cast<uint32_t>(std::clamp(static_cast<int>(std::floor(value / denom + 0.5f)), 0, 511));
    };
    return (static_cast<uint32_t>(exponent) << 27) | (quantise(b) << 18) | (quantise(g) << 9) | quantise(r);
}

// Box-filters an RGBA8 image into a full mip chain appended after level 0.
void buildMipChainRgba8(const std::vector<uint8_t>& base, uint32_t width, uint32_t height,
                        std::vector<uint8_t>& out, std::vector<MipLevel>& levels) {
    levels.clear();
    out = base;
    levels.push_back({0, width, height});
    uint32_t w = width, h = height;
    while (w > 1 || h > 1) {
        const uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        const size_t src = levels.back().offset;
        const size_t dst = out.size();
        out.resize(out.size() + static_cast<size_t>(nw) * nh * 4);
        for (uint32_t y = 0; y < nh; ++y) {
            const uint32_t y0 = std::min(y * 2, h - 1), y1 = std::min(y * 2 + 1, h - 1);
            for (uint32_t x = 0; x < nw; ++x) {
                const uint32_t x0 = std::min(x * 2, w - 1), x1 = std::min(x * 2 + 1, w - 1);
                const size_t a = src + (static_cast<size_t>(y0) * w + x0) * 4;
                const size_t b = src + (static_cast<size_t>(y0) * w + x1) * 4;
                const size_t c = src + (static_cast<size_t>(y1) * w + x0) * 4;
                const size_t d = src + (static_cast<size_t>(y1) * w + x1) * 4;
                const size_t o = dst + (static_cast<size_t>(y) * nw + x) * 4;
                for (size_t channel = 0; channel < 4; ++channel) {
                    out[o + channel] = static_cast<uint8_t>(
                        (out[a + channel] + out[b + channel] + out[c + channel] + out[d + channel] + 2) / 4);
                }
            }
        }
        levels.push_back({dst, nw, nh});
        w = nw; h = nh;
    }
}

// Mirrors the shader's wrap-around trilinear lookup into an R8 cube volume.
float sampleVolume8(const std::vector<uint8_t>& volume, uint32_t size, float u, float v, float w) {
    const float x = (u - std::floor(u)) * static_cast<float>(size);
    const float y = (v - std::floor(v)) * static_cast<float>(size);
    const float z = (w - std::floor(w)) * static_cast<float>(size);
    const uint32_t x0 = static_cast<uint32_t>(x) % size, x1 = (x0 + 1) % size;
    const uint32_t y0 = static_cast<uint32_t>(y) % size, y1 = (y0 + 1) % size;
    const uint32_t z0 = static_cast<uint32_t>(z) % size, z1 = (z0 + 1) % size;
    const float fx = x - std::floor(x), fy = y - std::floor(y), fz = z - std::floor(z);
    auto at = [&](uint32_t xi, uint32_t yi, uint32_t zi) {
        return static_cast<float>(volume[(static_cast<size_t>(zi) * size + yi) * size + xi]) / 255.0f;
    };
    const float c00 = at(x0, y0, z0) * (1.0f - fx) + at(x1, y0, z0) * fx;
    const float c10 = at(x0, y1, z0) * (1.0f - fx) + at(x1, y1, z0) * fx;
    const float c01 = at(x0, y0, z1) * (1.0f - fx) + at(x1, y0, z1) * fx;
    const float c11 = at(x0, y1, z1) * (1.0f - fx) + at(x1, y1, z1) * fx;
    return (c00 * (1.0f - fy) + c10 * fy) * (1.0f - fz) + (c01 * (1.0f - fy) + c11 * fy) * fz;
}

float sampleEquirectLuma(const std::vector<uint8_t>& pixels, uint32_t width, uint32_t height, float u, float v) {
    const float x = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(width - 1);
    const float y = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(height - 1);
    const uint32_t x0 = static_cast<uint32_t>(x), x1 = std::min(x0 + 1, width - 1);
    const uint32_t y0 = static_cast<uint32_t>(y), y1 = std::min(y0 + 1, height - 1);
    const float fx = x - static_cast<float>(x0), fy = y - static_cast<float>(y0);
    auto luma = [&](uint32_t xi, uint32_t yi) {
        const size_t i = (static_cast<size_t>(yi) * width + xi) * 4;
        return (static_cast<float>(pixels[i]) + static_cast<float>(pixels[i + 1]) + static_cast<float>(pixels[i + 2])) / (3.0f * 255.0f);
    };
    return (luma(x0, y0) * (1.0f - fx) + luma(x1, y0) * fx) * (1.0f - fy) +
           (luma(x0, y1) * (1.0f - fx) + luma(x1, y1) * fx) * fy;
}

// Bakes the low-frequency cloud fields into one RGBA8 volume indexed by the
// cloud deck's direction: R = coverage gate, G = base noise, B = filament warp.
// The ray march then needs one fetch for all three instead of a 2D lookup plus
// two 3D lookups (and no atan/asin) on every step.
void bakeCloudField(const std::vector<uint8_t>& baseNoise, uint32_t baseSize,
                    const std::vector<uint8_t>& detailNoise, uint32_t detailSize,
                    const std::vector<uint8_t>& coverage, uint32_t coverageWidth, uint32_t coverageHeight,
                    uint32_t size, std::vector<uint8_t>& out) {
    out.assign(static_cast<size_t>(size) * size * size * 4, 0);
    for (uint32_t z = 0; z < size; ++z) {
        const float w = (static_cast<float>(z) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
        for (uint32_t y = 0; y < size; ++y) {
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
            for (uint32_t x = 0; x < size; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
                const float inv = 1.0f / std::max(std::sqrt(u * u + v * v + w * w), 1.0e-6f);
                const float nx = u * inv, ny = v * inv, nz = w * inv;
                const float vx = nx * 0.5f + 0.5f, vy = ny * 0.5f + 0.5f, vz = nz * 0.5f + 0.5f;
                const float base = sampleVolume8(baseNoise, baseSize, vx * 1.7f, vy * 1.7f, vz * 1.7f);
                const float warp = sampleVolume8(detailNoise, detailSize, vx * 3.1f, vy * 3.1f, vz * 3.1f) - 0.5f;
                const float mapU = std::atan2(nz, nx) / (2.0f * kPi) + 0.5f;
                const float mapV = 0.5f - std::asin(std::clamp(ny, -1.0f, 1.0f)) / kPi;
                const float gate = smoothStep(0.18f, 0.52f, sampleEquirectLuma(coverage, coverageWidth, coverageHeight, mapU, mapV));
                const size_t i = ((static_cast<size_t>(z) * size + y) * size + x) * 4;
                out[i] = toByteValue(gate);
                out[i + 1] = toByteValue(base);
                out[i + 2] = toByteValue(warp + 0.5f);
                out[i + 3] = 255;
            }
        }
    }
}

Mat4 identity() {
    Mat4 r{};
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
}

VkSurfaceFormatKHR chooseSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& formats) {
    for (const auto& f : formats) {
        if (f.format == VK_FORMAT_B8G8R8A8_SRGB && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) return f;
    }
    return formats.front();
}

// FIFO is vsync-locked, so the renderer stops burning GPU time on frames the
// display will never show. MAILBOX would queue frames as fast as the GPU can
// produce them with no visible benefit.
VkPresentModeKHR choosePresentMode(const std::vector<VkPresentModeKHR>& modes, bool uncapped) {
    // Benchmark mode only: lift the vertical-sync cap so the measured frame
    // time reflects the GPU cost instead of the display refresh interval.
    if (uncapped) {
        for (const auto mode : modes) if (mode == VK_PRESENT_MODE_MAILBOX_KHR) return mode;
        for (const auto mode : modes) if (mode == VK_PRESENT_MODE_IMMEDIATE_KHR) return mode;
    }
    for (const auto mode : modes) if (mode == VK_PRESENT_MODE_FIFO_KHR) return mode;
    return modes.front();
}

VkExtent2D chooseExtent(const VkSurfaceCapabilitiesKHR& caps, GLFWwindow* window) {
    if (caps.currentExtent.width != std::numeric_limits<uint32_t>::max()) return caps.currentExtent;
    int width = 0, height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    return {
        std::clamp(static_cast<uint32_t>(width), caps.minImageExtent.width, caps.maxImageExtent.width),
        std::clamp(static_cast<uint32_t>(height), caps.minImageExtent.height, caps.maxImageExtent.height)
    };
}

} // namespace

EarthRenderer::EarthRenderer(GLFWwindow* window, bool captureSupport)
    : window_(window), captureSupport_(captureSupport) { initVulkan(); }

EarthRenderer::~EarthRenderer() {
    if (device_ != VK_NULL_HANDLE) vkDeviceWaitIdle(device_);
    cleanupSwapchain();

    if (skyPipeline_) vkDestroyPipeline(device_, skyPipeline_, nullptr);
    if (earthPipeline_) vkDestroyPipeline(device_, earthPipeline_, nullptr);
    if (atmospherePipeline_) vkDestroyPipeline(device_, atmospherePipeline_, nullptr);
    if (cloudPipeline_) vkDestroyPipeline(device_, cloudPipeline_, nullptr);
    if (cloudCompositePipeline_) vkDestroyPipeline(device_, cloudCompositePipeline_, nullptr);
    if (queryPool_) vkDestroyQueryPool(device_, queryPool_, nullptr);
    if (transmittancePipeline_) vkDestroyPipeline(device_, transmittancePipeline_, nullptr);
    if (scatteringPipeline_) vkDestroyPipeline(device_, scatteringPipeline_, nullptr);
    if (multipleScatteringPipeline_) vkDestroyPipeline(device_, multipleScatteringPipeline_, nullptr);
    if (fullscreenLayout_) vkDestroyPipelineLayout(device_, fullscreenLayout_, nullptr);
    if (sphereLayout_) vkDestroyPipelineLayout(device_, sphereLayout_, nullptr);
    if (computeLayout_) vkDestroyPipelineLayout(device_, computeLayout_, nullptr);
    if (descriptorPool_) vkDestroyDescriptorPool(device_, descriptorPool_, nullptr);
    if (graphicsSetLayout_) vkDestroyDescriptorSetLayout(device_, graphicsSetLayout_, nullptr);
    if (computeSetLayout_) vkDestroyDescriptorSetLayout(device_, computeSetLayout_, nullptr);
    if (renderPass_) vkDestroyRenderPass(device_, renderPass_, nullptr);
    if (cloudRenderPass_) vkDestroyRenderPass(device_, cloudRenderPass_, nullptr);
    if (linearSampler_) vkDestroySampler(device_, linearSampler_, nullptr);
    if (repeatSampler_) vkDestroySampler(device_, repeatSampler_, nullptr);
    if (anisoSampler_) vkDestroySampler(device_, anisoSampler_, nullptr);
    if (cubeSampler_) vkDestroySampler(device_, cubeSampler_, nullptr);
    destroyImage(transmittance_);
    destroyImage(scattering_);
    destroyImage(multipleScattering_);
    destroyImage(albedo_);
    destroyImage(roughness_);
    destroyImage(normal_);
    destroyImage(cloudCoverage_);
    destroyImage(cloudBase_);
    destroyImage(cloudDetail_);
    destroyImage(cloudBaked_);
    destroyImage(stars_);
    destroyBuffer(cameraBuffer_);
    destroyBuffer(sphereVertexBuffer_);
    destroyBuffer(sphereIndexBuffer_);
    if (imageAvailable_) vkDestroySemaphore(device_, imageAvailable_, nullptr);
    if (renderFinished_) vkDestroySemaphore(device_, renderFinished_, nullptr);
    if (inFlight_) vkDestroyFence(device_, inFlight_, nullptr);
    if (commandPool_) vkDestroyCommandPool(device_, commandPool_, nullptr);
    if (device_) vkDestroyDevice(device_, nullptr);
    if (surface_) vkDestroySurfaceKHR(instance_, surface_, nullptr);
    if (instance_) vkDestroyInstance(instance_, nullptr);
}

void EarthRenderer::initVulkan() {
    createInstance();
    createSurface();
    pickPhysicalDevice();
    createDevice();
    createCommandPool();
    createSwapchain();
    createRenderPass();
    createCloudRenderPass();
    createDepthBuffer();
    createFramebuffers();
    createCloudTarget();
    createResources();
    createDescriptors();
    createPipelines();
    createSyncObjects();
    updateCamera(0.0f);
    precomputeAtmosphereLuts();
}

void EarthRenderer::createInstance() {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Realtime Earth";
    app.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    app.pEngineName = "RealtimeEarthVk";
    app.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    app.apiVersion = VK_API_VERSION_1_2;

    uint32_t count = 0;
    const char** required = glfwGetRequiredInstanceExtensions(&count);
    std::vector<const char*> extensions(required, required + count);
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    check(vkCreateInstance(&info, nullptr, &instance_), "vkCreateInstance");
}

void EarthRenderer::createSurface() { check(glfwCreateWindowSurface(instance_, window_, nullptr, &surface_), "glfwCreateWindowSurface"); }

EarthRenderer::QueueFamily EarthRenderer::findQueueFamilies(VkPhysicalDevice device) const {
    QueueFamily result{};
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families.data());
    for (uint32_t i = 0; i < count; ++i) {
        if (families[i].queueCount && (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) result.graphics = i;
        if (families[i].queueCount && (families[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) result.compute = i;
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface_, &present);
        if (families[i].queueCount && present) result.present = i;
    }
    return result;
}

void EarthRenderer::pickPhysicalDevice() {
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance_, &count, nullptr);
    if (!count) throw std::runtime_error("No Vulkan physical device found");
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(instance_, &count, devices.data());
    for (VkPhysicalDevice candidate : devices) {
        const auto q = findQueueFamilies(candidate);
        if (q.graphics != UINT32_MAX && q.present != UINT32_MAX && q.compute != UINT32_MAX) {
            physicalDevice_ = candidate;
            queues_ = q;
            break;
        }
    }
    if (!physicalDevice_) throw std::runtime_error("No Vulkan device with graphics/present/compute queues found");
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physicalDevice_, &properties);
    timestampPeriod_ = properties.limits.timestampPeriod;
}

void EarthRenderer::createDevice() {
    std::vector<uint32_t> unique = {queues_.graphics, queues_.present, queues_.compute};
    std::sort(unique.begin(), unique.end());
    unique.erase(std::unique(unique.begin(), unique.end()), unique.end());
    const float priority = 1.0f;
    std::vector<VkDeviceQueueCreateInfo> queueInfos;
    for (const uint32_t family : unique) {
        VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        q.queueFamilyIndex = family;
        q.queueCount = 1;
        q.pQueuePriorities = &priority;
        queueInfos.push_back(q);
    }
    VkPhysicalDeviceFeatures supported{};
    vkGetPhysicalDeviceFeatures(physicalDevice_, &supported);
    VkPhysicalDeviceFeatures features{};
    // Only anisotropy is requested; everything else stays at the default-off
    // baseline so the renderer keeps running on modest GPUs.
    features.samplerAnisotropy = supported.samplerAnisotropy;
    const char* deviceExtensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.queueCreateInfoCount = static_cast<uint32_t>(queueInfos.size());
    info.pQueueCreateInfos = queueInfos.data();
    info.pEnabledFeatures = &features;
    info.enabledExtensionCount = 1;
    info.ppEnabledExtensionNames = deviceExtensions;
    check(vkCreateDevice(physicalDevice_, &info, nullptr, &device_), "vkCreateDevice");
    vkGetDeviceQueue(device_, queues_.graphics, 0, &graphicsQueue_);
    vkGetDeviceQueue(device_, queues_.present, 0, &presentQueue_);
    vkGetDeviceQueue(device_, queues_.compute, 0, &computeQueue_);
}

void EarthRenderer::createCommandPool() {
    VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    info.queueFamilyIndex = queues_.graphics;
    check(vkCreateCommandPool(device_, &info, nullptr, &commandPool_), "vkCreateCommandPool");
}

void EarthRenderer::createSwapchain() {
    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice_, surface_, &caps);
    uint32_t formatCount = 0, modeCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &formatCount, nullptr);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice_, surface_, &modeCount, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    std::vector<VkPresentModeKHR> modes(modeCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &formatCount, formats.data());
    vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice_, surface_, &modeCount, modes.data());
    const auto format = chooseSurfaceFormat(formats);
    swapchainFormat_ = format.format;
    swapchainExtent_ = chooseExtent(caps, window_);
    uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount && imageCount > caps.maxImageCount) imageCount = caps.maxImageCount;
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = surface_;
    info.minImageCount = imageCount;
    info.imageFormat = swapchainFormat_;
    info.imageColorSpace = format.colorSpace;
    info.imageExtent = swapchainExtent_;
    info.imageArrayLayers = 1;
    // TRANSFER_SRC is only requested when frame capture is enabled: it can
    // cost present throughput on some drivers.
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                      (captureSupport_ ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u);
    const uint32_t families[] = {queues_.graphics, queues_.present};
    if (queues_.graphics != queues_.present) {
        info.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        info.queueFamilyIndexCount = 2;
        info.pQueueFamilyIndices = families;
    } else info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = choosePresentMode(modes, uncappedPresent_);
    info.clipped = VK_TRUE;
    check(vkCreateSwapchainKHR(device_, &info, nullptr, &swapchain_), "vkCreateSwapchainKHR");
    vkGetSwapchainImagesKHR(device_, swapchain_, &imageCount, nullptr);
    swapchainImages_.resize(imageCount);
    vkGetSwapchainImagesKHR(device_, swapchain_, &imageCount, swapchainImages_.data());
    swapchainViews_.resize(imageCount);
    for (size_t i = 0; i < swapchainImages_.size(); ++i) {
        swapchainViews_[i] = createImageView(swapchainImages_[i], swapchainFormat_, VK_IMAGE_VIEW_TYPE_2D, 1);
    }
}

void EarthRenderer::createRenderPass() {
    VkAttachmentDescription color{};
    color.format = swapchainFormat_;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkAttachmentDescription depth{};
    depth.format = VK_FORMAT_D32_SFLOAT;
    depth.samples = VK_SAMPLE_COUNT_1_BIT;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depth.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depth.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;
    subpass.pDepthStencilAttachment = &depthRef;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    // The composite pass samples the half-resolution cloud buffer written by the
    // preceding render pass, so the fragment shader stage must be included here.
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                               VK_ACCESS_SHADER_READ_BIT;
    std::array<VkAttachmentDescription, 2> attachments{color, depth};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = static_cast<uint32_t>(attachments.size());
    info.pAttachments = attachments.data();
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 1;
    info.pDependencies = &dependency;
    check(vkCreateRenderPass(device_, &info, nullptr, &renderPass_), "vkCreateRenderPass");
}

// Single-attachment pass for the half-resolution cloud buffer. No depth: the
// cloud shell's front faces always sit in front of the planet, so the composite
// pass never needs occlusion information.
void EarthRenderer::createCloudRenderPass() {
    VkAttachmentDescription color{};
    color.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 1;
    info.pAttachments = &color;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 1;
    info.pDependencies = &dependency;
    check(vkCreateRenderPass(device_, &info, nullptr, &cloudRenderPass_), "vkCreateRenderPass cloud");
}

void EarthRenderer::createCloudTarget() {
    cloudExtent_ = {std::max(1u, static_cast<uint32_t>(swapchainExtent_.width * cloudScale_)),
                    std::max(1u, static_cast<uint32_t>(swapchainExtent_.height * cloudScale_))};
    createImage(cloudExtent_.width, cloudExtent_.height, 1, 1, 1, VK_FORMAT_R16G16B16A16_SFLOAT,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, 0, cloudTarget_);
    cloudTarget_.view = createImageView(cloudTarget_.image, cloudTarget_.format, VK_IMAGE_VIEW_TYPE_2D, 1);
    VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = cloudRenderPass_;
    info.attachmentCount = 1;
    info.pAttachments = &cloudTarget_.view;
    info.width = cloudExtent_.width;
    info.height = cloudExtent_.height;
    info.layers = 1;
    check(vkCreateFramebuffer(device_, &info, nullptr, &cloudFramebuffer_), "vkCreateFramebuffer cloud");
    // On a resize the target is rebuilt, so re-point the composite pass at it.
    if (graphicsSet_ != VK_NULL_HANDLE) {
        VkDescriptorImageInfo target{linearSampler_, cloudTarget_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, graphicsSet_, 12, 0, 1,
                                  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &target, nullptr, nullptr};
        vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    }
}

uint32_t EarthRenderer::findMemoryType(uint32_t filter, VkMemoryPropertyFlags properties) const {
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice_, &memory);
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
        if ((filter & (1u << i)) && (memory.memoryTypes[i].propertyFlags & properties) == properties) return i;
    }
    throw std::runtime_error("No compatible Vulkan memory type");
}

void EarthRenderer::createDepthBuffer() {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_D32_SFLOAT;
    info.extent = {swapchainExtent_.width, swapchainExtent_.height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    check(vkCreateImage(device_, &info, nullptr, &depthImage_), "vkCreateImage depth");
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device_, depthImage_, &requirements);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = requirements.size;
    alloc.memoryTypeIndex = findMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    check(vkAllocateMemory(device_, &alloc, nullptr, &depthMemory_), "vkAllocateMemory depth");
    check(vkBindImageMemory(device_, depthImage_, depthMemory_, 0), "vkBindImageMemory depth");
    depthView_ = createImageView(depthImage_, VK_FORMAT_D32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, 1, VK_IMAGE_ASPECT_DEPTH_BIT);
}

void EarthRenderer::createFramebuffers() {
    framebuffers_.resize(swapchainViews_.size());
    for (size_t i = 0; i < swapchainViews_.size(); ++i) {
        VkImageView attachments[] = {swapchainViews_[i], depthView_};
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        info.renderPass = renderPass_;
        info.attachmentCount = 2;
        info.pAttachments = attachments;
        info.width = swapchainExtent_.width;
        info.height = swapchainExtent_.height;
        info.layers = 1;
        check(vkCreateFramebuffer(device_, &info, nullptr, &framebuffers_[i]), "vkCreateFramebuffer");
    }
}

void EarthRenderer::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags properties, Buffer& out) {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    check(vkCreateBuffer(device_, &info, nullptr, &out.buffer), "vkCreateBuffer");
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device_, out.buffer, &requirements);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = requirements.size;
    alloc.memoryTypeIndex = findMemoryType(requirements.memoryTypeBits, properties);
    check(vkAllocateMemory(device_, &alloc, nullptr, &out.memory), "vkAllocateMemory buffer");
    check(vkBindBufferMemory(device_, out.buffer, out.memory, 0), "vkBindBufferMemory");
}

void EarthRenderer::createImage(uint32_t width, uint32_t height, uint32_t depth, uint32_t layers, uint32_t mipLevels,
                                VkFormat format, VkImageUsageFlags usage, VkImageCreateFlags flags, Image& out) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.flags = flags;
    info.imageType = depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {width, height, depth};
    info.mipLevels = mipLevels;
    info.arrayLayers = layers;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    check(vkCreateImage(device_, &info, nullptr, &out.image), "vkCreateImage");
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device_, out.image, &requirements);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = requirements.size;
    alloc.memoryTypeIndex = findMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    check(vkAllocateMemory(device_, &alloc, nullptr, &out.memory), "vkAllocateMemory image");
    check(vkBindImageMemory(device_, out.image, out.memory, 0), "vkBindImageMemory");
    out.format = format;
    out.layers = layers;
    out.mipLevels = mipLevels;
}

VkImageView EarthRenderer::createImageView(VkImage image, VkFormat format, VkImageViewType type, uint32_t layers,
                                           VkImageAspectFlags aspect, uint32_t mipLevels) const {
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = image;
    info.viewType = type;
    info.format = format;
    info.subresourceRange.aspectMask = aspect;
    info.subresourceRange.baseMipLevel = 0;
    info.subresourceRange.levelCount = mipLevels;
    info.subresourceRange.baseArrayLayer = 0;
    info.subresourceRange.layerCount = layers;
    VkImageView view = VK_NULL_HANDLE;
    check(vkCreateImageView(device_, &info, nullptr, &view), "vkCreateImageView");
    return view;
}

VkCommandBuffer EarthRenderer::beginSingleTimeCommands() const {
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandPool = commandPool_;
    alloc.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    check(vkAllocateCommandBuffers(device_, &alloc, &command), "vkAllocateCommandBuffers");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(command, &begin), "vkBeginCommandBuffer");
    return command;
}

void EarthRenderer::endSingleTimeCommands(VkCommandBuffer command) const {
    check(vkEndCommandBuffer(command), "vkEndCommandBuffer");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    check(vkQueueSubmit(graphicsQueue_, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit single time");
    check(vkQueueWaitIdle(graphicsQueue_), "vkQueueWaitIdle single time");
    vkFreeCommandBuffers(device_, commandPool_, 1, &command);
}

void EarthRenderer::transitionImage(VkImage image, VkImageLayout oldLayout, VkImageLayout newLayout,
                                    VkImageAspectFlags aspect, uint32_t layers, uint32_t mipLevels) const {
    VkCommandBuffer command = beginSingleTimeCommands();
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = aspect;
    barrier.subresourceRange.levelCount = mipLevels;
    barrier.subresourceRange.layerCount = layers;
    VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkPipelineStageFlags dstStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    }
    if (newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    } else if (newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        dstStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    }
    vkCmdPipelineBarrier(command, srcStage, dstStage,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
    endSingleTimeCommands(command);
}

void EarthRenderer::destroyImage(Image& image) {
    if (image.view) vkDestroyImageView(device_, image.view, nullptr);
    if (image.image) vkDestroyImage(device_, image.image, nullptr);
    if (image.memory) vkFreeMemory(device_, image.memory, nullptr);
    image = {};
}

void EarthRenderer::destroyBuffer(Buffer& buffer) {
    if (buffer.buffer) vkDestroyBuffer(device_, buffer.buffer, nullptr);
    if (buffer.memory) vkFreeMemory(device_, buffer.memory, nullptr);
    buffer = {};
}

void EarthRenderer::uploadBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage, Buffer& out) {
    Buffer staging{};
    createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging);
    void* mapped = nullptr;
    vkMapMemory(device_, staging.memory, 0, size, 0, &mapped);
    std::memcpy(mapped, data, static_cast<size_t>(size));
    vkUnmapMemory(device_, staging.memory);
    createBuffer(size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, out);
    VkCommandBuffer command = beginSingleTimeCommands();
    VkBufferCopy copy{0, 0, size};
    vkCmdCopyBuffer(command, staging.buffer, out.buffer, 1, &copy);
    endSingleTimeCommands(command);
    destroyBuffer(staging);
}

// Upload a 2D image or a six-layer cubemap through a host-visible staging buffer.
// The final image stays device-local and is sampled by the graphics shaders.
void EarthRenderer::uploadImage(const void* data, VkDeviceSize size, Image& image, uint32_t width, uint32_t height, uint32_t layers, VkFormat format, const std::vector<MipLevel>& mips) {
    const uint32_t mipLevels = static_cast<uint32_t>(mips.size());
    Buffer staging{};
    createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging);
    void* mapped = nullptr;
    vkMapMemory(device_, staging.memory, 0, size, 0, &mapped);
    std::memcpy(mapped, data, static_cast<size_t>(size));
    vkUnmapMemory(device_, staging.memory);
    createImage(width, height, 1, layers, mipLevels, format, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                layers == 6 ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0, image);
    image.view = createImageView(image.image, format, layers == 6 ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D, layers, VK_IMAGE_ASPECT_COLOR_BIT, mipLevels);
    transitionImage(image.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, layers, mipLevels);
    VkCommandBuffer command = beginSingleTimeCommands();
    std::vector<VkBufferImageCopy> regions;
    regions.reserve(static_cast<size_t>(layers) * mipLevels);
    for (uint32_t level = 0; level < mipLevels; ++level) {
        for (uint32_t layer = 0; layer < layers; ++layer) {
            VkBufferImageCopy region{};
            region.bufferOffset = mips[level].offset + static_cast<VkDeviceSize>(layer) * mips[level].width * mips[level].height * 4;
            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.imageSubresource.mipLevel = level;
            region.imageSubresource.baseArrayLayer = layer;
            region.imageSubresource.layerCount = 1;
            region.imageExtent = {mips[level].width, mips[level].height, 1};
            regions.push_back(region);
        }
    }
    vkCmdCopyBufferToImage(command, staging.buffer, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           static_cast<uint32_t>(regions.size()), regions.data());
    endSingleTimeCommands(command);
    transitionImage(image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, layers, mipLevels);
    destroyBuffer(staging);
}

// Upload a tightly packed 3D volume. Cloud noise uses this path, while atmospheric
// LUT volumes are written directly by compute shaders.
void EarthRenderer::uploadVolume(const void* data, VkDeviceSize size, Image& image, uint32_t width, uint32_t height,
                                 uint32_t depth, VkFormat format) {
    Buffer staging{};
    createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging);
    void* mapped = nullptr;
    vkMapMemory(device_, staging.memory, 0, size, 0, &mapped);
    std::memcpy(mapped, data, static_cast<size_t>(size));
    vkUnmapMemory(device_, staging.memory);
    createImage(width, height, depth, 1, 1, format, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, 0, image);
    image.view = createImageView(image.image, format, VK_IMAGE_VIEW_TYPE_3D, 1);
    transitionImage(image.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, 1);
    VkCommandBuffer command = beginSingleTimeCommands();
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {width, height, depth};
    vkCmdCopyBufferToImage(command, staging.buffer, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    endSingleTimeCommands(command);
    transitionImage(image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, 1);
    destroyBuffer(staging);
}

// Allocate LUT storage images, fallback material textures, 3D cloud noise,
// HDR stars, the camera UBO, and the curved sphere mesh.
void EarthRenderer::createResources() {
    // 2D transmittance and 3D scattering tables are generated once at startup.
    createImage(256, 64, 1, 1, 1, VK_FORMAT_R16G16B16A16_SFLOAT,
                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, 0, transmittance_);
    transmittance_.view = createImageView(transmittance_.image, transmittance_.format, VK_IMAGE_VIEW_TYPE_2D, 1);
    createImage(32, 128, 32, 1, 1, VK_FORMAT_R16G16B16A16_SFLOAT,
                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, 0, scattering_);
    scattering_.view = createImageView(scattering_.image, scattering_.format, VK_IMAGE_VIEW_TYPE_3D, 1);
    createImage(32, 128, 32, 1, 1, VK_FORMAT_R16G16B16A16_SFLOAT,
                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, 0, multipleScattering_);
    multipleScattering_.view = createImageView(multipleScattering_.image, multipleScattering_.format, VK_IMAGE_VIEW_TYPE_3D, 1);
    transitionImage(transmittance_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT, 1);
    transitionImage(scattering_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT, 1);
    transitionImage(multipleScattering_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT, 1);

    // Prefer production material files. The WIC path accepts PNG/JPEG/TIFF/BMP and
    // keeps this sample independent from a third-party image package on Windows.
    RgbaImage8 albedoFile, roughnessFile, normalFile;
    std::string albedoPath, roughnessPath, normalPath;
    const bool hasAlbedo = loadFirstRgba8({
        "assets/earth/albedo.png", "assets/earth/albedo.jpg", "assets/earth/albedo.jpeg",
        "assets/earth/albedo.tif", "assets/earth/albedo.bmp"}, albedoFile, albedoPath) ||
        loadFirstKtx2Rgba8({"assets/earth/albedo.ktx2"}, albedoFile, albedoPath);
    const bool hasRoughness = loadFirstRgba8({
        "assets/earth/roughness.png", "assets/earth/roughness.jpg", "assets/earth/roughness.jpeg",
        "assets/earth/roughness.tif", "assets/earth/roughness.bmp"}, roughnessFile, roughnessPath) ||
        loadFirstKtx2Rgba8({"assets/earth/roughness.ktx2"}, roughnessFile, roughnessPath);
    const bool hasNormal = loadFirstRgba8({
        "assets/earth/normal.png", "assets/earth/normal.jpg", "assets/earth/normal.jpeg",
        "assets/earth/normal.tif", "assets/earth/normal.bmp"}, normalFile, normalPath) ||
        loadFirstKtx2Rgba8({"assets/earth/normal.ktx2"}, normalFile, normalPath);

    constexpr uint32_t fallbackEarthWidth = 512;
    constexpr uint32_t fallbackEarthHeight = 256;
    std::vector<uint8_t> fallbackAlbedo;
    std::vector<uint8_t> fallbackRoughness;
    std::vector<uint8_t> fallbackNormal;
    const uint32_t earthWidth = hasAlbedo ? albedoFile.width : fallbackEarthWidth;
    const uint32_t earthHeight = hasAlbedo ? albedoFile.height : fallbackEarthHeight;
    makeFallbackEarthTextures(fallbackAlbedo, fallbackRoughness, fallbackNormal, earthWidth, earthHeight);
    const std::vector<uint8_t>& albedoPixels = hasAlbedo ? albedoFile.pixels : fallbackAlbedo;
    const std::vector<uint8_t>& roughnessPixels = hasRoughness ? roughnessFile.pixels : fallbackRoughness;
    const std::vector<uint8_t>& normalPixels = hasNormal ? normalFile.pixels : fallbackNormal;
    const uint32_t roughnessWidth = hasRoughness ? roughnessFile.width : earthWidth;
    const uint32_t roughnessHeight = hasRoughness ? roughnessFile.height : earthHeight;
    const uint32_t normalWidth = hasNormal ? normalFile.width : earthWidth;
    const uint32_t normalHeight = hasNormal ? normalFile.height : earthHeight;
    std::cout << "[assets] Earth albedo: " << (hasAlbedo ? albedoPath : "procedural fallback") << "\n";
    std::cout << "[assets] Earth roughness: " << (hasRoughness ? roughnessPath : "procedural fallback") << "\n";
    std::cout << "[assets] Earth normal: " << (hasNormal ? normalPath : "flat fallback") << "\n";

    RgbaImage8 cloudCoverageFile;
    std::string cloudCoveragePath;
    const bool hasCloudCoverage = loadFirstRgba8({
        "assets/earth/clouds.png", "assets/earth/clouds.jpg", "assets/earth/clouds.jpeg",
        "assets/earth/clouds.tif", "assets/earth/clouds.bmp"}, cloudCoverageFile, cloudCoveragePath) ||
        loadFirstKtx2Rgba8({"assets/earth/clouds.ktx2"}, cloudCoverageFile, cloudCoveragePath);
    std::vector<uint8_t> fallbackCloudCoverage{0, 0, 0, 255};
    const std::vector<uint8_t>& cloudCoveragePixels = hasCloudCoverage ? cloudCoverageFile.pixels : fallbackCloudCoverage;
    const uint32_t cloudCoverageWidth = hasCloudCoverage ? cloudCoverageFile.width : 1;
    const uint32_t cloudCoverageHeight = hasCloudCoverage ? cloudCoverageFile.height : 1;
    std::cout << "[assets] Cloud coverage: " << (hasCloudCoverage ? cloudCoveragePath : "procedural fallback") << "\n";

    constexpr uint32_t fallbackNoiseSize = 32;
    uint32_t cloudNoiseSize = fallbackNoiseSize;
    uint32_t detailNoiseSize = fallbackNoiseSize;
    std::vector<uint8_t> cloudNoise;
    std::vector<uint8_t> detailNoise;
    std::string cloudNoisePath, detailNoisePath;
    const bool hasCloudNoise = loadFirstRawVolume({
        "assets/noise/cloud_base_32.raw", "assets/noise/cloud_base_64.raw",
        "assets/noise/cloud_base_128.raw", "assets/noise/cloud_base.bin"},
        cloudNoiseSize, cloudNoise, cloudNoisePath) ||
        loadFirstKtx2Volume({"assets/noise/cloud_base_32.ktx2", "assets/noise/cloud_base_64.ktx2", "assets/noise/cloud_base_128.ktx2"},
                            cloudNoiseSize, cloudNoise, cloudNoisePath);
    const bool hasDetailNoise = loadFirstRawVolume({
        "assets/noise/cloud_detail_32.raw", "assets/noise/cloud_detail_64.raw",
        "assets/noise/cloud_detail_128.raw", "assets/noise/cloud_detail.bin"},
        detailNoiseSize, detailNoise, detailNoisePath) ||
        loadFirstKtx2Volume({"assets/noise/cloud_detail_32.ktx2", "assets/noise/cloud_detail_64.ktx2", "assets/noise/cloud_detail_128.ktx2"},
                            detailNoiseSize, detailNoise, detailNoisePath);
    if (!hasCloudNoise) {
        cloudNoiseSize = fallbackNoiseSize;
        cloudNoise.resize(static_cast<size_t>(cloudNoiseSize) * cloudNoiseSize * cloudNoiseSize);
        for (uint32_t z = 0; z < cloudNoiseSize; ++z) for (uint32_t y = 0; y < cloudNoiseSize; ++y) for (uint32_t x = 0; x < cloudNoiseSize; ++x) {
            const size_t i = (static_cast<size_t>(z) * cloudNoiseSize + y) * cloudNoiseSize + x;
            const Vec3 q{static_cast<float>(x) * 0.16f, static_cast<float>(y) * 0.16f, static_cast<float>(z) * 0.16f};
            cloudNoise[i] = static_cast<uint8_t>(std::clamp((0.34f + 0.50f * fbm3(q + Vec3{3.0f, 17.0f, 29.0f})) * 255.0f, 0.0f, 255.0f));
        }
    }
    if (!hasDetailNoise) {
        detailNoiseSize = fallbackNoiseSize;
        detailNoise.resize(static_cast<size_t>(detailNoiseSize) * detailNoiseSize * detailNoiseSize);
        for (uint32_t z = 0; z < detailNoiseSize; ++z) for (uint32_t y = 0; y < detailNoiseSize; ++y) for (uint32_t x = 0; x < detailNoiseSize; ++x) {
            const size_t i = (static_cast<size_t>(z) * detailNoiseSize + y) * detailNoiseSize + x;
            const Vec3 q{static_cast<float>(x) * 0.16f, static_cast<float>(y) * 0.16f, static_cast<float>(z) * 0.16f};
            detailNoise[i] = static_cast<uint8_t>(std::clamp((0.24f + 0.76f * fbm3(q * 2.7f + Vec3{41.0f, 7.0f, 13.0f})) * 255.0f, 0.0f, 255.0f));
        }
    }
    std::cout << "[assets] Cloud base: " << (hasCloudNoise ? cloudNoisePath : "procedural fallback") << "\n";
    std::cout << "[assets] Cloud detail: " << (hasDetailNoise ? detailNoisePath : "procedural fallback") << "\n";
    // Try real Radiance RGBE faces first. The fallback keeps the sample runnable
    // before production sky and terrain assets are installed.
    std::vector<float> starPixels;
    uint32_t starWidth = 1, starHeight = 1;
    const std::array<std::string, 6> starFaces{
        "assets/stars/px.hdr", "assets/stars/nx.hdr", "assets/stars/py.hdr",
        "assets/stars/ny.hdr", "assets/stars/pz.hdr", "assets/stars/nz.hdr"
    };
    if (!loadHdrCubemap(starFaces, starPixels, starWidth, starHeight)) {
        // HDR fallback keeps a clean checkout runnable. Replacing this vector
        // with decoded assets does not change descriptor bindings.
        starPixels.resize(24, 0.0f);
        for (uint32_t i = 0; i < 6; ++i) starPixels[i * 4 + 3] = 1.0f;
    }
    // Earth material maps get a full mip chain so minified views stop aliasing
    // and stay cache friendly.
    auto uploadRgba8WithMips = [this](const std::vector<uint8_t>& pixels, Image& image, uint32_t width, uint32_t height) {
        std::vector<uint8_t> chain;
        std::vector<MipLevel> levels;
        buildMipChainRgba8(pixels, width, height, chain, levels);
        uploadImage(chain.data(), chain.size(), image, width, height, 1, VK_FORMAT_R8G8B8A8_UNORM, levels);
    };
    uploadRgba8WithMips(albedoPixels, albedo_, earthWidth, earthHeight);
    uploadRgba8WithMips(roughnessPixels, roughness_, roughnessWidth, roughnessHeight);
    uploadRgba8WithMips(normalPixels, normal_, normalWidth, normalHeight);
    uploadImage(cloudCoveragePixels.data(), cloudCoveragePixels.size(), cloudCoverage_, cloudCoverageWidth, cloudCoverageHeight, 1,
                VK_FORMAT_R8G8B8A8_UNORM, {{0, cloudCoverageWidth, cloudCoverageHeight}});
    uploadVolume(cloudNoise.data(), cloudNoise.size(), cloudBase_, cloudNoiseSize, cloudNoiseSize, cloudNoiseSize, VK_FORMAT_R8_UNORM);
    uploadVolume(detailNoise.data(), detailNoise.size(), cloudDetail_, detailNoiseSize, detailNoiseSize, detailNoiseSize, VK_FORMAT_R8_UNORM);

    // Low-frequency cloud fields baked into one volume: R = coverage gate,
    // G = base noise, B = filament warp. The ray march samples all three at once.
    constexpr uint32_t cloudBakedSize = 192;
    std::vector<uint8_t> bakedCloud;
    bakeCloudField(cloudNoise, cloudNoiseSize, detailNoise, detailNoiseSize, cloudCoveragePixels,
                   cloudCoverageWidth, cloudCoverageHeight, cloudBakedSize, bakedCloud);
    uploadVolume(bakedCloud.data(), bakedCloud.size(), cloudBaked_, cloudBakedSize, cloudBakedSize, cloudBakedSize, VK_FORMAT_R8G8B8A8_UNORM);

    // Stars packed as shared-exponent RGB9E5: 4 bytes per texel instead of 16.
    std::vector<uint32_t> starPacked(starPixels.size() / 4);
    for (size_t i = 0; i < starPacked.size(); ++i) {
        starPacked[i] = packRgb9E5(starPixels[i * 4], starPixels[i * 4 + 1], starPixels[i * 4 + 2]);
    }
    uploadImage(starPacked.data(), starPacked.size() * sizeof(uint32_t), stars_, starWidth, starHeight, 6,
                VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, {{0, starWidth, starHeight}});

    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = VK_FILTER_LINEAR;
    sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.maxLod = 1.0f;
    check(vkCreateSampler(device_, &sampler, nullptr, &linearSampler_), "vkCreateSampler linear");
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    check(vkCreateSampler(device_, &sampler, nullptr, &repeatSampler_), "vkCreateSampler repeat");
    // Mip-mapped, anisotropically filtered sampler for the Earth material maps.
    // Anisotropy needs the feature enabled at device creation; fall back to
    // plain trilinear when the device cannot do it.
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physicalDevice_, &properties);
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    sampler.anisotropyEnable = properties.limits.maxSamplerAnisotropy > 1.0f ? VK_TRUE : VK_FALSE;
    sampler.maxAnisotropy = std::min(8.0f, properties.limits.maxSamplerAnisotropy);
    check(vkCreateSampler(device_, &sampler, nullptr, &anisoSampler_), "vkCreateSampler aniso");
    sampler.anisotropyEnable = VK_FALSE;
    sampler.maxAnisotropy = 1.0f;
    sampler.maxLod = 1.0f;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    check(vkCreateSampler(device_, &sampler, nullptr, &cubeSampler_), "vkCreateSampler cube");

    createBuffer(sizeof(CameraGpu), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, cameraBuffer_);

    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    constexpr uint32_t rings = 96, segments = 192;
    for (uint32_t y = 0; y <= rings; ++y) {
        const float v = static_cast<float>(y) / rings;
        const float phi = v * kPi;
        for (uint32_t x = 0; x <= segments; ++x) {
            const float u = static_cast<float>(x) / segments;
            const float theta = u * 2.0f * kPi - kPi;
            const Vec3 p{std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta)};
            vertices.push_back({p.x, p.y, p.z, p.x, p.y, p.z, u, v});
        }
    }
    for (uint32_t y = 0; y < rings; ++y) for (uint32_t x = 0; x < segments; ++x) {
        const uint32_t i0 = y * (segments + 1) + x;
        const uint32_t i1 = i0 + 1, i2 = i0 + segments + 1, i3 = i2 + 1;
        indices.insert(indices.end(), {i0, i1, i2, i1, i3, i2});
    }
    sphereIndexCount_ = static_cast<uint32_t>(indices.size());
    uploadBuffer(vertices.data(), sizeof(Vertex) * vertices.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, sphereVertexBuffer_);
    uploadBuffer(indices.data(), sizeof(uint32_t) * indices.size(), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, sphereIndexBuffer_);
}

// Graphics bindings are shared by sky, atmosphere, Earth, and clouds. Compute
// bindings are separate because storage images are needed during LUT generation.
void EarthRenderer::createDescriptors() {
    std::array<VkDescriptorSetLayoutBinding, 13> graphicsBindings{};
    graphicsBindings[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    for (uint32_t i = 1; i < 13; ++i) graphicsBindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo graphicsInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    graphicsInfo.bindingCount = static_cast<uint32_t>(graphicsBindings.size());
    graphicsInfo.pBindings = graphicsBindings.data();
    check(vkCreateDescriptorSetLayout(device_, &graphicsInfo, nullptr, &graphicsSetLayout_), "vkCreateDescriptorSetLayout graphics");

    std::array<VkDescriptorSetLayoutBinding, 7> computeBindings{};
    computeBindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    computeBindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    computeBindings[2] = {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    computeBindings[3] = {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    computeBindings[4] = {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    computeBindings[5] = {5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    computeBindings[6] = {6, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo computeInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    computeInfo.bindingCount = static_cast<uint32_t>(computeBindings.size());
    computeInfo.pBindings = computeBindings.data();
    check(vkCreateDescriptorSetLayout(device_, &computeInfo, nullptr, &computeSetLayout_), "vkCreateDescriptorSetLayout compute");

    // graphicsSet_ and cloudSet_ each bind 12 samplers, computeSet_ binds 3.
    std::array<VkDescriptorPoolSize, 3> sizes{{
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 28},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 6}
    }};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 3;
    pool.poolSizeCount = static_cast<uint32_t>(sizes.size());
    pool.pPoolSizes = sizes.data();
    check(vkCreateDescriptorPool(device_, &pool, nullptr, &descriptorPool_), "vkCreateDescriptorPool");
    std::array<VkDescriptorSetLayout, 3> layouts{graphicsSetLayout_, graphicsSetLayout_, computeSetLayout_};
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = descriptorPool_;
    allocate.descriptorSetCount = 3;
    allocate.pSetLayouts = layouts.data();
    std::array<VkDescriptorSet, 3> sets{};
    check(vkAllocateDescriptorSets(device_, &allocate, sets.data()), "vkAllocateDescriptorSets");
    graphicsSet_ = sets[0]; cloudSet_ = sets[1]; computeSet_ = sets[2];

    VkDescriptorBufferInfo cameraInfo{cameraBuffer_.buffer, 0, sizeof(CameraGpu)};
    std::array<VkDescriptorImageInfo, 12> graphicsImages{{
        {linearSampler_, transmittance_.view, VK_IMAGE_LAYOUT_GENERAL},
        {linearSampler_, scattering_.view, VK_IMAGE_LAYOUT_GENERAL},
        {linearSampler_, multipleScattering_.view, VK_IMAGE_LAYOUT_GENERAL},
        {anisoSampler_, albedo_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {anisoSampler_, roughness_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {anisoSampler_, normal_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {repeatSampler_, cloudBase_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {repeatSampler_, cloudDetail_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {linearSampler_, cloudCoverage_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {cubeSampler_, stars_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {repeatSampler_, cloudBaked_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {linearSampler_, cloudTarget_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
    }};
    std::array<VkWriteDescriptorSet, 13> graphicsWrites{};
    graphicsWrites[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, graphicsSet_, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &cameraInfo, nullptr};
    for (uint32_t i = 1; i < 13; ++i) graphicsWrites[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, graphicsSet_, i, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &graphicsImages[i - 1], nullptr, nullptr};

    std::array<VkDescriptorImageInfo, 6> computeImages{{
        {linearSampler_, transmittance_.view, VK_IMAGE_LAYOUT_GENERAL},
        {nullptr, transmittance_.view, VK_IMAGE_LAYOUT_GENERAL},
        {linearSampler_, scattering_.view, VK_IMAGE_LAYOUT_GENERAL},
        {nullptr, scattering_.view, VK_IMAGE_LAYOUT_GENERAL},
        {linearSampler_, multipleScattering_.view, VK_IMAGE_LAYOUT_GENERAL},
        {nullptr, multipleScattering_.view, VK_IMAGE_LAYOUT_GENERAL}
    }};
    std::array<VkWriteDescriptorSet, 7> computeWrites{};
    for (uint32_t i = 0; i < 6; ++i) {
        const VkDescriptorType type = (i % 2 == 0) ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        computeWrites[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, computeSet_, i, 0, 1, type, &computeImages[i], nullptr, nullptr};
    }
    computeWrites[6] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, computeSet_, 6, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &cameraInfo, nullptr};
    vkUpdateDescriptorSets(device_, static_cast<uint32_t>(graphicsWrites.size()), graphicsWrites.data(), 0, nullptr);

    // The half-resolution cloud pass renders into cloudTarget_, so its own set
    // must not reference that image at binding 12. Everything else is shared.
    std::array<VkDescriptorImageInfo, 12> cloudImages = graphicsImages;
    cloudImages[11] = {linearSampler_, cloudCoverage_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    std::array<VkWriteDescriptorSet, 13> cloudWrites{};
    cloudWrites[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, cloudSet_, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &cameraInfo, nullptr};
    for (uint32_t i = 1; i < 13; ++i) cloudWrites[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, cloudSet_, i, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &cloudImages[i - 1], nullptr, nullptr};
    vkUpdateDescriptorSets(device_, static_cast<uint32_t>(cloudWrites.size()), cloudWrites.data(), 0, nullptr);
    vkUpdateDescriptorSets(device_, static_cast<uint32_t>(computeWrites.size()), computeWrites.data(), 0, nullptr);
}

VkShaderModule EarthRenderer::loadShader(const std::string& path) const {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) file.open(std::string("build/") + path, std::ios::binary | std::ios::ate);
    if (!file) file.open(std::string("../") + path, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("Cannot open shader: " + path + " (run from build directory or project root)");
    const auto size = static_cast<size_t>(file.tellg());
    std::vector<char> bytes(size);
    file.seekg(0); file.read(bytes.data(), static_cast<std::streamsize>(size));
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = bytes.size();
    info.pCode = reinterpret_cast<const uint32_t*>(bytes.data());
    VkShaderModule module = VK_NULL_HANDLE;
    check(vkCreateShaderModule(device_, &info, nullptr, &module), "vkCreateShaderModule");
    return module;
}

void EarthRenderer::createPipelines() {
    auto makeGraphics = [&](const char* vert, const char* frag, VkPipelineLayout& layout, VkPipeline& pipeline,
                            bool sphere, bool depthTest, bool depthWrite, bool blend,
                            VkRenderPass renderPass, bool premultiplied) {
        VkShaderModule vs = loadShader(std::string("shaders/") + vert);
        VkShaderModule fs = loadShader(std::string("shaders/") + frag);
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr};
        VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkVertexInputBindingDescription binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
        std::array<VkVertexInputAttributeDescription, 3> attributes{{
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, px)},
            {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, nx)},
            {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, u)}
        }};
        if (sphere) { vertexInput.vertexBindingDescriptionCount = 1; vertexInput.pVertexBindingDescriptions = &binding; vertexInput.vertexAttributeDescriptionCount = 3; vertexInput.pVertexAttributeDescriptions = attributes.data(); }
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = sphere ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = 1; viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL; raster.lineWidth = 1.0f;
        // Front shell fragments are enough because the atmosphere and cloud shaders integrate their ray intervals explicitly.
        raster.cullMode = sphere ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
        raster.frontFace = sphere ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depth.depthTestEnable = depthTest; depth.depthWriteEnable = depthWrite; depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkPipelineColorBlendAttachmentState color{};
        color.blendEnable = blend;
        // Premultiplied sources (the half-resolution cloud buffer) blend with ONE
        // so bilinear upsampling never darkens the edges.
        color.srcColorBlendFactor = premultiplied ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
        color.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; color.colorBlendOp = VK_BLEND_OP_ADD;
        color.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE; color.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; color.alphaBlendOp = VK_BLEND_OP_ADD; color.colorWriteMask = 0xF;
        VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blending.attachmentCount = 1; blending.pAttachments = &color;
        std::array<VkDynamicState, 2> dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size()); dynamic.pDynamicStates = dynamicStates.data();
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1; layoutInfo.pSetLayouts = &graphicsSetLayout_;
        if (!layout) check(vkCreatePipelineLayout(device_, &layoutInfo, nullptr, &layout), "vkCreatePipelineLayout graphics");
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.stageCount = 2; info.pStages = stages; info.pVertexInputState = &vertexInput; info.pInputAssemblyState = &assembly; info.pViewportState = &viewport;
        info.pRasterizationState = &raster; info.pMultisampleState = &multisample; info.pDepthStencilState = &depth; info.pColorBlendState = &blending; info.pDynamicState = &dynamic;
        info.layout = layout; info.renderPass = renderPass; info.subpass = 0;
        check(vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), "vkCreateGraphicsPipelines");
        vkDestroyShaderModule(device_, vs, nullptr); vkDestroyShaderModule(device_, fs, nullptr);
    };
    // Opaque Earth first: its depth lets the sky skip the planet disc entirely.
    // The planet edge is antialiased in the fragment shader and blended over
    // the sky, so the sky is drawn first and the Earth uses premultiplied
    // blending (coverage in alpha).
    makeGraphics("earth.vert.spv", "earth.frag.spv", fullscreenLayout_, earthPipeline_, true, true, true, true, renderPass_, true);
    makeGraphics("fullscreen.vert.spv", "sky.frag.spv", fullscreenLayout_, skyPipeline_, false, false, false, false, renderPass_, false);
    makeGraphics("atmosphere.vert.spv", "atmosphere.frag.spv", fullscreenLayout_, atmospherePipeline_, true, false, false, true, renderPass_, false);
    makeGraphics("fullscreen.vert.spv", "cloud_composite.frag.spv", fullscreenLayout_, cloudCompositePipeline_, false, false, false, true, renderPass_, true);
    // Clouds march into the half-resolution pass, writing premultiplied colour.
    makeGraphics("cloud.vert.spv", "cloud.frag.spv", fullscreenLayout_, cloudPipeline_, true, false, false, false, cloudRenderPass_, false);

    auto makeCompute = [&](const char* file, VkPipeline& pipeline) {
        VkShaderModule shader = loadShader(std::string("shaders/") + file);
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1; layoutInfo.pSetLayouts = &computeSetLayout_;
        if (!computeLayout_) check(vkCreatePipelineLayout(device_, &layoutInfo, nullptr, &computeLayout_), "vkCreatePipelineLayout compute");
        VkPipelineShaderStageCreateInfo stage{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; stage.module = shader; stage.pName = "main";
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage = stage; info.layout = computeLayout_;
        check(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), "vkCreateComputePipelines");
        vkDestroyShaderModule(device_, shader, nullptr);
    };
    makeCompute("transmittance.comp.spv", transmittancePipeline_);
    makeCompute("scattering.comp.spv", scatteringPipeline_);
    makeCompute("multiple_scattering.comp.spv", multipleScatteringPipeline_);
}

void EarthRenderer::createSyncObjects() {
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    check(vkCreateSemaphore(device_, &semaphore, nullptr, &imageAvailable_), "vkCreateSemaphore imageAvailable");
    check(vkCreateSemaphore(device_, &semaphore, nullptr, &renderFinished_), "vkCreateSemaphore renderFinished");
    check(vkCreateFence(device_, &fence, nullptr, &inFlight_), "vkCreateFence");

    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = commandPool_;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    // Three timestamps per frame: frame start, cloud pass end, frame end.
    VkQueryPoolCreateInfo pool{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    pool.queryType = VK_QUERY_TYPE_TIMESTAMP;
    pool.queryCount = 3;
    check(vkCreateQueryPool(device_, &pool, nullptr, &queryPool_), "vkCreateQueryPool");
    check(vkAllocateCommandBuffers(device_, &alloc, &frameCommandBuffer_), "vkAllocateCommandBuffers frame");
}
// Dispatch the startup LUT passes in dependency order:
// transmittance -> single scattering -> approximate multiple scattering.
void EarthRenderer::precomputeAtmosphereLuts() {
    VkCommandBuffer command = beginSingleTimeCommands();
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, transmittancePipeline_);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, computeLayout_, 0, 1, &computeSet_, 0, nullptr);
    vkCmdDispatch(command, 16, 4, 1);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, scatteringPipeline_);
    vkCmdDispatch(command, 4, 16, 8);
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, multipleScatteringPipeline_);
    vkCmdDispatch(command, 4, 16, 8);
    // Make LUT writes visible to the later fragment stages on the graphics queue.
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 1, &barrier, 0, nullptr, 0, nullptr);
    endSingleTimeCommands(command);
}

Mat4 EarthRenderer::perspective(float fovY, float aspect, float nearPlane, float farPlane) {
    Mat4 result{};
    const float tanHalf = std::tan(fovY * 0.5f);
    result.m[0] = 1.0f / (aspect * tanHalf);
    result.m[5] = 1.0f / tanHalf;
    result.m[10] = farPlane / (nearPlane - farPlane);
    result.m[11] = -1.0f;
    result.m[14] = (nearPlane * farPlane) / (nearPlane - farPlane);
    return result;
}

Mat4 EarthRenderer::lookAt(Vec3 eye, Vec3 target, Vec3 up) {
    const Vec3 f = normalize(target - eye), s = normalize(cross(f, up)), u = cross(s, f);
    Mat4 result = identity();
    result.m[0] = s.x; result.m[4] = s.y; result.m[8] = s.z;
    result.m[1] = u.x; result.m[5] = u.y; result.m[9] = u.z;
    result.m[2] = -f.x; result.m[6] = -f.y; result.m[10] = -f.z;
    result.m[12] = -dot(s, eye); result.m[13] = -dot(u, eye); result.m[14] = dot(f, eye);
    return result;
}

void EarthRenderer::setOrbit(float yaw, float pitch, float distance) { orbitYaw_ = yaw; orbitPitch_ = pitch; orbitDistance_ = distance; }
void EarthRenderer::setStarRotation(float radians) { camera_.starRotation = radians; }
void EarthRenderer::setEarthRotation(float yaw, float pitch) { camera_.earthYaw = yaw; camera_.earthPitch = pitch; }

// Upload the camera in planet-centered meters. The same block is consumed by
// vertex, fragment, and compute shaders, with only the descriptor binding changed.
void EarthRenderer::updateCamera(float deltaSeconds) {
    time_ += deltaSeconds;
    const Vec3 eye{
        orbitDistance_ * std::cos(orbitPitch_) * std::sin(orbitYaw_),
        orbitDistance_ * std::sin(orbitPitch_),
        orbitDistance_ * std::cos(orbitPitch_) * std::cos(orbitYaw_)
    };
    int width = 1, height = 1;
    glfwGetFramebufferSize(window_, &width, &height);
    camera_.view = lookAt(eye, {0, 0, 0}, {0, 1, 0});
    camera_.proj = perspective(45.0f * kPi / 180.0f, std::max(width, 1) / static_cast<float>(std::max(height, 1)), 1000.0f, 3.0e8f);
    camera_.cameraPosition = eye;
    camera_.time = time_;
    camera_.sunDirection = normalize({0.35f, 0.25f, 0.90f});
    camera_.viewportWidth = static_cast<float>(width);
    camera_.viewportHeight = static_cast<float>(height);
    void* mapped = nullptr;
    vkMapMemory(device_, cameraBuffer_.memory, 0, sizeof(CameraGpu), 0, &mapped);
    std::memcpy(mapped, &camera_, sizeof(CameraGpu));
    vkUnmapMemory(device_, cameraBuffer_.memory);
}

// Frame order: the cloud deck marches into a half-resolution buffer, then the
// main pass draws opaque Earth, the depth-tested sky, the atmosphere shell and
// finally composites the cloud buffer on top.
void EarthRenderer::recordCommandBuffer(VkCommandBuffer command, uint32_t imageIndex) {
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    check(vkBeginCommandBuffer(command, &begin), "vkBeginCommandBuffer frame");
    if (gpuTiming_) {
        vkCmdResetQueryPool(command, queryPool_, 0, 3);
        vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queryPool_, 0);
    }
    const VkDeviceSize offset = 0;

    // --- Pass 1: cloud ray march at half resolution, premultiplied ---
    VkClearValue cloudClear{};
    cloudClear.color = {{0.0f, 0.0f, 0.0f, 0.0f}};
    VkRenderPassBeginInfo cloudPass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    cloudPass.renderPass = cloudRenderPass_;
    cloudPass.framebuffer = cloudFramebuffer_;
    cloudPass.renderArea.extent = cloudExtent_;
    cloudPass.clearValueCount = 1;
    cloudPass.pClearValues = &cloudClear;
    if (cloudsEnabled_) {
    vkCmdBeginRenderPass(command, &cloudPass, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport cloudViewport{0, 0, static_cast<float>(cloudExtent_.width), static_cast<float>(cloudExtent_.height), 0, 1};
    VkRect2D cloudScissor{{0, 0}, cloudExtent_};
    vkCmdSetViewport(command, 0, 1, &cloudViewport); vkCmdSetScissor(command, 0, 1, &cloudScissor);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, fullscreenLayout_, 0, 1, &cloudSet_, 0, nullptr);
    vkCmdBindVertexBuffers(command, 0, 1, &sphereVertexBuffer_.buffer, &offset);
    vkCmdBindIndexBuffer(command, sphereIndexBuffer_.buffer, 0, VK_INDEX_TYPE_UINT32);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, cloudPipeline_);
    vkCmdDrawIndexed(command, sphereIndexCount_, 1, 0, 0, 0);
    vkCmdEndRenderPass(command);
    }

    if (gpuTiming_) vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queryPool_, 1);
    // --- Pass 2: main scene ---
    VkClearValue clears[2]{};
    clears[0].color = {{0.001f, 0.002f, 0.008f, 1.0f}};
    clears[1].depthStencil = {1.0f, 0};
    VkRenderPassBeginInfo render{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    render.renderPass = renderPass_; render.framebuffer = framebuffers_[imageIndex]; render.renderArea.extent = swapchainExtent_;
    render.clearValueCount = 2; render.pClearValues = clears;
    vkCmdBeginRenderPass(command, &render, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport viewport{0, 0, static_cast<float>(swapchainExtent_.width), static_cast<float>(swapchainExtent_.height), 0, 1};
    VkRect2D scissor{{0, 0}, swapchainExtent_};
    vkCmdSetViewport(command, 0, 1, &viewport); vkCmdSetScissor(command, 0, 1, &scissor);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, fullscreenLayout_, 0, 1, &graphicsSet_, 0, nullptr);
    vkCmdBindVertexBuffers(command, 0, 1, &sphereVertexBuffer_.buffer, &offset);
    vkCmdBindIndexBuffer(command, sphereIndexBuffer_.buffer, 0, VK_INDEX_TYPE_UINT32);
    // Sky first, then the planet on top of it: the Earth pass blends its
    // one-pixel antialiased rim into the stars instead of cutting them.
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, skyPipeline_);
    vkCmdDraw(command, 3, 1, 0, 0);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, earthPipeline_);
    vkCmdDrawIndexed(command, sphereIndexCount_, 1, 0, 0, 0);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, atmospherePipeline_);
    vkCmdDrawIndexed(command, sphereIndexCount_, 1, 0, 0, 0);
    if (cloudsEnabled_) {
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, cloudCompositePipeline_);
        vkCmdDraw(command, 3, 1, 0, 0);
    }
    vkCmdEndRenderPass(command);
    if (gpuTiming_) vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queryPool_, 2);
    check(vkEndCommandBuffer(command), "vkEndCommandBuffer frame");
}

void EarthRenderer::drawFrame(float deltaSeconds) {
    updateCamera(deltaSeconds);
    vkWaitForFences(device_, 1, &inFlight_, VK_TRUE, UINT64_MAX);
    if (gpuTiming_ && gpuTimingValid_) {
        uint64_t stamps[3]{};
        if (vkGetQueryPoolResults(device_, queryPool_, 0, 3, sizeof(stamps), stamps, sizeof(uint64_t),
                                 VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS) {
            const double toMs = static_cast<double>(timestampPeriod_) / 1.0e6;
            lastCloudMs_ = static_cast<double>(stamps[1] - stamps[0]) * toMs;
            lastGpuMs_ = static_cast<double>(stamps[2] - stamps[0]) * toMs;
        }
    }
    uint32_t imageIndex = 0;
    VkResult result = vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX, imageAvailable_, VK_NULL_HANDLE, &imageIndex);
    if (result == VK_ERROR_OUT_OF_DATE_KHR) { recreateSwapchain(); return; }
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) check(result, "vkAcquireNextImageKHR");
    // Reset only after acquire succeeds. An out-of-date acquire must leave the
    // fence signaled so the next frame cannot deadlock waiting for it.
    vkResetFences(device_, 1, &inFlight_);
    check(vkResetCommandBuffer(frameCommandBuffer_, 0), "vkResetCommandBuffer frame");
    gpuTimingValid_ = gpuTiming_;
    recordCommandBuffer(frameCommandBuffer_, imageIndex);
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1; submit.pWaitSemaphores = &imageAvailable_; submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1; submit.pCommandBuffers = &frameCommandBuffer_; submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &renderFinished_;
    check(vkQueueSubmit(graphicsQueue_, 1, &submit, inFlight_), "vkQueueSubmit frame");
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1; present.pWaitSemaphores = &renderFinished_; present.swapchainCount = 1; present.pSwapchains = &swapchain_; present.pImageIndices = &imageIndex;
    result = vkQueuePresentKHR(presentQueue_, &present);
    lastImageIndex_ = imageIndex;
    hasPresentedFrame_ = true;
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR || framebufferResized_) { framebufferResized_ = false; recreateSwapchain(); }
    else check(result, "vkQueuePresentKHR");
}

bool EarthRenderer::captureFrame(const std::string& path) {
    if (!captureSupport_ || !hasPresentedFrame_ || swapchainImages_.empty()) return false;
    // Presentation is asynchronous; idle the whole device so the presentation
    // engine has released the image before we transition it for the copy.
    check(vkDeviceWaitIdle(device_), "vkDeviceWaitIdle capture");
    const uint32_t width = swapchainExtent_.width;
    const uint32_t height = swapchainExtent_.height;
    const VkDeviceSize size = static_cast<VkDeviceSize>(width) * height * 4;
    Buffer staging{};
    createBuffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging);

    VkCommandBuffer command = beginSingleTimeCommands();
    VkImage image = swapchainImages_[lastImageIndex_];
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {width, height, 1};
    vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging.buffer, 1, &region);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
    endSingleTimeCommands(command);

    void* mapped = nullptr;
    vkMapMemory(device_, staging.memory, 0, size, 0, &mapped);
    const uint8_t* pixels = static_cast<const uint8_t*>(mapped);
    // The swapchain is almost always B8G8R8A8; fall back to RGBA byte order.
    const bool bgra = swapchainFormat_ == VK_FORMAT_B8G8R8A8_UNORM || swapchainFormat_ == VK_FORMAT_B8G8R8A8_SRGB;
    const uint32_t rowStride = (width * 3 + 3) / 4 * 4;
    std::ofstream out(path, std::ios::binary);
    if (!out) { vkUnmapMemory(device_, staging.memory); destroyBuffer(staging); return false; }
    const uint32_t pixelOffset = 54 + rowStride * height;
    uint8_t header[54]{};
    header[0] = 'B'; header[1] = 'M';
    const auto write32 = [&header](size_t at, uint32_t value) {
        for (int i = 0; i < 4; ++i) header[at + i] = static_cast<uint8_t>((value >> (8 * i)) & 0xFFu);
    };
    write32(2, pixelOffset);
    write32(10, 54);
    write32(14, 40);
    write32(18, width);
    write32(22, height);   // positive: bottom-up rows
    header[26] = 1; header[27] = 0;
    header[28] = 24; header[29] = 0;
    write32(34, rowStride * height);
    out.write(reinterpret_cast<const char*>(header), sizeof(header));
    std::vector<uint8_t> row(rowStride, 0);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* src = pixels + static_cast<size_t>(height - 1 - y) * width * 4;
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t* px = src + x * 4;
            // BMP stores B, G, R.
            row[x * 3 + 0] = bgra ? px[0] : px[2];
            row[x * 3 + 1] = px[1];
            row[x * 3 + 2] = bgra ? px[2] : px[0];
        }
        out.write(reinterpret_cast<const char*>(row.data()), rowStride);
    }
    out.flush();
    const bool written = out.good();
    out.close();
    vkUnmapMemory(device_, staging.memory);
    destroyBuffer(staging);
    return written;
}
void EarthRenderer::cleanupSwapchain() {
    for (auto framebuffer : framebuffers_) vkDestroyFramebuffer(device_, framebuffer, nullptr);
    framebuffers_.clear();
    if (cloudFramebuffer_) { vkDestroyFramebuffer(device_, cloudFramebuffer_, nullptr); cloudFramebuffer_ = VK_NULL_HANDLE; }
    destroyImage(cloudTarget_);
    if (depthView_) vkDestroyImageView(device_, depthView_, nullptr);
    if (depthImage_) vkDestroyImage(device_, depthImage_, nullptr);
    if (depthMemory_) vkFreeMemory(device_, depthMemory_, nullptr);
    depthView_ = VK_NULL_HANDLE; depthImage_ = VK_NULL_HANDLE; depthMemory_ = VK_NULL_HANDLE;
    for (auto view : swapchainViews_) vkDestroyImageView(device_, view, nullptr);
    swapchainViews_.clear(); swapchainImages_.clear();
    if (swapchain_) vkDestroySwapchainKHR(device_, swapchain_, nullptr);
    swapchain_ = VK_NULL_HANDLE;
}

void EarthRenderer::recreateSwapchain() {
    int width = 0, height = 0;
    glfwGetFramebufferSize(window_, &width, &height);
    while (width == 0 || height == 0) { glfwWaitEvents(); glfwGetFramebufferSize(window_, &width, &height); }
    vkDeviceWaitIdle(device_);
    cleanupSwapchain();
    createSwapchain(); createDepthBuffer(); createFramebuffers(); createCloudTarget();
}

void EarthRenderer::setCloudsEnabled(bool enabled) { cloudsEnabled_ = enabled; }

void EarthRenderer::setCloudScale(float scale) {
    cloudScale_ = std::clamp(scale, 0.25f, 1.0f);
    if (cloudFramebuffer_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        vkDestroyFramebuffer(device_, cloudFramebuffer_, nullptr);
        cloudFramebuffer_ = VK_NULL_HANDLE;
        destroyImage(cloudTarget_);
        createCloudTarget();
    }
}

void EarthRenderer::setGpuTiming(bool enabled) {
    gpuTiming_ = enabled;
    gpuTimingValid_ = false;
    lastGpuMs_ = 0.0;
    lastCloudMs_ = 0.0;
}

void EarthRenderer::resize() { framebufferResized_ = true; }

void EarthRenderer::setUncappedPresent(bool uncapped) {
    if (uncappedPresent_ == uncapped) return;
    uncappedPresent_ = uncapped;
    if (swapchain_ != VK_NULL_HANDLE) recreateSwapchain();
}








