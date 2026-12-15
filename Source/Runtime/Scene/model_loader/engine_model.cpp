// -----------------------------------------------------------------------------
// The following glTF loading logic is partly based on Syoyo Fujita's tinygltf examples.
// See: https://github.com/syoyo/tinygltf/tree/release/examples
// -----------------------------------------------------------------------------

#define TINYGLTF_IMPLEMENTATION
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "tiny_gltf.h"
#include "engine_model.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <cstring>
#include <type_traits>
#include <unordered_map>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

// Get the memory address of the data buffer
// Address = Buffer Start + BufferView Offset + Accessor Offset
static const uint8_t* accessorPtr(const tinygltf::Model& m,
    const tinygltf::Accessor& acc)
{
    auto& bv = m.bufferViews[acc.bufferView];
    auto& buf = m.buffers[bv.buffer];
    return buf.data.data() + bv.byteOffset + acc.byteOffset;
}

// Get the byte stride (step size between elements)
static size_t accessorStride(const tinygltf::Model& m,
    const tinygltf::Accessor& acc)
{
    auto& bv = m.bufferViews[acc.bufferView];

    // Use the stride defined in the file, or calculate tightly packed size
    if (bv.byteStride > 0) return bv.byteStride;
    return tinygltf::GetComponentSizeInBytes(acc.componentType)
        * tinygltf::GetNumComponentsInType(acc.type);
}

// gltf.texture.index �� image index
static int texIndex(const tinygltf::Model& gltf, int texIdx) {
    if (texIdx < 0 || static_cast<size_t>(texIdx) >= gltf.textures.size()) return -1;
    return gltf.textures[texIdx].source; // image index
}

// ---------- Material Parsing ----------
static float materialNumber(double value, float fallback) {
    return std::abs(value) <= std::numeric_limits<float>::max() ? static_cast<float>(value) : fallback;
}

static float materialNumber(const tinygltf::Value& value, float fallback) {
    return value.IsNumber() ? materialNumber(value.GetNumberAsDouble(), fallback) : fallback;
}

// The mesh loader exposes only TEXCOORD_0. Keep the authored factors if a
// material extension needs a different UV set or a transform we cannot sample.
static int extensionMapIndex(const tinygltf::Model& gltf, const tinygltf::Value& info) {
    if (!info.IsObject() || !info.Get("index").IsInt()) return -1;
    const auto* uv = info.Has("texCoord") ? &info.Get("texCoord") : nullptr;
    const auto& extensions = info.Get("extensions");
    if (extensions.Has("KHR_texture_transform")) {
        const auto& transform = extensions.Get("KHR_texture_transform");
        if (!transform.IsObject()) return -1;
        if (transform.Has("texCoord")) uv = &transform.Get("texCoord");
        const auto identityPair = [&](const char* name, double expected) {
            if (!transform.Has(name)) return true;
            const auto& v = transform.Get(name);
            return v.ArrayLen() == 2 && v.Get(0).IsNumber() && v.Get(1).IsNumber() &&
                v.Get(0).GetNumberAsDouble() == expected && v.Get(1).GetNumberAsDouble() == expected;
        };
        if (!identityPair("offset", 0) || !identityPair("scale", 1) ||
            (transform.Has("rotation") && materialNumber(transform.Get("rotation"), 1.f) != 0.f))
            return -1;
    }
    if (uv && (!uv->IsInt() || uv->GetNumberAsInt() != 0)) return -1;
    return texIndex(gltf, info.Get("index").GetNumberAsInt());
}

static float unitFactor(const tinygltf::Value& v, float fallback = 0.f) {
    return std::clamp(materialNumber(v, fallback), 0.f, 1.f);
}

static glm::vec3 unitColor(const tinygltf::Value& v, glm::vec3 fallback) {
    if (v.ArrayLen() != 3) return fallback;
    for (int i = 0; i < 3; ++i) fallback[i] = unitFactor(v.Get(i), fallback[i]);
    return fallback;
}

