#include "Runtime/Project/ProjectDescriptor.hpp"
#include "Runtime/Renderer/RenderUtilities/MaterialTable.hpp"
#include "Runtime/Renderer/RenderUtilities/Transparency.hpp"
#include "Runtime/Scene/model_loader/engine_model.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {
void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

Json ReadJson(const fs::path& file) {
    std::ifstream stream(file);
    Require(static_cast<bool>(stream), "Cannot read " + engine::ProjectPathText(file));
    return Json::parse(stream);
}

struct CurrentDirectory {
    fs::path previous = fs::current_path();
    explicit CurrentDirectory(const fs::path& directory) { fs::current_path(directory); }
    ~CurrentDirectory() { std::error_code ignored; fs::current_path(previous, ignored); }
};

struct Fixture {
    fs::path base;
    fs::path root;

    explicit Fixture(const fs::path& diagnostics) {
        fs::create_directories(diagnostics / "fixtures");
        base = fs::canonical(diagnostics / "fixtures");
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt != 100; ++attempt) {
            const auto candidate = base / ("sponza-" + std::to_string(stamp) + "-" + std::to_string(attempt));
            if (fs::create_directory(candidate)) { root = candidate; break; }
        }
        Require(!root.empty(), "Cannot create a unique Sponza fixture");
        fs::create_directory(root / "unrelated caller");
    }

    ~Fixture() {
        std::error_code ignored;
        const auto resolved = fs::weakly_canonical(root, ignored);
        if (!ignored && !root.empty() && resolved.parent_path() == base &&
            resolved.filename().string().starts_with("sponza-"))
            fs::remove_all(resolved, ignored);
    }
};

void CheckSharedMaterialDraws(const std::vector<EngineMaterial>& materials) {
    engine::MaterialTable table(materials);
    std::vector<RenderBatch> draws(2);
    draws[0].materialIndex = draws[1].materialIndex = 0;
    draws[0].entityId = 1;
    draws[1].entityId = 2;
    table.Resolve(draws);
    Require(table.Slots().empty() && &table.Materials() == &materials &&
        draws[0].materialIndex == 0 && draws[1].materialIndex == 0 &&
        !draws[0].materialInstance && !draws[1].materialInstance,
        "Shared glTF draws must retain their source index without creating per-entity overrides");
    Require(engine::IsBlendMaterial(0, table.Materials()),
        "Shared transmission must reach the transparent pass even when alphaMode is MASK");

    draws[0].materialInstance = MakeMaterialInstance(materials[0]);
    draws[0].materialInstance->properties.transmissionFactor = 0;
    auto secondView = draws;
    table.Resolve(draws);
    table.Resolve(secondView);
    const auto edited = draws[0].materialIndex;
    Require(table.Slots().size() == 1 && table.Slots()[0].source == 0 &&
        table.Materials().size() == materials.size() + 1 && edited == materials.size() &&
        secondView[0].materialIndex == edited && draws[1].materialIndex == 0 && secondView[1].materialIndex == 0,
        "An edited entity needs one override across views and must leave its sibling shared");
    Require(!table.Materials().at(edited).refractive && !engine::IsBlendMaterial(edited, table.Materials()) &&
        table.Materials()[0].refractive && materials[0].refractive && !materials[0].alphaBlend,
        "Disabling transmission must restore the original alpha mode only for the edited entity");
}

