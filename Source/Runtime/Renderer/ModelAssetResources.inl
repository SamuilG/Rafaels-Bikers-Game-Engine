// Included inside RenderSystem. Model slots and descriptors are device-owned;
// only leases and mutable scene state move between editor and play worlds.
private:
    struct GpuModelAsset {
        std::shared_ptr<ModelAsset> asset;
        std::filesystem::path sourceFile;
        lut::Buffer materialUniforms;
        lut::DescriptorPool descriptors;
        bool hlodAttempted = false;
    };
    struct RetiredModelAsset {
        uint64_t afterSubmission = 0;
        uint64_t bytes = 0;
        std::vector<lut::Image> images;
        std::vector<lut::ImageView> views;
        std::vector<lut::Buffer> buffers;
        lut::DescriptorPool descriptors;
    };
    std::unordered_map<std::string, GpuModelAsset> mSharedModelAssets;
    std::vector<RetiredModelAsset> mRetiredModelAssets;
    std::vector<std::shared_ptr<const ModelAsset>> mWorldModelAssets;
    std::shared_ptr<const ModelAsset> mPreviewModelAsset;
    ModelAssetSlots mTextureSlots, mMaterialSlots, mMeshSlots;
    std::vector<RayQueryGeometry> mRayQueryGeometry;
    std::vector<DdgiTexture> mDdgiTextures;
    std::vector<RayAlphaSource> mRayAlphaMaps;
    uint64_t mRayQueryGeneration = 0;
    uint64_t mLastModelSubmission = 0;
    uint64_t mCompletedModelSubmission = 0;
    std::vector<uint64_t> mModelFrameSubmissions;
    uint64_t mModelUploads = 0;
    uint64_t mProceduralAssetId = 0;

    static std::string ModelAssetKey(const std::filesystem::path& file) {
        const auto utf8 = file.generic_u8string();
        std::string key(reinterpret_cast<const char*>(utf8.data()), utf8.size());
#ifdef _WIN32
        // Windows paths are case insensitive. Preserve UTF-8 bytes outside ASCII.
        for (auto& c : key) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
#endif
        return key + ":" + std::to_string(std::filesystem::file_size(file)) + ":" +
            std::to_string(std::filesystem::last_write_time(file).time_since_epoch().count());
    }

    uint64_t ModelAllocationBytes(VmaAllocation allocation) const {
        if (!allocation) return 0;
        VmaAllocationInfo info{};
        vmaGetAllocationInfo(mAllocator.allocator, allocation, &info);
        return info.size;
    }

    uint32_t AllocateMeshSlots(std::size_t count) {
        const auto oldSize = mModel.meshes.size();
        const auto first = mMeshSlots.Allocate(count, oldSize);
        const auto end = first + count;
        if (end <= oldSize) return first;
        // An appended range consumes no free slots. Publish its size only
        // once every stream has room, even when a proxy allocation fails.
        try {
            mMeshPositions.resize(end);
            mMeshTexCoords.resize(end);
            mMeshNormals.resize(end);
            mMeshIndices.resize(end);
            if (mWindow.rayQueryEnabled) mRayQueryGeometry.resize(end);
            mModel.meshes.resize(end);
        } catch (...) {
            mMeshPositions.resize(oldSize);
            mMeshTexCoords.resize(oldSize);
            mMeshNormals.resize(oldSize);
            mMeshIndices.resize(oldSize);
            if (mWindow.rayQueryEnabled) mRayQueryGeometry.resize(oldSize);
            throw;
        }
        return first;
    }

    void ReleaseMeshSlots(uint32_t first, std::size_t count, RetiredModelAsset* retired) {
        mGpuStatic.ReleaseMeshes(first, count);
        const auto release = [&](lut::Buffer& buffer) {
            // Only page owners have allocations. Failed, unpublished uploads
            // have no outstanding draws and need no deferred destruction.
            if (retired && buffer.allocation) retired->buffers.push_back(std::move(buffer));
            else buffer = {};
        };
        for (std::size_t i = 0; i < count; ++i) {
            const auto slot = first + static_cast<uint32_t>(i);
            // Future builds must stop using this slot immediately. Previously
            // submitted queries retain their page owners in RetiredModelAsset.
            if (mWindow.rayQueryEnabled && mRayQueryGeometry[slot].generation) {
                mRayQueryGeometry[slot] = {};
                ++mRayQueryGeneration;
            }
            for (auto* buffer : {&mMeshPositions[slot], &mMeshTexCoords[slot], &mMeshNormals[slot], &mMeshIndices[slot]}) {
                release(*buffer);
            }
            if (auto it = mMeshJointIndices.find(slot); it != mMeshJointIndices.end()) {
                release(it->second); mMeshJointIndices.erase(it);
            }
            if (auto it = mMeshJointWeights.find(slot); it != mMeshJointWeights.end()) {
                release(it->second); mMeshJointWeights.erase(it);
            }
            mPortalGroundSurface.ForgetMesh(slot);
            mModel.meshes[slot] = EngineMesh{};
        }
        mMeshSlots.Release(first, count);
    }

    // Only called for an asset with no entity, preview, or world leases.
    void RetireModelAsset(GpuModelAsset& entry) {
        const auto& asset = *entry.asset;
        RetiredModelAsset retired;
        retired.afterSubmission = mLastModelSubmission;
        retired.bytes = asset.gpuBytes;
        retired.descriptors = std::move(entry.descriptors);
        if (entry.materialUniforms.allocation)
            retired.buffers.push_back(std::move(entry.materialUniforms));
        for (std::size_t i = 0; i < asset.model.textures.size(); ++i) {
            const auto slot = asset.firstTexture + i;
            if (mWindow.rayQueryEnabled) {
                mDdgiTextures[slot] = DdgiTexture{};
                mRayAlphaMaps[slot].reset();
            }
            retired.images.push_back(std::move(mModelTextures[slot]));
            retired.views.push_back(std::move(mModelTextureViews[slot]));
        }
        ReleaseMeshSlots(asset.firstMesh, asset.model.meshes.size(), &retired);
        ReleaseMeshSlots(asset.firstProxyMesh, asset.proxyMeshCount, &retired);
        for (std::size_t i = 0; i < asset.model.materials.size(); ++i) {
            const auto slot = asset.firstMaterial + i;
            mModel.materials[slot] = EngineMaterial{};
            mMaterialDescriptors[slot] = VK_NULL_HANDLE;
            mDebugMaterialDescriptors[slot] = VK_NULL_HANDLE;
        }
        mTextureSlots.Release(asset.firstTexture, asset.model.textures.size());
        mMaterialSlots.Release(asset.firstMaterial, asset.model.materials.size());
        mRetiredModelAssets.push_back(std::move(retired));
    }

    void RegisterRayQueryGeometry(std::span<const uint32_t> slots) {
        static_assert(sizeof(glm::vec3) == 3 * sizeof(float));
        static_assert(sizeof(glm::vec2) == 2 * sizeof(float));
        // Query each backing buffer once, even for large shared pages.
        const auto address = [&](VkBuffer buffer) {
            const VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, buffer};
            return vkGetBufferDeviceAddress(mWindow.device, &info);
        };
        const auto positions = address(mMeshPositions[slots.front()].buffer);
        const auto indices = address(mMeshIndices[slots.front()].buffer);
        const auto uvBuffer = mMeshTexCoords[slots.front()].buffer;
        const auto uv = uvBuffer ? address(uvBuffer) : 0;
        const auto normalBuffer = mMeshNormals[slots.front()].buffer;
        const auto normals = normalBuffer ? address(normalBuffer) : 0;
        if (!positions || !indices) return;
        for (const auto slot : slots) {
            const auto& mesh = mModel.meshes[slot];
            const auto vertices = mesh.positions.size();
            if (!vertices || vertices > UINT32_MAX || mesh.indices.empty() ||
                mesh.indices.size() > UINT32_MAX || mesh.indices.size() % 3 ||
                std::any_of(mesh.indices.begin(), mesh.indices.end(), [vertices](uint32_t i) { return i >= vertices; }))
                continue;
            mRayQueryGeometry[slot] = {++mRayQueryGeneration,
                positions + mMeshPositions[slot].offset, indices + mMeshIndices[slot].offset,
                static_cast<uint32_t>(vertices), static_cast<uint32_t>(mesh.indices.size()),
                uv && mesh.texcoords.size() >= vertices ? uv + mMeshTexCoords[slot].offset : 0,
                normals && mesh.normals.size() >= vertices ? normals + mMeshNormals[slot].offset : 0};
        }
    }

    void UploadGeometryPage(lut::UploadBatch& uploads, std::span<const uint32_t> slots, VkBufferUsageFlags rayUsage) {
        // Keep the original, mesh-local indices. Binding the page at zero
        // lets indirect commands address it with firstIndex and vertexOffset.
        std::vector<lut::UploadBatch::Segment> segments;
        segments.reserve(slots.size());
        const auto upload = [&](auto field, std::vector<lut::Buffer>& buffers, VkBufferUsageFlags usage) {
            segments.clear();
            for (auto slot : slots)
                segments.push_back(std::as_bytes(std::span(mModel.meshes[slot].*field)));
            // Register each allocation immediately so a partial upload is
            // reclaimed by the normal failed-import retirement path.
            auto& owner = buffers[slots.front()];
            owner = uploads.UploadBuffer(segments, usage);
            VkDeviceSize offset = segments.front().size();
            for (std::size_t i = 1; i < slots.size(); ++i) {
                buffers[slots[i]] = owner.BorrowSlice(offset);
                offset += segments[i].size();
            }
        };
        upload(&EngineMesh::positions, mMeshPositions, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | rayUsage);
        upload(&EngineMesh::texcoords, mMeshTexCoords, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | rayUsage);
        upload(&EngineMesh::normals, mMeshNormals, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | rayUsage);
        upload(&EngineMesh::indices, mMeshIndices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | rayUsage);
        if (rayUsage) RegisterRayQueryGeometry(slots);
    }

    uint64_t UploadModelGeometry(lut::UploadBatch& uploads, uint32_t firstMesh,
        std::size_t count, uint32_t firstMaterial, bool sourceGeometry) {
        // Camera-dependent HLOD proxies never enter the world-space scene.
        const VkBufferUsageFlags rayUsage = sourceGeometry && mWindow.rayQueryEnabled
            ? VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
              VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT : 0;
        constexpr std::size_t minPageMeshes = 32;
        constexpr VkDeviceSize maxPage = 128ull << 20;
        constexpr VkDeviceSize maxIndices = 64ull << 20;
        constexpr VkDeviceSize vertexStride = 2 * sizeof(glm::vec3) + sizeof(glm::vec2);
        std::vector<uint32_t> rigid;
        if (count >= minPageMeshes) rigid.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            const auto slot = firstMesh + static_cast<uint32_t>(i);
            auto& mesh = mModel.meshes[slot];
            mesh.materialIndex += firstMaterial;
            const auto vertices = mesh.positions.size();
            if (count >= minPageMeshes && vertices && !mesh.indices.empty() &&
                mesh.texcoords.size() == vertices && mesh.normals.size() == vertices &&
                mesh.indices.size() <= maxIndices / sizeof(uint32_t) &&
                vertices <= (maxPage - mesh.indices.size() * sizeof(uint32_t)) / vertexStride) {
                rigid.push_back(slot);
            } else {
                UploadSingleMesh(uploads, mesh, slot, rayUsage);
            }
            // Even meshes with skin attributes can be used as rigid props.
            // Animated draws bind the shared base slices and their own skin streams.
            if (mesh.isSkinned) UploadSkinningBuffers(uploads, mesh, slot, rayUsage != 0);
            if (i % 32 == 0) glfwPollEvents();
        }

        // Group related materials without changing any externally visible slot.
        std::stable_sort(rigid.begin(), rigid.end(), [&](uint32_t a, uint32_t b) {
            return mModel.meshes[a].materialIndex < mModel.meshes[b].materialIndex;
        });
        for (std::size_t first = 0; first < rigid.size();) {
            std::size_t end = first;
            VkDeviceSize bytes = 0, indices = 0;
            // Each stream fits the staging budget and all firstIndex and
            // signed vertexOffset values are well inside the Vulkan limits.
            for (; end < rigid.size(); ++end) {
                const auto& mesh = mModel.meshes[rigid[end]];
                indices += mesh.indices.size() * sizeof(uint32_t);
                bytes += mesh.positions.size() * vertexStride;
                if (bytes + indices > maxPage || indices > maxIndices) break;
            }
            UploadGeometryPage(uploads, std::span(rigid).subspan(first, end - first), rayUsage);
            first = end;
            glfwPollEvents();
        }
        uint64_t allocatedBytes = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto slot = firstMesh + static_cast<uint32_t>(i);
            for (auto* buffer : {&mMeshPositions[slot], &mMeshTexCoords[slot], &mMeshNormals[slot], &mMeshIndices[slot]})
                allocatedBytes += ModelAllocationBytes(buffer->allocation);
            if (mModel.meshes[slot].isSkinned) {
                allocatedBytes += ModelAllocationBytes(mMeshJointIndices.at(slot).allocation);
                allocatedBytes += ModelAllocationBytes(mMeshJointWeights.at(slot).allocation);
                if (rayUsage) {
                    auto& input = mRayQueryGeometry[slot];
                    const auto& mesh = mModel.meshes[slot];
                    if (input.generation && mesh.jointIndices.size() >= input.vertexCount &&
                        mesh.jointWeights.size() >= input.vertexCount) {
                        const auto address = [&](const lut::Buffer& buffer) {
                            VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, buffer.buffer};
                            return vkGetBufferDeviceAddress(mWindow.device, &info) + buffer.offset;
                        };
                        input.joints = address(mMeshJointIndices.at(slot));
                        input.weights = address(mMeshJointWeights.at(slot));
                    }
                }
            }
        }
        return allocatedBytes;
    }

    std::shared_ptr<const ModelAsset> UploadModelAsset(std::string key, EngineModel model,
        const std::filesystem::path& sourceFile = {}) {
        // Keep ownership registered through failed/partial uploads too, so the
        // ordinary retirement path can clean every successfully created object.
        auto asset = std::make_shared<ModelAsset>();
        asset->key = key;
        asset->model = std::move(model);
        if (!asset->model.skins.empty())
            asset->skeleton = std::make_shared<SkeletonAsset>(asset->model);
        const auto textures = asset->model.textures.size();
        const auto materials = asset->model.materials.size();
        const auto meshes = asset->model.meshes.size();
        asset->firstTexture = mTextureSlots.Allocate(textures, mModelTextures.size());
        asset->firstMaterial = mMaterialSlots.Allocate(materials, mModel.materials.size());
        asset->firstMesh = AllocateMeshSlots(meshes);
        mModelTextures.resize(std::max(mModelTextures.size(), asset->firstTexture + textures));
        if (mWindow.rayQueryEnabled) {
            mDdgiTextures.resize(mModelTextures.size());
            mRayAlphaMaps.resize(mModelTextures.size());
        }
        mModelTextureViews.resize(mModelTextures.size());
        mModel.materials.resize(std::max(mModel.materials.size(), asset->firstMaterial + materials));
        mMaterialDescriptors.resize(mModel.materials.size(), VK_NULL_HANDLE);
        mDebugMaterialDescriptors.resize(mModel.materials.size(), VK_NULL_HANDLE);
        GpuModelAsset entry;
        entry.asset = asset;
        entry.sourceFile = sourceFile;
        entry.descriptors = lut::create_descriptor_pool(mWindow,
            static_cast<uint32_t>(std::max<std::size_t>(1, materials) * 2 * kMaterialTextureCount),
            static_cast<uint32_t>(std::max<std::size_t>(2, materials * 2)));
        auto [position, inserted] = mSharedModelAssets.emplace(key, std::move(entry));
        try {
            // Source pixels are discarded immediately after upload. Cache only the
            // probe maps and the alpha channel of declared cutouts, once per texture.
            if (mWindow.rayQueryEnabled) {
                for (const auto& mat : asset->model.materials) {
                    if (mat.alphaMaskTexture >= 0 && std::size_t(mat.alphaMaskTexture) < textures) {
                        auto& alpha = mRayAlphaMaps[asset->firstTexture + mat.alphaMaskTexture];
                        if (!alpha) alpha = CaptureRayAlpha(asset->model.textures[mat.alphaMaskTexture]);
                    }
                    for (int index : {mat.baseColorTexture, mat.metalRoughTexture, mat.emissiveTexture}) {
                        if (index < 0 || static_cast<std::size_t>(index) >= textures) continue;
                        auto& reduced = mDdgiTextures[asset->firstTexture + index];
                        if (reduced.empty()) reduced = DownsampleDdgiTexture(asset->model.textures[index]);
                    }
                }
            }
            lut::UploadBatch uploads(mWindow, mCmdPool.handle, mAllocator);
            const auto formats = lut::MaterialTextureFormats::Query(mWindow.physicalDevice);
            for (std::size_t i = 0; i < textures; ++i) {
                auto& texture = asset->model.textures[i];
                const auto slot = asset->firstTexture + i;
                if (uint64_t(texture.width) * texture.height != texture.pixels.size() / 4 || texture.pixels.size() % 4)
                    throw lut::Error("Invalid RGBA8 model texture {}", i);
                const auto layout = lut::PackMaterialTexture(texture.pixels, texture.space == ETextureSpace::srgb, formats);
                mModelTextures[slot] = uploads.UploadImage8(texture.pixels.data(),
                    texture.width, texture.height, layout.format);
                asset->gpuBytes += ModelAllocationBytes(mModelTextures[slot].allocation);
                mModelTextureViews[slot] = lut::create_image_view_texture2d(mWindow,
                    mModelTextures[slot].image, layout.format, layout.components);
                std::vector<uint8_t>().swap(texture.pixels);
                glfwPollEvents();
            }
            auto& uniforms = position->second.materialUniforms;
            uniforms = UploadMaterialUniforms(asset->model.materials);
            asset->gpuBytes += ModelAllocationBytes(uniforms.allocation);
            for (std::size_t i = 0; i < materials; ++i) {
                auto material = asset->model.materials[i];
                for (int* index : {&material.baseColorTexture, &material.normalTexture,
                    &material.metalRoughTexture, &material.occlusionTexture,
                    &material.emissiveTexture, &material.alphaMaskTexture,
                    &material.specularTexture, &material.specularColorTexture,
                    &material.clearcoatTexture, &material.clearcoatRoughnessTexture, &material.clearcoatNormalTexture,
                    &material.sheenColorTexture, &material.sheenRoughnessTexture, &material.anisotropyTexture,
                    &material.diffuseTransmissionTexture, &material.diffuseTransmissionColorTexture,
                    &material.heightTexture, &material.transmissionTexture, &material.thicknessTexture,
                    &material.iridescenceTexture, &material.iridescenceThicknessTexture})
                    if (*index >= 0) *index += asset->firstTexture;
                const auto slot = asset->firstMaterial + static_cast<uint32_t>(i);
                mModel.materials[slot] = material;
                AddOneMaterialDescriptor(mDefaultSampler.handle, mMaterialDescriptors, material,
                    position->second.descriptors.handle, slot, uniforms.buffer, i * mMaterialStride);
                AddOneMaterialDescriptor(mDebugSampler.handle, mDebugMaterialDescriptors, material,
                    position->second.descriptors.handle, slot, uniforms.buffer, i * mMaterialStride);
            }
            const auto& source = asset->model.meshes;
            std::copy(source.begin(), source.end(), mModel.meshes.begin() + asset->firstMesh);
            mPortalGroundSurface.PrepareMeshes(asset->firstMesh, source);
            asset->gpuBytes += UploadModelGeometry(uploads, asset->firstMesh, meshes, asset->firstMaterial, true);
            uploads.Finish();
            ++mModelUploads;
            ResetPerformanceHistory();
            return asset;
        } catch (...) {
            // The upload batch has finished or released its command buffer.
            // Drain earlier scene submissions before releasing retired assets.
            WaitForGpuIdle();
            RetireModelAsset(position->second);
            mSharedModelAssets.erase(position);
            mRetiredModelAssets.clear();
            throw;
        }
    }