// POM and the artist-facing subsurface profile have no matching core glTF
// fields. An optional extras.steer block also allows overriding KHR factors.
static void loadSteerProperties(const tinygltf::Model& gltf, const tinygltf::Value& steer,
                                EngineMaterial& material) {
    if (!steer.IsObject()) return;
    auto values = material.imported;
    VisitMaterialExtensions(values, [&](const char* key, auto& field) {
        const auto& input = steer.Get(key);
        using T = std::decay_t<decltype(field)>;
        if constexpr (std::is_same_v<T, glm::vec3>) field = unitColor(input, field);
        else if constexpr (std::is_same_v<T, bool>) {
            if (input.IsBool()) field = input.Get<bool>();
        } else if constexpr (std::is_same_v<T, int>) {
            if (input.IsInt()) field = input.GetNumberAsInt();
        } else field = materialNumber(input, field);
    });
    // Keep invalid optional extras from corrupting the standard material.
    if (values.Valid()) {
        material.imported = values;
        material.heightTexture = extensionMapIndex(gltf, steer.Get("heightTexture"));
    }
}

static void loadMaterialProperties(const tinygltf::Model& gltf, const tinygltf::Material& mat,
                                   EngineMaterial& material) {
    auto& values = material.imported;
    values.normalScale = materialNumber(mat.normalTexture.scale, 1.f);
    values.occlusionStrength = std::clamp(materialNumber(mat.occlusionTexture.strength, 1.f), 0.f, 1.f);
    const auto extension = [&](const char* name) -> const tinygltf::Value* {
        const auto it = mat.extensions.find(name);
        return it != mat.extensions.end() && it->second.IsObject() ? &it->second : nullptr;
    };
    if (const auto* emission = extension("KHR_materials_emissive_strength"))
        values.emissiveStrength = std::max(0.f, materialNumber(emission->Get("emissiveStrength"), 1.f));
    if (const auto* refraction = extension("KHR_materials_ior"))
        values.ior = std::max(1.f, materialNumber(refraction->Get("ior"), 1.5f));
    if (const auto* specular = extension("KHR_materials_specular")) {
        values.specularFactor = std::clamp(materialNumber(specular->Get("specularFactor"), 1.f), 0.f, 1.f);
        const auto& color = specular->Get("specularColorFactor");
        if (color.ArrayLen() == 3) {
            for (int i = 0; i < 3; ++i)
                values.specularColorFactor[i] = std::max(0.f, materialNumber(color.Get(i), 1.f));
        }
        material.specularTexture = extensionMapIndex(gltf, specular->Get("specularTexture"));
        material.specularColorTexture = extensionMapIndex(gltf, specular->Get("specularColorTexture"));
    }
    if (const auto* coat = extension("KHR_materials_clearcoat")) {
        values.clearcoatFactor = unitFactor(coat->Get("clearcoatFactor"));
        values.clearcoatRoughness = unitFactor(coat->Get("clearcoatRoughnessFactor"));
        material.clearcoatTexture = extensionMapIndex(gltf, coat->Get("clearcoatTexture"));
        material.clearcoatRoughnessTexture = extensionMapIndex(gltf, coat->Get("clearcoatRoughnessTexture"));
        const auto& normal = coat->Get("clearcoatNormalTexture");
        material.clearcoatNormalTexture = extensionMapIndex(gltf, normal);
        if (normal.IsObject()) values.clearcoatNormalScale = materialNumber(normal.Get("scale"), 1.f);
    }
    if (const auto* sheen = extension("KHR_materials_sheen")) {
        values.sheenColor = unitColor(sheen->Get("sheenColorFactor"), values.sheenColor);
        values.sheenRoughness = unitFactor(sheen->Get("sheenRoughnessFactor"));
        material.sheenColorTexture = extensionMapIndex(gltf, sheen->Get("sheenColorTexture"));
        material.sheenRoughnessTexture = extensionMapIndex(gltf, sheen->Get("sheenRoughnessTexture"));
    }
    if (const auto* anisotropy = extension("KHR_materials_anisotropy")) {
        values.anisotropyStrength = unitFactor(anisotropy->Get("anisotropyStrength"));
        values.anisotropyRotation = materialNumber(anisotropy->Get("anisotropyRotation"), 0.f);
        material.anisotropyTexture = extensionMapIndex(gltf, anisotropy->Get("anisotropyTexture"));
    }
    if (const auto* diffuse = extension("KHR_materials_diffuse_transmission")) {
        values.diffuseTransmissionFactor = unitFactor(diffuse->Get("diffuseTransmissionFactor"));
        values.diffuseTransmissionColor = unitColor(diffuse->Get("diffuseTransmissionColorFactor"), values.diffuseTransmissionColor);
        material.diffuseTransmissionTexture = extensionMapIndex(gltf, diffuse->Get("diffuseTransmissionTexture"));
        material.diffuseTransmissionColorTexture = extensionMapIndex(gltf, diffuse->Get("diffuseTransmissionColorTexture"));
    }
    if (const auto* transmission = extension("KHR_materials_transmission")) {
        values.transmissionFactor = unitFactor(transmission->Get("transmissionFactor"));
        material.transmissionTexture = extensionMapIndex(gltf, transmission->Get("transmissionTexture"));
    }
    if (const auto* volume = extension("KHR_materials_volume")) {
        values.thickness = std::max(0.f, materialNumber(volume->Get("thicknessFactor"), 0.f));
        values.attenuationDistance = std::max(0.f, materialNumber(volume->Get("attenuationDistance"), 0.f));
        values.attenuationColor = unitColor(volume->Get("attenuationColor"), values.attenuationColor);
        material.thicknessTexture = extensionMapIndex(gltf, volume->Get("thicknessTexture"));
    }
    if (const auto* film = extension("KHR_materials_iridescence")) {
        values.iridescenceFactor = unitFactor(film->Get("iridescenceFactor"));
        values.iridescenceIor = std::max(1.f, materialNumber(film->Get("iridescenceIor"), values.iridescenceIor));
        values.iridescenceThicknessMin = std::max(0.f,
            materialNumber(film->Get("iridescenceThicknessMinimum"), values.iridescenceThicknessMin));
        values.iridescenceThicknessMax = std::max(values.iridescenceThicknessMin,
            materialNumber(film->Get("iridescenceThicknessMaximum"), values.iridescenceThicknessMax));
        material.iridescenceTexture = extensionMapIndex(gltf, film->Get("iridescenceTexture"));
        material.iridescenceThicknessTexture = extensionMapIndex(gltf, film->Get("iridescenceThicknessTexture"));
    }
    if (mat.extras.Has("steer")) loadSteerProperties(gltf, mat.extras.Get("steer"), material);
}