void CheckMaterialTextureSelection(const fs::path& directory) {
    // A one-pixel RGBA PNG with known content.
    constexpr std::array<uint8_t, 70> png{
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
        0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00,
        0x0D, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0x10, 0x0C, 0xDD, 0xDD,
        0x00, 0x00, 0x03, 0x3E, 0x01, 0xA2, 0x89, 0xF6, 0x39, 0xF2, 0x00, 0x00,
        0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
    {
        std::ofstream image(directory / "external image.png", std::ios::binary);
        image.write(reinterpret_cast<const char*>(png.data()), png.size());
        Require(static_cast<bool>(image), "Could not write the external test PNG");
    }
    {
        constexpr float positions[]{0, 0, 0, 1, 0, 0, 0, 1, 0};
        constexpr uint16_t indicesAndPadding[]{0, 1, 2, 0};
        constexpr char paddingAndInvalidImage[6]{};
        std::ofstream buffer(directory / "model.bin", std::ios::binary);
        buffer.write(reinterpret_cast<const char*>(positions), sizeof positions);
        buffer.write(reinterpret_cast<const char*>(indicesAndPadding), sizeof indicesAndPadding);
        buffer.write(reinterpret_cast<const char*>(png.data()), png.size());
        buffer.write(paddingAndInvalidImage, sizeof paddingAndInvalidImage);
        Require(static_cast<bool>(buffer), "Could not write triangle and image buffer");
    }
    const auto path = directory / "texture-selection.gltf";
    {
        std::ofstream file(path);
        file << R"({
          "asset":{"version":"2.0"},
          "extensionsUsed":["KHR_materials_specular","KHR_materials_ior","KHR_materials_emissive_strength","KHR_texture_transform"],
          "buffers":[{"uri":"model.bin","byteLength":120}],
          "bufferViews":[
            {"buffer":0,"byteLength":36,"target":34962},
            {"buffer":0,"byteOffset":36,"byteLength":6,"target":34963},
            {"buffer":0,"byteOffset":44,"byteLength":70},
            {"buffer":0,"byteOffset":116,"byteLength":4}
          ],
          "accessors":[
            {"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
            {"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}
          ],
          "images":[
            {"name":"Specular","uri":"data:image/png;base64,"},
            {"name":"External","uri":"external%20image.png"},
            {"name":"Buffer view","bufferView":2,"mimeType":"image/png"},
            {"name":"Invalid PNG","bufferView":3,"mimeType":"image/png"},
            {"name":"Data URI","uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGMQDN3dAAADPgGiifY58gAAAABJRU5ErkJggg=="},
            {"name":"Missing normal","uri":"missing.png"},
            {"name":"Points only","uri":"data:image/png;base64,"},
            {"name":"Unused external","uri":"unused.png"},
            {"name":"Specular weight","bufferView":2,"mimeType":"image/png"},
            {"name":"Specular color","uri":"external%20image.png"}
          ],
          "textures":[{"source":0},{"source":2},{"source":1},{"source":1},{"source":5},
                      {"source":3},{"source":4},{"source":6},{"source":7},{"source":8},{"source":9}],
          "materials":[
            {"pbrMetallicRoughness":{"baseColorTexture":{"index":2},"metallicRoughnessTexture":{"index":1}},
             "normalTexture":{"index":3,"scale":0.5},"occlusionTexture":{"index":1,"strength":0.25},
             "emissiveTexture":{"index":6},"emissiveFactor":[1,0.5,0],"alphaMode":"MASK",
             "extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":3},
               "KHR_materials_ior":{"ior":1.75},
               "KHR_materials_specular":{"specularFactor":0.5,"specularColorFactor":[2,1,0.25],
                 "specularTexture":{"index":9},"specularColorTexture":{"index":10}}}},
            {"normalTexture":{"index":4},"emissiveTexture":{"index":5}},
            {"pbrMetallicRoughness":{"baseColorTexture":{"index":7}},
             "extensions":{"KHR_materials_specular":{"specularTexture":{"index":0}}}}
          ],
          "meshes":[
            {"primitives":[{"attributes":{"POSITION":0},"indices":1},
                           {"attributes":{"POSITION":0},"indices":1,"material":1}]},
            {"primitives":[{"attributes":{"POSITION":0},"mode":0,"material":2}]}
          ],
          "nodes":[{"mesh":0},{"mesh":1}],"scenes":[{"nodes":[0,1]}],"scene":0
        })";
        Require(static_cast<bool>(file), "Could not write texture selection glTF");
    }
    const auto model = load_engine_model_glb(engine::ProjectPathText(path).c_str());
    Require(model.materials.size() == 3 && model.meshes.size() == 2 && model.scenes.size() == 2,
        "Texture selection must preserve material and triangle geometry indices");
    Require(model.meshes[0].materialIndex == 0 && model.meshes[1].materialIndex == 1,
        "An implicit primitive material must use engine material zero");
    Require(model.textures.size() == 6, "Only decoded images in supported, used slots should survive");
    const auto& masked = model.materials[0];
    Require(masked.baseColorTexture == 0 && masked.alphaMaskTexture == 0 && masked.normalTexture == 0 &&
        masked.metalRoughTexture == 1 && masked.occlusionTexture == 1 && masked.emissiveTexture == 3,
        "Core material slots, shared image aliases and alpha mask must remap together");
    Require(model.materials[1].normalTexture == -1 && model.materials[1].emissiveTexture == 2 &&
        model.materials[2].baseColorTexture == -1 && model.materials[2].specularTexture == -1,
        "Missing or unused images must select the material default");
    Require(masked.specularTexture == 4 && masked.specularColorTexture == 5,
        "Specular-only references must survive image filtering and index compaction");
    const auto& p = masked.imported;
    Require(p.Valid() && p.useSpecularTextures && p.normalScale == 0.5f && p.occlusionStrength == 0.25f &&
        p.emissiveStrength == 3 && p.ior == 1.75f && p.specularFactor == 0.5f &&
        p.specularColorFactor == glm::vec3(2, 1, 0.25f) && masked.emissiveFactor == glm::vec4(1, 0.5f, 0, 1),
        "glTF parameters must be imported separately from the unscaled emissive color");
    const auto& defaults = model.materials[1].imported;
    const auto legacy = MakeMaterialInstance(masked, false).properties;
    Require(defaults.normalScale == 1 && defaults.emissiveStrength == 1 && defaults.occlusionStrength == 1 &&
        defaults.ior == 1.5f && defaults.specularFactor == 1 && defaults.specularColorFactor == glm::vec3(1) &&
        model.materials[1].fromGltf && MakeMaterialInstance(model.materials[1]).properties == defaults &&
        MakeMaterialInstance(model.materials[1]).emissiveFactor == glm::vec3(0),
        "Missing glTF factors must retain their defaults, including zero emission with an emissive map");
    Require(masked.fromGltf && MakeMaterialInstance(masked).properties == p &&
        MakeMaterialInstance(masked) == MakeMaterialInstance(masked, true) &&
        MakeMaterialInstance(masked).emissiveFactor == glm::vec3(1, 0.5f, 0),
        "The default glTF edit must preserve imported strengths and unscaled emissive color");
    Require(legacy == MaterialProperties::Legacy() && legacy.normalScale == 2.5f &&
        legacy.emissiveStrength == 5 && !legacy.useSpecularTextures,
        "An explicit legacy edit must preserve the old rendering defaults");
    EngineMaterial procedural{};
    procedural.emissiveFactor = glm::vec4(1);
    Require(!procedural.fromGltf && MakeMaterialInstance(procedural).properties == legacy &&
        MakeMaterialInstance(procedural).emissiveFactor == glm::vec3(0),
        "Procedural materials must keep legacy defaults and stay dark without an emission map");

    const std::vector<uint8_t> originalPixels{0x11, 0x55, 0xBB, 0x80};
    for (const size_t index : {0u, 1u, 3u, 4u, 5u}) {
        const auto& texture = model.textures[index];
        Require(texture.width == 1 && texture.height == 1 && texture.pixels == originalPixels,
            "External, buffer view and data URI images must decode to the same pixels");
        Require(texture.space == (index == 1 || index == 4 ? ETextureSpace::unorm : ETextureSpace::srgb),
            "Compaction must preserve material texture color space");
    }
    const auto& invalid = model.textures[2];
    Require(invalid.width == 1 && invalid.height == 1 && invalid.pixels == std::vector<uint8_t>(4, 255),
        "A referenced image with unsupported contents must keep the white fallback");

    auto document = ReadJson(path);
    const auto reload = [&] {
        std::ofstream(path) << document;
        return load_engine_model_glb(engine::ProjectPathText(path).c_str());
    };
    auto& first = document["materials"][0];
    auto& specular = first["extensions"]["KHR_materials_specular"];
    specular["specularColorTexture"]["index"] = 1; // Also the linear ORM map.
    document["materials"][1]["extensions"]["KHR_materials_specular"] = Json::parse(R"({
        "specularTexture":{"index":10},"specularColorTexture":{"index":10,"texCoord":1,
        "extensions":{"KHR_texture_transform":{"texCoord":0,"scale":[1,1],"offset":[0,0]}}}})");
    const auto aliases = reload();
    const auto& mixed = aliases.materials.at(0);
    const auto& packed = aliases.materials.at(1);
    Require(aliases.textures.size() == 7 &&
        aliases.textures.at(mixed.metalRoughTexture).space == ETextureSpace::unorm &&
        aliases.textures.at(mixed.specularColorTexture).space == ETextureSpace::srgb &&
        packed.specularColorTexture == packed.specularTexture &&
        aliases.textures.at(packed.specularTexture).space == ETextureSpace::srgb,
        "Mixed RGB data needs two color spaces, but linear alpha can share an sRGB image");

    first["normalTexture"]["scale"] = 1e100;
    first["occlusionTexture"]["strength"] = -1;
    first["extensions"]["KHR_materials_ior"]["ior"] = 0;
    first["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"] = -1;
    specular["specularFactor"] = 10;
    specular["specularColorFactor"] = {-2, 2, "bad"};
    specular["specularTexture"] = {{"index", 0}, {"texCoord", 1}};
    specular["specularColorTexture"] = Json::parse(
        R"({"index":0,"extensions":{"KHR_texture_transform":{"scale":[1,2]}}})");
    const auto fallback = reload();
    const auto& safe = fallback.materials.at(0);
    Require(safe.imported.Valid() && safe.imported.ior == 1 && safe.imported.specularFactor == 1 &&
        safe.imported.specularColorFactor == glm::vec3(0, 2, 1) && safe.imported.emissiveStrength == 0 &&
        safe.imported.normalScale == 1 && safe.imported.occlusionStrength == 0 &&
        safe.specularTexture == -1 && safe.specularColorTexture == -1,
        "Invalid values must stay finite and unsupported specular UVs must skip decoding");

    // No base texture references image 0. This image must be decoded solely
    // for the advanced materials. It needs one RGB color and one data view.
    document["images"][0]["uri"] = "external%20image.png";
    first["extensions"] = Json::parse(R"({
        "KHR_materials_clearcoat":{"clearcoatFactor":0.85,"clearcoatRoughnessFactor":0.2,
            "clearcoatTexture":{"index":0},"clearcoatRoughnessTexture":{"index":0},
            "clearcoatNormalTexture":{"index":2,"scale":-0.75}},
        "KHR_materials_sheen":{"sheenColorFactor":[1,0.25,0.5],"sheenRoughnessFactor":0.4,
            "sheenColorTexture":{"index":0},"sheenRoughnessTexture":{"index":0}},
        "KHR_materials_anisotropy":{"anisotropyStrength":0.75,"anisotropyRotation":-1.25,
            "anisotropyTexture":{"index":0}},
        "KHR_materials_diffuse_transmission":{"diffuseTransmissionFactor":0.6,
            "diffuseTransmissionColorFactor":[0.4,0.8,0.1],
            "diffuseTransmissionTexture":{"index":0},"diffuseTransmissionColorTexture":{"index":0}},
        "KHR_materials_transmission":{"transmissionFactor":0.9,"transmissionTexture":{"index":0}},
        "KHR_materials_volume":{"thicknessFactor":0.3,"attenuationColor":[0.95,0.2,0.1],
            "attenuationDistance":2.5,"thicknessTexture":{"index":0}},
        "KHR_materials_iridescence":{"iridescenceFactor":0.8,"iridescenceIor":1.55,
            "iridescenceThicknessMinimum":50,"iridescenceThicknessMaximum":650,
            "iridescenceTexture":{"index":0},"iridescenceThicknessTexture":{"index":0}}
    })");
    auto& steer = first["extras"]["steer"];
    steer = Json::parse(R"({"parallaxScale":0.04,"parallaxSteps":36,"heightSource":0,"heightTexture":{"index":0},
        "subsurfaceFactor":0.7,"subsurfaceRadius":0.04,"subsurfaceColor":[1,0.4,0.3]})");
    const auto layered = reload();
    const auto& layers = layered.materials.at(0);
    const auto& a = layers.imported;
    Require(a.Valid() && a.clearcoatFactor == .85f && a.clearcoatRoughness == .2f && a.clearcoatNormalScale == -.75f &&
        a.sheenColor == glm::vec3(1,.25f,.5f) && a.sheenRoughness == .4f,
        "Clear coat or sheen factors were ignored");
    Require(a.anisotropyStrength == .75f && a.anisotropyRotation == -1.25f &&
        a.diffuseTransmissionFactor == .6f && a.diffuseTransmissionColor == glm::vec3(.4f,.8f,.1f) &&
        a.parallaxScale == .04f && a.parallaxSteps == 36 && a.heightSource == 0,
        "Anisotropy, diffuse transmission or parallax factors were ignored");
    Require(a.transmissionFactor == .9f && a.thickness == .3f && a.attenuationDistance == 2.5f &&
        a.attenuationColor == glm::vec3(.95f,.2f,.1f) && a.subsurfaceFactor == .7f &&
        a.subsurfaceRadius == .04f && a.subsurfaceColor == glm::vec3(1,.4f,.3f) &&
        a.iridescenceFactor == .8f && a.iridescenceIor == 1.55f &&
        a.iridescenceThicknessMin == 50 && a.iridescenceThicknessMax == 650,
        "Glass, volume, scattering or thin-film properties were ignored");
    Require(layers.fromGltf && MakeMaterialInstance(layers).properties == a &&
        MakeMaterialInstance(layers, false).properties == legacy && layers.refractive && !layers.alphaBlend,
        "Imported transmission must enable refraction while preserving the authored alpha mode");
    CheckSharedMaterialDraws(layered.materials);
    const auto dataMap = layers.heightTexture;
    const auto colorMap = layers.sheenColorTexture;
    Require(dataMap >= 0 && colorMap >= 0 && dataMap != colorMap &&
        layered.textures.at(dataMap).space == ETextureSpace::unorm &&
        layered.textures.at(colorMap).space == ETextureSpace::srgb &&
        layered.textures.at(dataMap).pixels == layered.textures.at(colorMap).pixels &&
        layers.clearcoatNormalTexture != layers.baseColorTexture &&
        layered.textures.at(layers.clearcoatNormalTexture).space == ETextureSpace::unorm &&
        layered.textures.at(layers.baseColorTexture).space == ETextureSpace::srgb,
        "Extension RGB and data maps sharing images require independent color spaces");
    Require(layers.sheenRoughnessTexture == colorMap && layers.diffuseTransmissionTexture == colorMap &&
        layers.diffuseTransmissionColorTexture == colorMap && layers.clearcoatTexture == dataMap &&
        layers.clearcoatRoughnessTexture == dataMap && layers.anisotropyTexture == dataMap &&
        layers.transmissionTexture == dataMap && layers.thicknessTexture == dataMap &&
        layers.iridescenceTexture == dataMap && layers.iridescenceThicknessTexture == dataMap,
        "Extension texture remap lost a channel or duplicated a compatible image");

    auto& surface = first["extensions"];
    surface["KHR_materials_volume"].erase("attenuationDistance");
    surface["KHR_materials_iridescence"]["iridescenceThicknessMaximum"] = -1;
    surface["KHR_materials_transmission"]["transmissionTexture"]["texCoord"] = 1;
    surface["KHR_materials_sheen"]["sheenColorTexture"]["extensions"]["KHR_texture_transform"]["rotation"] = .5;
    steer["parallaxSteps"] = 500;
    const auto guarded = reload();
    const auto& rejected = guarded.materials.at(0);
    Require(rejected.imported.Valid() && rejected.imported.attenuationDistance == 0 &&
        rejected.imported.iridescenceThicknessMax == 50 && rejected.transmissionTexture == -1 &&
        rejected.sheenColorTexture == -1 && rejected.imported.parallaxScale == 0 && rejected.heightTexture == -1 &&
        rejected.imported.clearcoatFactor == .85f,
        "Invalid extras, transformed UVs or unordered film bounds compromised the glTF material");
    std::puts("PASS PBR 2-4: seven KHR extensions, extras.steer, all 13 maps, mixed color spaces and fallbacks");

    document["materials"] = Json::parse(R"([
        {"emissiveFactor":[0.5,0.25,0.125],"extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":3.5}}},
        {"emissiveFactor":[1,0,0],"alphaMode":"BLEND","extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":0},
            "KHR_materials_transmission":{"transmissionFactor":0}}},
        {"emissiveFactor":[0,0.25,0]}
    ])");
    document["meshes"][1]["primitives"][0]["mode"] = 4;
    const auto untextured = reload();
    const auto& lamp = untextured.materials.at(0);
    const auto& off = untextured.materials.at(1);
    const auto& plain = untextured.materials.at(2);
    Require(lamp.emissiveTexture == -1 && MakeMaterialInstance(lamp).emissiveFactor == glm::vec3(.5f,.25f,.125f) &&
        MakeMaterialInstance(lamp).properties.emissiveStrength == 3.5f &&
        MakeMaterialInstance(lamp, false).emissiveFactor == glm::vec3(0),
        "Factor-only glTF emission must retain its color and multiplier separately from legacy black");
    Require(MakeMaterialInstance(off).emissiveFactor == glm::vec3(1,0,0) &&
        MakeMaterialInstance(off).properties.emissiveStrength == 0 && off.alphaBlend && !off.refractive &&
        MakeMaterialInstance(plain).emissiveFactor == glm::vec3(0,.25f,0) &&
        MakeMaterialInstance(plain).properties.emissiveStrength == 1,
        "Explicit zero strengths must remain zero and omitted emissive strength must default to one");
}

