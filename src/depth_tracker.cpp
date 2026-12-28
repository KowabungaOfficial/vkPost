#include "depth_tracker.hpp"

#include <algorithm>
#include <cmath>

#include "format.hpp"

namespace vkPost
{
    std::string depthFormatName(VkFormat format)
    {
        switch (format)
        {
            case VK_FORMAT_D16_UNORM: return "D16_UNORM";
            case VK_FORMAT_X8_D24_UNORM_PACK32: return "X8_D24_UNORM";
            case VK_FORMAT_D32_SFLOAT: return "D32_SFLOAT";
            case VK_FORMAT_D16_UNORM_S8_UINT: return "D16_UNORM_S8_UINT";
            case VK_FORMAT_D24_UNORM_S8_UINT: return "D24_UNORM_S8_UINT";
            case VK_FORMAT_D32_SFLOAT_S8_UINT: return "D32_SFLOAT_S8_UINT";
            default: return "format " + std::to_string(format);
        }
    }

    std::string layoutName(VkImageLayout layout)
    {
        switch (layout)
        {
            case VK_IMAGE_LAYOUT_GENERAL: return "GENERAL";
            case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL: return "DEPTH_STENCIL_ATTACHMENT_OPTIMAL";
            case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL: return "DEPTH_STENCIL_READ_ONLY_OPTIMAL";
            case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: return "SHADER_READ_ONLY_OPTIMAL";
            case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: return "TRANSFER_SRC_OPTIMAL";
            case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: return "TRANSFER_DST_OPTIMAL";
            case VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL: return "DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL";
            case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_STENCIL_READ_ONLY_OPTIMAL: return "DEPTH_ATTACHMENT_STENCIL_READ_ONLY_OPTIMAL";
            case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL: return "DEPTH_ATTACHMENT_OPTIMAL";
            case VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL: return "DEPTH_READ_ONLY_OPTIMAL";
            case VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL: return "READ_ONLY_OPTIMAL";
            case VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL: return "ATTACHMENT_OPTIMAL";
            default: return "layout " + std::to_string(layout);
        }
    }

    size_t HandleSet::slotOf(uint64_t key)
    {
        // splitmix64's finalizer: handles are often aligned pointers or counters
        key ^= key >> 30;
        key *= 0xbf58476d1ce4e5b9ull;
        key ^= key >> 27;
        key *= 0x94d049bb133111ebull;
        key ^= key >> 31;
        return static_cast<size_t>(key) & (capacity - 1);
    }

    bool HandleSet::contains(uint64_t key) const
    {
        if (key == empty || key == removed)
            return false;
        size_t slot = slotOf(key);
        for (size_t i = 0; i < capacity; i++)
        {
            const uint64_t value = slots[slot].load(std::memory_order_acquire);
            if (value == key)
                return true;
            if (value == empty)
                return false;
            slot = (slot + 1) & (capacity - 1);
        }
        return false;
    }

    bool HandleSet::insert(uint64_t key)
    {
        if (key == empty || key == removed)
            return false;
        if (contains(key))
            return true;
        size_t slot = slotOf(key);
        for (size_t i = 0; i < capacity; i++)
        {
            const uint64_t value = slots[slot].load(std::memory_order_relaxed);
            if (value == empty || value == removed)
            {
                if (value == empty)
                    used++;
                slots[slot].store(key, std::memory_order_release);
                return true;
            }
            slot = (slot + 1) & (capacity - 1);
        }
        return false;
    }

    void HandleSet::erase(uint64_t key)
    {
        if (key == empty || key == removed)
            return;
        size_t slot = slotOf(key);
        for (size_t i = 0; i < capacity; i++)
        {
            const uint64_t value = slots[slot].load(std::memory_order_relaxed);
            if (value == key)
            {
                slots[slot].store(removed, std::memory_order_release);
                return;
            }
            if (value == empty)
                return;
            slot = (slot + 1) & (capacity - 1);
        }
    }

    void HandleSet::clear()
    {
        for (auto& slot : slots)
            slot.store(empty, std::memory_order_release);
        used = 0;
    }

    template<typename Map>
    void DepthTracker::rebuild(HandleSet& set, const Map& map)
    {
        set.clear();
        for (const auto& entry : map)
            set.insert(handleKey(entry.first));
    }

    bool DepthTracker::isCandidate(const VkImageCreateInfo& info)
    {
        if (info.imageType != VK_IMAGE_TYPE_2D || !isDepthFormat(info.format) || info.samples != VK_SAMPLE_COUNT_1_BIT
            || info.tiling != VK_IMAGE_TILING_OPTIMAL || !(info.usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)
            || (info.usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) || (info.flags & VK_IMAGE_CREATE_SPARSE_BINDING_BIT) || info.extent.width < 2
            || info.extent.height < 2)
        {
            return false;
        }
        // memory shared with other APIs or processes has to keep the usage it was made with
        for (auto pNext = static_cast<const VkBaseInStructure*>(info.pNext); pNext; pNext = pNext->pNext)
        {
            if (pNext->sType == VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO)
                return false;
        }
        return true;
    }