static std::vector<EngineMaterial> loadMaterials(const tinygltf::Model& gltf)
{
    std::vector<EngineMaterial> out;
    out.reserve(gltf.materials.size());

    for (auto& mat : gltf.materials) {
        EngineMaterial m{};
        auto& pbr = mat.pbrMetallicRoughness;

        // 1. Base Color Texture & Factor
        m.baseColorTexture = texIndex(gltf, pbr.baseColorTexture.index);

        if (pbr.baseColorFactor.size() == 4) {
            m.baseColorFactor = glm::vec4(
                static_cast<float>(pbr.baseColorFactor[0]),
                static_cast<float>(pbr.baseColorFactor[1]),
                static_cast<float>(pbr.baseColorFactor[2]),
                static_cast<float>(pbr.baseColorFactor[3])
            );
        }
        else {
            m.baseColorFactor = glm::vec4(1.0f);
        }

        // 2. Metallic & Roughness (ORM Map)
        m.metalRoughTexture = texIndex(gltf, pbr.metallicRoughnessTexture.index);
        m.metallicFactor = static_cast<float>(pbr.metallicFactor);
        m.roughnessFactor = static_cast<float>(pbr.roughnessFactor);

        // 3. Normal Texture
        m.normalTexture = texIndex(gltf, mat.normalTexture.index);

        // 4. Occlusion Texture
        m.occlusionTexture = texIndex(gltf, mat.occlusionTexture.index);

        // 5. Emissive Texture & Factor
        m.emissiveTexture = texIndex(gltf, mat.emissiveTexture.index);

        if (mat.emissiveFactor.size() == 3) {
            m.emissiveFactor = glm::vec4(
                static_cast<float>(mat.emissiveFactor[0]),
                static_cast<float>(mat.emissiveFactor[1]),
                static_cast<float>(mat.emissiveFactor[2]),
                1.0f
            );
        }
        else {
            m.emissiveFactor = glm::vec4(0.0f);
        }

        // 6. Alpha Masking
        if (mat.alphaMode == "MASK") {
            m.alphaMaskTexture = m.baseColorTexture; // alpha in baseColor.a
            m.alphaCutoff = static_cast<float>(mat.alphaCutoff);
        }
        else if (mat.alphaMode == "BLEND") {
            m.alphaBlend = true;
            m.alphaCutoff = 0.0f;
        }

        loadMaterialProperties(gltf, mat, m);
        m.fromGltf = true;
        m.refractive = m.imported.transmissionFactor > 0.0f;
        out.push_back(m);
    }
    return out;
}