void CheckPackageFiles(const fs::path& directory) {
    Require(!fs::exists(directory / "Sponza.steer/Assets/Sponza.glb"),
        "The unrelated 2.3 GB Sponza.glb must not be included in the sample project");
    for (const auto& item : fs::recursive_directory_iterator(directory)) {
        Require(!item.is_symlink(), "Project must not depend on a local symbolic link: " + engine::ProjectPathText(item.path()));
        if (item.is_regular_file())
            Require(item.file_size() <= 2147483648ULL,
                "Project contains a file exceeding the LFS upload limit: " + engine::ProjectPathText(item.path()));
    }
    const auto marker = ReadJson(directory / "Sponza.steer/.steer-project.json");
    Require(marker == Json({{"schemaVersion", 1}, {"project", "Sponza.steerproj"}}),
        "Save Project ownership marker is missing or belongs to a different project");
}

void CheckStudioBalls(const Json& document, const Json& instanceId, const EngineModel& model) {
    std::unordered_map<std::string, uint32_t> balls;
    std::set<uint32_t> materials;
    for (const auto& entity : document.at("entities")) {
        const auto name = entity.at("name").get<std::string>();
        if (!name.starts_with("Ball ")) continue;
        const auto& ref = entity.at("model");
        const auto& part = model.scenes.at(ref.at("part").get<std::size_t>());
        Require(ref.at("instance") == instanceId && part.name == name && entity.at("status").at("visible") == true,
            "Missing or mismatched PBR Studio ball: " + name);
        const auto index = model.meshes.at(part.meshIndex).materialIndex;
        Require(balls.emplace(name, index).second && materials.insert(index).second,
            "PBR Studio balls must have independent materials: " + name);
    }
    Require(balls.size() == 15, "Expected 15 visible PBR Studio balls");
    const auto sample = [&](const char* name) -> const EngineMaterial& {
        return model.materials.at(balls.at(name));
    };
    Require(sample("Ball 06 CLEAR COAT").imported.clearcoatFactor > 0 &&
        sample("Ball 07 VELVET").imported.sheenColor != glm::vec3(0) &&
        sample("Ball 08 BRUSHED").imported.anisotropyStrength > 0 &&
        sample("Ball 09 BACKLIGHT").imported.diffuseTransmissionFactor > 0,
        "PBR Studio lost a layered or directional material");
    const auto& relief = sample("Ball 10 PARALLAX");
    const auto& glass = sample("Ball 11 GLASS");
    const auto& lamp = sample("Ball 14 EMISSION");
    Require(relief.imported.parallaxScale > 0 && relief.HasHeightSource(relief.imported) &&
        glass.refractive && glass.imported.transmissionFactor > 0 && glass.imported.thickness > 0 &&
        sample("Ball 12 WAX").imported.subsurfaceFactor > 0 &&
        sample("Ball 13 THIN FILM").imported.iridescenceFactor > 0 &&
        lamp.emissiveTexture >= 0 && lamp.imported.emissiveStrength > 1,
        "PBR Studio lost relief, glass volume, subsurface scattering, thin film or emission");
}

