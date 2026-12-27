// Included by DeferredRendering.cpp inside namespace engine. This pass only
// requests the extra descriptor set on a device with a usable ray scene.
struct DeferredRendering::ContactPass {
    struct Mask {
        lut::ImageWithView mask;
        VkExtent2D size{};
    };
    struct Slot {
        VkDescriptorSet set{};
        std::shared_ptr<Mask> retained;
    };
    lut::DescriptorSetLayout bindings;
    lut::PipelineLayout layout;
    lut::Pipeline trace, lighting[2], display;
    VkFormat displayFormat{};
    lut::DescriptorPool pool;
    std::vector<Slot> slots;
    std::shared_ptr<Mask> target;
    VkDescriptorSet set{};
    ContactShadowSettings settings;
    VkDeviceAddress cutouts{};

    ContactPass(const lut::VulkanWindow& window, VkDescriptorSetLayout scene, VkDescriptorSetLayout gbuffer,
                uint32_t frames) {
        const VkDescriptorSetLayoutBinding entries[]{
            {0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
            {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT}
        };
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = std::size(entries);
        info.pBindings = entries;
        VkDescriptorSetLayout raw{};
        Check(vkCreateDescriptorSetLayout(window.device, &info, nullptr, &raw), "Contact shadow bindings");
        bindings = lut::DescriptorSetLayout(window.device, raw);
        const VkDescriptorSetLayout sets[]{scene, gbuffer, raw};
        const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 80};
        VkPipelineLayoutCreateInfo create{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        create.setLayoutCount = std::size(sets);
        create.pSetLayouts = sets;
        create.pushConstantRangeCount = 1;
        create.pPushConstantRanges = &push;
        VkPipelineLayout handle{};
        Check(vkCreatePipelineLayout(window.device, &create, nullptr, &handle), "Contact shadow layout");
        layout = lut::PipelineLayout(window.device, handle);
        trace = CreateFullscreenEffectPipeline(window, handle, "Assets/Shaders/spirv/contact_shadow.frag.spv",
            VK_FORMAT_R8_UNORM, VK_COLOR_COMPONENT_R_BIT);
        const VkDescriptorPoolSize counts[]{
            {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, frames},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, frames}
        };
        VkDescriptorPoolCreateInfo sizes{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        sizes.maxSets = frames;
        sizes.poolSizeCount = std::size(counts);
        sizes.pPoolSizes = counts;
        VkDescriptorPool rawPool{};
        Check(vkCreateDescriptorPool(window.device, &sizes, nullptr, &rawPool), "Contact shadow descriptors");
        pool = lut::DescriptorPool(window.device, rawPool);
        slots.resize(frames);
        for (auto& slot : slots) slot.set = lut::alloc_desc_set(window, rawPool, raw);
    }

    void Begin(VkCommandBuffer cmd, VkExtent2D size, VkImageView view, VkPipeline pipeline) const {
        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView = view;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo pass{VK_STRUCTURE_TYPE_RENDERING_INFO};
        pass.renderArea.extent = size;
        pass.layerCount = pass.colorAttachmentCount = 1;
        pass.pColorAttachments = &color;
        vkCmdBeginRendering(cmd, &pass);
        const VkViewport viewport{0,0,float(size.width),float(size.height),0,1};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &pass.renderArea);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    }