// An sRGB texture still samples alpha linearly. A packed color/roughness
// image can therefore be shared, but e.g. color + height R need two uploads.
enum class ImageRole { CoreColor, CoreData, Alpha, Color, Data };
struct MaterialImage {
    int EngineMaterial::* field;
    ImageRole role;
};
static constexpr MaterialImage kMaterialImages[] = {
    {&EngineMaterial::baseColorTexture, ImageRole::CoreColor},
    {&EngineMaterial::normalTexture, ImageRole::CoreData},
    {&EngineMaterial::metalRoughTexture, ImageRole::CoreData},
    {&EngineMaterial::occlusionTexture, ImageRole::CoreData},
    {&EngineMaterial::emissiveTexture, ImageRole::CoreColor},
    {&EngineMaterial::alphaMaskTexture, ImageRole::Alpha},
    {&EngineMaterial::specularTexture, ImageRole::Alpha},
    {&EngineMaterial::specularColorTexture, ImageRole::Color},
    {&EngineMaterial::clearcoatTexture, ImageRole::Data},
    {&EngineMaterial::clearcoatRoughnessTexture, ImageRole::Data},
    {&EngineMaterial::clearcoatNormalTexture, ImageRole::Data},
    {&EngineMaterial::sheenColorTexture, ImageRole::Color},
    {&EngineMaterial::sheenRoughnessTexture, ImageRole::Alpha},
    {&EngineMaterial::anisotropyTexture, ImageRole::Data},
    {&EngineMaterial::diffuseTransmissionTexture, ImageRole::Alpha},
    {&EngineMaterial::diffuseTransmissionColorTexture, ImageRole::Color},
    {&EngineMaterial::heightTexture, ImageRole::Data},
    {&EngineMaterial::transmissionTexture, ImageRole::Data},
    {&EngineMaterial::thicknessTexture, ImageRole::Data},
    {&EngineMaterial::iridescenceTexture, ImageRole::Data},
    {&EngineMaterial::iridescenceThicknessTexture, ImageRole::Data}
};

static bool loadsPrimitive(const tinygltf::Primitive& primitive) {
    return primitive.mode == TINYGLTF_MODE_TRIANGLES && primitive.attributes.contains("POSITION");
}

static size_t primitiveMaterial(const tinygltf::Primitive& primitive) {
    return primitive.material < 0 ? 0 : static_cast<size_t>(primitive.material);
}

struct ImageUsage {
    bool legacyColor = false;
    bool legacyData = false;
    bool extensionColor = false;
    bool extensionData = false;
};
using MaterialImageUsage = std::unordered_map<int, ImageUsage>;

static MaterialImageUsage collectImageUsage(
    const tinygltf::Model& gltf, const std::vector<EngineMaterial>& materials)
{
    std::vector<bool> usedMaterials(materials.size());
    for (const auto& mesh : gltf.meshes) {
        for (const auto& primitive : mesh.primitives) {
            const auto index = primitiveMaterial(primitive);
            if (index < materials.size() && loadsPrimitive(primitive)) usedMaterials[index] = true;
        }
    }

    MaterialImageUsage usage;
    for (size_t i = 0; i < materials.size(); ++i) {
        if (!usedMaterials[i]) continue;
        for (const auto slot : kMaterialImages) {
            const int source = materials[i].*slot.field;
            if (source < 0) continue;
            auto& use = usage[source];
            if (slot.role == ImageRole::CoreData) use.legacyData = true;
            if (slot.role == ImageRole::Color) use.extensionColor = true;
            if (slot.role == ImageRole::Data) use.extensionData = true;
        }
    }
    // Preserve the existing color space choice when a decoded image is also
    // referenced by a color slot, even if another texture aliases that source.
    for (const auto& material : materials) {
        for (const int source : {material.baseColorTexture, material.emissiveTexture}) {
            if (auto entry = usage.find(source); entry != usage.end())
                entry->second.legacyColor = true;
        }
    }
    return usage;
}

