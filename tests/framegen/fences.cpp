#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include <cassert>
#include <cstdio>
#include <unordered_map>
#include <cstdint>

enum Fault { ok, importFail, resetCmd, beginCmd, endCmd, resetFence, submit, timeout, deviceLoss };
struct AHardwareBuffer {};
struct Texture { bool sizeChanged=false; };
struct Drawable { AHardwareBuffer* ahb; int width=1280, height=720; Texture *composerTexture=nullptr; };
struct VulkanAHBImage {
    VkImage image{};
    VkImageView imageView{};
    VkImageLayout currentLayout=VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlagBits currentStage=VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkAccessFlags currentAccess=0;
};
struct PushConstants {int width,height;};

struct Fake {
    Fault fault=ok;
    int resets=0, submits=0, waits=0, destroyed=0, polls=0;
    bool initialized=true, submissionPending=false, cleanupRequested=false, isOperationPending=false;
    VkDevice device=(VkDevice)1;
    VkQueue queue=(VkQueue)1;
    VkFence fence=(VkFence)1;
    VkCommandBuffer commandBuffer=(VkCommandBuffer)1;
    VkPipeline frameGenPipeline=(VkPipeline)1;
    VkPipelineLayout frameGenPipelineLayout{};
    VkDescriptorSet frameGenDescriptorSet{};
    VkSampler frameGenSampler{};
    std::unordered_map<AHardwareBuffer*,VulkanAHBImage> ahbImages;
    Texture texture;
    void handleDeviceLoss() {initialized=false;}
    void destroyAHBImage(VulkanAHBImage&) {assert(!submissionPending);++destroyed;}
    VulkanAHBImage* getOrCreateAHBImage(AHardwareBuffer* a,int,int,VkImageUsageFlags) {
        if (fault==importFail) return nullptr;
        return &ahbImages[a];
    }
    VkResult createComposerTexture(Drawable* d) {
        if (fault==importFail) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        d->composerTexture=&texture;
        return VK_SUCCESS;
    }
    void destroyComposerTexture(Drawable* d) {d->composerTexture=nullptr;}
    void swapColors(Drawable*) {}
    void vkCmdPipelineBarrier(...) {}
    void vkUpdateDescriptorSets(...) {}
    void vkCmdBindPipeline(...) {}
    void vkCmdPushConstants(...) {}
    void vkCmdBindDescriptorSets(...) {}
    void vkCmdDispatch(...) {}
    VkResult result(Fault f) {return fault==f ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_SUCCESS;}
    VkResult vkResetCommandBuffer(...) {return result(resetCmd);}
    VkResult vkBeginCommandBuffer(...) {return result(beginCmd);}
    VkResult vkEndCommandBuffer(...) {return result(endCmd);}
    VkResult vkResetFences(...) {assert(!submissionPending); ++resets; return result(resetFence);}
    VkResult vkQueueSubmit(...) {
        assert(!submissionPending && resets>submits);
        ++submits;
        return fault==deviceLoss ? VK_ERROR_DEVICE_LOST : result(submit);
    }
    VkResult vkWaitForFences(VkDevice,int,VkFence*,int,uint64_t ns) {
        assert(submissionPending);
        ++waits;
        if (!ns) ++polls;
        return fault==timeout ? VK_TIMEOUT : VK_SUCCESS;
    }
    #define printf(...) ((void)0)
    #include "composer.inc"
    #undef printf
};

int main() {
    AHardwareBuffer buffers[16];
    for (bool color : {false,true}) {
        for (Fault fault : {importFail, resetCmd, beginCmd, endCmd, resetFence, submit, timeout, deviceLoss}) {
            Fake f;
            Drawable a{buffers}, b{buffers+1};
            auto run=[&](){return color ? f.apply(&b) : f.vulkanInterpolate(&a,&b,buffers+2);};
            f.fault=fault;
            assert(!run() && !f.isOperationPending);
            if (fault<resetFence) assert(!f.resets);
            if (fault!=timeout) {
                assert(!f.waits && !f.submissionPending);
                for (auto &entry : f.ahbImages) assert(entry.second.currentLayout==VK_IMAGE_LAYOUT_UNDEFINED);
            } else {
                assert(f.submissionPending && f.waits==1);
                f.cleanupAHBImages();
                assert(f.cleanupRequested && !f.destroyed);
                for(int i=0;i<100;i++) assert(!run());
                assert(f.polls==101 && f.waits==102 && f.submits==1);
            }
            f.fault=ok;
            if (fault==deviceLoss) {
                assert(!f.initialized && !run());
                continue;
            }
            assert(run() && !f.submissionPending && !f.cleanupRequested);
            if (!color) {
                if (fault==timeout) assert(f.destroyed==3);
                assert(f.ahbImages[buffers].currentLayout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                assert(f.ahbImages[buffers+2].currentLayout==VK_IMAGE_LAYOUT_GENERAL);
            }
            assert(f.waits==(fault==timeout ? 104 : 1));
        }
    }
    Fake f;
    Drawable a{buffers}, b{buffers+1};
    for(int i=2;i<16;i++) {
        assert(f.vulkanInterpolate(&a,&b,buffers+i));
        assert(f.ahbImages.size()<=8 && f.ahbImages.count(buffers) && f.ahbImages.count(buffers+1));
    }
    assert(!f.vulkanInterpolate(&a,&b,buffers));
    puts("PASS Vulkan generation and color swap, 16 injected failures, timeout polling, cleanup, device loss and cache churn");
}
