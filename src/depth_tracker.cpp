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

    size_t HandleSet::find(uint64_t key) const
    {
        if (key == empty || key == removed)
            return capacity;
        size_t slot = slotOf(key);
        for (size_t i = 0; i < capacity; i++)
        {
            const uint64_t value = slots[slot].load(std::memory_order_acquire);
            if (value == key)
                return slot;
            if (value == empty)
                return capacity;
            slot = (slot + 1) & (capacity - 1);
        }
        return capacity;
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
                                         std::vector<VkSampleCountFlagBits> samples,
                                         std::vector<DepthLoad>             loads)
    {
        std::lock_guard<std::mutex> lock(mutex);
        loads.resize(depthFinalLayouts.size());
        renderPasses[renderPass] = {std::move(depthFinalLayouts), std::move(depthStored), std::move(samples), std::move(loads)};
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
                state = state->second.layouts.empty() && state->second.uses.empty() && state->second.events.empty() ? commandStates.erase(state)
                                                                                                                    : std::next(state);
            // the counts move with the command buffers; what is drawn meanwhile may be lost, it is only an estimate
            std::vector<std::pair<VkCommandBuffer, uint64_t>> counts;
            for (const auto& state : commandStates)
            {
                const size_t slot = commandBuffers.find(handleKey(state.first));
                if (slot < HandleSet::capacity)
                    counts.emplace_back(state.first, vertexCounts[slot].load(std::memory_order_relaxed));
            }
            rebuild(commandBuffers, commandStates);
            for (auto& count : vertexCounts)
                count.store(0, std::memory_order_relaxed);
            for (const auto& [other, vertices] : counts)
            {
                const size_t slot = commandBuffers.find(handleKey(other));
                if (slot < HandleSet::capacity)
                    vertexCounts[slot].store(vertices, std::memory_order_relaxed);
            }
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
        if (layout != VK_IMAGE_LAYOUT_UNDEFINED)
        {
            auto it = imageInfo.find(image);
            if (it != imageInfo.end())
                it->second.recordedLayout = layout;
        }
    }

    void DepthTracker::countVertices(VkCommandBuffer commandBuffer, CommandState& state)
    {
        if (!counting)
            return;
        const size_t slot = commandBuffers.find(handleKey(commandBuffer));
        if (slot >= HandleSet::capacity)
            return;
        const uint64_t vertices = vertexCounts[slot].exchange(0, std::memory_order_relaxed);
        if (vertices == 0 || (state.target == VK_NULL_HANDLE && !state.insidePass))
            return;
        if (!state.events.empty() && !state.events.back().ends && state.events.back().image == state.target)
        {
            state.events.back().vertices += vertices;
        }
        else
        {
            Event event;
            event.image    = state.target;
            event.vertices = vertices;
            state.events.push_back(event);
        }
        auto it = imageInfo.find(state.target);
        if (it != imageInfo.end())
            it->second.recordedVertices += vertices;
    }

    DepthTracker::Copy DepthTracker::depthEnds(VkCommandBuffer commandBuffer, CommandState& state, VkImage image, VkImageLayout layout)
    {
        Copy copy;
        if (!counting)
            return copy;
        countVertices(commandBuffer, state);
        auto it = imageInfo.find(image);
        if (it == imageInfo.end())
            return copy;
        Image& info = it->second;

        Event event;
        event.image           = image;
        event.ends            = true;
        event.recorded        = info.recordedVertices;
        info.recordedVertices = 0;
        if (info.earlyClear.copyBefore(event.recorded) && info.copy != VK_NULL_HANDLE && layout != VK_IMAGE_LAYOUT_UNDEFINED
            && layout != VK_IMAGE_LAYOUT_PREINITIALIZED && !stopped.load(std::memory_order_relaxed))
        {
            copy.image   = image;
            copy.target  = info.copy;
            copy.format  = info.format;
            copy.extent  = info.extent;
            copy.layout  = layout;
            event.copied = true;
        }
        state.events.push_back(event);
        return copy;
    }

    void DepthTracker::noDepth(VkCommandBuffer commandBuffer)
    {
        if (!counting || !commandBuffers.contains(handleKey(commandBuffer)))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        auto                        state = commandStates.find(commandBuffer);
        if (state == commandStates.end())
            return;
        countVertices(commandBuffer, state->second);
        state->second.target = VK_NULL_HANDLE;
        state->second.rendering.reset();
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

    void DepthTracker::beginCommandBuffer(VkCommandBuffer commandBuffer, bool insideRenderPass)
    {
        // a secondary command buffer inside of a render pass draws to a depth image it doesn't name
        const bool follow = insideRenderPass && counting;
        if (!follow && !commandBuffers.contains(handleKey(commandBuffer)))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        auto                        it    = commandStates.find(commandBuffer);
        CommandState*               state = it != commandStates.end() ? &it->second : follow ? stateOf(commandBuffer) : nullptr;
        if (!state)
            return;
        state->layouts.clear();
        state->uses.clear();
        state->events.clear();
        state->target     = VK_NULL_HANDLE;
        state->insidePass = follow;
        state->scopes     = 0;
        state->rendering.reset();
        const size_t slot = commandBuffers.find(handleKey(commandBuffer));
        if (slot < HandleSet::capacity)
            vertexCounts[slot].store(0, std::memory_order_relaxed);
    }

    DepthTracker::Copy DepthTracker::beginRenderPass(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo& info)
    {
        Copy copy;
        if (!framebuffers.contains(handleKey(info.framebuffer)))
        {
            noDepth(commandBuffer);
            return copy;
        }
        std::lock_guard<std::mutex> lock(mutex);
        auto                        framebuffer = framebufferInfo.find(info.framebuffer);
        auto                        renderPass  = renderPasses.find(info.renderPass);
        if (framebuffer == framebufferInfo.end() || renderPass == renderPasses.end())
            return copy;

        const auto& finalLayouts = renderPass->second.depthFinalLayouts;
        const auto& stored       = renderPass->second.depthStored;
        const auto& loads        = renderPass->second.loads;
        // the depth image of attachment i
        auto        attached     = [&](VkImage image, size_t i) {
            CommandState* state = counting ? stateOf(commandBuffer) : nullptr;
            if (state)
            {
                countVertices(commandBuffer, *state);
                state->rendering.reset();
                if (!loads[i].loaded)
                {
                    VkImageLayout layout = loads[i].layout;
                    if (layout == VK_IMAGE_LAYOUT_UNDEFINED)
                        layout = knownLayout(*state, image);
                    copy = depthEnds(commandBuffer, *state, image, layout);
                }
                state->target = image;
            }
            use(commandBuffer, image, finalLayouts[i], stored[i] ? Use::Stored : Use::Discarded);
        };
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
                        attached(view->second, i);
                }
            }
            return copy;
        }
        const auto& depthImages = framebuffer->second.depthImages;
        for (size_t i = 0; i < depthImages.size() && i < finalLayouts.size(); i++)
        {
            if (depthImages[i] != VK_NULL_HANDLE && finalLayouts[i] != VK_IMAGE_LAYOUT_UNDEFINED && imageInfo.count(depthImages[i]))
                attached(depthImages[i], i);
        }
        return copy;
    }

    VkImageLayout DepthTracker::knownLayout(const CommandState& state, VkImage image) const
    {
        for (const auto& entry : state.layouts)
            if (entry.first == image)
                return entry.second;
        // from an earlier command buffer: only if the order of recording and of submitting say the same
        auto it = imageInfo.find(image);
        return it != imageInfo.end() && it->second.layout == it->second.recordedLayout ? it->second.layout : VK_IMAGE_LAYOUT_UNDEFINED;
    }

    std::shared_ptr<const DepthTracker::Rendering> DepthTracker::resumable(const VkRenderingInfo& info)
    {
        // Going on with it must be the same as if it never ended: everything is stored, nothing is left for later, and
        // there is nothing in it that isn't known here. (The newer names aren't in every Vulkan header.)
        constexpr VkFlags contentsInline = 0x10, concurrentAccess = 0x100; // VK_KHR_maintenance7, 10
        constexpr VkFlags knownFlags     = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT | contentsInline | concurrentAccess;
        if (info.flags & ~knownFlags)
            return nullptr;
        auto rendering  = std::make_shared<Rendering>();
        rendering->info = info;
        rendering->info.pNext = nullptr;
        for (auto next = static_cast<const VkBaseInStructure*>(info.pNext); next; next = next->pNext)
        {
            if (next->sType != VK_STRUCTURE_TYPE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR || rendering->info.pNext)
                return nullptr;
            rendering->shadingRate       = *reinterpret_cast<const VkRenderingFragmentShadingRateAttachmentInfoKHR*>(next);
            rendering->shadingRate.pNext = nullptr;
            rendering->info.pNext        = &rendering->shadingRate;
        }

        constexpr size_t notesPerAttachment = 2;
        rendering->notes.reserve((info.colorAttachmentCount + 2) * notesPerAttachment); // the pointers to them stay valid
        // an attachment that loads what was stored in it; false if it wasn't, or can't be known
        auto loading = [&](const VkRenderingAttachmentInfo& from, VkRenderingAttachmentInfo& to) {
            to       = from;
            to.pNext = nullptr;
            if (from.imageView == VK_NULL_HANDLE)
                return true;
            to.loadOp    = VK_ATTACHMENT_LOAD_OP_LOAD;
            size_t count = 0;
            for (auto next = static_cast<const VkBaseInStructure*>(from.pNext); next; next = next->pNext)
            {
                constexpr int attachmentFlagsInfo = 1000630002, feedbackLoopInfo = 1000527001;
                if ((int(next->sType) != attachmentFlagsInfo && int(next->sType) != feedbackLoopInfo) || ++count > notesPerAttachment)
                    return false;
                Rendering::Note note = *reinterpret_cast<const Rendering::Note*>(next);
                note.base.pNext      = static_cast<const VkBaseInStructure*>(to.pNext);
                rendering->notes.push_back(note);
                to.pNext = &rendering->notes.back();
            }
            return from.storeOp == VK_ATTACHMENT_STORE_OP_STORE;
        };
        rendering->colors.resize(info.colorAttachmentCount);
        for (uint32_t i = 0; i < info.colorAttachmentCount; i++)
            if (!loading(info.pColorAttachments[i], rendering->colors[i]))
                return nullptr;
        if (!loading(*info.pDepthAttachment, rendering->depth))
            return nullptr;
        rendering->info.pColorAttachments = rendering->colors.data();
        rendering->info.pDepthAttachment  = &rendering->depth;
        if (info.pStencilAttachment)
        {
            if (!loading(*info.pStencilAttachment, rendering->stencil))
                return nullptr;
            rendering->info.pStencilAttachment = &rendering->stencil;
        }
        return rendering;
    }

    DepthTracker::Copy DepthTracker::beginRendering(VkCommandBuffer commandBuffer, const VkRenderingInfo& info)
    {
        Copy                             copy;
        const VkRenderingAttachmentInfo* depth = info.pDepthAttachment;
        if (!depth || depth->imageView == VK_NULL_HANDLE || !views.contains(handleKey(depth->imageView)))
        {
            noDepth(commandBuffer);
            return copy;
        }
        std::lock_guard<std::mutex> lock(mutex);
        auto                        view = viewImages.find(depth->imageView);
        if (view == viewImages.end())
            return copy;
        // a render pass that only resumes one that was suspended isn't another use
        const bool resuming = info.flags & VK_RENDERING_RESUMING_BIT;
        if (CommandState* state = counting ? stateOf(commandBuffer) : nullptr)
        {
            countVertices(commandBuffer, *state);
            state->rendering.reset();
            if (!resuming && depth->loadOp != VK_ATTACHMENT_LOAD_OP_LOAD)
                copy = depthEnds(commandBuffer, *state, view->second, depth->imageLayout);
            state->target = view->second;
            auto image    = imageInfo.find(view->second);
            if (image != imageInfo.end() && image->second.earlyClear.copying())
                state->rendering = resumable(info);
        }
        use(commandBuffer,
            view->second,
            depth->imageLayout,
            resuming                                             ? Use::None
            : depth->storeOp == VK_ATTACHMENT_STORE_OP_DONT_CARE ? Use::Discarded
                                                                 : Use::Stored);
        return copy;
    }

    DepthTracker::Copy DepthTracker::barrier(
        VkCommandBuffer commandBuffer, VkImage image, VkImageAspectFlags aspects, VkImageLayout newLayout, VkImageLayout oldLayout)
    {
        Copy copy;
        if (!(aspects & VK_IMAGE_ASPECT_DEPTH_BIT) || !follows(image))
            return copy;
        std::lock_guard<std::mutex> lock(mutex);
        if (!imageInfo.count(image))
            return copy;
        if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && counting)
        {
            // What was in it isn't needed anymore. Copied only on the way to being a depth attachment: there the command
            // buffer belongs to a graphics queue, others can't copy depth.
            const bool attachment = newLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL || newLayout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL
                                    || newLayout == VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL
                                    || newLayout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_STENCIL_READ_ONLY_OPTIMAL;
            CommandState* state = stateOf(commandBuffer);
            if (state)
                copy = depthEnds(commandBuffer, *state, image, attachment ? knownLayout(*state, image) : VK_IMAGE_LAYOUT_UNDEFINED);
        }
        use(commandBuffer, image, newLayout, Use::None);
        return copy;
    }

    DepthTracker::Copy DepthTracker::clearImage(VkCommandBuffer commandBuffer, VkImage image, VkImageLayout layout)
    {
        if (!counting || !follows(image))
            return {};
        std::lock_guard<std::mutex> lock(mutex);
        CommandState*               state = stateOf(commandBuffer);
        return state ? depthEnds(commandBuffer, *state, image, layout) : Copy();
    }

    DepthTracker::Copy DepthTracker::clearAttachment(VkCommandBuffer commandBuffer, uint32_t rectCount, const VkClearRect* pRects)
    {
        if (!counting || !commandBuffers.contains(handleKey(commandBuffer)))
            return {};
        std::lock_guard<std::mutex> lock(mutex);
        auto                        state = commandStates.find(commandBuffer);
        if (state == commandStates.end())
            return {};
        auto image = imageInfo.find(state->second.target);
        if (image == imageInfo.end())
            return {};
        // only a clear of most of the image, not of a corner of it (a mirror, a second player's view)
        uint64_t area = 0;
        for (uint32_t i = 0; i < rectCount; i++)
            area = std::max(area, uint64_t(pRects[i].rect.extent.width) * pRects[i].rect.extent.height);
        if (area * 2 < uint64_t(image->second.extent.width) * image->second.extent.height)
            return {};
        // only between the two halves of a rendering, which has to be one that can be split here
        const auto rendering = state->second.scopes == 0 ? state->second.rendering : nullptr;
        Copy copy = depthEnds(commandBuffer, state->second, image->first, rendering ? rendering->depth.imageLayout : VK_IMAGE_LAYOUT_UNDEFINED);
        if (copy)
            copy.rendering = rendering;
        return copy;
    }

    void DepthTracker::scope(VkCommandBuffer commandBuffer, bool begins)
    {
        if (!commandBuffers.contains(handleKey(commandBuffer)))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        auto                        state = commandStates.find(commandBuffer);
        if (state != commandStates.end())
            state->second.scopes += begins ? 1 : -1;
    }

    void DepthTracker::renderingStateSet(VkCommandBuffer commandBuffer)
    {
        if (!commandBuffers.contains(handleKey(commandBuffer)))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        auto                        state = commandStates.find(commandBuffer);
        if (state != commandStates.end())
            state->second.rendering.reset();
    }

    void DepthTracker::setCopyImage(VkImage image, VkImage copy)
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto                        it = imageInfo.find(image);
        if (it != imageInfo.end())
        {
            it->second.copy   = copy;
            it->second.copied = false;
        }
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
        countVertices(commandBuffer, *primary);
        for (uint32_t i = 0; i < count; i++)
        {
            auto secondary = commandStates.find(pSecondaries[i]);
            if (secondary == commandStates.end() || &secondary->second == primary)
                continue;
            countVertices(pSecondaries[i], secondary->second);
            for (Event event : secondary->second.events)
            {
                if (event.image == VK_NULL_HANDLE)
                {
                    // drawn inside of the primary's render pass
                    event.image = primary->target;
                    auto image  = imageInfo.find(event.image);
                    if (image == imageInfo.end())
                        continue;
                    image->second.recordedVertices += event.vertices;
                }
                primary->events.push_back(event);
            }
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
            countVertices(pCommandBuffers[i], state->second);
            for (const Event& event : state->second.events)
            {
                auto it = imageInfo.find(event.image);
                if (it == imageInfo.end())
                    continue;
                Image& image = it->second;
                image.vertices += event.vertices;
                if (!event.ends)
                    continue;
                if (image.vertices > image.clearedVertices)
                {
                    image.clearedVertices  = image.vertices;
                    image.clearedThreshold = event.recorded / 2;
                }
                image.vertices = 0;
                image.copied   = image.copied || event.copied;
            }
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

    DepthTracker::Choice DepthTracker::choose(VkExtent2D window, bool copies)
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

            Image& image = chosen->second;
            if (!copies)
                image.earlyClear.reset();
            else if (image.uses > 0)
                image.earlyClear.frame(image.clearedVertices, image.clearedThreshold, image.vertices);
            choice.needsCopy = image.earlyClear.copying();
            image.copied     = image.copied && choice.needsCopy;
            if (image.copied)
                choice.copy = image.copy;
        }
        for (auto& [handle, image] : imageInfo)
        {
            image.uses             = 0;
            image.storedUses       = 0;
            image.vertices         = 0;
            image.clearedVertices  = 0;
            image.clearedThreshold = 0;
            if (handle != current)
                image.earlyClear.reset();
        }
        return choice;
    }

    size_t DepthTracker::followedImages() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return imageInfo.size();
    }
} // namespace vkPost