static void loadTextures(tinygltf::Model& gltf, const MaterialImageUsage& usage, EngineModel& model)
{
    struct ImageIndices { int primary = -1; int color = -1; int data = -1; };
    std::vector<ImageIndices> remap(gltf.images.size());
    model.textures.reserve(std::min(usage.size(), gltf.images.size()));
    for (size_t source = 0; source < gltf.images.size(); ++source) {
        auto& image = gltf.images[source];
        const auto entry = usage.find(static_cast<int>(source));
        if (entry == usage.end() || image.image.empty()) continue;

        // Preserve the legacy interpretation if color aliases a core data
        // slot. Extensions always get the color space defined for their role.
        const auto& use = entry->second;
        auto& indices = remap[source];
        const bool srgb = use.legacyColor || (use.extensionColor && !use.legacyData);
        if (srgb ? use.extensionData : use.extensionColor) {
            (srgb ? indices.data : indices.color) = static_cast<int>(model.textures.size());
            model.textures.push_back({image.image, image.width, image.height,
                srgb ? ETextureSpace::unorm : ETextureSpace::srgb, image.name});
        }
        indices.primary = static_cast<int>(model.textures.size());
        (srgb ? indices.color : indices.data) = indices.primary;
        model.textures.push_back({std::move(image.image), image.width, image.height,
            srgb ? ETextureSpace::srgb : ETextureSpace::unorm, std::move(image.name)});
    }
    for (auto& material : model.materials) {
        for (const auto slot : kMaterialImages) {
            int& source = material.*slot.field;
            const auto mapped = source >= 0 && static_cast<size_t>(source) < remap.size()
                ? remap[source] : ImageIndices{};
            if (slot.role == ImageRole::Color) source = mapped.color;
            else if (slot.role == ImageRole::Data) source = mapped.data;
            else source = mapped.primary;
        }
    }
}

static std::vector<EngineMesh> loadMeshes(
    const tinygltf::Model& gltf,
    std::vector<std::vector<uint32_t>>& meshMap)
{
    std::vector<EngineMesh> out;
    meshMap.resize(gltf.meshes.size());

    for (size_t i = 0; i < gltf.meshes.size(); ++i) {
        auto& gltfMesh = gltf.meshes[i];

        for (auto& prim : gltfMesh.primitives) {
            if (!loadsPrimitive(prim)) continue;

            EngineMesh mesh;

            mesh.materialIndex = static_cast<uint32_t>(primitiveMaterial(prim));

            // POSITION
            auto posIt = prim.attributes.find("POSITION");

            {
                auto& acc = gltf.accessors[posIt->second];
                auto* data = accessorPtr(gltf, acc);
                size_t stride = accessorStride(gltf, acc);
                mesh.positions.resize(acc.count);
                for (size_t k = 0; k < acc.count; ++k)
                    mesh.positions[k] = *reinterpret_cast<const glm::vec3*>(data + k * stride);
            }

            // NORMAL
            auto normIt = prim.attributes.find("NORMAL");
            if (normIt != prim.attributes.end()) {
                auto& acc = gltf.accessors[normIt->second];
                auto* data = accessorPtr(gltf, acc);
                size_t stride = accessorStride(gltf, acc);
                mesh.normals.resize(acc.count);
                for (size_t k = 0; k < acc.count; ++k)
                    mesh.normals[k] = *reinterpret_cast<const glm::vec3*>(data + k * stride);
            }
            else {
                mesh.normals.assign(mesh.positions.size(), glm::vec3(0.f, 1.f, 0.f));
            }

            // TEXCOORD_0
            auto uvIt = prim.attributes.find("TEXCOORD_0");
            if (uvIt != prim.attributes.end()) {
                auto& acc = gltf.accessors[uvIt->second];
                auto* data = accessorPtr(gltf, acc);
                size_t stride = accessorStride(gltf, acc);
                mesh.texcoords.resize(acc.count);
                for (size_t k = 0; k < acc.count; ++k)
                    mesh.texcoords[k] = *reinterpret_cast<const glm::vec2*>(data + k * stride);
            }
            else {
                mesh.texcoords.assign(mesh.positions.size(), glm::vec2(0.f));
            }

            // INDICES
            if (prim.indices >= 0) {
                auto& acc = gltf.accessors[prim.indices];
                auto* data = accessorPtr(gltf, acc);
                mesh.indices.reserve(acc.count);
                for (size_t k = 0; k < acc.count; ++k) {
                    uint32_t idx = 0;
                    switch (acc.componentType) {
                    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
                        idx = reinterpret_cast<const uint32_t*>(data)[k]; break;
                    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
                        idx = reinterpret_cast<const uint16_t*>(data)[k]; break;
                    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
                        idx = reinterpret_cast<const uint8_t*>(data)[k];  break;
                    }
                    mesh.indices.push_back(idx);
                }
            }

            // JOINTS_0 (bone indices per vertex, up to 4)
            auto jointsIt = prim.attributes.find("JOINTS_0");
            if (jointsIt != prim.attributes.end()) {
                auto& acc = gltf.accessors[jointsIt->second];
                auto* data = accessorPtr(gltf, acc);
                size_t stride = accessorStride(gltf, acc);
                mesh.jointIndices.resize(acc.count, glm::uvec4(0));
                for (size_t k = 0; k < acc.count; ++k) {
                    const uint8_t* src = data + k * stride;
                    if (acc.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE) {
                        mesh.jointIndices[k] = glm::uvec4(src[0], src[1], src[2], src[3]);
                    } else if (acc.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) {
                        auto* s = reinterpret_cast<const uint16_t*>(src);
                        mesh.jointIndices[k] = glm::uvec4(s[0], s[1], s[2], s[3]);
                    }
                }
            }

            // WEIGHTS_0 (influence weights per vertex, sum to 1.0)
            auto weightsIt = prim.attributes.find("WEIGHTS_0");
            if (weightsIt != prim.attributes.end()) {
                auto& acc = gltf.accessors[weightsIt->second];
                auto* data = accessorPtr(gltf, acc);
                size_t stride = accessorStride(gltf, acc);
                mesh.jointWeights.resize(acc.count, glm::vec4(0.0f));
                for (size_t k = 0; k < acc.count; ++k) {
                    const uint8_t* src = data + k * stride;
                    if (acc.componentType == TINYGLTF_COMPONENT_TYPE_FLOAT) {
                        mesh.jointWeights[k] = *reinterpret_cast<const glm::vec4*>(src);
                    } else if (acc.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE) {
                        mesh.jointWeights[k] = glm::vec4(src[0], src[1], src[2], src[3]) / 255.0f;
                    } else if (acc.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) {
                        auto* s = reinterpret_cast<const uint16_t*>(src);
                        mesh.jointWeights[k] = glm::vec4(s[0], s[1], s[2], s[3]) / 65535.0f;
                    }
                }
            }

            if (!mesh.jointIndices.empty() && !mesh.jointWeights.empty())
                mesh.isSkinned = true;

            // Frustum culling AABB
            if (!mesh.positions.empty()) {
                mesh.localAabbMin = mesh.positions[0];
                mesh.localAabbMax = mesh.positions[0];
                for (const glm::vec3& position : mesh.positions) {
                    mesh.localAabbMin = glm::min(mesh.localAabbMin, position);
                    mesh.localAabbMax = glm::max(mesh.localAabbMax, position);
                }
            }

            meshMap[i].push_back(static_cast<uint32_t>(out.size()));
            out.push_back(std::move(mesh));
        }
    }
    return out;
}