void CheckColorRoom(const Json& document, const Json& instanceId, const EngineModel& model) {
    std::set<std::string> names;
    std::set<uint32_t> meshes;
    std::size_t columns = 0;
    for (const auto& entity : document.at("entities")) {
        if (!entity.contains("model")) continue;
        const auto& ref = entity.at("model");
        if (ref.at("instance") != instanceId) continue;
        const auto name = entity.at("name").get<std::string>();
        const auto& part = model.scenes.at(ref.at("part").get<std::size_t>());
        Require(part.name == name && entity.at("status").at("visible") == true,
            "Missing or mismatched Color Room part: " + name);
        Require(names.insert(name).second && meshes.insert(part.meshIndex).second,
            "Color Room parts must have independent names and meshes: " + name);
        if (name.starts_with("Column ")) ++columns;
    }
    for (const auto* name : {"Wall Red", "Wall Blue", "Wall Green", "Wall White", "Floor", "Ceiling"})
        Require(names.contains(name), std::string("Missing Color Room surface: ") + name);
    Require(columns >= 2 && meshes.size() == model.scenes.size() && meshes.size() == model.meshes.size(),
        "Expected multiple columns and one visible entity per Color Room mesh");
}

void CheckModels(const engine::ProjectDescriptor& project, const Json& document, const std::string& expectedAsset) {
    std::unordered_map<std::string, std::size_t> partCounts;
    bool found = false;
    for (const auto& source : document.at("models")) {
        const auto asset = source.at("asset").get<std::string>();
        found = found || asset == expectedAsset;
        const auto path = project.assetRoot / fs::u8path(asset).lexically_relative("Assets");
        // Use the production decoder: a saved part indexes EngineModel::scenes,
        // which is not necessarily the GLB mesh count or node count.
        const auto model = load_engine_model_glb(engine::ProjectPathText(path).c_str());
        Require(!model.scenes.empty(), "Model contains no renderable parts: " + asset);
        for (const auto& part : model.scenes) {
            Require(part.meshIndex < model.meshes.size(), "Invalid decoded mesh reference: " + asset);
            Require(model.meshes[part.meshIndex].materialIndex < model.materials.size(),
                "Invalid decoded material reference: " + asset);
        }
        if (asset == "Assets/Models/PBRStudio.glb") CheckStudioBalls(document, source.at("id"), model);
        if (asset == "Assets/Models/ColorRoom.glb") CheckColorRoom(document, source.at("id"), model);
        partCounts.emplace(source.at("id").get<std::string>(), model.scenes.size());
    }
    Require(found, "Scene must reference its portable model: " + expectedAsset);
    for (const auto& entity : document.at("entities")) {
        if (!entity.contains("model")) continue;
        const auto& part = entity.at("model");
        Require(part.at("part").get<std::size_t>() < partCounts.at(part.at("instance").get<std::string>()),
            "Saved model part no longer exists for entity " + entity.at("name").get<std::string>());
    }
}

