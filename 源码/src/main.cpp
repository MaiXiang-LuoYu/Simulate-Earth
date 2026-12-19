#include "earth_renderer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

static EarthRenderer* g_renderer = nullptr;
static double g_lastX = 0.0, g_lastY = 0.0;
static bool g_dragging = false;
static float g_yaw = 0.0f, g_pitch = 0.15f, g_distance = 5.0e7f;   // camera orbit (Alt+drag)
static float g_earthYaw = 0.0f, g_earthPitch = 0.0f;               // planet spin (plain drag)
// The planet spins on its own axis; the star field drifts much slower.
static constexpr float EARTH_SPIN = 0.05f;  // rad/s, planet axial rotation
static constexpr float STAR_SPIN = 0.015f; // rad/s, background drift
static float g_starRotation = 0.0f;

static bool altHeld(GLFWwindow* window) {
    return glfwGetKey(window, GLFW_KEY_LEFT_ALT) == GLFW_PRESS ||
           glfwGetKey(window, GLFW_KEY_RIGHT_ALT) == GLFW_PRESS;
}

static void framebufferResizeCallback(GLFWwindow*, int, int) { if (g_renderer) g_renderer->resize(); }
static void mouseButtonCallback(GLFWwindow* window, int button, int action, int) {
    if (button == GLFW_MOUSE_BUTTON_LEFT) {
        g_dragging = action == GLFW_PRESS;
        glfwGetCursorPos(window, &g_lastX, &g_lastY);
    }
}
static constexpr float DRAG_SENSITIVITY = 0.006f;  // radians per pixel

// One drag step. The globe must travel the same way as the cursor, so every
// sign below was chosen from measured screen-space behaviour on this
// renderer (see docs/rotation.md): raising earthYaw moves the surface right,
// raising earthPitch or orbitPitch moves it up, and raising orbitYaw moves it
// left because the camera itself orbits.
static void applyDrag(float dxPixels, float dyPixels, bool alt) {
    const float yawStep = dxPixels * DRAG_SENSITIVITY;
    // GLFW cursor Y grows downward, and a larger pitch moves the surface up,
    // so dragging down has to lower the pitch.
    const float pitchStep = -dyPixels * DRAG_SENSITIVITY;
    if (alt) {
        // Alt+drag: orbit the camera around the (unchanged) planet. The
        // camera moving left makes everything on screen move right, hence the
        // inverted yaw sign.
        g_yaw -= yawStep;
        g_pitch = std::clamp(g_pitch + pitchStep, -1.4f, 1.4f);
        if (g_renderer) g_renderer->setOrbit(g_yaw, g_pitch, g_distance);
    } else {
        // Plain drag: spin the planet itself under a stationary camera.
        g_earthYaw += yawStep;
        g_earthPitch = std::clamp(g_earthPitch + pitchStep, -1.4f, 1.4f);
        if (g_renderer) g_renderer->setEarthRotation(g_earthYaw, g_earthPitch);
    }
}

static void cursorCallback(GLFWwindow* window, double x, double y) {
    if (!g_dragging) return;
    applyDrag(static_cast<float>(x - g_lastX), static_cast<float>(y - g_lastY), altHeld(window));
    g_lastX = x; g_lastY = y;
}
static void scrollCallback(GLFWwindow*, double, double y) {
    if (!g_renderer) return;
    g_distance = std::clamp(g_distance * std::exp(static_cast<float>(-y) * 0.12f), 6.75e6f, 2.0e8f);
    g_renderer->setOrbit(g_yaw, g_pitch, g_distance);
}