// Forward declaration (defined later in this file)
static glm::mat4 getNodeTransform(const tinygltf::Node& node);

// Build the flat node array with parent indices and default local transforms
static std::vector<EngineNode> loadNodes(const tinygltf::Model& gltf)
{
    std::vector<EngineNode> nodes(gltf.nodes.size());

    // First pass: set default local transforms
    for (size_t i = 0; i < gltf.nodes.size(); ++i) {
        nodes[i].name = gltf.nodes[i].name;
        nodes[i].localTransform = getNodeTransform(gltf.nodes[i]);
        nodes[i].parentIndex = -1;
    }

    // Second pass: assign parent indices from children lists
    for (size_t i = 0; i < gltf.nodes.size(); ++i) {
        for (int child : gltf.nodes[i].children) {
            if (child >= 0 && child < (int)nodes.size())
                nodes[child].parentIndex = (int)i;
        }
    }

    return nodes;
}

// Load skin data (joint lists and inverse bind matrices)
static std::vector<EngineSkin> loadSkins(const tinygltf::Model& gltf)
{
    std::vector<EngineSkin> skins;
    skins.reserve(gltf.skins.size());

    for (auto& gltfSkin : gltf.skins) {
        EngineSkin skin;
        skin.skeletonRoot = gltfSkin.skeleton;
        skin.joints = gltfSkin.joints;

        // Load inverse bind matrices
        if (gltfSkin.inverseBindMatrices >= 0) {
            auto& acc = gltf.accessors[gltfSkin.inverseBindMatrices];
            auto* data = accessorPtr(gltf, acc);
            size_t stride = accessorStride(gltf, acc);
            skin.inverseBindMatrices.resize(acc.count, glm::mat4(1.0f));
            for (size_t k = 0; k < acc.count; ++k)
                skin.inverseBindMatrices[k] = *reinterpret_cast<const glm::mat4*>(data + k * stride);
        } else {
            // Default: identity matrices for each joint
            skin.inverseBindMatrices.resize(skin.joints.size(), glm::mat4(1.0f));
        }

        skins.push_back(std::move(skin));
    }
    return skins;
}

