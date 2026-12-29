#ifndef DEPTH_TRACKER_HPP_INCLUDED
#define DEPTH_TRACKER_HPP_INCLUDED

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "early_clear.hpp"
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

        bool contains(uint64_t key) const
        {
            return find(key) < capacity;
        }
        // the key's place in the set, until the set is built again; capacity if it isn't in it
        size_t find(uint64_t key) const;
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
    // - Some games clear the depth after they drew the world and draw the weapon or the HUD with new depth
    //   (depthBeforeClear): the vertices drawn between two clears tell which part of a frame is the world. When it's one
    //   that ends with a clear, the depth is copied before those clears (Copy, recorded by the hook of the command that
    //   clears) and the effects read the copy.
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
            bool          needsCopy = false;                  // the game clears it before the end of the frame: setCopyImage()
            VkImage       copy      = VK_NULL_HANDLE;         // read this one instead, it has what was there before the clear
        };

        // a dynamic rendering, to end it and go on with it later
        struct Rendering
        {
            VkRenderingInfo                        info;
            std::vector<VkRenderingAttachmentInfo> colors;
            VkRenderingAttachmentInfo              depth;
            VkRenderingAttachmentInfo              stencil;
            // what extends the attachments (VkRenderingAttachmentFlagsInfoKHR, VkAttachmentFeedbackLoopInfoEXT: a flag each)
            // and the rendering
            struct Note
            {
                VkBaseInStructure base;
                uint32_t          value;
            };
            std::vector<Note>                              notes;
            VkRenderingFragmentShadingRateAttachmentInfoKHR shadingRate;
        };

        // the copy to make before the command that clears a depth image
        struct Copy
        {
            VkImage       image  = VK_NULL_HANDLE; // nothing to copy without one
            VkImage       target = VK_NULL_HANDLE;
            VkFormat      format = VK_FORMAT_UNDEFINED;
            VkExtent2D    extent = {0, 0};
            VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED; // the image is in it, and stays in it
            // the command is inside of this rendering, which ends before the copy and goes on after it
            std::shared_ptr<const Rendering> rendering;

            explicit operator bool() const
            {
                return image != VK_NULL_HANDLE;
            }
        };

        // whether the vertices of draws are counted (the draw hooks are installed): only then depth is copied. Before the
        // first command
        void countDraws(bool on)
        {
            counting = on;
        }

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
        // and what it starts from
        struct DepthLoad
        {
            bool          loaded = true;                      // false: cleared, or not needed
            VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED; // the layout it comes in, UNDEFINED if the render pass doesn't say
        };
        void renderPassCreated(VkRenderPass                       renderPass,
                               std::vector<VkImageLayout>         depthFinalLayouts,
                               std::vector<bool>                  depthStored,
                               std::vector<VkSampleCountFlagBits> samples,
                               std::vector<DepthLoad>             loads = {});
        // the sample count of a depth attachment of a render pass, 0 if not known
        VkSampleCountFlagBits attachmentSamples(VkRenderPass renderPass, uint32_t attachment) const;
        void                  renderPassDestroyed(VkRenderPass renderPass);
        void framebufferCreated(VkFramebuffer framebuffer, bool imageless, const VkImageView* pAttachments, uint32_t attachmentCount);
        void framebufferDestroyed(VkFramebuffer framebuffer);

        // the commands, each in the state of its command buffer; the ones that end what is in a depth image return the
        // copy to make first
        void beginCommandBuffer(VkCommandBuffer commandBuffer, bool insideRenderPass = false);
        Copy beginRenderPass(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo& info);
        Copy beginRendering(VkCommandBuffer commandBuffer, const VkRenderingInfo& info);
        // only the barriers of followed images that change the depth aspect's layout; one from UNDEFINED ends what is in it
        Copy barrier(VkCommandBuffer    commandBuffer,
                     VkImage            image,
                     VkImageAspectFlags aspects,
                     VkImageLayout      newLayout,
                     VkImageLayout      oldLayout = VK_IMAGE_LAYOUT_MAX_ENUM);
        // vkCmdClearDepthStencilImage
        Copy clearImage(VkCommandBuffer commandBuffer, VkImage image, VkImageLayout layout);
        // vkCmdClearAttachments with the depth
        Copy clearAttachment(VkCommandBuffer commandBuffer, uint32_t rectCount, const VkClearRect* pRects);
        // no locks: called for every draw
        void draw(VkCommandBuffer commandBuffer, uint64_t vertices)
        {
            const size_t slot = commandBuffers.find(handleKey(commandBuffer));
            // only the thread that records the command buffer counts in it
            if (slot < HandleSet::capacity)
                vertexCounts[slot].store(vertexCounts[slot].load(std::memory_order_relaxed) + vertices, std::memory_order_relaxed);
        }
        // the end of a render pass or a rendering: what was drawn in it counts now
        void endPass(VkCommandBuffer commandBuffer)
        {
            noDepth(commandBuffer);
        }
        // Something that begins (and ends) inside of a rendering, so that it can't be ended in between: a query,
        // conditional rendering, transform feedback
        void scope(VkCommandBuffer commandBuffer, bool begins);
        // a state that doesn't survive the end of a rendering was set (vkCmdSetRenderingAttachmentLocations)
        void renderingStateSet(VkCommandBuffer commandBuffer);
        void executeCommands(VkCommandBuffer commandBuffer, uint32_t count, const VkCommandBuffer* pSecondaries);
        // the command buffers' layouts and uses count from now on, in the order of the calls
        void submitted(const VkCommandBuffer* pCommandBuffers, uint32_t count);

        // The depth buffer for a window of this size: of the window's size if the game has one that it used since the last
        // call, else of its aspect ratio (render scaling); the one most used. A new choice must win for a while before it
        // replaces one that is still used (games that alternate don't make it flicker). Starts the next count.
        // copies: the effects read depth, so it is copied if the game clears it too early
        Choice choose(VkExtent2D window, bool copies = false);

        // where depth of this image is copied to; it lives as long as the image
        void setCopyImage(VkImage image, VkImage copy);
        // no more copies from now on, from any state (vkPost turned itself off)
        static void stopCopies()
        {
            stopped.store(true, std::memory_order_relaxed);
        }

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

            // the vertices drawn since the depth was cleared last, in the order the commands are recorded, and the layout
            // the last one left (games record a frame's commands in order, mostly)
            uint64_t      recordedVertices = 0;
            VkImageLayout recordedLayout   = VK_IMAGE_LAYOUT_UNDEFINED;
            // the same in the order of the submissions, since the last frame
            uint64_t vertices = 0;
            // the most that were drawn before a clear in this frame, and what recordedVertices was then
            uint64_t clearedVertices  = 0;
            uint64_t clearedThreshold = 0;
            EarlyClear earlyClear;
            VkImage    copy   = VK_NULL_HANDLE;
            bool       copied = false; // the copy has something in it
        };
        // what happened to an image in a command buffer, in its order
        struct Event
        {
            VkImage  image    = VK_NULL_HANDLE; // none: the one of the render pass a secondary command buffer is executed in
            uint64_t vertices = 0;              // drawn into it
            bool     ends     = false;          // then its depth was cleared or not needed anymore
            bool     copied   = false;          // but copied before
            uint64_t recorded = 0;              // recordedVertices then
        };
        struct RenderPass
        {
            std::vector<VkImageLayout>         depthFinalLayouts; // per attachment, UNDEFINED for color attachments
            std::vector<bool>                  depthStored;       // per attachment: the depth is stored at the end
            std::vector<VkSampleCountFlagBits> samples;
            std::vector<DepthLoad>             loads;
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
            std::vector<Event>                             events;
            VkImage                                        target     = VK_NULL_HANDLE; // the depth image draws go to now
            bool                                           insidePass = false;          // a secondary one inside of a render pass
            int                                            scopes     = 0;
            std::shared_ptr<const Rendering>               rendering; // the one it is in now, if it can be ended in between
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
        bool                                              counting    = false;
        static inline std::atomic<bool>                   stopped{false};
        std::array<std::atomic<uint64_t>, HandleSet::capacity> vertexCounts{}; // by the command buffers' places in the set

        // with the lock: the vertices drawn since the last call belong to the image that was drawn to
        void countVertices(VkCommandBuffer commandBuffer, CommandState& state);
        // with the lock: the depth of the image ends here; layout: UNDEFINED if not known
        Copy depthEnds(VkCommandBuffer commandBuffer, CommandState& state, VkImage image, VkImageLayout layout);
        // with the lock: the layout the image is in now, UNDEFINED if that isn't certain
        VkImageLayout knownLayout(const CommandState& state, VkImage image) const;
        // the rendering, loading what it clears, if it can be ended and gone on with; else nullptr
        static std::shared_ptr<const Rendering> resumable(const VkRenderingInfo& info);
        // the command buffer draws to no followed depth image now
        void noDepth(VkCommandBuffer commandBuffer);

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