std::array<Json, 3> CheckProject(const fs::path& descriptor) {
    const auto project = engine::ProjectDescriptor::Load(descriptor);
    Require(project.contentModule == "scene" && project.startupScene == "main", "Expected a generic scene project");
    const auto manifest = ReadJson(descriptor);
    Require(manifest.at("schemaVersion") == 2 && manifest.at("assetRoot") == "Sponza.steer/Assets" &&
        manifest.at("scenes").at(0).at("path") == "Sponza.steer/Scenes/Main.scene.json" &&
        manifest.at("scenes").at(1).at("path") == "Sponza.steer/Scenes/PBRStudio.scene.json" &&
        manifest.at("scenes").at(2).at("path") == "Sponza.steer/Scenes/ColorRoom.scene.json",
        "Project paths must stay relative and inside the companion directory");
    Require(project.scenes.size() == 3 && project.scenes[0].id == "main" && project.scenes[0].name == "Main" &&
        project.snapshotPath == project.scenes[0].path &&
        project.scenes[1].id == "pbr-studio" && project.scenes[1].name == "PBR Studio" &&
        project.scenes[2].id == "color-room" && project.scenes[2].name == "Color Room",
        "Sponza must start in Main, followed by PBR Studio and Color Room");
    const auto mainSky = engine::SceneSkyboxPath(project.assetRoot, project.Scene("main").path);
    const auto studioSky = engine::SceneSkyboxPath(project.assetRoot, project.Scene("pbr-studio").path);
    Require(mainSky == project.assetRoot / "Skybox/StandardCubeMap.png" && fs::is_regular_file(mainSky) &&
        studioSky == project.assetRoot / "Skybox/PBRStudio.png" && fs::is_regular_file(studioSky),
        "Main must retain its outdoor environment and PBR Studio must use its own softboxes");
    Require(engine::SceneSkyboxPath(project.assetRoot, project.Scene("color-room").path) == mainSky,
        "Color Room must use Main's skybox");
    std::array<Json, 3> documents{project.ReadScene("main"), project.ReadScene("pbr-studio"), project.ReadScene("color-room")};
    Require(documents[2].at("renderSettings") == documents[0].at("renderSettings"),
        "Color Room must retain Main's render settings");
    for (const auto* component : {"camera", "light"}) {
        const auto entities = [component](const Json& document) {
            Json result = Json::object();
            for (const auto& entity : document.at("entities"))
                if (entity.contains(component)) result[entity.at("id").get<std::string>()] = entity;
            return result;
        };
        const auto expected = entities(documents[0]);
        Require(!expected.empty() && entities(documents[2]) == expected,
            std::string("Color Room must retain Main's entities for component: ") + component);
    }
    CheckModels(project, documents[0], "Assets/Models/sponza.glb");
    CheckModels(project, documents[1], "Assets/Models/PBRStudio.glb");
    CheckModels(project, documents[2], "Assets/Models/ColorRoom.glb");
    return documents;
}
} // namespace