// Load animation clips
static std::vector<EngineAnimation> loadAnimations(const tinygltf::Model& gltf)
{
    std::vector<EngineAnimation> animations;
    animations.reserve(gltf.animations.size());

    for (auto& gltfAnim : gltf.animations) {
        EngineAnimation anim;
        anim.name = gltfAnim.name;

        // Load samplers
        for (auto& gltfSampler : gltfAnim.samplers) {
            EngineAnimSampler sampler;

            // Interpolation mode
            if (gltfSampler.interpolation == "STEP")
                sampler.interp = 1;
            else
                sampler.interp = 0; // LINEAR (default)

            // Input: timestamps
            if (gltfSampler.input >= 0) {
                auto& acc = gltf.accessors[gltfSampler.input];
                auto* data = accessorPtr(gltf, acc);
                size_t stride = accessorStride(gltf, acc);
                sampler.times.resize(acc.count);
                for (size_t k = 0; k < acc.count; ++k)
                    sampler.times[k] = *reinterpret_cast<const float*>(data + k * stride);
                if (!sampler.times.empty())
                    anim.duration = glm::max(anim.duration, sampler.times.back());
            }

            // Output: TRS values
            if (gltfSampler.output >= 0) {
                auto& acc = gltf.accessors[gltfSampler.output];
                auto* data = accessorPtr(gltf, acc);
                size_t stride = accessorStride(gltf, acc);
                sampler.values.resize(acc.count, glm::vec4(0.0f));
                for (size_t k = 0; k < acc.count; ++k) {
                    const float* src = reinterpret_cast<const float*>(data + k * stride);
                    if (acc.type == TINYGLTF_TYPE_VEC3) {
                        sampler.values[k] = glm::vec4(src[0], src[1], src[2], 0.0f);
                    } else if (acc.type == TINYGLTF_TYPE_VEC4) {
                        sampler.values[k] = glm::vec4(src[0], src[1], src[2], src[3]);
                    }
                }
            }

            anim.samplers.push_back(std::move(sampler));
        }

        // Load channels
        for (auto& gltfChan : gltfAnim.channels) {
            EngineAnimChannel chan;
            chan.samplerIndex = gltfChan.sampler;
            chan.nodeIndex    = gltfChan.target_node;
            const std::string& path = gltfChan.target_path;
            if      (path == "translation") chan.path = 0;
            else if (path == "rotation")    chan.path = 1;
            else if (path == "scale")       chan.path = 2;
            else continue; // skip unknown paths (e.g., "weights" for morph targets)
            anim.channels.push_back(chan);
        }

        animations.push_back(std::move(anim));
    }
    return animations;
}


static glm::mat4 getNodeTransform(const tinygltf::Node& node) {
    if (node.matrix.size() == 16) {
        return glm::make_mat4(node.matrix.data());
    }
    else {
      
        glm::mat4 translation = glm::mat4(1.0f);
        glm::mat4 rotation = glm::mat4(1.0f);
        glm::mat4 scale = glm::mat4(1.0f);

        if (node.translation.size() == 3) {
            translation = glm::translate(glm::mat4(1.0f),
                glm::vec3(node.translation[0], node.translation[1], node.translation[2]));
        }
        if (node.rotation.size() == 4) {
            glm::quat q = glm::make_quat(node.rotation.data());
            rotation = glm::mat4(q);
        }
        if (node.scale.size() == 3) {
            scale = glm::scale(glm::mat4(1.0f),
                glm::vec3(node.scale[0], node.scale[1], node.scale[2]));
        }
        return translation * rotation * scale;
    }
}


static void processNode(
    const tinygltf::Model& gltf,
    int nodeIdx,
    const glm::mat4& parentMatrix,
    const std::vector<std::vector<uint32_t>>& meshMap,
    std::vector<EngineInstance>& outInstances,
    std::map<std::string, glm::mat4>& namedTransforms)
{
    if (nodeIdx < 0 || nodeIdx >= (int)gltf.nodes.size()) return;
    const tinygltf::Node& node = gltf.nodes[nodeIdx];

    glm::mat4 localMatrix  = getNodeTransform(node);
    glm::mat4 globalMatrix = parentMatrix * localMatrix;

    // Record transform for every named node (including empty/anchor nodes with no mesh)
    if (!node.name.empty())
        namedTransforms[node.name] = globalMatrix;

    if (node.mesh >= 0 && node.mesh < (int)meshMap.size()) {
        const auto& engineMeshIndices = meshMap[node.mesh];
        for (uint32_t meshIndex : engineMeshIndices) {
            EngineInstance instance;
            instance.meshIndex  = meshIndex;
            instance.transform  = globalMatrix;
            instance.name       = node.name.empty() ? ("Node_" + std::to_string(nodeIdx)) : node.name;
            instance.skinIndex  = node.skin;   // -1 if no skin
            instance.nodeIndex  = nodeIdx;
            outInstances.push_back(instance);
        }
    }

    for (int childIdx : node.children) {
        processNode(gltf, childIdx, globalMatrix, meshMap, outInstances, namedTransforms);
    }
}



