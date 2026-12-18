#include "earth_renderer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>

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
static void cursorCallback(GLFWwindow* window, double x, double y) {
    if (!g_dragging || !g_renderer) return;
    const float dx = static_cast<float>(x - g_lastX) * 0.006f;
    // GLFW cursor Y grows downward, so invert it: dragging up should tilt the
    // view toward the north pole (look down from above), matching the intuitive
    // orbit direction shared by the horizontal axis.
    const float dy = -static_cast<float>(y - g_lastY) * 0.006f;
    if (altHeld(window)) {
        // Alt+drag: orbit the camera around the (unchanged) planet.
        g_yaw += dx;
        g_pitch = std::clamp(g_pitch + dy, -1.4f, 1.4f);
        g_renderer->setOrbit(g_yaw, g_pitch, g_distance);
    } else {
        // Plain drag: spin the planet itself under a stationary camera.
        g_earthYaw += dx;
        g_earthPitch = std::clamp(g_earthPitch + dy, -1.4f, 1.4f);
        g_renderer->setEarthRotation(g_earthYaw, g_earthPitch);
    }
    g_lastX = x; g_lastY = y;
}
static void scrollCallback(GLFWwindow*, double, double y) {
    if (!g_renderer) return;
    g_distance = std::clamp(g_distance * std::exp(static_cast<float>(-y) * 0.12f), 6.75e6f, 2.0e8f);
    g_renderer->setOrbit(g_yaw, g_pitch, g_distance);
}

int main() {
    if (!glfwInit()) return EXIT_FAILURE;
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    GLFWwindow* window = glfwCreateWindow(1440, 900, "Realtime Earth / Vulkan", nullptr, nullptr);
    if (!window) { glfwTerminate(); return EXIT_FAILURE; }
    try {
        EarthRenderer renderer(window);
        g_renderer = &renderer;
        glfwSetFramebufferSizeCallback(window, framebufferResizeCallback);
        glfwSetMouseButtonCallback(window, mouseButtonCallback);
        glfwSetCursorPosCallback(window, cursorCallback);
        glfwSetScrollCallback(window, scrollCallback);
        auto previous = std::chrono::steady_clock::now();
        while (!glfwWindowShouldClose(window)) {
            glfwPollEvents();
            if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) glfwSetWindowShouldClose(window, GLFW_TRUE);
            if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS) g_distance = std::max(6.75e6f, g_distance * 0.995f);
            if (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS) g_distance = std::min(2.0e8f, g_distance * 1.005f);
            if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS) {
                renderer.setOrbit(g_yaw, g_pitch, g_distance);
            }
            const auto now = std::chrono::steady_clock::now();
            const float dt = std::min(std::chrono::duration<float>(now - previous).count(), 0.1f);
            previous = now;

            // Automatic axial spin now rotates the planet geometry itself;
            // the camera stays put unless the user Alt+drags. The background
            // drifts slowly on its own clock.
            // Negative rate: with this mesh's UV convention (theta = 2PI*u - PI,
            // z = sin(theta)) a decreasing yaw spins the globe eastward, which is
            // the physically correct direction.
            g_earthYaw -= EARTH_SPIN * dt;
            renderer.setEarthRotation(g_earthYaw, g_earthPitch);
            g_starRotation -= STAR_SPIN * dt;
            renderer.setStarRotation(g_starRotation);
            renderer.drawFrame(dt);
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

