// Included by RayQueryScene.cpp. All CPU selection happens before recording.
// A shared palette is one admission unit, so reducing the triangle budget
// never removes only one material section of the rider.
namespace {
std::vector<RenderBatch> SelectSkins(const RayQueryScene::Skins& input, std::span<const RayQueryGeometry> geometry,
    const VkPhysicalDeviceAccelerationStructurePropertiesKHR& limits, size_t rigidCount, VkDeviceSize maxStorage,
    RayQueryStatistics& stats) {
    if (input.draws.empty() || !input.palette || !input.budget) return {};
    struct Group {
        std::vector<const RenderBatch*> draws;
        uint64_t triangles{}, vertices{};
        bool valid = true;
        int priority = 2;
    };
    std::vector<Group> groups;
    std::unordered_map<uint32_t, size_t> indices;
    for (const auto& draw : input.draws) {
        if (!draw.isSkinned || draw.isPortalClone || draw.mainViewOnly) continue;
        auto [it, inserted] = indices.emplace(draw.boneBaseIndex, groups.size());
        if (inserted) groups.emplace_back();
        auto& group = groups[it->second];
        group.draws.push_back(&draw);
        if (draw.attachedEntityId)
            group.priority = std::min(group.priority, draw.attachedEntityId == input.player ? 0 : 1);
        if (draw.meshIndex >= geometry.size() || !draw.boneCount ||
            size_t(draw.boneBaseIndex) + draw.boneCount > input.bones.size() || !ValidTransform(draw.transform)) {
            group.valid = false;
            continue;
        }
        const auto& mesh = geometry[draw.meshIndex];
        if (!mesh.generation || !mesh.normals || !mesh.joints || !mesh.weights ||
            mesh.indexCount < 3 || mesh.indexCount / 3 > limits.maxPrimitiveCount) group.valid = false;
        group.triangles += mesh.indexCount / 3;
        group.vertices += mesh.vertexCount;
    }
    std::stable_sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) {
        return a.priority < b.priority;
    });
    std::vector<RenderBatch> result;
    uint64_t vertices = 0;
    // The consecutive suffix fits the six-bit animated key in reflection_trace.glsl.
    // Cap sparse-index assets independently of triangle cost.
    for (const auto& group : groups) {
        const auto draws = result.size() + group.draws.size();
        if (!group.valid || draws > 64 || rigidCount + draws > limits.maxInstanceCount ||
            rigidCount + draws > (1u << 24) || (rigidCount + draws) * sizeof(MeshData) > maxStorage ||
            stats.skinnedTriangles + group.triangles > input.budget || vertices + group.vertices > 3ull * input.budget) {
            stats.skippedSkins += static_cast<uint32_t>(group.draws.size());
            continue;
        }
        for (const auto* draw : group.draws) result.push_back(*draw);
        stats.skinnedTriangles += static_cast<uint32_t>(group.triangles);
        vertices += group.vertices;
    }
    return result;
}

bool SamePose(std::span<const glm::mat4> a, std::span<const glm::mat4> b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size_bytes()) == 0;
}
} // namespace