EngineModel load_engine_model_glb(const char* path)
{
    tinygltf::Model    gltf;
    tinygltf::TinyGLTF loader;
    std::string err, warn;
    EngineModel model;
    std::optional<MaterialImageUsage> usage;
    const auto imageUsage = [&](const tinygltf::Model& source) -> const MaterialImageUsage& {
        if (!usage) {
            model.materials = loadMaterials(source);
            usage = collectImageUsage(source, model.materials);
        }
        return *usage;
    };
    loader.SetImageLoadFilter([&](const tinygltf::Model& source, int imageIndex) {
        return imageUsage(source).contains(imageIndex);
    });

    // Custom image loader: tries STB first; falls back to a 1×1 white pixel
    // for unsupported formats (WebP, KTX2, …) so the engine never hard-crashes
    // on an exotic texture encoding.
    loader.SetImageLoader(
        [](tinygltf::Image* image, const int /*idx*/,
           std::string* /*err*/, std::string* /*warn*/,
           int /*reqW*/, int /*reqH*/,
           const unsigned char* bytes, int size, void* /*user*/) -> bool
        {
            int w = 0, h = 0, comp = 0;
            const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> data(
                stbi_load_from_memory(bytes, size, &w, &h, &comp, 4), stbi_image_free);
            if (data) {
                image->width      = w;
                image->height     = h;
                image->component  = 4;
                image->bits       = 8;
                image->pixel_type = TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE;
                image->image.assign(data.get(), data.get() + static_cast<size_t>(w) * h * 4);
                return true;
            }
            // Unsupported format (WebP, KTX2 …) – use 1×1 white placeholder
            fprintf(stderr, "[tinygltf] Unsupported image format '%s', using white fallback.\n",
                    image->name.c_str());
            image->width      = 1;
            image->height     = 1;
            image->component  = 4;
            image->bits       = 8;
            image->pixel_type = TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE;
            image->image      = { 255, 255, 255, 255 };
            return true;
        },
        nullptr);

    // --- 根据文件扩展名选择加载方式 ---
    std::string filePath(path);
    bool ret = false;

    if (filePath.length() >= 5 && filePath.substr(filePath.length() - 5) == ".gltf") {
        ret = loader.LoadASCIIFromFile(&gltf, &err, &warn, path);
    }
    else {
        ret = loader.LoadBinaryFromFile(&gltf, &err, &warn, path);
    }

    if (!ret)
        throw std::runtime_error(std::string("tinygltf failed to load ") + path + ": " + err);

    if (!warn.empty())
        fprintf(stderr, "[tinygltf warn] %s\n", warn.c_str());
    // 1. Pack selected textures and remap material slots before renderer upload.
    loadTextures(gltf, imageUsage(gltf), model);

    std::vector<std::vector<uint32_t>> meshMap;
    model.meshes = loadMeshes(gltf, meshMap);

    // 2. Node hierarchy (needed for animation joint-matrix computation)
    model.nodes = loadNodes(gltf);

    // 3. Skins and animations
    model.skins      = loadSkins(gltf);
    model.animations = loadAnimations(gltf);

    // 4. Build scene instances from node graph
    if (!gltf.scenes.empty()) {
        int sceneIdx = gltf.defaultScene > -1 ? gltf.defaultScene : 0;
        for (int nodeIdx : gltf.scenes[sceneIdx].nodes)
            processNode(gltf, nodeIdx, glm::mat4(1.0f), meshMap, model.scenes, model.namedTransforms);
    }
    else {
        for (size_t i = 0; i < model.meshes.size(); ++i) {
            EngineInstance inst;
            inst.meshIndex = static_cast<uint32_t>(i);
            inst.transform = glm::mat4(1.0f);
            inst.name      = "Fallback_Mesh_" + std::to_string(i);
            model.scenes.push_back(inst);
        }
    }

    return model;
}