public:
    std::shared_ptr<const ModelAsset> AcquireModelAsset(const std::string& path, EngineModel* decoded = nullptr) {
        const auto file = std::filesystem::weakly_canonical(std::filesystem::u8path(path));
        const auto key = ModelAssetKey(file);
        if (auto it = mSharedModelAssets.find(key); it != mSharedModelAssets.end()) return it->second.asset;
        // Cold imports already synchronously upload. Drain unused old assets
        // before allocating the replacement, avoiding a temporary double budget.
        CollectModelResources(true);
        return UploadModelAsset(key, decoded ? std::move(*decoded) : load_engine_model_glb(path.c_str()), file);
    }

    // Only static scene imports opt in. A lease acquired for a thumbnail or
    // preview may already exist; editor and play share one completed result.
    bool EnsureHlod(const std::shared_ptr<const ModelAsset>& lease) {
        if (!lease) return false;
        const auto it = mSharedModelAssets.find(lease->key);
        if (it == mSharedModelAssets.end() || it->second.asset != lease) return false;
        auto& entry = it->second;
        if (entry.hlodAttempted) return lease->proxyMeshCount != 0;
        entry.hlodAttempted = true;
        const auto asset = entry.asset; // keep alive while polling events
        const auto& model = asset->model;
        if (model.scenes.size() < 512 || !model.skins.empty() || !model.animations.empty()) return false;
        uint64_t triangles = 0;
        for (const auto& part : model.scenes) {
            if (part.skinIndex >= 0 || part.meshIndex >= model.meshes.size()) return false;
            const auto& mesh = model.meshes[part.meshIndex];
            if (mesh.isSkinned) return false;
            triangles += mesh.indices.size() / 3;
        }
        if (triangles < 500'000) return false;

        uint32_t first = 0, count = 0;
        try {
            std::vector<EngineMesh> proxies;
            HlodCacheStatus status{};
            auto tree = LoadOrBuildHlod(model, proxies, entry.sourceFile,
                "Intermediate/HlodCache", status, glfwPollEvents);
            if (tree.roots.empty() || proxies.empty()) return false;
            for (const auto& mesh : proxies) {
                if (mesh.isSkinned || mesh.materialIndex >= model.materials.size() ||
                    mesh.positions.empty() || mesh.indices.empty() || mesh.indices.size() % 3 ||
                    mesh.texcoords.size() != mesh.positions.size() || mesh.normals.size() != mesh.positions.size())
                    throw std::runtime_error("Invalid HLOD proxy mesh");
            }
            first = AllocateMeshSlots(proxies.size());
            count = static_cast<uint32_t>(proxies.size());
            std::move(proxies.begin(), proxies.end(), mModel.meshes.begin() + first);
            lut::UploadBatch uploads(mWindow, mCmdPool.handle, mAllocator);
            const auto bytes = UploadModelGeometry(uploads, first, count, asset->firstMaterial, false);
            uploads.Finish();
            // Draws still consult indices.size(), but no collision, picking or
            // authoring path needs a CPU copy of the baked vertex streams.
            for (uint32_t i = 0; i < count; ++i) {
                auto& mesh = mModel.meshes[first + i];
                std::vector<glm::vec3>().swap(mesh.positions);
                std::vector<glm::vec3>().swap(mesh.normals);
                std::vector<glm::vec2>().swap(mesh.texcoords);
            }
            asset->hlod = std::move(tree);
            asset->firstProxyMesh = first;
            asset->proxyMeshCount = count;
            asset->proxyGpuBytes = bytes;
            asset->gpuBytes += bytes;
        } catch (const std::exception& error) {
            // UploadBatch has drained any in-flight transfer on unwinding.
            // Keep all original geometry and descriptors available for draws.
            ReleaseMeshSlots(first, count, nullptr);
            std::fprintf(stderr, "Using original geometry for %s. HLOD failed: %s\n",
                asset->key.c_str(), error.what());
            return false;
        }
        ResetPerformanceHistory();
        return true;
    }

    // Run after UI deletion/preview cancellation and before recording the next
    // frame. Recorded commands hold raw handles; retired objects outlive every
    // submission that could still use those handles, even if slots are reused.
    void CollectModelResources(bool waitForGpu = false) {
        bool changed = false;
        for (auto it = mSharedModelAssets.begin(); it != mSharedModelAssets.end();) {
            if (it->second.asset.use_count() == 1) {
                RetireModelAsset(it->second);
                it = mSharedModelAssets.erase(it);
                changed = true;
            } else ++it;
        }
        if (waitForGpu && !mRetiredModelAssets.empty()) {
            WaitForGpuIdle();
            mCompletedModelSubmission = mLastModelSubmission;
        }
        std::erase_if(mRetiredModelAssets, [&](const auto& retired) {
            return retired.afterSubmission <= mCompletedModelSubmission;
        });
        if (changed) ResetPerformanceHistory();
        if (mState) mState->renderStats.modelResources = GetModelResourceStatistics();
    }

    ModelResourceStatistics GetModelResourceStatistics() const {
        ModelResourceStatistics result;
        result.assets = static_cast<uint32_t>(mSharedModelAssets.size());
        result.pendingAssets = static_cast<uint32_t>(mRetiredModelAssets.size());
        result.uploads = mModelUploads;
        for (const auto& [key, entry] : mSharedModelAssets) {
            result.textures += static_cast<uint32_t>(entry.asset->model.textures.size());
            result.meshes += static_cast<uint32_t>(entry.asset->model.meshes.size());
            result.hlodMeshes += entry.asset->proxyMeshCount;
            result.hlodBytes += entry.asset->proxyGpuBytes;
            result.residentBytes += entry.asset->gpuBytes;
        }
        for (const auto& retired : mRetiredModelAssets) result.pendingBytes += retired.bytes;
        return result;
    }

    std::size_t ModelMeshSlotCount() const { return mModel.meshes.size(); }

    // Allocated bytes rather than VMA's retained heap-block capacity. Used by
    // lifecycle regressions to verify that Vulkan allocations really disappear.
    uint64_t AllocatedGpuResourceBytes() const {
        VmaTotalStatistics statistics{};
        vmaCalculateStatistics(mAllocator.allocator, &statistics);
        return statistics.total.statistics.allocationBytes;
    }
