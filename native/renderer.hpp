#pragma once
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include <glm/mat4x4.hpp>
#include "scene.hpp"
#include "visibility.hpp"
#include "live.hpp"
#include "skins.hpp"
#include "ui_frame.hpp"
#include <vector>
#include <utility>

namespace aldente {
// Single-frame renderer: simple synchronization first, throughput tuning later.
class Renderer {
public:
    Renderer() = default;
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    void initialize(GLFWwindow* window, const Scene& scene, bool enableMipmaps=true, bool enableVsync=false,
                    std::vector<uint32_t> objectDraws={}, uint32_t objectCount=0, const std::vector<SkinRange>& skins={});
    bool draw(const glm::mat4& viewProjection, const std::vector<ObjectState>* objects=nullptr, const std::vector<SkinPose>* skins=nullptr, const UiFrame* ui=nullptr, bool uiOnly=false);
    float aspect() const;
    void toggleCulling() { culling_ = !culling_; }
    bool culling() const { return culling_; }
    uint64_t submittedTriangles() const { return submittedTriangles_; }
private:
    struct Buffer { VkBuffer handle{}; VkDeviceMemory memory{}; };
    GLFWwindow* window_{};
    VkInstance instance_{};
    VkSurfaceKHR surface_{};
    VkPhysicalDevice physical_{};
    VkDevice device_{};
    VkQueue queue_{};
    uint32_t family_{};
    VkSwapchainKHR swapchain_{};
    VkFormat colorFormat_{}, depthFormat_{};
    VkExtent2D extent_{};
    std::vector<VkImageView> views_;
    std::vector<VkFramebuffer> framebuffers_;
    std::vector<VkSemaphore> finished_;
    VkImage depth_{};
    VkDeviceMemory depthMemory_{};
    VkImageView depthView_{};
    VkRenderPass renderPass_{};
    VkPipelineLayout layout_{};
    VkPipeline pipeline_{}, waterPipeline_{};
    VkCommandPool pool_{};
    VkCommandBuffer command_{};
    VkSemaphore acquired_{};
    VkFence fence_{};
    Buffer vertices_, indices_, lightUV_, lightingUniform_, objectBuffer_;
    struct GpuTexture {
        VkImage image{};
        VkDeviceMemory memory{};
        VkImageView view{};
        VkDescriptorSet set{};
    };
    std::vector<GpuTexture> textures_;
    std::vector<DrawRange> draws_;
    std::vector<Bounds> bounds_;
    std::vector<uint32_t> objectDraws_;
    std::vector<ObjectState> previousObjects_;
    std::vector<ObjectMatrix> objectMatrices_;
    std::vector<Bounds> liveBounds_;
    struct AnimatedMesh { SkinRange range; std::vector<Vertex> vertices; uint64_t revision{}; };
    std::vector<AnimatedMesh> animated_;
    std::vector<bool> animatedSlots_;
    void uploadSkinPoses(const std::vector<SkinPose>& poses);
    std::vector<size_t> opaqueDraws_, waterDraws_;
    std::vector<std::pair<float, size_t>> visibleWater_;
    bool culling_ = true;
    uint64_t submittedTriangles_ = 0;
    bool requestedVsync_ = false;
    bool requestedMipmaps_ = true, mipmaps_ = false, linearFiltering_ = false;
    float anisotropy_ = 1.f;
    std::vector<Buffer> staging_;
    VkDeviceSize stagingBytes_ = 0;
    bool uploading_ = false;
    Buffer stage(const void* data, VkDeviceSize size);
    void flushUploads();
    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags flags);
    void uploadGeometry(Buffer& target, const void* data, VkDeviceSize size, VkBufferUsageFlags usage, VkAccessFlags access);
    VkDescriptorSetLayout textureLayout_{};
    VkDescriptorPool texturePool_{};
    VkSampler sampler_{};
    // UI image is updated in-place once per incoming frame, never per FPS.
    GpuTexture uiTexture_;
    Buffer uiStaging_;
    VkDescriptorSetLayout uiTextureLayout_{};
    VkDescriptorPool uiPool_{};
    VkSampler uiSampler_{};
    VkPipelineLayout uiLayout_{};
    VkPipeline uiPipeline_{};
    uint64_t uiRevision_=0;
    void createUiResources();
    void createUiPipeline();
    void uploadUi(const UiFrame& frame);
    void destroyUiResources();
    void createTextures(const Materials& materials);
    void uploadTexture(GpuTexture& texture, const TexturePixels& pixels);
    void destroyTextures();

    void createDevice();
    void createSwapchain();
    void destroySwapchain();
    bool recreateSwapchain();
    void createRenderPass();
    void createDepth();
    void createPipeline();
    void createCommands();
    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags flags) const;
    Buffer upload(const void* data, VkDeviceSize size, VkBufferUsageFlags usage);
    void destroyBuffer(Buffer& buffer);
    VkImageView imageView(VkImage image, VkFormat format, VkImageAspectFlags aspect, uint32_t levels=1);
};
}