    void DepthTracker::imageCreated(VkImage image, const VkImageCreateInfo& info)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (images.needsRebuild())
            rebuild(images, imageInfo);
        if (!images.insert(handleKey(image)))
            return; // too many depth images to follow, this one won't be chosen
        Image entry;
        entry.format     = info.format;
        entry.extent     = {info.extent.width, info.extent.height};
        imageInfo[image] = entry;
    }

    void DepthTracker::imageDestroyed(VkImage image)
    {
        std::lock_guard<std::mutex> lock(mutex);
        images.erase(handleKey(image));
        imageInfo.erase(image);
        for (auto it = viewImages.begin(); it != viewImages.end();)
        {
            if (it->second == image)
            {
                views.erase(handleKey(it->first));
                it = viewImages.erase(it);
            }
            else
            {
                ++it;
            }
        }
        if (current == image)
            current = VK_NULL_HANDLE;
        if (pending == image)
        {
            pending     = VK_NULL_HANDLE;
            pendingWins = 0;
        }
    }

    void DepthTracker::viewCreated(VkImageView view, VkImage image)
    {
        if (!follows(image))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        if (views.needsRebuild())
            rebuild(views, viewImages);
        if (views.insert(handleKey(view)))
            viewImages[view] = image;
    }

    void DepthTracker::viewDestroyed(VkImageView view)
    {
        if (!views.contains(handleKey(view)))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        views.erase(handleKey(view));
        viewImages.erase(view);
    }

    void DepthTracker::renderPassCreated(VkRenderPass                       renderPass,
                                         std::vector<VkImageLayout>         depthFinalLayouts,
                                         std::vector<bool>                  depthStored,
                                         std::vector<VkSampleCountFlagBits> samples)
    {
        std::lock_guard<std::mutex> lock(mutex);
        renderPasses[renderPass] = {std::move(depthFinalLayouts), std::move(depthStored), std::move(samples)};
    }

    VkSampleCountFlagBits DepthTracker::attachmentSamples(VkRenderPass renderPass, uint32_t attachment) const
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto                        it = renderPasses.find(renderPass);
        if (it == renderPasses.end() || attachment >= it->second.samples.size())
            return VkSampleCountFlagBits(0);
        return it->second.samples[attachment];
    }

    void DepthTracker::renderPassDestroyed(VkRenderPass renderPass)
    {
        std::lock_guard<std::mutex> lock(mutex);
        renderPasses.erase(renderPass);
    }

    void DepthTracker::framebufferCreated(VkFramebuffer framebuffer, bool imageless, const VkImageView* pAttachments, uint32_t attachmentCount)
    {
        Framebuffer entry;
        entry.imageless = imageless;
        if (!imageless)
        {
            bool any = false;
            for (uint32_t i = 0; i < attachmentCount; i++)
                any = any || views.contains(handleKey(pAttachments[i]));
            if (!any)
                return;
        }

        std::lock_guard<std::mutex> lock(mutex);
        if (!imageless)
        {
            entry.depthImages.resize(attachmentCount, VK_NULL_HANDLE);
            for (uint32_t i = 0; i < attachmentCount; i++)
            {
                auto view = viewImages.find(pAttachments[i]);
                if (view != viewImages.end())
                    entry.depthImages[i] = view->second;
            }
        }
        if (framebuffers.needsRebuild())
            rebuild(framebuffers, framebufferInfo);
        if (framebuffers.insert(handleKey(framebuffer)))
            framebufferInfo[framebuffer] = std::move(entry);
    }

    void DepthTracker::framebufferDestroyed(VkFramebuffer framebuffer)
    {
        if (!framebuffers.contains(handleKey(framebuffer)))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        framebuffers.erase(handleKey(framebuffer));
        framebufferInfo.erase(framebuffer);
    }

    DepthTracker::CommandState* DepthTracker::stateOf(VkCommandBuffer commandBuffer)
    {
        auto it = commandStates.find(commandBuffer);
        if (it != commandStates.end())
            return &it->second;
        if (commandBuffers.needsRebuild())
        {
            // forget the command buffers that have nothing to count (most of them were begun again or freed)
            for (auto state = commandStates.begin(); state != commandStates.end();)
                state = state->second.layouts.empty() && state->second.uses.empty() ? commandStates.erase(state) : std::next(state);
            rebuild(commandBuffers, commandStates);
        }
        if (!commandBuffers.insert(handleKey(commandBuffer)))
            return nullptr;
        return &commandStates[commandBuffer];
    }

    void DepthTracker::use(VkCommandBuffer commandBuffer, VkImage image, VkImageLayout layout, Use kind)
    {
        CommandState* state = stateOf(commandBuffer);
        if (state)
            record(*state, image, layout, kind);
    }

    void DepthTracker::record(CommandState& state, VkImage image, VkImageLayout layout, Use kind)
    {
        if (kind != Use::None)
            state.uses.emplace_back(image, kind == Use::Stored);
        if (layout == VK_IMAGE_LAYOUT_UNDEFINED)
            return; // keeps the layout it had
        for (auto& entry : state.layouts)
        {
            if (entry.first == image)
            {
                entry.second = layout;
                return;
            }
        }
        state.layouts.emplace_back(image, layout);
    }

    void DepthTracker::beginCommandBuffer(VkCommandBuffer commandBuffer)
    {
        if (!commandBuffers.contains(handleKey(commandBuffer)))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        auto                        it = commandStates.find(commandBuffer);
        if (it != commandStates.end())
        {
            it->second.layouts.clear();
            it->second.uses.clear();
        }
    }

    void DepthTracker::beginRenderPass(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo& info)
    {
        if (!framebuffers.contains(handleKey(info.framebuffer)))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        auto                        framebuffer = framebufferInfo.find(info.framebuffer);
        auto                        renderPass  = renderPasses.find(info.renderPass);
        if (framebuffer == framebufferInfo.end() || renderPass == renderPasses.end())
            return;

        const auto& finalLayouts = renderPass->second.depthFinalLayouts;
        const auto& stored       = renderPass->second.depthStored;
        if (framebuffer->second.imageless)
        {
            // VK_KHR_imageless_framebuffer: the attachments come with the render pass
            for (auto pNext = static_cast<const VkBaseInStructure*>(info.pNext); pNext; pNext = pNext->pNext)
            {
                if (pNext->sType != VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO)
                    continue;
                auto attachments = reinterpret_cast<const VkRenderPassAttachmentBeginInfo*>(pNext);
                for (uint32_t i = 0; i < attachments->attachmentCount && i < finalLayouts.size(); i++)
                {
                    if (finalLayouts[i] == VK_IMAGE_LAYOUT_UNDEFINED)
                        continue;
                    auto view = viewImages.find(attachments->pAttachments[i]);
                    if (view != viewImages.end())
                        use(commandBuffer, view->second, finalLayouts[i], stored[i] ? Use::Stored : Use::Discarded);
                }
            }
            return;
        }
        const auto& depthImages = framebuffer->second.depthImages;
        for (size_t i = 0; i < depthImages.size() && i < finalLayouts.size(); i++)
        {
            if (depthImages[i] != VK_NULL_HANDLE && finalLayouts[i] != VK_IMAGE_LAYOUT_UNDEFINED && imageInfo.count(depthImages[i]))
                use(commandBuffer, depthImages[i], finalLayouts[i], stored[i] ? Use::Stored : Use::Discarded);
        }
    }

    void DepthTracker::beginRendering(VkCommandBuffer commandBuffer, const VkRenderingInfo& info)
    {
        const VkRenderingAttachmentInfo* depth = info.pDepthAttachment;
        if (!depth || depth->imageView == VK_NULL_HANDLE || !views.contains(handleKey(depth->imageView)))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        auto                        view = viewImages.find(depth->imageView);
        if (view == viewImages.end())
            return;
        // a render pass that only resumes one that was suspended isn't another use
        const bool resuming = info.flags & VK_RENDERING_RESUMING_BIT;
        use(commandBuffer,
            view->second,
            depth->imageLayout,
            resuming                                             ? Use::None
            : depth->storeOp == VK_ATTACHMENT_STORE_OP_DONT_CARE ? Use::Discarded
                                                                 : Use::Stored);
    }

    void DepthTracker::barrier(VkCommandBuffer commandBuffer, VkImage image, VkImageAspectFlags aspects, VkImageLayout newLayout)
    {
        if (!(aspects & VK_IMAGE_ASPECT_DEPTH_BIT) || !follows(image))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        if (imageInfo.count(image))
            use(commandBuffer, image, newLayout, Use::None);
    }

    void DepthTracker::executeCommands(VkCommandBuffer commandBuffer, uint32_t count, const VkCommandBuffer* pSecondaries)
    {
        bool any = false;
        for (uint32_t i = 0; i < count && !any; i++)
            any = commandBuffers.contains(handleKey(pSecondaries[i]));
        if (!any)
            return;
        std::lock_guard<std::mutex> lock(mutex);
        // first: getting the primary's state may forget the states without commands to count
        CommandState* primary = stateOf(commandBuffer);
        if (!primary)
            return;
        for (uint32_t i = 0; i < count; i++)
        {
            auto secondary = commandStates.find(pSecondaries[i]);
            if (secondary == commandStates.end() || &secondary->second == primary)
                continue;
            for (const auto& entry : secondary->second.uses)
                primary->uses.push_back(entry);
            for (const auto& layout : secondary->second.layouts)
                record(*primary, layout.first, layout.second, Use::None);
        }
    }

    void DepthTracker::submitted(const VkCommandBuffer* pCommandBuffers, uint32_t count)
    {
        bool any = false;
        for (uint32_t i = 0; i < count && !any; i++)
            any = commandBuffers.contains(handleKey(pCommandBuffers[i]));
        if (!any)
            return;
        std::lock_guard<std::mutex> lock(mutex);
        for (uint32_t i = 0; i < count; i++)
        {
            auto state = commandStates.find(pCommandBuffers[i]);
            if (state == commandStates.end())
                continue;
            for (const auto& [image, stored] : state->second.uses)
            {
                auto it = imageInfo.find(image);
                if (it != imageInfo.end())
                {
                    it->second.uses++;
                    it->second.storedUses += stored ? 1 : 0;
                }
            }
            for (const auto& layout : state->second.layouts)
            {
                auto it = imageInfo.find(layout.first);
                if (it != imageInfo.end())
                    it->second.layout = layout.second;
            }
        }
    }

    DepthTracker::Choice DepthTracker::choose(VkExtent2D window)
    {
        std::lock_guard<std::mutex> lock(mutex);

        auto usable = [](const Image& image) { return image.layout != VK_IMAGE_LAYOUT_UNDEFINED && image.layout != VK_IMAGE_LAYOUT_PREINITIALIZED; };
        const double windowAspect = window.height ? double(window.width) / window.height : 0.0;

        // the most used one of the window's size; if the game has none, the most used (then largest) of its aspect ratio;
        // one whose depth a render pass stored before one whose depth is always discarded (still there on most GPUs)
        VkImage  best       = VK_NULL_HANDLE;
        bool     bestSize   = false;
        bool     bestStored = false;
        uint64_t bestUses   = 0;
        uint64_t bestArea   = 0;
        uint64_t allUses    = 0;
        for (const auto& [handle, image] : imageInfo)
        {
            allUses += image.uses;
            if (image.uses == 0 || !usable(image))
                continue;
            const bool sameSize = image.extent.width == window.width && image.extent.height == window.height;
            const bool sameAspect =
                windowAspect > 0.0 && std::abs(double(image.extent.width) / image.extent.height - windowAspect) < windowAspect * 0.01;
            if (!sameSize && !sameAspect)
                continue;
            const uint64_t area   = uint64_t(image.extent.width) * image.extent.height;
            const bool     stored = image.storedUses > 0;
            const bool     better =
                best == VK_NULL_HANDLE || (sameSize && !bestSize) || (sameSize == bestSize && stored && !bestStored)
                || (sameSize == bestSize && stored == bestStored && (image.uses > bestUses || (image.uses == bestUses && area > bestArea)));
            if (better)
            {
                best       = handle;
                bestSize   = sameSize;
                bestStored = stored;
                bestUses   = image.uses;
                bestArea   = area;
            }
        }

        auto currentImage = imageInfo.find(current);
        if (currentImage == imageInfo.end() || !usable(currentImage->second))
        {
            // nothing chosen yet, or it's gone: the best one right away
            current     = best;
            pending     = VK_NULL_HANDLE;
            pendingWins = 0;
        }
        else if (allUses > 0)
        {
            if (best == current || best == VK_NULL_HANDLE)
            {
                pending     = VK_NULL_HANDLE;
                pendingWins = 0;
            }
            else
            {
                // another one wins: it replaces the current one when it won 30 frames in a row (or if the current one
                // wasn't used at all this frame for as long)
                if (best != pending)
                {
                    pending     = best;
                    pendingWins = 0;
                }
                if (++pendingWins >= 30)
                {
                    current     = best;
                    pending     = VK_NULL_HANDLE;
                    pendingWins = 0;
                }
            }
        }

        Choice choice;
        auto   chosen = imageInfo.find(current);
        if (chosen != imageInfo.end())
        {
            choice.image  = current;
            choice.format = chosen->second.format;
            choice.extent = chosen->second.extent;
            choice.layout = chosen->second.layout;
            choice.uses   = chosen->second.uses;
        }
        for (auto& entry : imageInfo)
        {
            entry.second.uses       = 0;
            entry.second.storedUses = 0;
        }
        return choice;
    }

    size_t DepthTracker::followedImages() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return imageInfo.size();
    }
} // namespace vkPost
