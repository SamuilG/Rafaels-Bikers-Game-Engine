#include "DdgiMaterial.hpp"
#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace engine {
namespace {
constexpr int kSide = 16; // Keep in sync with ddgi_material.glsl.
constexpr int kTexels = kSide * kSide;

float LinearByte(std::uint8_t component, ETextureSpace space) {
    static const auto srgb = [] {
        std::array<float, 256> table{};
        for (int i = 0; i < 256; ++i) {
            const float x = float(i) / 255.f;
            table[i] = x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f);
        }
        return table;
    }();
    return space == ETextureSpace::srgb ? srgb[component] : float(component) / 255.f;
}

std::uint32_t AppendMap(std::vector<std::uint32_t>& dst, const EngineMaterial& mat,
                        std::span<const DdgiTexture> textures) {
    const auto lookup = [&](int index) -> const std::uint32_t* {
        if (index < 0 || std::size_t(index) >= textures.size() || textures[index].size() != kTexels)
            return nullptr;
        return textures[index].data();
    };
    const auto* base = lookup(mat.baseColorTexture);
    const auto* mr = lookup(mat.metalRoughTexture);
    const auto* emission = lookup(mat.emissiveTexture);
    if (!base && !mr && !emission) return 0;

    // One uvec2 per texel. Pack glTF metallic (B) and roughness (G) into
    // the spare alpha channels. Entity factors stay in the instance record.
    const auto first = dst.size() / 2;
    if (first > UINT32_MAX - kTexels) throw std::length_error("DDGI texture table too large");
    for (int i = 0; i < kTexels; ++i) {
        const std::uint32_t color = base ? base[i] : 0xffffffffu;
        const std::uint32_t orm = mr ? mr[i] : 0xffffffffu;
        const std::uint32_t glow = emission ? emission[i] : 0xffffffffu;
        dst.push_back((color & 0xffffffu) | (((orm >> 16) & 255u) << 24));
        dst.push_back((glow & 0xffffffu) | (((orm >> 8) & 255u) << 24));
    }
    return static_cast<std::uint32_t>(first);
}

// The light can be smaller than one ray's solid angle at every city probe.
// Integrate its area once, in world units. A single instanced mesh may contain
// hundreds of disjoint bulbs, and normal/UV seams need not share indices.
struct Emitter {
    glm::vec3 position;
    float area;
    glm::vec3 areaNormal; // Area vector, before normalizing the cluster.
};

MaterialInstance SurfaceFactors(const RenderBatch& batch, const EngineMaterial& source) {
    const auto& edit = batch.materialInstance;
    return edit && edit->Valid() ? *edit : MakeMaterialInstance(source);
}

bool SampleEmitter(const RenderBatch& batch, const EngineMaterial& source, glm::vec3 emission) {
    // Texture masks and animated props remain in the ordinary hit shader.
    return batch.isStatic && !batch.isSkinned && source.emissiveTexture < 0 &&
        glm::all(glm::greaterThanEqual(emission, glm::vec3(0.f))) &&
        glm::any(glm::greaterThan(emission, glm::vec3(0.f))) &&
        std::isfinite(emission.r + emission.g + emission.b);
}

bool CollectEmitters(std::vector<Emitter>& parts, const EngineMesh& mesh, const glm::mat4& world) {
    parts.clear();
    const auto& v = mesh.positions;
    const glm::mat3 linear(world);
    // Keep the authored front under mirrored and non-uniform transforms.
    const float winding = glm::determinant(linear) < 0.f ? -.5f : .5f;
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const auto a = mesh.indices[i], b = mesh.indices[i+1], c = mesh.indices[i+2];
        if (std::max({a, b, c}) >= v.size()) return false;
        const auto ab = linear * (v[b] - v[a]);
        const auto ac = linear * (v[c] - v[a]);
        // Keep broad area sources on the regular probe-hit estimator. Switch
        // a whole instance together, so no triangle can contribute twice.
        if (std::max({glm::dot(ab, ab), glm::dot(ac, ac), glm::dot(ac-ab, ac-ab)}) > 4.f) return false;
        const auto cross = glm::cross(ab, ac);
        const float area = .5f * glm::length(cross);
        if (!std::isfinite(area)) return false;
        if (area < 1e-9f) continue;
        const auto center = glm::vec3(world * glm::vec4(v[a], 1.f)) + (ab + ac) / 3.f;
        if (!glm::all(glm::lessThan(glm::abs(center), glm::vec3(1e8f)))) return false;
        // Search backwards to exploit triangle locality. Bound work even for
        // pathological tessellated surfaces imported as a single instance.
        auto it = std::find_if(parts.rbegin(), parts.rend(), [&](const Emitter& part) {
            const auto d = center - part.position;
            return glm::dot(d, d) <= .25f;
        });
        if (it == parts.rend()) {
            if (parts.size() == 512) return false;
            parts.push_back({center, area, winding * cross});
        } else {
            it->area += area;
            it->areaNormal += winding * cross;
            it->position += (center - it->position) * (area / it->area);
        }
    }
    return !parts.empty();
}

