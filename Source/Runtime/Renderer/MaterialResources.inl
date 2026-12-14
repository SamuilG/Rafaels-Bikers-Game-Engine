// Included inside RenderSystem. Shared draws and thumbnails use one immutable
// legacy uniform. Mutable descriptor sets and buffers belong to a fence slot.
struct MaterialFrame {
    lut::Buffer uniforms;
    lut::DescriptorPool pool;
    std::vector<VkDescriptorSet> sets;
    std::vector<VkDescriptorSet> draws;
};
std::vector<MaterialFrame> mMaterialFrames;
lut::Buffer mLegacyMaterialUniform;
VkDeviceSize mMaterialStride = sizeof(MaterialUniform);

lut::Buffer CreateMaterialBuffer(VkDeviceSize size) {
    return lut::create_buffer(mAllocator, size, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
}

void InitMaterialUniforms() {
    VkPhysicalDeviceProperties device{};
    vkGetPhysicalDeviceProperties(mWindow.physicalDevice, &device);
    const auto alignment = device.limits.minUniformBufferOffsetAlignment;
    mMaterialStride = (sizeof(MaterialUniform) + alignment - 1) & ~(alignment - 1);
    mLegacyMaterialUniform = CreateMaterialBuffer(sizeof(MaterialUniform));
    const MaterialUniform defaults;
    if (vmaCopyMemoryToAllocation(mAllocator.allocator, &defaults, mLegacyMaterialUniform.allocation,
            0, sizeof(defaults)) != VK_SUCCESS)
        throw lut::Error("Failed to upload default material parameters");
}

void WriteMaterialDescriptor(VkDescriptorSet set, VkSampler sampler, const EngineMaterial& mat,
    const std::vector<lut::ImageView>& views, const MaterialProperties* properties = nullptr,
    VkBuffer uniforms = VK_NULL_HANDLE, VkDeviceSize offset = 0) {
    const auto white = mDefaultGrayView.handle; // 255,255,255,255
    const auto texture = [&](int index, VkImageView fallback) {
        return index >= 0 && static_cast<std::size_t>(index) < views.size() && views[index].handle
            ? views[index].handle : fallback;
    };
    const auto mr = texture(mat.metalRoughTexture, white);
    const bool useMaps = properties && properties->useSpecularTextures;
    const VkImageView images[kMaterialTextureCount]{
        texture(mat.baseColorTexture, white), mr, mr,
        texture(mat.emissiveTexture, properties ? white : mDefaultBlackView.handle),
        texture(mat.normalTexture, mDefaultNormalView.handle), texture(mat.occlusionTexture, white),
        useMaps ? texture(mat.specularTexture, white) : white,
        useMaps ? texture(mat.specularColorTexture, white) : white
    };
    VkDescriptorImageInfo infos[kMaterialTextureCount]{};
    VkWriteDescriptorSet writes[kMaterialTextureCount + 1]{};
    for (uint32_t i = 0; i < kMaterialTextureCount; ++i) {
        infos[i] = {sampler, images[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, i, 0, 1,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &infos[i], nullptr, nullptr};
    }
    VkDescriptorBufferInfo info{uniforms ? uniforms : mLegacyMaterialUniform.buffer, offset, sizeof(MaterialUniform)};
    writes[kMaterialTextureCount] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set,
        kMaterialTextureCount, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &info, nullptr};
    vkUpdateDescriptorSets(mWindow.device, kMaterialTextureCount + 1, writes, 0, nullptr);
}

void AddOneMaterialDescriptor(VkSampler sampler, std::vector<VkDescriptorSet>& out, const EngineMaterial& mat,
    VkDescriptorPool pool, uint32_t slot) {
    auto set = lut::alloc_desc_set(mWindow, pool, mObjectLayout.handle);
    WriteMaterialDescriptor(set, sampler, mat, mModelTextureViews);
    out.at(slot) = set;
}

// Called after waiting on mFrameDone[mFrameIndex]. No descriptor or uniform
// referenced by another in-flight frame may be overwritten while editing.
const std::vector<VkDescriptorSet>& PrepareMaterialInstances(const MaterialTable& table,
    const std::vector<VkDescriptorSet>& shared) {
    const auto& slots = table.Slots();
    if (slots.empty()) return shared;
    if (mMaterialFrames.size() < mCmdBuffers.size()) mMaterialFrames.resize(mCmdBuffers.size());
    auto& frame = mMaterialFrames[mFrameIndex];
    if (frame.sets.size() < slots.size()) {
        const auto count = static_cast<uint32_t>(std::max(slots.size(), frame.sets.size() * 2));
        frame.pool = lut::create_descriptor_pool(mWindow, count * kMaterialTextureCount, count);
        frame.uniforms = CreateMaterialBuffer(mMaterialStride * count);
        frame.sets.resize(count);
        for (auto& set : frame.sets) set = lut::alloc_desc_set(mWindow, frame.pool.handle, mObjectLayout.handle);
    }
    frame.draws = shared;
    const auto sampler = &shared == &mDebugMaterialDescriptors ? mDebugSampler.handle : mDefaultSampler.handle;
    VmaAllocationInfo mapping{};
    vmaGetAllocationInfo(mAllocator.allocator, frame.uniforms.allocation, &mapping);
    if (!mapping.pMappedData) throw lut::Error("Failed to map material instance parameters");
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const auto& slot = slots[i];
        const auto& mat = mModel.materials[slot.source];
        const auto offset = i * mMaterialStride;
        MaterialUniform data(slot.value.properties);
        // Keep the original normal fallback when no normal map exists.
        if (mat.normalTexture < 0) data.strengths.x = MaterialProperties::Legacy().normalScale;
        std::memcpy(static_cast<char*>(mapping.pMappedData) + offset, &data, sizeof(data));
        WriteMaterialDescriptor(frame.sets[i], sampler, mat, mModelTextureViews,
            &slot.value.properties, frame.uniforms.buffer, offset);
        frame.draws.push_back(frame.sets[i]);
    }
    if (vmaFlushAllocation(mAllocator.allocator, frame.uniforms.allocation, 0, slots.size() * mMaterialStride) != VK_SUCCESS)
        throw lut::Error("Failed to flush material instance parameters");
    return frame.draws;
}