int wmain(int argc, wchar_t** argv) try {
    Require(argc == 3, "Usage: SponzaProjectTests <repository root> <diagnostics directory>");
    const auto repository = fs::canonical(argv[1]);
    const auto diagnostics = fs::absolute(argv[2]);
    const auto projectDirectory = repository / "Projects/Sponza";
    const auto descriptor = projectDirectory / "Sponza.steerproj";
    Fixture fixture(diagnostics);

    CheckMaterialTextureSelection(fixture.root);
    std::puts("PASS shared glTF defaults, overrides, factor-only emission, legacy materials and texture selection");

    CheckPackageFiles(projectDirectory);
    std::puts("PASS portable package contains its ownership marker and no oversized unrelated model");
    std::array<Json, 3> original;
    {
        CurrentDirectory caller(fixture.root / "unrelated caller");
        original = CheckProject(descriptor);
        const auto relative = fs::relative(descriptor, fs::current_path());
        Require(fs::equivalent(engine::ProjectDescriptor::Load(relative).filePath, descriptor),
            "Relative project arguments must resolve from an unrelated caller directory");
    }
    std::puts("PASS Main, PBR Studio and Color Room load all model parts from an unrelated working directory");

    const auto relocated = fixture.root / "relocated project";
    fs::copy(projectDirectory, relocated, fs::copy_options::recursive);
    CheckPackageFiles(relocated);
    {
        CurrentDirectory caller(fixture.root / "unrelated caller");
        const auto copied = CheckProject(relocated / "Sponza.steerproj");
        Require(copied == original, "Moving the project changed an authored scene");
        const auto loaded = engine::ProjectDescriptor::Load(relocated / "Sponza.steerproj");
        Require(fs::equivalent(loaded.assetRoot, relocated / "Sponza.steer/Assets"),
            "Relocated project still resolves to assets outside its own copy");
    }
    std::puts("PASS independently copied project preserves all three scenes and loads its own assets");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL %s\n", error.what());
    return 1;
}