// This reuses the material texture SSBO, including on devices at the six
// storage-buffer limit. See ddgi_emitters.glsl for the matching range lookup.
struct EmitterGrid {
    struct Reference { std::uint32_t hash, address; };
    std::vector<Reference> refs;
    std::vector<Emitter> parts;
    static constexpr float kCellSize = 8.f;
    static constexpr std::uint32_t kMinBuckets = 1024;

    void Add(DdgiMaterialData& out, const Emitter& part, glm::vec3 emission, float ceiling) {
        auto& dst = out.texels;
        if (dst.size() > UINT32_MAX - 10) throw std::length_error("DDGI light table too large");
        const auto address = static_cast<std::uint32_t>(dst.size() / 2);
        const float peak = std::max({emission.x, emission.y, emission.z});
        // Use a disk with twice the geometric area to approximate the spread
        // of a fixture. Its finite solid angle bounds near-field irradiance.
        // Limit the far tail to 16 m even for very bright signs.
        const float range2 = std::min(256.f, 120.f * peak * part.area);
        const float radius2 = 2.f * part.area / 3.14159265f;
        const auto flux = emission * radius2;
        for (float value : {part.position.x, part.position.y, part.position.z, range2,
            flux.x, flux.y, flux.z, radius2})
            dst.push_back(std::bit_cast<std::uint32_t>(value));
        // Keep the legacy four-uvec2 prefix. Only a Phase 12.4 table has
        // the extra orientation record. Closed bulbs and opposing triangles
        // have little net area vector, so their directional weight vanishes.
        if (ceiling > 0.f) {
            const float length = glm::length(part.areaNormal);
            const auto axis = part.areaNormal / std::max(length, 1e-12f);
            dst.push_back(glm::packSnorm4x8(glm::vec4(axis, std::min(length / part.area, 1.f))));
            dst.push_back(0u);
        }
        ++out.emitterCount;
        const float extent2 = range2 * std::max(1.f, ceiling * ceiling);
        const float range = std::sqrt(extent2);
        const auto lo = glm::ivec3(glm::floor((part.position - range) / kCellSize));
        const auto hi = glm::ivec3(glm::floor((part.position + range) / kCellSize));
        for (int z = lo.z; z <= hi.z; ++z) for (int y = lo.y; y <= hi.y; ++y)
            for (int x = lo.x; x <= hi.x; ++x) {
                const auto center = (glm::vec3(x,y,z) + .5f) * kCellSize;
                const auto d = glm::max(glm::abs(center - part.position) - .5f * kCellSize, glm::vec3(0));
                if (glm::dot(d,d) > extent2) continue;
                const auto hash = (std::uint32_t(x) * 73856093u) ^ (std::uint32_t(y) * 19349663u) ^
                    (std::uint32_t(z) * 83492791u);
                refs.push_back({hash, address});
            }
    }

    void Finish(std::vector<std::uint32_t>& dst) {
        if (refs.empty()) return;
        const auto buckets = std::bit_ceil(std::clamp(refs.size() / 2, std::size_t(kMinBuckets), std::size_t(1u<<20)));
        if (dst.size() + 2*buckets + refs.size() + 1 > UINT32_MAX)
            throw std::length_error("DDGI light index too large");
        const auto base = dst.size();
        dst[0] = static_cast<std::uint32_t>(base / 2);
        dst[1] = static_cast<std::uint32_t>(buckets - 1);
        dst.resize(base + 2*buckets);
        // Count references per bucket, then scatter into contiguous ranges.
        // A collision only adds a distance test. Deduplicate the same emitter
        // in two aliased cells so hash collisions never multiply light.
        for (auto& ref : refs) {
            ref.hash &= dst[1];
            auto* bucket = &dst[base + 2*ref.hash];
            if (bucket[1] == ref.address) { ref.address = 0; continue; }
            ++bucket[0];
            bucket[1] = ref.address;
        }
        auto cursor = static_cast<std::uint32_t>(dst.size());
        for (std::size_t i = base; i < dst.size(); i += 2) {
            const auto count = dst[i];
            dst[i] = dst[i+1] = cursor;
            cursor += count;
        }
        dst.resize(cursor + (cursor & 1u));
        for (const auto& ref : refs) {
            if (ref.address) dst[dst[base + 2*ref.hash + 1]++] = ref.address;
        }
    }
};
} // namespace