    void Trace(VkCommandBuffer cmd, VkDescriptorSet scene, VkDescriptorSet gbuffer) const {
        const auto image = target->mask.image;
        // The previous frame can still read the same scratch image. Discard
        // its contents after the last sample, without draining unrelated work.
        lut::image_barrier(cmd, image,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        Begin(cmd, target->size, target->mask.view, trace.handle);
        const VkDescriptorSet sets[]{scene, gbuffer, set};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout.handle, 0, std::size(sets), sets, 0, nullptr);
        struct Parameters { glm::vec4 limits; glm::uvec4 trace; };
        const Parameters pc{{settings.rayLength, settings.maxDistance, settings.normalBias, settings.strength},
            {settings.halfResolution ? 2u : 1u, (settings.skinned ? 0x0cu : 0x04u) |
                (cutouts ? (settings.skinned ? 0x30u : 0x10u) : 0u),
                std::uint32_t(cutouts), std::uint32_t(cutouts >> 32)}};
        static_assert(sizeof(pc) == 32);
        vkCmdPushConstants(cmd, layout.handle, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
        lut::image_barrier(cmd, image, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
};

bool DeferredRendering::RequestContacts(bool enabled) {
    // A missing optional shader or unsupported target must not repeatedly
    // allocate geometry or compile pipelines. Switching off allows a retry.
    if (!enabled) mContactFailure.clear();
    return enabled && mContactFailure.empty();
}

void DeferredRendering::PrepareContacts(const lut::VulkanWindow& window, const lut::Allocator& allocator,
    VkDescriptorSetLayout sceneLayout, std::size_t slot, std::size_t frameCount, VkAccelerationStructureKHR world,
    VkDeviceAddress cutouts, bool giSource, const ContactShadowSettings& settings, ContactShadowStatus& status) {
    // This slot's submission has retired. Keep old sizes alive for all other
    // slots until their own fences signal, even when switching off or resizing.
    status = {};
    if (mContacts) {
        mContacts->set = VK_NULL_HANDLE;
        if (slot < mContacts->slots.size()) mContacts->slots[slot].retained.reset();
    }
    if (!world) {
        if (mContacts) mContacts->target.reset();
        status.message = mContactFailure;
        return;
    }
    try {
        if (!mContacts || mContacts->slots.size() != frameCount)
            mContacts = std::make_unique<ContactPass>(window, sceneLayout, mSetLayout.handle, uint32_t(frameCount));
        auto& pass = *mContacts;
        auto& lighting = pass.lighting[giSource ? 1 : 0];
        if (!lighting.handle) lighting = LightingPipeline(window, pass.layout.handle, giSource, true);
        if (settings.showMask && (!pass.display.handle || pass.displayFormat != window.swapchainFormat)) {
            pass.display = CreateFullscreenEffectPipeline(window, pass.layout.handle,
                "Assets/Shaders/spirv/contact_shadow_display.frag.spv", window.swapchainFormat);
            pass.displayFormat = window.swapchainFormat;
        }
        const VkExtent2D size = settings.halfResolution ?
            VkExtent2D{(mExtent.width + 1) / 2, (mExtent.height + 1) / 2} : mExtent;
        if (!pass.target || pass.target->size.width != size.width || pass.target->size.height != size.height) {
            auto mask = std::make_shared<ContactPass::Mask>();
            mask->size = size;
            mask->mask = create_offscreen_buffer(window, allocator, size, 0, VK_FORMAT_R8_UNORM);
            pass.target = std::move(mask);
        }

        auto& frame = pass.slots.at(slot);
        VkWriteDescriptorSetAccelerationStructureKHR top{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        top.accelerationStructureCount = 1;
        top.pAccelerationStructures = &world;
        const VkDescriptorImageInfo view{mSampler.handle, pass.target->mask.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkWriteDescriptorSet writes[]{
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, &top, frame.set, 0, 0, 1, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.set, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &view}
        };
        vkUpdateDescriptorSets(window.device, std::size(writes), writes, 0, nullptr);
        frame.retained = pass.target;
        pass.settings = settings;
        pass.cutouts = cutouts;
        pass.set = frame.set;
        status.active = true;
        status.width = size.width;
        status.height = size.height;
    } catch (const std::exception& e) {
        mContactFailure = std::string("Using CSM. ") + e.what();
        status.message = mContactFailure;
    }
}

void DeferredRendering::DisplayContacts(VkCommandBuffer cmd, const ImageAndView& output, VkExtent2D extent,
    FrameGraph* frameGraph) const {
    if (!mContacts || !mContacts->set || !mContacts->settings.showMask) return;
    const auto& pass = *mContacts;
    FrameGraphCapture graph(frameGraph);
    graph.Pass("Contact shadow mask", "Contact shadows");
    graph.Viewport(extent);
    graph.Use(pass.target->mask.image, FrameGraph::Access::Sample);
    graph.Use(output.image, FrameGraph::Access::Color);
    Barrier(cmd, output.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    pass.Begin(cmd, extent, output.view, pass.display.handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.layout.handle, 2, 1, &pass.set, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
}
