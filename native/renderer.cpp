#include "renderer.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <glm/gtc/type_ptr.hpp>
#include <glm/vec4.hpp>

namespace aldente {
namespace {
void check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(operation) + " (VkResult " + std::to_string(result) + ")");
}
std::vector<uint32_t> readShader(const char* name) {
    std::string path = std::string(ALDENTE_SHADER_DIR) + "/" + name;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("Cannot open shader: " + path);
    const std::streamoff size = file.tellg();
    if (size <= 0 || size % 4) throw std::runtime_error("Invalid SPIR-V size");
    std::vector<uint32_t> words(static_cast<size_t>(size) / 4);
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(words.data()), static_cast<std::streamsize>(size))) throw std::runtime_error("Cannot read shader");
    return words;
}
VkShaderModule shaderModule(VkDevice device, const char* name) {
    auto code = readShader(name);
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = code.size() * sizeof(uint32_t); info.pCode = code.data();
    VkShaderModule shader{};
    check(vkCreateShaderModule(device, &info, nullptr, &shader), "Create shader module");
    return shader;
}
}
void Renderer::initialize(GLFWwindow* window, const Scene& scene, bool enableMipmaps, bool enableVsync, std::vector<uint32_t> objectDraws, uint32_t objectCount, const std::vector<SkinRange>& skins) {
    window_ = window;
    requestedMipmaps_=enableMipmaps;
    requestedVsync_=enableVsync;
    uint32_t extensionCount = 0;
    auto extensions = glfwGetRequiredInstanceExtensions(&extensionCount);
    if (!extensions || !extensionCount) throw std::runtime_error("GLFW has no Vulkan surface extensions");
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Al Dente"; app.applicationVersion = VK_MAKE_VERSION(0,0,4); app.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app; info.enabledExtensionCount = extensionCount; info.ppEnabledExtensionNames = extensions;
    check(vkCreateInstance(&info, nullptr, &instance_), "Create Vulkan instance");
    check(glfwCreateWindowSurface(instance_, window_, nullptr, &surface_), "Create window surface");
    createDevice();
    createCommands();
    bounds_ = drawBounds(scene);
    if (objectCount>maxLiveObjects || (!objectDraws.empty() && objectDraws.size()!=scene.materials.draws.size()) ||
        std::any_of(objectDraws.begin(),objectDraws.end(),[&](uint32_t slot){return slot>objectCount;}))
        throw std::runtime_error("Dynamic draw classification mismatch");
    objectDraws_=std::move(objectDraws);
    previousObjects_.resize(objectCount+1);
    objectMatrices_.resize(objectCount+1,identityMatrix);
    liveBounds_=bounds_;
    animatedSlots_.resize(objectCount+1);
    for(auto range:skins) {
        animated_.push_back({range, std::vector<Vertex>(scene.vertices.begin()+range.first,scene.vertices.begin()+range.first+range.count),0});
        animatedSlots_.at(range.slot)=true;
    }
    uploadGeometry(vertices_, scene.vertices.data(), scene.vertices.size()*sizeof(Vertex),
                   VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT);
    uploadGeometry(indices_, scene.indices.data(), scene.indices.size()*sizeof(uint32_t),
                   VK_BUFFER_USAGE_INDEX_BUFFER_BIT, VK_ACCESS_INDEX_READ_BIT);
    uploadGeometry(lightUV_, scene.lightUV.data(), scene.lightUV.size()*sizeof(scene.lightUV[0]),
                   VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT);
    lightingUniform_=upload(&scene.lighting,sizeof(SceneLighting),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    objectBuffer_=upload(objectMatrices_.data(),objectMatrices_.size()*sizeof(ObjectMatrix),
                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    createTextures(scene.materials);
    flushUploads();
    createUiResources();
    createSwapchain();
}
void Renderer::createDevice() {
    uint32_t count = 0;
    check(vkEnumeratePhysicalDevices(instance_, &count, nullptr), "Enumerate GPUs");
    std::vector<VkPhysicalDevice> devices(count);
    check(vkEnumeratePhysicalDevices(instance_, &count, devices.data()), "Read GPUs");
    int bestScore = -1;
    for (auto gpu : devices) {
        uint32_t extensionCount = 0;
        if (vkEnumerateDeviceExtensionProperties(gpu, nullptr, &extensionCount, nullptr) != VK_SUCCESS) continue;
        std::vector<VkExtensionProperties> exts(extensionCount);
        if (vkEnumerateDeviceExtensionProperties(gpu, nullptr, &extensionCount, exts.data()) != VK_SUCCESS) continue;
        if (std::none_of(exts.begin(), exts.end(), [](const auto& e){ return std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0; })) continue;
        uint32_t formats = 0, modes = 0;
        if (vkGetPhysicalDeviceSurfaceFormatsKHR(gpu,surface_,&formats,nullptr) != VK_SUCCESS || !formats ||
            vkGetPhysicalDeviceSurfacePresentModesKHR(gpu,surface_,&modes,nullptr) != VK_SUCCESS || !modes) continue;
        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, families.data());
        for (uint32_t i=0; i<familyCount; ++i) {
            VkBool32 present = false;
            if (vkGetPhysicalDeviceSurfaceSupportKHR(gpu,i,surface_,&present) != VK_SUCCESS || !present || !(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
            VkPhysicalDeviceProperties properties{}; vkGetPhysicalDeviceProperties(gpu,&properties);
            int score = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 100 : 10;
            if (score > bestScore) { bestScore=score; physical_=gpu; family_=i; }
            break;
        }
    }
    if (!physical_) throw std::runtime_error("No Vulkan GPU with a combined graphics/present queue and swapchain support");
    VkPhysicalDeviceProperties properties{}; vkGetPhysicalDeviceProperties(physical_, &properties);
    std::cout << "Vulkan GPU: " << properties.deviceName << '\n';
    for (auto format : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D16_UNORM}) {
        VkFormatProperties p{}; vkGetPhysicalDeviceFormatProperties(physical_,format,&p);
        if (p.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) { depthFormat_=format; break; }
    }
    if (depthFormat_ == VK_FORMAT_UNDEFINED) throw std::runtime_error("No supported depth format");
    float priority = 1.f;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueFamilyIndex=family_; queueInfo.queueCount=1; queueInfo.pQueuePriorities=&priority;
    const char* extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.queueCreateInfoCount=1; deviceInfo.pQueueCreateInfos=&queueInfo;
    deviceInfo.enabledExtensionCount=1; deviceInfo.ppEnabledExtensionNames=&extension;
    VkPhysicalDeviceFeatures supported{}, enabled{};
    vkGetPhysicalDeviceFeatures(physical_, &supported);
    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(physical_, VK_FORMAT_R8G8B8A8_SRGB, &format);
    constexpr VkFormatFeatureFlags blitFeatures = VK_FORMAT_FEATURE_BLIT_SRC_BIT |
        VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    // Color and data images share a sampler, so require support for both formats.
    VkFormatProperties dataFormat{};
    vkGetPhysicalDeviceFormatProperties(physical_, VK_FORMAT_R8G8B8A8_UNORM, &dataFormat);
    const auto commonFeatures = format.optimalTilingFeatures & dataFormat.optimalTilingFeatures;
    linearFiltering_ = (commonFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
    mipmaps_ = requestedMipmaps_ && (commonFeatures & blitFeatures) == blitFeatures;
    enabled.samplerAnisotropy = supported.samplerAnisotropy && mipmaps_;
    if (enabled.samplerAnisotropy) anisotropy_ = std::min(4.f, properties.limits.maxSamplerAnisotropy);
    deviceInfo.pEnabledFeatures = &enabled;
    std::cout << "Mipmaps: " << (mipmaps_ ? "enabled" : requestedMipmaps_ ? "unsupported" : "disabled")
              << "; anisotropy: " << anisotropy_ << "x\n";
    check(vkCreateDevice(physical_,&deviceInfo,nullptr,&device_), "Create logical device");
    vkGetDeviceQueue(device_,family_,0,&queue_);
}
uint32_t Renderer::memoryType(uint32_t bits, VkMemoryPropertyFlags flags) const {
    VkPhysicalDeviceMemoryProperties properties{}; vkGetPhysicalDeviceMemoryProperties(physical_,&properties);
    for (uint32_t i=0;i<properties.memoryTypeCount;++i)
        if ((bits & (1u<<i)) && (properties.memoryTypes[i].propertyFlags & flags)==flags) return i;
    throw std::runtime_error("No compatible Vulkan memory type");
}
Renderer::Buffer Renderer::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags flags) {
    Buffer buffer;
    try {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size=size; info.usage=usage; info.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        check(vkCreateBuffer(device_,&info,nullptr,&buffer.handle),"Create buffer");
        VkMemoryRequirements requirements{}; vkGetBufferMemoryRequirements(device_,buffer.handle,&requirements);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize=requirements.size;
        allocation.memoryTypeIndex=memoryType(requirements.memoryTypeBits,flags);
        check(vkAllocateMemory(device_,&allocation,nullptr,&buffer.memory),"Allocate buffer memory");
        check(vkBindBufferMemory(device_,buffer.handle,buffer.memory,0),"Bind buffer memory");
        return buffer;
    } catch (...) { destroyBuffer(buffer); throw; }
}
Renderer::Buffer Renderer::upload(const void* data, VkDeviceSize size, VkBufferUsageFlags usage) {
    auto buffer=createBuffer(size,usage,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    try {
        void* mapped{}; check(vkMapMemory(device_,buffer.memory,0,size,0,&mapped),"Map staging memory");
        std::memcpy(mapped,data,static_cast<size_t>(size)); vkUnmapMemory(device_,buffer.memory);
        return buffer;
    } catch (...) { destroyBuffer(buffer); throw; }
}
// Keep temporary buffers alive until the GPU completes each bounded upload batch.
Renderer::Buffer Renderer::stage(const void* data, VkDeviceSize size) {
    constexpr VkDeviceSize budget = 64ull * 1024 * 1024;
    if (uploading_ && stagingBytes_ + size > budget) flushUploads();
    if (!uploading_) {
        check(vkResetCommandBuffer(command_,0),"Reset upload commands");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(command_,&begin),"Begin upload batch");
        uploading_=true;
    }
    auto buffer=upload(data,size,VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    try { staging_.push_back(buffer); }
    catch (...) { destroyBuffer(buffer); throw; }
    stagingBytes_+=size;
    return buffer;
}
void Renderer::flushUploads() {
    if (!uploading_) return;
    check(vkEndCommandBuffer(command_),"End upload batch");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount=1; submit.pCommandBuffers=&command_;
    check(vkQueueSubmit(queue_,1,&submit,VK_NULL_HANDLE),"Submit upload batch");
    check(vkQueueWaitIdle(queue_),"Wait for upload batch");
    for (auto& buffer : staging_) destroyBuffer(buffer);
    staging_.clear(); stagingBytes_=0; uploading_=false;
}
void Renderer::uploadGeometry(Buffer& target, const void* data, VkDeviceSize size,
                              VkBufferUsageFlags usage, VkAccessFlags access) {
    target=createBuffer(size,usage|VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    auto staging=stage(data,size);
    VkBufferCopy copy{0,0,size};
    vkCmdCopyBuffer(command_,staging.handle,target.handle,1,&copy);
    VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=access;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer=target.handle; barrier.size=VK_WHOLE_SIZE;
    vkCmdPipelineBarrier(command_,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                         0,0,nullptr,1,&barrier,0,nullptr);
}
void Renderer::destroyBuffer(Buffer& b) {
    if (b.handle) vkDestroyBuffer(device_,b.handle,nullptr);
    if (b.memory) vkFreeMemory(device_,b.memory,nullptr);
    b={};
}
VkImageView Renderer::imageView(VkImage image,VkFormat format,VkImageAspectFlags aspect,uint32_t levels) {
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image=image; info.viewType=VK_IMAGE_VIEW_TYPE_2D; info.format=format;
    info.subresourceRange={aspect,0,levels,0,1};
    VkImageView view{}; check(vkCreateImageView(device_,&info,nullptr,&view),"Create image view"); return view;
}
// Texture data lives in device-local optimal images; staging buffers are temporary.
void Renderer::uploadTexture(GpuTexture& texture, const TexturePixels& pixels) {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical_, &properties);
    if (pixels.width > properties.limits.maxImageDimension2D || pixels.height > properties.limits.maxImageDimension2D)
        throw std::runtime_error("Texture exceeds GPU image dimension limit");
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType=VK_IMAGE_TYPE_2D;
    image.format=pixels.linearData ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R8G8B8A8_SRGB;
    image.extent={pixels.width,pixels.height,1};
    image.mipLevels=mipmaps_ ? std::bit_width(std::max(pixels.width,pixels.height)) : 1;
    image.arrayLayers=1;
    image.samples=VK_SAMPLE_COUNT_1_BIT; image.tiling=VK_IMAGE_TILING_OPTIMAL;
    image.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
    if (image.mipLevels>1) image.usage|=VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    image.sharingMode=VK_SHARING_MODE_EXCLUSIVE; image.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
    check(vkCreateImage(device_,&image,nullptr,&texture.image),"Create texture image");
    VkMemoryRequirements requirements{}; vkGetImageMemoryRequirements(device_,texture.image,&requirements);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize=requirements.size;
    allocation.memoryTypeIndex=memoryType(requirements.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    check(vkAllocateMemory(device_,&allocation,nullptr,&texture.memory),"Allocate texture memory");
    check(vkBindImageMemory(device_,texture.image,texture.memory,0),"Bind texture memory");
    auto staging=stage(pixels.rgba.data(),pixels.rgba.size());
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.image=texture.image;
    barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,image.mipLevels,0,1};
    barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(command_,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; copy.imageExtent={pixels.width,pixels.height,1};
    vkCmdCopyBufferToImage(command_,staging.handle,texture.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
    // Generate the smaller levels on the GPU. Each completed level becomes
    // the source for the next one, then transitions to shader read-only.
    int32_t width=pixels.width, height=pixels.height;
    barrier.subresourceRange.levelCount=1;
    for (uint32_t level=1; level<image.mipLevels; ++level) {
        barrier.subresourceRange.baseMipLevel=level-1;
        barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(command_,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        const int32_t nextWidth=std::max(1,width/2), nextHeight=std::max(1,height/2);
        VkImageBlit blit{};
        blit.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,level-1,0,1};
        blit.srcOffsets[1]={width,height,1};
        blit.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,level,0,1};
        blit.dstOffsets[1]={nextWidth,nextHeight,1};
        vkCmdBlitImage(command_,texture.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       texture.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,VK_FILTER_LINEAR);
        barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT; barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(command_,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        width=nextWidth; height=nextHeight;
    }
    barrier.subresourceRange.baseMipLevel=image.mipLevels-1;
    barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(command_,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    texture.view=imageView(texture.image,image.format,VK_IMAGE_ASPECT_COLOR_BIT,image.mipLevels);
}
void Renderer::createTextures(const Materials& materials) {
    draws_=materials.draws;
    // Classify once at startup rather than scanning every draw twice per frame.
    for (size_t i=0; i<draws_.size(); ++i) {
        const float mode=draws_[i].tintCutoff[3];
        (mode == -6.f || mode == -7.f ? waterDraws_ : opaqueDraws_).push_back(i);
    }
    visibleWater_.reserve(waterDraws_.size());
    std::array<VkDescriptorSetLayoutBinding,3> bindings{{
        {0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {1,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr}}};
    VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.bindingCount=bindings.size(); layout.pBindings=bindings.data();
    check(vkCreateDescriptorSetLayout(device_,&layout,nullptr,&textureLayout_),"Create texture descriptor layout");
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter=sampler.minFilter=linearFiltering_ ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    sampler.mipmapMode=mipmaps_ ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.anisotropyEnable=anisotropy_>1.f; sampler.maxAnisotropy=anisotropy_;
    sampler.addressModeU=sampler.addressModeV=sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler.maxLod=mipmaps_ ? VK_LOD_CLAMP_NONE : 0.f;
    check(vkCreateSampler(device_,&sampler,nullptr,&sampler_),"Create texture sampler");
    uint32_t count=static_cast<uint32_t>(materials.textures.size());
    std::array<VkDescriptorPoolSize,3> sizes{{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,count},{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,count},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,count}}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets=count; pool.poolSizeCount=sizes.size(); pool.pPoolSizes=sizes.data();
    check(vkCreateDescriptorPool(device_,&pool,nullptr,&texturePool_),"Create texture descriptor pool");
    textures_.resize(count);
    for (uint32_t i=0;i<count;++i) {
        auto& texture=textures_[i];
        uploadTexture(texture,materials.textures[i]);
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool=texturePool_; alloc.descriptorSetCount=1; alloc.pSetLayouts=&textureLayout_;
        check(vkAllocateDescriptorSets(device_,&alloc,&texture.set),"Allocate texture descriptor");
        VkDescriptorImageInfo info{sampler_,texture.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet=texture.set; write.dstBinding=0; write.descriptorCount=1;
        write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo=&info;
        VkDescriptorBufferInfo lightInfo{lightingUniform_.handle,0,sizeof(SceneLighting)};
        VkWriteDescriptorSet lightWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        lightWrite.dstSet=texture.set; lightWrite.dstBinding=1; lightWrite.descriptorCount=1;
        lightWrite.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; lightWrite.pBufferInfo=&lightInfo;
        VkDescriptorBufferInfo objectInfo{objectBuffer_.handle,0,objectMatrices_.size()*sizeof(ObjectMatrix)};
        VkWriteDescriptorSet objectWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        objectWrite.dstSet=texture.set; objectWrite.dstBinding=2; objectWrite.descriptorCount=1;
        objectWrite.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; objectWrite.pBufferInfo=&objectInfo;
        std::array<VkWriteDescriptorSet,3> writes{write,lightWrite,objectWrite};
        vkUpdateDescriptorSets(device_,writes.size(),writes.data(),0,nullptr);
    }
}
void Renderer::destroyTextures() {
    if (texturePool_) vkDestroyDescriptorPool(device_,texturePool_,nullptr);
    for (auto& texture : textures_) {
        if (texture.view) vkDestroyImageView(device_,texture.view,nullptr);
        if (texture.image) vkDestroyImage(device_,texture.image,nullptr);
        if (texture.memory) vkFreeMemory(device_,texture.memory,nullptr);
    }
    if (sampler_) vkDestroySampler(device_,sampler_,nullptr);
    if (textureLayout_) vkDestroyDescriptorSetLayout(device_,textureLayout_,nullptr);
}
void Renderer::createSwapchain() {
    VkSurfaceCapabilitiesKHR caps{};
    check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_,surface_,&caps),"Read surface capabilities");
    uint32_t count=0;
    check(vkGetPhysicalDeviceSurfaceFormatsKHR(physical_,surface_,&count,nullptr),"Count surface formats");
    if (!count) throw std::runtime_error("No surface formats");
    std::vector<VkSurfaceFormatKHR> formats(count);
    check(vkGetPhysicalDeviceSurfaceFormatsKHR(physical_,surface_,&count,formats.data()),"Read surface formats");
    auto format=formats.front();
    if (format.format==VK_FORMAT_UNDEFINED) format={VK_FORMAT_B8G8R8A8_SRGB,VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    for (auto f:formats) if ((f.format==VK_FORMAT_B8G8R8A8_SRGB || f.format==VK_FORMAT_R8G8B8A8_SRGB) && f.colorSpace==VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { format=f; break; }
    colorFormat_=format.format;
    if (caps.currentExtent.width!=std::numeric_limits<uint32_t>::max()) extent_=caps.currentExtent;
    else {
        int w,h; glfwGetFramebufferSize(window_,&w,&h);
        extent_={std::clamp(uint32_t(w),caps.minImageExtent.width,caps.maxImageExtent.width),std::clamp(uint32_t(h),caps.minImageExtent.height,caps.maxImageExtent.height)};
    }
    if (!extent_.width || !extent_.height) throw std::runtime_error("Empty framebuffer extent");
    uint32_t images=caps.minImageCount+1;
    if (caps.maxImageCount && images>caps.maxImageCount) images=caps.maxImageCount;
    VkCompositeAlphaFlagBitsKHR alpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    for (auto candidate:{VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR})
        if (caps.supportedCompositeAlpha & candidate) { alpha=candidate; break; }
    // FIFO is guaranteed by Vulkan. Immediate and mailbox are optional.
    // Query the current surface again whenever the swapchain is rebuilt.
    uint32_t modeCount = 0;
    check(vkGetPhysicalDeviceSurfacePresentModesKHR(physical_, surface_, &modeCount, nullptr),
          "Count presentation modes");
    if (!modeCount) throw std::runtime_error("No presentation modes");
    std::vector<VkPresentModeKHR> modes(modeCount);
    check(vkGetPhysicalDeviceSurfacePresentModesKHR(physical_, surface_, &modeCount, modes.data()),
          "Read presentation modes");
    modes.resize(modeCount);
    const auto supports = [&modes](VkPresentModeKHR mode) {
        return std::find(modes.begin(), modes.end(), mode) != modes.end();
    };
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    const char* modeName = "FIFO (VSync on)";
    if (!requestedVsync_) {
        if (supports(VK_PRESENT_MODE_IMMEDIATE_KHR)) {
            presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
            modeName = "IMMEDIATE (VSync off; tearing possible)";
        } else if (supports(VK_PRESENT_MODE_MAILBOX_KHR)) {
            presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
            modeName = "MAILBOX (latest frame; tear-free fallback)";
        } else {
            modeName = "FIFO (VSync off unavailable on this surface)";
        }
    }
    std::cout << "Present mode: " << modeName << '\n';
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface=surface_; info.minImageCount=images; info.imageFormat=format.format; info.imageColorSpace=format.colorSpace;
    info.imageExtent=extent_; info.imageArrayLayers=1; info.imageUsage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode=VK_SHARING_MODE_EXCLUSIVE; info.preTransform=caps.currentTransform;
    info.compositeAlpha=alpha; info.presentMode=presentMode; info.clipped=VK_TRUE;
    check(vkCreateSwapchainKHR(device_,&info,nullptr,&swapchain_),"Create swapchain");
    check(vkGetSwapchainImagesKHR(device_,swapchain_,&count,nullptr),"Count swapchain images");
    std::vector<VkImage> swapImages(count);
    check(vkGetSwapchainImagesKHR(device_,swapchain_,&count,swapImages.data()),"Read swapchain images");
    for (auto image:swapImages) views_.push_back(imageView(image,colorFormat_,VK_IMAGE_ASPECT_COLOR_BIT));
    createRenderPass(); createDepth(); createPipeline(); createUiPipeline();
    for (auto view:views_) {
        std::array<VkImageView,2> attachments{view,depthView_};
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass=renderPass_; fb.attachmentCount=2; fb.pAttachments=attachments.data(); fb.width=extent_.width; fb.height=extent_.height; fb.layers=1;
        VkFramebuffer framebuffer{}; check(vkCreateFramebuffer(device_,&fb,nullptr,&framebuffer),"Create framebuffer"); framebuffers_.push_back(framebuffer);
        VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkSemaphore ready{}; check(vkCreateSemaphore(device_,&sem,nullptr,&ready),"Create present semaphore"); finished_.push_back(ready);
    }
}
void Renderer::createRenderPass() {
    std::array<VkAttachmentDescription,2> attachments{};
    attachments[0].format=colorFormat_; attachments[0].samples=VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR; attachments[0].storeOp=VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE; attachments[0].stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout=VK_IMAGE_LAYOUT_UNDEFINED; attachments[0].finalLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    attachments[1].format=depthFormat_; attachments[1].samples=VK_SAMPLE_COUNT_1_BIT;
    attachments[1].loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR; attachments[1].storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE; attachments[1].stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].initialLayout=VK_IMAGE_LAYOUT_UNDEFINED; attachments[1].finalLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference color{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, depth{1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{}; sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS; sub.colorAttachmentCount=1; sub.pColorAttachments=&color; sub.pDepthStencilAttachment=&depth;
    VkSubpassDependency dependency{}; dependency.srcSubpass=VK_SUBPASS_EXTERNAL; dependency.dstSubpass=0;
    dependency.srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependency.dstStageMask=dependency.srcStageMask;
    dependency.srcAccessMask=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependency.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount=2; info.pAttachments=attachments.data(); info.subpassCount=1; info.pSubpasses=&sub; info.dependencyCount=1; info.pDependencies=&dependency;
    check(vkCreateRenderPass(device_,&info,nullptr,&renderPass_),"Create render pass");
}
void Renderer::createDepth() {
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType=VK_IMAGE_TYPE_2D; image.format=depthFormat_; image.extent={extent_.width,extent_.height,1}; image.mipLevels=1; image.arrayLayers=1;
    image.samples=VK_SAMPLE_COUNT_1_BIT; image.tiling=VK_IMAGE_TILING_OPTIMAL; image.usage=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    image.sharingMode=VK_SHARING_MODE_EXCLUSIVE; image.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
    check(vkCreateImage(device_,&image,nullptr,&depth_),"Create depth image");
    VkMemoryRequirements requirements{}; vkGetImageMemoryRequirements(device_,depth_,&requirements);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; allocation.allocationSize=requirements.size;
    allocation.memoryTypeIndex=memoryType(requirements.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    check(vkAllocateMemory(device_,&allocation,nullptr,&depthMemory_),"Allocate depth memory");
    check(vkBindImageMemory(device_,depth_,depthMemory_,0),"Bind depth memory");
    VkImageAspectFlags aspects=VK_IMAGE_ASPECT_DEPTH_BIT;
    if (depthFormat_==VK_FORMAT_D24_UNORM_S8_UINT) aspects|=VK_IMAGE_ASPECT_STENCIL_BIT;
    depthView_=imageView(depth_,depthFormat_,aspects);
}
void Renderer::createPipeline() {
    VkShaderModule vert{},frag{};
    try {
        vert=shaderModule(device_,"mesh.vert.spv"); frag=shaderModule(device_,"mesh.frag.spv");
        std::array<VkPipelineShaderStageCreateInfo,2> stages{};
        stages[0]={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}; stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT; stages[0].module=vert; stages[0].pName="main";
        stages[1]={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}; stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module=frag; stages[1].pName="main";
        std::array<VkVertexInputBindingDescription,2> bindings{{{0,sizeof(Vertex),VK_VERTEX_INPUT_RATE_VERTEX},
            {1,8,VK_VERTEX_INPUT_RATE_VERTEX}}};
        std::array<VkVertexInputAttributeDescription,5> attributes{{
            {0,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,position)},
            {1,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,normal)},
            {2,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,color)},
            {3,0,VK_FORMAT_R32G32_SFLOAT,offsetof(Vertex,uv)},
            {4,1,VK_FORMAT_R32G32_SFLOAT,0}}};
        VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertex.vertexBindingDescriptionCount=bindings.size(); vertex.pVertexBindingDescriptions=bindings.data(); vertex.vertexAttributeDescriptionCount=attributes.size(); vertex.pVertexAttributeDescriptions=attributes.data();
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; viewport.viewportCount=1; viewport.scissorCount=1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode=VK_POLYGON_MODE_FILL; raster.cullMode=VK_CULL_MODE_NONE; raster.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE; raster.lineWidth=1.f;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depth.depthTestEnable=VK_TRUE; depth.depthWriteEnable=VK_TRUE; depth.depthCompareOp=VK_COMPARE_OP_LESS;
        VkPipelineColorBlendAttachmentState blendAttachment{}; blendAttachment.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; blend.attachmentCount=1; blend.pAttachments=&blendAttachment;
        std::array<VkDynamicState,2> dynamicStates{VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dynamic.dynamicStateCount=2; dynamic.pDynamicStates=dynamicStates.data();
        VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,128};
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; layout.pushConstantRangeCount=1; layout.pPushConstantRanges=&push;
        // Reuse the same image layout at four set indices, so a texture can be
        // used by ordinary materials or any of the terrain layers.
        const std::array<VkDescriptorSetLayout,4> imageLayouts{textureLayout_, textureLayout_, textureLayout_, textureLayout_};
        layout.setLayoutCount=imageLayouts.size(); layout.pSetLayouts=imageLayouts.data();
        check(vkCreatePipelineLayout(device_,&layout,nullptr,&layout_),"Create pipeline layout");
        VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipeline.stageCount=2; pipeline.pStages=stages.data(); pipeline.pVertexInputState=&vertex; pipeline.pInputAssemblyState=&assembly;
        pipeline.pViewportState=&viewport; pipeline.pRasterizationState=&raster; pipeline.pMultisampleState=&ms; pipeline.pDepthStencilState=&depth;
        pipeline.pColorBlendState=&blend; pipeline.pDynamicState=&dynamic; pipeline.layout=layout_; pipeline.renderPass=renderPass_;
        check(vkCreateGraphicsPipelines(device_,VK_NULL_HANDLE,1,&pipeline,nullptr,&pipeline_),"Create graphics pipeline");
        if (!waterDraws_.empty()) {
            // Water is composited after opaque geometry. Test depth, but don't
            // write depth: overlapping transparent ranges are sorted back to front.
            depth.depthWriteEnable=VK_FALSE;
            blendAttachment.blendEnable=VK_TRUE;
            blendAttachment.srcColorBlendFactor=VK_BLEND_FACTOR_SRC_ALPHA;
            blendAttachment.dstColorBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blendAttachment.colorBlendOp=VK_BLEND_OP_ADD;
            blendAttachment.srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE;
            blendAttachment.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blendAttachment.alphaBlendOp=VK_BLEND_OP_ADD;
            check(vkCreateGraphicsPipelines(device_,VK_NULL_HANDLE,1,&pipeline,nullptr,&waterPipeline_),"Create water pipeline");
        }
    } catch (...) { if (vert) vkDestroyShaderModule(device_,vert,nullptr); if (frag) vkDestroyShaderModule(device_,frag,nullptr); throw; }
    vkDestroyShaderModule(device_,vert,nullptr); vkDestroyShaderModule(device_,frag,nullptr);
}
// A single reusable image and staging buffer are enough for the interface.
// This keeps the 15 Hz screenshot stream independent of the uncapped world FPS.
void Renderer::createUiResources() {
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType=VK_IMAGE_TYPE_2D; image.format=VK_FORMAT_R8G8B8A8_SRGB;
    image.extent={uiWidth,uiHeight,1}; image.mipLevels=1; image.arrayLayers=1;
    image.samples=VK_SAMPLE_COUNT_1_BIT; image.tiling=VK_IMAGE_TILING_OPTIMAL;
    image.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
    image.sharingMode=VK_SHARING_MODE_EXCLUSIVE; image.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
    check(vkCreateImage(device_,&image,nullptr,&uiTexture_.image),"Create UI image");
    VkMemoryRequirements requirements{}; vkGetImageMemoryRequirements(device_,uiTexture_.image,&requirements);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize=requirements.size;
    alloc.memoryTypeIndex=memoryType(requirements.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    check(vkAllocateMemory(device_,&alloc,nullptr,&uiTexture_.memory),"Allocate UI image");
    check(vkBindImageMemory(device_,uiTexture_.image,uiTexture_.memory,0),"Bind UI image");
    uiTexture_.view=imageView(uiTexture_.image,image.format,VK_IMAGE_ASPECT_COLOR_BIT);
    uiStaging_=createBuffer(VkDeviceSize(uiWidth)*uiHeight*4,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    // Nearest avoids interpolating the magenta key into neighbouring glyphs.
    sampler.magFilter=sampler.minFilter=VK_FILTER_NEAREST;
    sampler.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.addressModeU=sampler.addressModeV=sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    check(vkCreateSampler(device_,&sampler,nullptr,&uiSampler_),"Create UI sampler");
    VkDescriptorSetLayoutBinding binding{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
    VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.bindingCount=1; layout.pBindings=&binding;
    check(vkCreateDescriptorSetLayout(device_,&layout,nullptr,&uiTextureLayout_),"Create UI descriptor layout");
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets=1; pool.poolSizeCount=1; pool.pPoolSizes=&size;
    check(vkCreateDescriptorPool(device_,&pool,nullptr,&uiPool_),"Create UI descriptor pool");
    VkDescriptorSetAllocateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    set.descriptorPool=uiPool_; set.descriptorSetCount=1; set.pSetLayouts=&uiTextureLayout_;
    check(vkAllocateDescriptorSets(device_,&set,&uiTexture_.set),"Allocate UI descriptor");
    VkDescriptorImageInfo info{uiSampler_,uiTexture_.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet=uiTexture_.set; write.dstBinding=0; write.descriptorCount=1;
    write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo=&info;
    vkUpdateDescriptorSets(device_,1,&write,0,nullptr);
}
void Renderer::createUiPipeline() {
    VkShaderModule vert{},frag{};
    try {
        vert=shaderModule(device_,"ui.vert.spv"); frag=shaderModule(device_,"ui.frag.spv");
        std::array<VkPipelineShaderStageCreateInfo,2> stages{};
        stages[0]={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}; stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT; stages[0].module=vert; stages[0].pName="main";
        stages[1]={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}; stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module=frag; stages[1].pName="main";
        VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; viewport.viewportCount=1; viewport.scissorCount=1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; raster.polygonMode=VK_POLYGON_MODE_FILL; raster.cullMode=VK_CULL_MODE_NONE; raster.lineWidth=1;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        VkPipelineColorBlendAttachmentState attachment{}; attachment.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; blend.attachmentCount=1; blend.pAttachments=&attachment;
        std::array<VkDynamicState,2> states{VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dynamic.dynamicStateCount=states.size(); dynamic.pDynamicStates=states.data();
        VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT,0,4};
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount=1; layout.pSetLayouts=&uiTextureLayout_; layout.pushConstantRangeCount=1; layout.pPushConstantRanges=&push;
        check(vkCreatePipelineLayout(device_,&layout,nullptr,&uiLayout_),"Create UI pipeline layout");
        VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipeline.stageCount=stages.size(); pipeline.pStages=stages.data(); pipeline.pVertexInputState=&vertex; pipeline.pInputAssemblyState=&assembly;
        pipeline.pViewportState=&viewport; pipeline.pRasterizationState=&raster; pipeline.pMultisampleState=&ms; pipeline.pDepthStencilState=&depth;
        pipeline.pColorBlendState=&blend; pipeline.pDynamicState=&dynamic; pipeline.layout=uiLayout_; pipeline.renderPass=renderPass_;
        check(vkCreateGraphicsPipelines(device_,VK_NULL_HANDLE,1,&pipeline,nullptr,&uiPipeline_),"Create UI pipeline");
    } catch (...) { if(vert) vkDestroyShaderModule(device_,vert,nullptr); if(frag) vkDestroyShaderModule(device_,frag,nullptr); throw; }
    vkDestroyShaderModule(device_,vert,nullptr); vkDestroyShaderModule(device_,frag,nullptr);
}
void Renderer::uploadUi(const UiFrame& frame) {
    const VkDeviceSize bytes=VkDeviceSize(uiWidth)*uiHeight*4;
    if (!frame.revision || frame.pixels.size()!=bytes) return;
    void* mapped{};
    check(vkMapMemory(device_,uiStaging_.memory,0,bytes,0,&mapped),"Map UI staging buffer");
    std::memcpy(mapped,frame.pixels.data(),bytes); vkUnmapMemory(device_,uiStaging_.memory);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.image=uiTexture_.image; barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    barrier.oldLayout=uiRevision_?VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcAccessMask=uiRevision_?VK_ACCESS_SHADER_READ_BIT:0; barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(command_,uiRevision_?VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    VkBufferImageCopy copy{}; copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; copy.imageExtent={uiWidth,uiHeight,1};
    vkCmdCopyBufferToImage(command_,uiStaging_.handle,uiTexture_.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
    barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(command_,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    uiRevision_=frame.revision;
}
void Renderer::destroyUiResources() {
    if(uiPool_) vkDestroyDescriptorPool(device_,uiPool_,nullptr);
    if(uiSampler_) vkDestroySampler(device_,uiSampler_,nullptr);
    if(uiTextureLayout_) vkDestroyDescriptorSetLayout(device_,uiTextureLayout_,nullptr);
    if(uiTexture_.view) vkDestroyImageView(device_,uiTexture_.view,nullptr);
    if(uiTexture_.image) vkDestroyImage(device_,uiTexture_.image,nullptr);
    if(uiTexture_.memory) vkFreeMemory(device_,uiTexture_.memory,nullptr);
    destroyBuffer(uiStaging_);
}

void Renderer::createCommands() {
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pool.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; pool.queueFamilyIndex=family_;
    check(vkCreateCommandPool(device_,&pool,nullptr,&pool_),"Create command pool");
    VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; allocation.commandPool=pool_; allocation.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; allocation.commandBufferCount=1;
    check(vkAllocateCommandBuffers(device_,&allocation,&command_),"Allocate command buffer");
    VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; check(vkCreateSemaphore(device_,&sem,nullptr,&acquired_),"Create acquire semaphore");
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fence.flags=VK_FENCE_CREATE_SIGNALED_BIT;
    check(vkCreateFence(device_,&fence,nullptr,&fence_),"Create frame fence");
}
float Renderer::aspect() const { return float(extent_.width)/float(extent_.height); }
// Update only animated ranges, before the render pass. The previous frame
// fence has already completed. vkCmdUpdateBuffer copies its input into the
// command buffer; no extra per-frame allocation or mapped staging is required.
void Renderer::uploadSkinPoses(const std::vector<SkinPose>& poses) {
    bool updated=false;
    if(poses.size()!=animated_.size()) throw std::runtime_error("Skin pose count mismatch");
    for(size_t i=0;i<poses.size();++i) {
        const auto& pose=poses[i]; auto& mesh=animated_[i];
        if(pose.revision==mesh.revision) continue;
        if(pose.range.slot!=mesh.range.slot || pose.vertices.size()!=mesh.vertices.size())
            throw std::runtime_error("Skin pose range mismatch");
        for(size_t j=0;j<mesh.vertices.size();++j) {
            mesh.vertices[j].position=pose.vertices[j].position;
            mesh.vertices[j].normal=pose.vertices[j].normal;
        }
        // Vulkan limits vkCmdUpdateBuffer to 65536 bytes, aligned to four.
        constexpr size_t chunk=65536/sizeof(Vertex);
        for(size_t start=0;start<mesh.vertices.size();start+=chunk) {
            size_t n=std::min(chunk,mesh.vertices.size()-start);
            vkCmdUpdateBuffer(command_,vertices_.handle,(VkDeviceSize(mesh.range.first)+start)*sizeof(Vertex),n*sizeof(Vertex),mesh.vertices.data()+start);
        }
        mesh.revision=pose.revision; updated=true;
    }
    if(updated) {
        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer=vertices_.handle; barrier.size=VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(command_,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,0,0,nullptr,1,&barrier,0,nullptr);
    }
}
bool Renderer::draw(const glm::mat4& viewProjection,const std::vector<ObjectState>* objects,const std::vector<SkinPose>* skins,const UiFrame* ui,bool uiOnly) {
    int w,h; glfwGetFramebufferSize(window_,&w,&h);
    if (!w || !h) { glfwWaitEventsTimeout(0.05); return false; }
    check(vkWaitForFences(device_,1,&fence_,VK_TRUE,UINT64_MAX),"Wait for previous frame");
    // The previous frame fence protects host writes to the transform buffer.
    // Update only on a changed state, not for every uncapped display frame.
    if (objects && *objects!=previousObjects_) {
        if(objects->size()!=previousObjects_.size()) throw std::runtime_error("Dynamic state size mismatch");
        bool matricesChanged=false;
        for(size_t slot=1;slot<objects->size();++slot) {
            if((*objects)[slot].matrix!=objectMatrices_[slot]) {
                objectMatrices_[slot]=(*objects)[slot].matrix;
                matricesChanged=true;
            }
        }
        if(matricesChanged) {
            void* mapped{};
            const auto bytes=objectMatrices_.size()*sizeof(ObjectMatrix);
            check(vkMapMemory(device_,objectBuffer_.memory,0,bytes,0,&mapped),"Map object transforms");
            std::memcpy(mapped,objectMatrices_.data(),bytes);
            vkUnmapMemory(device_,objectBuffer_.memory);
            for(size_t i=0;i<objectDraws_.size();++i) {
                uint32_t slot=objectDraws_[i];
                if(slot && (*objects)[slot].matrix!=previousObjects_[slot].matrix)
                    liveBounds_[i]=transformBounds(bounds_[i],objectMatrices_[slot]);
            }
        }
        previousObjects_=*objects;
    }
    uint32_t index=0;
    VkResult result=vkAcquireNextImageKHR(device_,swapchain_,UINT64_MAX,acquired_,VK_NULL_HANDLE,&index);
    if (result==VK_ERROR_OUT_OF_DATE_KHR) { recreateSwapchain(); return false; }
    bool suboptimal=result==VK_SUBOPTIMAL_KHR;
    if (!suboptimal) check(result,"Acquire swapchain image");
    check(vkResetFences(device_,1,&fence_),"Reset frame fence");
    check(vkResetCommandBuffer(command_,0),"Reset command buffer");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(command_,&begin),"Begin command buffer");
    if(skins) uploadSkinPoses(*skins);
    if(ui && ui->revision!=uiRevision_) uploadUi(*ui);
    std::array<VkClearValue,2> clear{};
    clear[0].color={{.035f,.055f,.08f,1.f}}; clear[1].depthStencil={1.f,0};
    VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO}; pass.renderPass=renderPass_; pass.framebuffer=framebuffers_.at(index); pass.renderArea={{0,0},extent_}; pass.clearValueCount=2; pass.pClearValues=clear.data();
    vkCmdBeginRenderPass(command_,&pass,VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command_,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_);
    VkViewport viewport{0,0,float(extent_.width),float(extent_.height),0,1}; VkRect2D scissor{{0,0},extent_};
    vkCmdSetViewport(command_,0,1,&viewport); vkCmdSetScissor(command_,0,1,&scissor);
    const std::array<VkBuffer,2> vertexBuffers{vertices_.handle,lightUV_.handle};
    const std::array<VkDeviceSize,2> offsets{0,0};
    vkCmdBindVertexBuffers(command_,0,vertexBuffers.size(),vertexBuffers.data(),offsets.data()); vkCmdBindIndexBuffer(command_,indices_.handle,0,VK_INDEX_TYPE_UINT32);
    constexpr VkShaderStageFlags stages=VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT;
    static_assert(sizeof(glm::mat4)==64);
    vkCmdPushConstants(command_,layout_,stages,0,64,glm::value_ptr(viewProjection));
    // Draws share the same vertex/index buffers. Only material state changes.
    std::array<VkDescriptorSet,4> bound{};
    const Frustum frustum(glm::value_ptr(viewProjection));
    submittedTriangles_=0;
    const float waterTime=static_cast<float>(glfwGetTime());
    const auto slotFor = [&](size_t i) { return objectDraws_.empty()?0u:objectDraws_[i]; };
    const auto visible = [&](size_t i) {
        const uint32_t slot=slotFor(i);
        if(slot && !previousObjects_[slot].visible) return false;
        return !culling_ || (slot && animatedSlots_[slot]) || draws_[i].tintCutoff[3]==-4.f || frustum.intersects(liveBounds_[i]);
    };
    const auto submitDraw = [&](size_t i, bool water) {
        const auto& draw=draws_[i];
        const uint32_t slot=slotFor(i);
        const bool moved=slot && objectMatrices_[slot]!=identityMatrix;
        submittedTriangles_+=draw.count/3;
        const std::array<VkDescriptorSet,4> sets{textures_.at(draw.texture).set,
            textures_.at(draw.green).set, textures_.at(draw.blue).set, textures_.at(moved?0u:draw.lightmap).set};
        if (sets!=bound) {
            vkCmdBindDescriptorSets(command_,VK_PIPELINE_BIND_POINT_GRAPHICS,layout_,0,sets.size(),sets.data(),0,nullptr);
            bound=sets;
        }
        vkCmdPushConstants(command_,layout_,stages,64,16,draw.uv.data());
        // The water modes use the otherwise unused tint R channel for time.
        // This keeps the push-constant block within Vulkan's guaranteed 128 bytes.
        auto tint=draw.tintCutoff;
        if (water) tint[0]=waterTime;
        vkCmdPushConstants(command_,layout_,stages,80,16,tint.data());
        vkCmdPushConstants(command_,layout_,stages,96,16,draw.greenUV.data());
        vkCmdPushConstants(command_,layout_,stages,112,16,draw.blueUV.data());
        vkCmdDrawIndexed(command_,draw.count,1,draw.first,0,moved?slot:0u);
    };
    if (!uiOnly && !(ui && !ui->keyed))
        for (size_t i : opaqueDraws_) if (visible(i)) submitDraw(i, false);
    if (!uiOnly && !(ui && !ui->keyed) && !waterDraws_.empty()) {
        visibleWater_.clear();
        for (size_t i : waterDraws_) if (visible(i)) {
            const auto& b=liveBounds_[i];
            // Perspective clip W is view-space distance along the camera axis.
            const glm::vec4 center((b.minimum[0]+b.maximum[0])*.5f,
                                   (b.minimum[1]+b.maximum[1])*.5f,
                                   (b.minimum[2]+b.maximum[2])*.5f, 1.f);
            visibleWater_.emplace_back((viewProjection*center).w, i);
        }
        std::sort(visibleWater_.begin(), visibleWater_.end(),
                  [](const auto& a, const auto& b){ return a.first > b.first; });
        if (!visibleWater_.empty()) {
            vkCmdBindPipeline(command_,VK_PIPELINE_BIND_POINT_GRAPHICS,waterPipeline_);
            // Both pipelines share the same layout; bound descriptors remain valid.
            for (const auto& entry : visibleWater_) submitDraw(entry.second, true);
        }
    }
    if (ui && uiRevision_!=0 && uiPipeline_) {
        vkCmdBindPipeline(command_,VK_PIPELINE_BIND_POINT_GRAPHICS,uiPipeline_);
        vkCmdBindDescriptorSets(command_,VK_PIPELINE_BIND_POINT_GRAPHICS,uiLayout_,0,1,&uiTexture_.set,0,nullptr);
        const int keyed=ui->keyed?1:0;
        vkCmdPushConstants(command_,uiLayout_,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(keyed),&keyed);
        vkCmdDraw(command_,3,1,0,0);
    }
    vkCmdEndRenderPass(command_); check(vkEndCommandBuffer(command_),"End command buffer");
    // A render-finished semaphore belongs to each swapchain image, not each
    // frame. Reacquiring that image ensures the old present wait has finished.
    VkPipelineStageFlags stage=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.waitSemaphoreCount=1; submit.pWaitSemaphores=&acquired_; submit.pWaitDstStageMask=&stage;
    submit.commandBufferCount=1; submit.pCommandBuffers=&command_; submit.signalSemaphoreCount=1; submit.pSignalSemaphores=&finished_[index];
    check(vkQueueSubmit(queue_,1,&submit,fence_),"Submit frame");
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR}; present.waitSemaphoreCount=1; present.pWaitSemaphores=&finished_[index];
    present.swapchainCount=1; present.pSwapchains=&swapchain_; present.pImageIndices=&index;
    result=vkQueuePresentKHR(queue_,&present);
    if (result!=VK_SUCCESS && result!=VK_ERROR_OUT_OF_DATE_KHR && result!=VK_SUBOPTIMAL_KHR) check(result,"Present frame");
    if (result==VK_ERROR_OUT_OF_DATE_KHR || result==VK_SUBOPTIMAL_KHR || suboptimal) recreateSwapchain();
    return true;
}
bool Renderer::recreateSwapchain() {
    int w,h; glfwGetFramebufferSize(window_,&w,&h);
    if (!w || !h) return false;
    check(vkDeviceWaitIdle(device_),"Wait before rebuilding swapchain"); destroySwapchain(); createSwapchain(); return true;
}
void Renderer::destroySwapchain() {
    for (auto fb:framebuffers_) vkDestroyFramebuffer(device_,fb,nullptr); framebuffers_.clear();
    for (auto sem:finished_) vkDestroySemaphore(device_,sem,nullptr); finished_.clear();
    if (uiPipeline_) vkDestroyPipeline(device_,uiPipeline_,nullptr); uiPipeline_={};
    if (uiLayout_) vkDestroyPipelineLayout(device_,uiLayout_,nullptr); uiLayout_={};
    if (waterPipeline_) vkDestroyPipeline(device_,waterPipeline_,nullptr); waterPipeline_={};
    if (pipeline_) vkDestroyPipeline(device_,pipeline_,nullptr); pipeline_={};
    if (layout_) vkDestroyPipelineLayout(device_,layout_,nullptr); layout_={};
    if (renderPass_) vkDestroyRenderPass(device_,renderPass_,nullptr); renderPass_={};
    if (depthView_) vkDestroyImageView(device_,depthView_,nullptr); depthView_={};
    if (depth_) vkDestroyImage(device_,depth_,nullptr); depth_={};
    if (depthMemory_) vkFreeMemory(device_,depthMemory_,nullptr); depthMemory_={};
    for (auto view:views_) vkDestroyImageView(device_,view,nullptr); views_.clear();
    if (swapchain_) vkDestroySwapchainKHR(device_,swapchain_,nullptr); swapchain_={};
}
Renderer::~Renderer() {
    if (device_) {
        vkDeviceWaitIdle(device_);
        for (auto& buffer : staging_) destroyBuffer(buffer);
        destroySwapchain(); destroyUiResources(); destroyTextures(); destroyBuffer(vertices_); destroyBuffer(indices_); destroyBuffer(lightUV_); destroyBuffer(lightingUniform_); destroyBuffer(objectBuffer_);
        if (fence_) vkDestroyFence(device_,fence_,nullptr);
        if (acquired_) vkDestroySemaphore(device_,acquired_,nullptr);
        if (pool_) vkDestroyCommandPool(device_,pool_,nullptr);
        vkDestroyDevice(device_,nullptr);
    }
    if (surface_) vkDestroySurfaceKHR(instance_,surface_,nullptr);
    if (instance_) vkDestroyInstance(instance_,nullptr);
}
}