// Only inputs to explicit light sampling participate in this key. A pickup
// can move thousands of unrelated TLAS slots without changing a single lamp.
struct DdgiEmitterIndex {
    struct Source {
        std::uint64_t generation;
        std::uint32_t mesh;
        glm::vec3 emission;
        glm::mat4 transform;
        bool operator==(const Source&) const = default;
    };
    float rangeCeiling{};
    std::vector<Source> sources;
    std::vector<std::uint8_t> sampled;
    std::uint32_t count{};
    std::vector<std::uint32_t> words;
};

struct DdgiMaterialCache {
    std::shared_ptr<const DdgiEmitterIndex> lights;
    // Compare actual packed pixels. Asset slots and texture IDs can be recycled.
    std::vector<std::uint32_t> maps;
};

bool MovedDdgiEmitter(std::span<const RenderBatch* const> moved, const EngineModel& model) {
    return std::any_of(moved.begin(), moved.end(), [&](const RenderBatch* batch) {
        if (!batch->isStatic || batch->materialIndex >= model.materials.size()) return false;
        const auto& source = model.materials[batch->materialIndex];
        const auto m = SurfaceFactors(*batch, source);
        return SampleEmitter(*batch, source, m.emissiveFactor * m.properties.emissiveStrength);
    });
}

DdgiTexture DownsampleDdgiTexture(const EngineTexture& texture) {
    const auto width = texture.width, height = texture.height;
    if (width <= 0 || height <= 0 || texture.pixels.size() / 4 < std::size_t(width) * height) return {};
    // Bounded 4x4 stratified box estimate per output texel, in linear space.
    // Even very large imports read at most 4096 source pixels per texture.
    DdgiTexture result(kTexels);
    const int nx = std::clamp(1 + (width - 1) / kSide, 1, 4);
    const int ny = std::clamp(1 + (height - 1) / kSide, 1, 4);
    for (int y = 0; y < kSide; ++y) {
        for (int x = 0; x < kSide; ++x) {
            glm::vec3 sum(0.f);
            for (int j = 0; j < ny; ++j) {
                const auto v = std::size_t(2 * (y * ny + j) + 1) * height / (2 * kSide * ny);
                for (int i = 0; i < nx; ++i) {
                    const auto u = std::size_t(2 * (x * nx + i) + 1) * width / (2 * kSide * nx);
                    const auto* pixel = texture.pixels.data() + 4 * (v * width + u);
                    for (int c = 0; c < 3; ++c) sum[c] += LinearByte(pixel[c], texture.space);
                }
            }
            result[y * kSide + x] = glm::packUnorm4x8(glm::vec4(sum / float(nx * ny), 1.f));
        }
    }
    return result;
}

