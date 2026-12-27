// Included by RayQueryScene.cpp in namespace engine.
RayAlphaSource CaptureRayAlpha(const EngineTexture& texture) {
    const int w = texture.width, h = texture.height;
    if (w <= 0 || h <= 0 || texture.pixels.size() / 4 < std::size_t(w) * h) return {};
    auto result = std::make_shared<RayAlphaMap>();
    const auto nx = std::min(std::uint32_t(w), RayAlphaMap::kMaxSide);
    const auto ny = std::min(std::uint32_t(h), RayAlphaMap::kMaxSide);
    result->dimensions = nx | (ny << 16);
    result->pixels.resize((nx * ny + 3u) / 4u);
    // Match the base level exactly up to the cap. Average larger footprints
    // before applying the material cutoff. Work is bounded per retained texel.
    const auto sx = std::min(4u, 1u + (w-1u) / nx), sy = std::min(4u, 1u + (h-1u) / ny);
    for (std::uint32_t y = 0; y < ny; ++y) {
        for (std::uint32_t x = 0; x < nx; ++x) {
            std::uint32_t sum{};
            for (std::uint32_t v = 0; v < sy; ++v) {
                const auto row = std::size_t(2u * (y*sy+v) + 1u) * h / (2u * ny * sy);
                for (std::uint32_t u = 0; u < sx; ++u) {
                    const auto col = std::size_t(2u * (x*sx+u) + 1u) * w / (2u * nx * sx);
                    sum += texture.pixels[4 * (row*w + col) + 3];
                }
            }
            const auto k = y * nx + x;
            result->pixels[k / 4u] |= ((sum + sx*sy/2u) / (sx*sy)) << (8u*(k%4u));
        }
    }
    return result;
}

namespace {
struct MaskImage {
    RayAlphaSource source;
    lut::Buffer buffer;
    VkDeviceAddress address{};
};

struct Masks {
    static constexpr VkDeviceSize kByteLimit = 32u * 1024u * 1024u;
    // std430 layout in ray_cutout.glsl, indexed by the TLAS custom index.
    struct Entry {
        VkDeviceAddress indices{}, texcoords{}, pixels{};
        std::uint32_t dimensions{};
        float threshold{};
        bool operator==(const Entry&) const = default;
    };
    static_assert(sizeof(Entry) == 32 && offsetof(Entry, threshold) == 28);
    std::unordered_map<const RayAlphaMap*, std::shared_ptr<MaskImage>> images;
    std::vector<std::pair<std::uint32_t, Entry>> rigid;
    lut::Buffer entries;
    VkDeviceAddress address{};
    VkDeviceSize bytes{};
    std::uint32_t count{};

    void Upload(VkDevice device, const lut::Allocator& allocator, lut::Buffer& buffer,
                VkDeviceAddress& dst, const void* data, VkDeviceSize size) {
        if (bytes + size > kByteLimit) throw lut::Error("RT cutout table exceeds 32 MiB");
        buffer = lut::create_buffer(allocator, size, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
        Check(vmaCopyMemoryToAllocation(allocator.allocator, data, buffer.allocation, 0, size), "alpha upload");
        dst = Address(device, buffer);
        bytes += size;
    }

    void Build(VkDevice device, const lut::Allocator& allocator, const Masks* old,
               std::span<const RenderBatch* const> draws, std::span<const EngineMaterial> materials,
               std::span<const RayQueryGeometry> geometry, std::span<const RayAlphaSource> sources) {
        std::vector<Entry> records;
        for (std::uint32_t i = 0; i < draws.size(); ++i) {
            const auto& draw = *draws[i];
            if (draw.materialIndex >= materials.size()) continue;
            const auto& mat = materials[draw.materialIndex];
            if (!Masked(mat)) continue;
            const auto& mesh = geometry[draw.meshIndex];
            const auto& edit = draw.materialInstance;
            const float alpha = edit && edit->Valid() ? edit->baseColorFactor.a : mat.baseColorFactor.a;
            if (records.empty()) {
                // Reject an oversized dense table before allocating its CPU
                // copy or uploading any of the individual texture planes.
                if (draws.size() > kByteLimit / sizeof(Entry))
                    throw lut::Error("RT cutout table exceeds 32 MiB");
                records.resize(draws.size());
            }
            auto& record = records[i];
            record.threshold = alpha > 0.f ? mat.alphaCutoff / alpha : 2.f;
            if (mesh.texcoords && mat.alphaMaskTexture >= 0) {
                if (std::size_t(mat.alphaMaskTexture) >= sources.size() || !sources[mat.alphaMaskTexture])
                    throw lut::Error("Missing alpha source for masked surface");
                const auto& source = sources[mat.alphaMaskTexture];
                auto& image = images[source.get()];
                if (!image && old) {
                    const auto it = old->images.find(source.get());
                    if (it != old->images.end()) {
                        image = it->second;
                        bytes += source->pixels.size() * sizeof(std::uint32_t);
                    }
                }
                if (!image) {
                    image = std::make_shared<MaskImage>();
                    image->source = source;
                    Upload(device, allocator, image->buffer, image->address, source->pixels.data(),
                        source->pixels.size() * sizeof(std::uint32_t));
                }
                record.indices = mesh.indices;
                record.texcoords = mesh.texcoords;
                record.pixels = image->address;
                record.dimensions = source->dimensions;
            }
            ++count;
            if (!draw.isSkinned) rigid.emplace_back(i, record);
        }
        if (count) Upload(device, allocator, entries, address, records.data(), records.size() * sizeof(Entry));
    }
};
} // namespace