void RayQueryScene::Impl::PrepareSkins(VkDevice device, const lut::Allocator& allocator, Frame& frame,
    const Skins& input, std::span<const RayQueryGeometry> geometry,
    std::shared_ptr<const MeshTable> table, RayQueryStatistics& stats) {
    auto next = SelectSkins(input, geometry, limits, batches.size(), maxStorage, stats);
    skinChanged = layoutChanged || next.size() != selected.size();
    skinMaterialsChanged = false;
    for (size_t i = 0; !skinChanged && i < next.size(); ++i) {
        const auto& a = next[i];
        const auto& b = selected[i];
        skinChanged = a.entityId != b.entityId || a.meshIndex != b.meshIndex || a.boneCount != b.boneCount;
        skinMaterialsChanged |= a.materialIndex != b.materialIndex || a.materialInstance != b.materialInstance;
    }
    if (skinChanged) ++skinLayoutId;
    if (next.empty()) {
        selected.clear();
        lastBones.clear();
        return;
    }
    if (!skin.handle) {
        const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SkinDispatch)};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &range;
        VkPipelineLayout raw{};
        Check(vkCreatePipelineLayout(device, &info, nullptr, &raw), "skinning layout");
        skinLayout = lut::PipelineLayout(device, raw);
        skin = ComputePipeline(device, raw, "Assets/Shaders/spirv/ray_skin.comp.spv");
    }

    auto& build = *frame.build;
    // A layout ID changes on topology, instance identity, visibility, slot or
    // upload changes. UPDATE only touches an initialized AS of the same shape.
    auto world = frame.world;
    const bool fresh = !world || world->table != table || !world->animated ||
        world->animated->layout != skinLayoutId || world->animated->refit != input.refitTlas;
    constexpr auto hostWrite = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    if (fresh) {
        world = std::make_shared<World>();
        world->table = table;
        world->animated = std::make_unique<Animated>();
        auto& data = *world->animated;
        data.layout = skinLayoutId;
        data.refit = input.refitTlas;
        data.parts.resize(next.size());
        data.skinInstances.resize(next.size());
        std::vector<MeshData> meshes;
        meshes.reserve(instances.size() + next.size());
        for (const auto* batch : batches) {
            const auto& mesh = geometry[batch->meshIndex];
            meshes.push_back({mesh.positions, mesh.indices, batch->entityId, batch->materialIndex, 0});
        }
        VkDeviceSize boneBytes = 0;
        for (size_t i = 0; i < next.size(); ++i) {
            const auto& draw = next[i];
            const auto& mesh = geometry[draw.meshIndex];
            auto& part = data.parts[i];
            const VkDeviceSize bytes = VkDeviceSize(mesh.vertexCount) * 9 * sizeof(float);
            part.vertices = lut::create_buffer(allocator, bytes, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
            part.positions = Address(device, part.vertices);
            meshes.push_back({part.positions, mesh.indices, draw.entityId, draw.materialIndex, mesh.vertexCount});
            data.bytes += bytes;
            boneBytes += draw.boneCount * sizeof(glm::mat4);
        }
        const auto meshBytes = meshes.size() * sizeof(MeshData);
        data.meshes = lut::create_buffer(allocator, meshBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, hostWrite);
        Check(vmaCopyMemoryToAllocation(allocator.allocator, meshes.data(), data.meshes.allocation, 0, meshBytes),
            "reflection mesh table upload");
        data.previous = lut::create_buffer(allocator, boneBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, hostWrite);
        data.previousAddress = Address(device, data.previous);
        data.bytes += meshBytes + boneBytes;
    }

    auto& data = *world->animated;
    const auto changes = instanceUpdates.Since(data.uploadedSequence);
    bool dirty = fresh || changes.size != 0;
    std::vector<glm::mat4> previous;
    for (size_t i = 0; i < next.size(); ++i) {
        const auto& draw = next[i];
        const auto& mesh = geometry[draw.meshIndex];
        auto& part = data.parts[i];
        const auto bones = input.bones.subspan(draw.boneBaseIndex, draw.boneCount);
        const auto index = static_cast<uint32_t>(instances.size() + i);
        auto& instance = data.skinInstances[i];
        const auto transform = InstanceTransform(draw.transform);
        if (fresh || std::memcmp(&instance.transform, &transform, sizeof(transform))) {
            instance.transform = transform;
            dirty = true;
        }

        // The previous rendered pose is independent of the slot we just
        // retired. Bake the root delta into its palette once per draw.
        VkDeviceAddress oldAddress = 0;
        bool poseChanged = skinChanged;
        if (!skinChanged) {
            const auto& last = selected[i];
            const auto old = std::span<const glm::mat4>(lastBones).subspan(last.boneBaseIndex, last.boneCount);
            poseChanged = last.transform != draw.transform || !SamePose(bones, old);
            if (poseChanged && input.reflectionAttributes) {
                oldAddress = data.previousAddress + previous.size() * sizeof(glm::mat4);
                if (last.transform == draw.transform) {
                    previous.insert(previous.end(), old.begin(), old.end());
                } else {
                    const auto root = glm::inverse(draw.transform) * last.transform;
                    for (const auto& bone : old) previous.push_back(root * bone);
                }
            }
        }
        const bool deform = !SamePose(bones, part.palette);
        // Visibility needs positions only. Retain buffer capacity so a
        // reflection toggle cannot reallocate or invalidate the BLAS.
        // Populate the missing streams on demand, even on a still pose.
        if (deform || (input.reflectionAttributes && (oldAddress || part.moving || !part.attributesValid))) {
            build.skins.push_back({mesh.positions, input.reflectionAttributes ? mesh.normals : 0, mesh.joints, mesh.weights,
                input.palette + draw.boneBaseIndex * sizeof(glm::mat4), oldAddress, part.positions,
                mesh.vertexCount, draw.boneCount});
            part.moving = oldAddress != 0;
            part.attributesValid = input.reflectionAttributes;
        }
        if (deform) {
            auto job = TriangleJob(mesh, part.positions);
            job.dynamic = job.allowUpdate = true;
            build.Add(device, allocator, part.bottom, job);
            if (fresh) data.bytes += part.bottom.bytes;
            part.palette.assign(bones.begin(), bones.end());
            dirty = true;
        }
        instance.instanceCustomIndex = index;
        dirty |= UpdateMask(instance, draw, materials, exclusion);
        const auto bit = std::uint64_t{1} << i;
        if (instance.mask & 0x08u) skinCasters |= bit;
        if (instance.mask & 0x20u) maskedSkinCasters |= bit;
        // Compare consecutive submissions, not the contents of the retired
        // flight slot. A still hand can have a different pose in that slot.
        if (poseChanged || draw.materialIndex != selected[i].materialIndex ||
            draw.materialInstance != selected[i].materialInstance || draw.castShadow != selected[i].castShadow)
            changedPoses |= bit;
        instance.accelerationStructureReference = part.bottom.address;
    }
    if (!previous.empty())
        Check(vmaCopyMemoryToAllocation(allocator.allocator, previous.data(), data.previous.allocation,
            0, previous.size() * sizeof(glm::mat4)), "previous pose upload");
    if (dirty) build.Top(device, allocator, *world, instances, fresh ? nullptr : &changes);
    data.uploadedSequence = sequence;
    current = std::move(world);
    selected = std::move(next);
    lastBones.assign(input.bones.begin(), input.bones.end());
    reflected = batches;
    for (const auto& draw : selected) reflected.push_back(&draw);
    stats.skinnedInstances = static_cast<uint32_t>(selected.size());
}
