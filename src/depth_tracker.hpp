#ifndef DEPTH_TRACKER_HPP_INCLUDED
#define DEPTH_TRACKER_HPP_INCLUDED

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "vulkan_include.hpp"

namespace vkPost
{
    template<typename T>
    uint64_t handleKey(T handle)
    {
        if constexpr (std::is_pointer_v<T>)
            return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(handle));
        else
            return static_cast<uint64_t>(handle);
    }

    // for the log
    std::string depthFormatName(VkFormat format);
    std::string layoutName(VkImageLayout layout);

    // A set of Vulkan handles whose lookups need no lock (the hooks of commands the game calls thousands of times per
    // frame only look); insert, erase and clear need the owner's lock.
    class HandleSet
    {
    public:
        static constexpr size_t capacity = 1024;

        bool contains(uint64_t key) const;
        // false if the set is full
        bool insert(uint64_t key);
        void erase(uint64_t key);
        void clear();
        // removed entries slow the lookups down, the owner builds the set again when there are many
        bool needsRebuild() const
        {
            return used > capacity * 3 / 4;
        }

    private:
        static constexpr uint64_t empty   = 0;
        static constexpr uint64_t removed = ~0ull;

        std::array<std::atomic<uint64_t>, capacity> slots{};
        size_t                                      used = 0; // entries and removed entries

        static size_t slotOf(uint64_t key);
    };

    // Finds the game's depth buffer for the effects that read depth (depthCapture):
    // - the depth images the game creates get VK_IMAGE_USAGE_SAMPLED_BIT, so that the effects can read them, also when
    //   depthCapture is turned on while the game runs
    // - its render passes and dynamic renderings count how often each one is used (stored) per frame, the most used one
    //   of the window's size (or aspect ratio, for render scaling) is the depth buffer
    // - its barriers and render passes tell in which layout the image is when the game presents: each command buffer
    //   keeps the layouts it leaves, they count when it is submitted, in the order of the submissions
    // Thread safe: games record command buffers on many threads.
    class DepthTracker
    {
    public:
        struct Choice
        {
            VkImage       image  = VK_NULL_HANDLE;
            VkFormat      format = VK_FORMAT_UNDEFINED;
            VkExtent2D    extent = {0, 0};
            VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED; // the layout the game left it in
            uint64_t      uses   = 0;                         // render passes that used it since the last choice
        };

        // whether an image like this can be a depth buffer the effects read (it then needs SAMPLED usage); the format must
        // also support sampling
        static bool isCandidate(const VkImageCreateInfo& info);

        void imageCreated(VkImage image, const VkImageCreateInfo& info);
        bool follows(VkImage image) const
        {
            return images.contains(handleKey(image));
        }
        // the image is gone: forgets it and its views
        void imageDestroyed(VkImage image);
        void viewCreated(VkImageView view, VkImage image);
        void viewDestroyed(VkImageView view);
        // per attachment: the layout a depth attachment ends in (UNDEFINED for color attachments), whether its depth is
        // stored and its sample count
        void renderPassCreated(VkRenderPass                       renderPass,
                               std::vector<VkImageLayout>         depthFinalLayouts,
                               std::vector<bool>                  depthStored,
                               std::vector<VkSampleCountFlagBits> samples);
        // the sample count of a depth attachment of a render pass, 0 if not known
        VkSampleCountFlagBits attachmentSamples(VkRenderPass renderPass, uint32_t attachment) const;
        void                  renderPassDestroyed(VkRenderPass renderPass);
        void framebufferCreated(VkFramebuffer framebuffer, bool imageless, const VkImageView* pAttachments, uint32_t attachmentCount);
        void framebufferDestroyed(VkFramebuffer framebuffer);

        // the commands, each in the state of its command buffer
        void beginCommandBuffer(VkCommandBuffer commandBuffer);
        void beginRenderPass(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo& info);
        void beginRendering(VkCommandBuffer commandBuffer, const VkRenderingInfo& info);
        // only the barriers of followed images that change the depth aspect's layout
        void barrier(VkCommandBuffer commandBuffer, VkImage image, VkImageAspectFlags aspects, VkImageLayout newLayout);
        void executeCommands(VkCommandBuffer commandBuffer, uint32_t count, const VkCommandBuffer* pSecondaries);
        // the command buffers' layouts and uses count from now on, in the order of the calls
        void submitted(const VkCommandBuffer* pCommandBuffers, uint32_t count);

        // The depth buffer for a window of this size: of the window's size if the game has one that it used since the last
        // call, else of its aspect ratio (render scaling); the one most used. A new choice must win for a while before it
        // replaces one that is still used (games that alternate don't make it flicker). Starts the next count.
        Choice choose(VkExtent2D window);

        // for tests: the number of followed images, views, framebuffers and command buffers with commands to count
        size_t followedImages() const;

    private:
        struct Image
        {
            VkFormat      format;
            VkExtent2D    extent;
            VkImageLayout layout     = VK_IMAGE_LAYOUT_UNDEFINED;
            uint64_t      uses       = 0;
            uint64_t      storedUses = 0; // of them the ones that stored its depth (not VK_ATTACHMENT_STORE_OP_DONT_CARE)
        };
        struct RenderPass
        {
            std::vector<VkImageLayout>         depthFinalLayouts; // per attachment, UNDEFINED for color attachments
            std::vector<bool>                  depthStored;       // per attachment: the depth is stored at the end
            std::vector<VkSampleCountFlagBits> samples;
        };
        struct Framebuffer
        {
            bool                 imageless = false;
            std::vector<VkImage> depthImages; // per attachment, VK_NULL_HANDLE if no followed image
        };
        struct CommandState
        {
            std::vector<std::pair<VkImage, VkImageLayout>> layouts; // the last layout of each image
            std::vector<std::pair<VkImage, bool>>          uses;    // and whether the depth was stored
        };

        mutable std::mutex                                mutex;
        HandleSet                                         images;
        HandleSet                                         views;
        HandleSet                                         framebuffers;
        HandleSet                                         commandBuffers; // the ones with a CommandState
        std::unordered_map<VkImage, Image>                imageInfo;
        std::unordered_map<VkImageView, VkImage>          viewImages;
        std::unordered_map<VkRenderPass, RenderPass>      renderPasses;
        std::unordered_map<VkFramebuffer, Framebuffer>    framebufferInfo;
        std::unordered_map<VkCommandBuffer, CommandState> commandStates;
        VkImage                                           current     = VK_NULL_HANDLE;
        VkImage                                           pending     = VK_NULL_HANDLE; // the choice that may replace it
        uint32_t                                          pendingWins = 0;

        // with the lock: the state of a command buffer (nullptr if there are too many to follow)
        CommandState* stateOf(VkCommandBuffer commandBuffer);
        // a use of the image (Use::None for a barrier) and the layout it leaves it in (UNDEFINED: keeps the layout it had)
        enum class Use
        {
            None,
            Discarded, // a render pass that doesn't store the depth
            Stored,
        };
        void        use(VkCommandBuffer commandBuffer, VkImage image, VkImageLayout layout, Use kind);
        static void record(CommandState& state, VkImage image, VkImageLayout layout, Use kind);
        template<typename Map>
        void rebuild(HandleSet& set, const Map& map);
    };
} // namespace vkPost

#endif // DEPTH_TRACKER_HPP_INCLUDED
