#pragma once

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <cstdint>
#include <string>
#include <vector>

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    Vec3 operator+(const Vec3& b) const { return {x + b.x, y + b.y, z + b.z}; }
    Vec3 operator-(const Vec3& b) const { return {x - b.x, y - b.y, z - b.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
};

struct Mat4 { float m[16]{}; };

struct CameraGpu {
    Mat4 view{};
    Mat4 proj{};
    Vec3 cameraPosition{};
    float time = 0.0f;
    Vec3 sunDirection{0.35f, 0.25f, 0.90f};
    float exposure = 1.0f;
    Vec3 planetCenter{};
    float planetRadius = 6.371e6f;
    float atmosphereRadius = 6.471e6f;
    float cloudBottom = 6.381e6f;
    float cloudTop = 6.431e6f;
    float viewportWidth = 1.0f;
    float viewportHeight = 1.0f;
    // Slow background counter-rotation: the sky is sampled with this extra
    // Y-axis rotation so it drifts slower than the orbiting camera.
    float starRotation = 0.0f;
    float earthYaw = 0.0f;
    float earthPitch = 0.0f;
    // std140 rounds the block size to a 16-byte boundary. Keep CPU and GLSL sizes identical.
    float std140Padding[3]{};
};

class EarthRenderer {
public:
    explicit EarthRenderer(GLFWwindow* window);
    ~EarthRenderer();

    EarthRenderer(const EarthRenderer&) = delete;
    EarthRenderer& operator=(const EarthRenderer&) = delete;

    void drawFrame(float deltaSeconds);
    void resize();
    void setOrbit(float yaw, float pitch, float distance);
    void setStarRotation(float radians);
    void setEarthRotation(float yaw, float pitch);

private:
    struct QueueFamily { uint32_t graphics = UINT32_MAX, present = UINT32_MAX, compute = UINT32_MAX; };
    struct Buffer { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; };
    struct Image { VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; VkFormat format{}; uint32_t layers = 1; };

    GLFWwindow* window_ = nullptr;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    QueueFamily queues_{};
    VkQueue graphicsQueue_ = VK_NULL_HANDLE;
    VkQueue presentQueue_ = VK_NULL_HANDLE;
    VkQueue computeQueue_ = VK_NULL_HANDLE;
    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout graphicsSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout computeSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorSet graphicsSet_ = VK_NULL_HANDLE;
    VkDescriptorSet computeSet_ = VK_NULL_HANDLE;
    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    VkPipelineLayout fullscreenLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout sphereLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout computeLayout_ = VK_NULL_HANDLE;
    VkPipeline skyPipeline_ = VK_NULL_HANDLE;
    VkPipeline earthPipeline_ = VK_NULL_HANDLE;
    VkPipeline atmospherePipeline_ = VK_NULL_HANDLE;
    VkPipeline cloudPipeline_ = VK_NULL_HANDLE;
    VkPipeline transmittancePipeline_ = VK_NULL_HANDLE;
    VkPipeline scatteringPipeline_ = VK_NULL_HANDLE;
    VkPipeline multipleScatteringPipeline_ = VK_NULL_HANDLE;

    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapchainFormat_ = VK_FORMAT_B8G8R8A8_SRGB;
    VkExtent2D swapchainExtent_{};
    std::vector<VkImage> swapchainImages_;
    std::vector<VkImageView> swapchainViews_;
    std::vector<VkFramebuffer> framebuffers_;
    VkImage depthImage_ = VK_NULL_HANDLE;
    VkDeviceMemory depthMemory_ = VK_NULL_HANDLE;
    VkImageView depthView_ = VK_NULL_HANDLE;

    Image transmittance_{}, scattering_{}, multipleScattering_{};
    Image albedo_{}, roughness_{}, normal_{}, cloudCoverage_{}, cloudBase_{}, cloudDetail_{}, stars_{};
    VkSampler linearSampler_ = VK_NULL_HANDLE;
    VkSampler repeatSampler_ = VK_NULL_HANDLE;
    VkSampler cubeSampler_ = VK_NULL_HANDLE;
    Buffer cameraBuffer_{};
    CameraGpu camera_{};
    Buffer sphereVertexBuffer_{}, sphereIndexBuffer_{};
    uint32_t sphereIndexCount_ = 0;

    VkCommandBuffer frameCommandBuffer_ = VK_NULL_HANDLE;
    VkSemaphore imageAvailable_ = VK_NULL_HANDLE;
    VkSemaphore renderFinished_ = VK_NULL_HANDLE;
    VkFence inFlight_ = VK_NULL_HANDLE;
    bool framebufferResized_ = false;
    float orbitYaw_ = 0.0f, orbitPitch_ = 0.35f, orbitDistance_ = 2.8e7f;
    float time_ = 0.0f;

    void initVulkan();
    void cleanupSwapchain();
    void recreateSwapchain();
    void createInstance();
    void createSurface();
    void pickPhysicalDevice();
    void createDevice();
    void createCommandPool();
    void createSwapchain();
    void createRenderPass();
    void createDepthBuffer();
    void createFramebuffers();
    void createDescriptors();
    void createResources();
    void createPipelines();
    void createSyncObjects();
    void precomputeAtmosphereLuts();
    void updateCamera(float deltaSeconds);
    void recordCommandBuffer(VkCommandBuffer commandBuffer, uint32_t imageIndex);

    uint32_t findMemoryType(uint32_t filter, VkMemoryPropertyFlags properties) const;
    QueueFamily findQueueFamilies(VkPhysicalDevice device) const;
    VkShaderModule loadShader(const std::string& path) const;
    VkCommandBuffer beginSingleTimeCommands() const;
    void endSingleTimeCommands(VkCommandBuffer commandBuffer) const;
    void createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags properties, Buffer& out);
    void createImage(uint32_t width, uint32_t height, uint32_t depth, uint32_t layers, VkFormat format,
                     VkImageUsageFlags usage, VkImageCreateFlags flags, Image& out);
    VkImageView createImageView(VkImage image, VkFormat format, VkImageViewType type, uint32_t layers,
                                VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) const;
    void transitionImage(VkImage image, VkImageLayout oldLayout, VkImageLayout newLayout,
                         VkImageAspectFlags aspect, uint32_t layers) const;
    void uploadBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage, Buffer& out);
    void uploadImage(const void* data, VkDeviceSize size, Image& image, uint32_t width, uint32_t height,
                     uint32_t layers, VkFormat format);
    void uploadVolume(const void* data, VkDeviceSize size, Image& image, uint32_t width, uint32_t height,
                      uint32_t depth, VkFormat format);
    void destroyImage(Image& image);
    void destroyBuffer(Buffer& buffer);
    static Mat4 perspective(float fovY, float aspect, float nearPlane, float farPlane);
    static Mat4 lookAt(Vec3 eye, Vec3 target, Vec3 up);
};






