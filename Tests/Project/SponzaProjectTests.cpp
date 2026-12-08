#include "Runtime/Project/ProjectDescriptor.hpp"
#include "Runtime/Scene/model_loader/engine_model.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>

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
          "extensionsUsed":["KHR_materials_specular"],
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
            {"name":"Unused external","uri":"unused.png"}
          ],
          "textures":[{"source":0},{"source":2},{"source":1},{"source":1},{"source":5},
                      {"source":3},{"source":4},{"source":6},{"source":7}],
          "materials":[
            {"pbrMetallicRoughness":{"baseColorTexture":{"index":2},"metallicRoughnessTexture":{"index":1}},
             "normalTexture":{"index":3},"occlusionTexture":{"index":1},"emissiveTexture":{"index":6},
             "alphaMode":"MASK","extensions":{"KHR_materials_specular":{"specularTexture":{"index":0}}}},
            {"normalTexture":{"index":4},"emissiveTexture":{"index":5}},
            {"pbrMetallicRoughness":{"baseColorTexture":{"index":7}}}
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
    Require(model.textures.size() == 4, "Only decoded images in supported, used slots should survive");
    const auto& masked = model.materials[0];
    Require(masked.baseColorTexture == 0 && masked.alphaMaskTexture == 0 && masked.normalTexture == 0 &&
        masked.metalRoughTexture == 1 && masked.occlusionTexture == 1 && masked.emissiveTexture == 3,
        "Core material slots, shared image aliases and alpha mask must remap together");
    Require(model.materials[1].normalTexture == -1 && model.materials[1].emissiveTexture == 2 &&
        model.materials[2].baseColorTexture == -1, "Missing or unused images must select the material default");

    const std::vector<uint8_t> originalPixels{0x11, 0x55, 0xBB, 0x80};
    for (const size_t index : {0u, 1u, 3u}) {
        const auto& texture = model.textures[index];
        Require(texture.width == 1 && texture.height == 1 && texture.pixels == originalPixels,
            "External, buffer view and data URI images must decode to the same pixels");
        Require(texture.space == (index == 1 ? ETextureSpace::unorm : ETextureSpace::srgb),
            "Compaction must preserve material texture color space");
    }
    const auto& invalid = model.textures[2];
    Require(invalid.width == 1 && invalid.height == 1 && invalid.pixels == std::vector<uint8_t>(4, 255),
        "A referenced image with unsupported contents must keep the white fallback");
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

Json CheckProject(const fs::path& descriptor) {
    const auto project = engine::ProjectDescriptor::Load(descriptor);
    Require(project.contentModule == "scene" && project.startupScene == "main", "Expected a generic scene project");
    const auto manifest = ReadJson(descriptor);
    Require(manifest.at("assetRoot") == "Sponza.steer/Assets" &&
        manifest.at("sceneSnapshot") == "Sponza.steer/Scenes/Main.scene.json",
        "Project paths must stay relative and inside the companion directory");
    const auto document = ReadJson(project.snapshotPath);
    engine::ValidateSceneDocumentAssets(document, project.assetRoot);

    std::unordered_map<std::string, std::size_t> partCounts;
    bool hasSponza = false;
    for (const auto& source : document.at("models")) {
        const auto asset = source.at("asset").get<std::string>();
        hasSponza = hasSponza || asset == "Assets/Models/sponza.glb";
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
        partCounts.emplace(source.at("id").get<std::string>(), model.scenes.size());
    }
    Require(hasSponza, "The sample scene must reference its portable Sponza model");
    for (const auto& entity : document.at("entities")) {
        if (!entity.contains("model")) continue;
        const auto& part = entity.at("model");
        Require(part.at("part").get<std::size_t>() < partCounts.at(part.at("instance").get<std::string>()),
            "Saved model part no longer exists for entity " + entity.at("name").get<std::string>());
    }
    return document;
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
    std::puts("PASS selected glTF image sources, compact material slots, aliases and texture fallbacks");

    CheckPackageFiles(projectDirectory);
    std::puts("PASS portable package contains its ownership marker and no oversized unrelated model");
    Json original;
    {
        CurrentDirectory caller(fixture.root / "unrelated caller");
        original = CheckProject(descriptor);
        const auto relative = fs::relative(descriptor, fs::current_path());
        Require(fs::equivalent(engine::ProjectDescriptor::Load(relative).filePath, descriptor),
            "Relative project arguments must resolve from an unrelated caller directory");
    }
    std::puts("PASS real project, resources and all decoded model parts load from an unrelated working directory");

    const auto relocated = fixture.root / "relocated project";
    fs::copy(projectDirectory, relocated, fs::copy_options::recursive);
    CheckPackageFiles(relocated);
    {
        CurrentDirectory caller(fixture.root / "unrelated caller");
        const auto copied = CheckProject(relocated / "Sponza.steerproj");
        Require(copied == original, "Moving the project changed its authored scene");
        const auto loaded = engine::ProjectDescriptor::Load(relocated / "Sponza.steerproj");
        Require(fs::equivalent(loaded.assetRoot, relocated / "Sponza.steer/Assets"),
            "Relocated project still resolves to assets outside its own copy");
    }
    std::puts("PASS independently copied project preserves the scene and loads its own assets");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL %s\n", error.what());
    return 1;
}