DdgiMaterialData BuildDdgiMaterials(std::span<const RenderBatch* const> batches,
    std::span<const RayQueryGeometry> geometry, const EngineModel& model,
    std::span<const DdgiTexture> textures, bool sampleEmitters, const DdgiMaterialCache* previous, bool cutouts, bool guideOnly,
    std::unordered_set<std::uint64_t>* independentSources, float emitterRangeCeiling) {
    if (independentSources) independentSources->clear();
    DdgiMaterialData out;
    out.materials.reserve(batches.size());
    out.texels = {0, 0}; // Reserved index header. Texture maps always start at a nonzero offset.
    // Pack maps in asset-slot order. Reparenting a pickup can change the
    // first occurrence of a material without changing any texture pixels.
    std::vector<std::uint32_t> maps(model.materials.size());
    std::vector<std::size_t> slots;
    std::vector<DdgiEmitterIndex::Source> sources;
    bool reusable = sampleEmitters && previous && previous->lights &&
        previous->lights->rangeCeiling == emitterRangeCeiling;
    if (reusable) {
        sources.reserve(previous->lights->sources.size());
        slots.reserve(previous->lights->sources.size());
    }
    // Material entries always follow the current instanceCustomIndex order.
    for (const auto* batch : batches) {
        auto& material = out.materials.emplace_back();
        material.baseMetallic = glm::vec4(1, 1, 1, 0);
        material.emission = glm::vec4(0.f);
        if (batch->materialIndex >= model.materials.size()) continue;
        const auto& source = model.materials[batch->materialIndex];
        const auto factors = SurfaceFactors(*batch, source);
        material.baseMetallic = glm::vec4(glm::vec3(factors.baseColorFactor), factors.metallicFactor);
        material.roughness = factors.roughnessFactor;
        // Pack RGB8 in the unused fourth float. All 24-bit integers are
        // exact in FP32. This keeps the 48-byte ray record and atlas intact.
        const auto& p = factors.properties;
        const float f = (p.ior - 1.f) / (p.ior + 1.f);
        const auto dielectric = glm::min(p.specularColorFactor * (f * f), glm::vec3(1.f)) * p.specularFactor;
        material.emission = glm::vec4(factors.emissiveFactor * p.emissiveStrength,
            float(glm::packUnorm4x8(glm::vec4(dielectric, 0.f))));
        if (batch->meshIndex >= geometry.size()) continue;
        // A disk estimator would illuminate the holes in a cutout. Keep
        // such sources in the ordinary alpha-tested ray-hit estimator.
        if (sampleEmitters && !(cutouts && (source.alphaMaskTexture >= 0 || source.alphaMasked)) &&
            SampleEmitter(*batch, source, glm::vec3(material.emission)) &&
            batch->meshIndex < model.meshes.size()) {
            const auto generation = geometry[batch->meshIndex].generation;
            if (!generation) reusable = false;
            sources.push_back({generation, batch->meshIndex, glm::vec3(material.emission), batch->transform});
            slots.push_back(out.materials.size() - 1);
        }
        material.texcoords = geometry[batch->meshIndex].texcoords;
        if (material.texcoords) maps[batch->materialIndex] = 1;
    }
    for (std::size_t i = 0; i < maps.size(); ++i)
        if (maps[i]) maps[i] = AppendMap(out.texels, model.materials[i], textures);
    for (std::size_t i = 0; i < batches.size(); ++i) {
        auto& material = out.materials[i];
        if (material.texcoords) material.firstTexel = maps[batches[i]->materialIndex];
    }
    if (!sampleEmitters) return out;

    // Keep the light index at the start of the buffer. Its absolute addresses
    // then remain valid even when picking up a prop exposes a new texture map.
    auto cache = std::make_shared<DdgiMaterialCache>();
    if (reusable && sources == previous->lights->sources) {
        cache->lights = previous->lights;
        out.reuseEmitters = true;
    } else {
        auto index = std::make_shared<DdgiEmitterIndex>();
        index->rangeCeiling = emitterRangeCeiling;
        index->sources = std::move(sources);
        EmitterGrid emitters;
        DdgiMaterialData packed;
        packed.texels = {0, 0};
        for (const auto& light : index->sources) {
            const bool sampled = CollectEmitters(emitters.parts, model.meshes[light.mesh], light.transform);
            index->sampled.push_back(sampled);
            if (sampled)
                for (const auto& part : emitters.parts) emitters.Add(packed, part, light.emission, emitterRangeCeiling);
        }
        emitters.Finish(packed.texels);
        index->words = std::move(packed.texels);
        index->count = packed.emitterCount;
        cache->lights = std::move(index);
    }
    const auto& index = *cache->lights;
    // DDGI substitutes the disk estimator. RTGI only uses disks as direction
    // proposals and evaluates actual geometry with MIS, including ordinary hits.
    for (std::size_t i = 0; !guideOnly && i < slots.size(); ++i)
        if (index.sampled[i]) {
            auto& e = out.materials[slots[i]].emission;
            if (independentSources) {
                // F0 is an exact RGB8 integer in [0, 2^24-1]. A reversible
                // negative tag leaves emission intact for indirect cache hits.
                e.w = -1.f - e.w;
                independentSources->insert(batches[slots[i]]->entityId);
            } else {
                e = glm::vec4(0.f, 0.f, 0.f, e.w);
            }
        }

    out.emitterCount = index.count;
    cache->maps = std::move(out.texels);
    // Each section starts with a uvec2 header. Only the index header survives.
    const auto shift = index.words.size() / 2 - 1;
    if (shift + cache->maps.size() / 2 > UINT32_MAX)
        throw std::length_error("DDGI texture table too large");
    for (auto& material : out.materials)
        if (material.firstTexel) material.firstTexel += static_cast<std::uint32_t>(shift);
    out.reuseTexels = out.reuseEmitters && cache->maps == previous->maps;
    if (!out.reuseTexels) {
        out.texels.reserve(index.words.size() + cache->maps.size() - 2);
        out.texels.insert(out.texels.end(), index.words.begin(), index.words.end());
        out.texels.insert(out.texels.end(), cache->maps.begin() + 2, cache->maps.end());
    }
    out.cache = std::move(cache);
    return out;
}
} // namespace engine