int main(int argc, char** argv) {
    // Optional self-check flags. Without them the program behaves exactly as
    // before.
    //   --capture <file.bmp> [--capture-frame N]  dump the Nth frame, then exit
    //   --fixed-dt <seconds>                     deterministic time step
    //   --bench <frames>                         uncapped present + timing report
    //   --cloud-scale <0.25..1>                  cloud buffer resolution (default 0.5)
    std::string capturePath;
    int captureFrame = 30;
    int benchFrames = 0;
    float fixedDt = -1.0f;
    float cloudScale = -1.0f;
    bool noSpin = false;
    bool noClouds = false;
    float dragDx = 0.0f, dragDy = 0.0f;
    bool dragAlt = false;
    bool hasEarthYaw = false, hasEarthPitch = false, hasOrbitYaw = false, hasOrbitPitch = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--capture" && i + 1 < argc) capturePath = argv[++i];
        else if (arg == "--capture-frame" && i + 1 < argc) captureFrame = std::max(1, std::atoi(argv[++i]));
        else if (arg == "--fixed-dt" && i + 1 < argc) fixedDt = static_cast<float>(std::atof(argv[++i]));
        else if (arg == "--bench" && i + 1 < argc) benchFrames = std::max(1, std::atoi(argv[++i]));
        else if (arg == "--cloud-scale" && i + 1 < argc) cloudScale = static_cast<float>(std::atof(argv[++i]));
        else if (arg == "--earth-yaw" && i + 1 < argc) { g_earthYaw = static_cast<float>(std::atof(argv[++i])); hasEarthYaw = true; }
        else if (arg == "--earth-pitch" && i + 1 < argc) { g_earthPitch = static_cast<float>(std::atof(argv[++i])); hasEarthPitch = true; }
        else if (arg == "--orbit-yaw" && i + 1 < argc) { g_yaw = static_cast<float>(std::atof(argv[++i])); hasOrbitYaw = true; }
        else if (arg == "--orbit-pitch" && i + 1 < argc) { g_pitch = static_cast<float>(std::atof(argv[++i])); hasOrbitPitch = true; }
        else if (arg == "--distance" && i + 1 < argc) g_distance = static_cast<float>(std::atof(argv[++i]));
        else if (arg == "--no-spin") noSpin = true;
        else if (arg == "--no-clouds") noClouds = true;
        else if (arg == "--drag-dx" && i + 1 < argc) dragDx = static_cast<float>(std::atof(argv[++i]));
        else if (arg == "--drag-dy" && i + 1 < argc) dragDy = static_cast<float>(std::atof(argv[++i]));
        else if (arg == "--drag-alt") dragAlt = true;
    }
    if (!glfwInit()) return EXIT_FAILURE;
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    GLFWwindow* window = glfwCreateWindow(1440, 900, "Realtime Earth / Vulkan", nullptr, nullptr);
    if (!window) { glfwTerminate(); return EXIT_FAILURE; }
    try {
        EarthRenderer renderer(window, !capturePath.empty());
        g_renderer = &renderer;
        if (cloudScale > 0.0f) renderer.setCloudScale(cloudScale);
        renderer.setCloudsEnabled(!noClouds);
        if (hasOrbitYaw || hasOrbitPitch) renderer.setOrbit(g_yaw, g_pitch, g_distance);
        if (hasEarthYaw || hasEarthPitch) renderer.setEarthRotation(g_earthYaw, g_earthPitch);
        // Test hook: apply one synthetic drag step through the real path.
        if (dragDx != 0.0f || dragDy != 0.0f) applyDrag(dragDx, dragDy, dragAlt);
        if (benchFrames > 0) renderer.setUncappedPresent(true);
        if (benchFrames > 0) renderer.setGpuTiming(true);
        glfwSetFramebufferSizeCallback(window, framebufferResizeCallback);
        glfwSetMouseButtonCallback(window, mouseButtonCallback);
        glfwSetCursorPosCallback(window, cursorCallback);
        glfwSetScrollCallback(window, scrollCallback);
        auto previous = std::chrono::steady_clock::now();
        constexpr int kBenchWarmup = 20;
        auto benchStart = previous;
        int frame = 0;
        double gpuMsSum = 0.0, cloudMsSum = 0.0;
        int gpuSamples = 0;
        while (!glfwWindowShouldClose(window)) {
            glfwPollEvents();
            if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) glfwSetWindowShouldClose(window, GLFW_TRUE);
            if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS) g_distance = std::max(6.75e6f, g_distance * 0.995f);
            if (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS) g_distance = std::min(2.0e8f, g_distance * 1.005f);
            if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS) {
                renderer.setOrbit(g_yaw, g_pitch, g_distance);
            }
            const auto now = std::chrono::steady_clock::now();
            const float dt = fixedDt > 0.0f ? fixedDt : std::min(std::chrono::duration<float>(now - previous).count(), 0.1f);
            previous = now;

            // Automatic axial spin now rotates the planet geometry itself;
            // the camera stays put unless the user Alt+drags. The background
            // drifts slowly on its own clock.
            // Negative rate: with this mesh's UV convention (theta = 2PI*u - PI,
            // z = sin(theta)) a decreasing yaw spins the globe eastward, which is
            // the physically correct direction.
            if (!noSpin)             g_earthYaw -= EARTH_SPIN * dt;
            renderer.setEarthRotation(g_earthYaw, g_earthPitch);
            if (!noSpin)             g_starRotation -= STAR_SPIN * dt;
            renderer.setStarRotation(g_starRotation);
            renderer.drawFrame(dt);
            ++frame;
            if (benchFrames > 0) {
                if (frame == kBenchWarmup) benchStart = std::chrono::steady_clock::now();
                if (frame > kBenchWarmup && frame <= kBenchWarmup + benchFrames) {
                    gpuMsSum += renderer.lastGpuMilliseconds();
                    cloudMsSum += renderer.lastCloudPassMilliseconds();
                    ++gpuSamples;
                }
                if (frame == kBenchWarmup + benchFrames) {
                    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - benchStart).count();
                    std::cerr << "[bench] wall " << (seconds / benchFrames * 1000.0) << " ms/frame, "
                              << (benchFrames / seconds) << " fps\n";
                    if (gpuSamples > 0) {
                        std::cerr << "[bench] gpu frame " << (gpuMsSum / gpuSamples) << " ms, cloud pass "
                                  << (cloudMsSum / gpuSamples) << " ms (" << gpuSamples << " samples)\n";
                    }
                    glfwSetWindowShouldClose(window, GLFW_TRUE);
                }
            }
            if (!capturePath.empty() && frame >= captureFrame) {
                const bool ok = renderer.captureFrame(capturePath);
                std::cerr << (ok ? "[capture] wrote " : "[capture] FAILED to write ") << capturePath << '\n';
                glfwSetWindowShouldClose(window, GLFW_TRUE);
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << '\n';
        glfwDestroyWindow(window);
        glfwTerminate();
        return EXIT_FAILURE;
    }
    glfwDestroyWindow(window);
    glfwTerminate();
    return EXIT_SUCCESS;
}

