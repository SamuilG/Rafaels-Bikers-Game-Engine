#include "Runtime/Project/ProjectDescriptor.hpp"
#include "Runtime/Scene/model_loader/engine_model.hpp"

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
