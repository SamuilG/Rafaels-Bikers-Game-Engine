#include "Runtime/Project/ProjectStorage.hpp"
#include "Runtime/Project/AssetImport.hpp"
#include "Applications/Editor/RecentProjects.hpp"
#include <chrono>
#include <cstdio>
#include <limits>

namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace engine;

static void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
template<class F> static void Reject(F action, const char* message) {
    try { action(); } catch (const std::exception&) { return; }
    throw std::runtime_error(message);
}
static Json Identity() { return Json::array({1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}); }
static Json Entity(const char* id, const char* name) {
    return {{"id",id},{"name",name},{"parent",nullptr},{"transform",Identity()},
        {"status",{{"visible",true},{"physics",false}}},{"layer",0}};
}
static Json Document() {
    auto camera = Entity("camera", "PlayerCamera");
    CameraSettings settings;
    settings.mode = CameraMode::Free;
    settings.automaticFov = false;
    settings.fov = 63.0f;
    camera["camera"] = {{"settings", SerializeCameraSettings(settings)}, {"freeTransform", Identity()}};
    return {{"schemaVersion",1},{"models",Json::array()},
        {"entities",Json::array({camera, Entity("parent", "Parent"), Entity("child", "Child")})},
        {"particles",Json::array()}};
}
static void Write(const fs::path& file, const std::string& value) {
    fs::create_directories(file.parent_path());
    std::ofstream stream(file, std::ios::binary);
    stream << value;
    Require(static_cast<bool>(stream), "fixture file write failed");
}
static std::string Read(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    Require(static_cast<bool>(stream), "fixture file read failed");
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
struct Fixture {
    fs::path base = fs::absolute("Intermediate/Diagnostics/generic-project/fixtures");
    fs::path root;
    Fixture() {
        fs::create_directories(base);
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 100; ++i) {
            const auto candidate = base / ("project-" + std::to_string(stamp) + "-" + std::to_string(i));
            if (fs::create_directory(candidate)) { root = candidate; break; }
        }
        Require(!root.empty(), "cannot allocate fixture");
        Write(root / "source/Assets/Shaders/example.spv", "shader fixture");
        Write(root / "source/Assets/Models/example.glb", "model fixture for filesystem preflight only");
        fs::create_directories(root / "saved");
    }
    ~Fixture() {
        std::error_code ignored;
        if (!root.empty() && root.parent_path() == base && root.filename().string().starts_with("project-"))
            fs::remove_all(root, ignored);
    }
};

static void ValidateDocuments() {
    auto valid = Document();
    valid["entities"][2]["parent"] = "parent";
    ValidateSceneDocument(valid);
    const auto bad = [&](auto mutate, const char* message) {
        auto value = valid; mutate(value);
        Reject([&] { ValidateSceneDocument(value); }, message);
    };
    bad([](Json& j) { j["entities"][2]["id"]="parent"; }, "accepted duplicate identity");
    bad([](Json& j) { j["entities"][1]["parent"]="child"; }, "accepted parent cycle");
    bad([](Json& j) { j["entities"][2]["parent"]="absent"; }, "accepted missing parent");
    bad([](Json& j) { j["entities"][1]["transform"][0]=std::numeric_limits<double>::infinity(); }, "accepted non-finite matrix");
    bad([](Json& j) { j["entities"][0]["camera"]["freeTransform"][0]=2; }, "accepted scaled camera");
    bad([](Json& j) { j["entities"][2]["parent"]=nullptr; j["entities"][2]["name"]="Parent"; }, "accepted duplicate sibling name");
    bad([](Json& j) { j["entities"][2]["model"]={{"instance","missing"},{"part",0}}; }, "accepted missing model import");
    bad([](Json& j) { j[kSceneRenderSettings]["msaaSamples"] = 3; }, "accepted an invalid MSAA sample count");
    bad([](Json& j) { j[kSceneRenderSettings]["contactShadows"]["rayLength"] = 0; }, "accepted zero contact ray");
    bad([](Json& j) { j[kSceneRenderSettings]["contactShadows"]["maxDistance"] = 101; }, "accepted excessive contact range");
    bad([](Json& j) { j[kSceneRenderSettings]["contactShadows"]["strength"] = 1.1; }, "accepted excessive contact strength");
    bad([](Json& j) { j[kSceneRenderSettings]["contactShadows"]["normalBias"] = -0.1; }, "accepted negative contact bias");
    bad([](Json& j) { j[kSceneRenderSettings]["contactShadows"]["skinned"] = "yes"; }, "accepted invalid contact flag");
    bad([](Json& j) { j[kSceneRenderSettings]["shadowMapResolution"] = 3072; }, "accepted an invalid shadow map tier");
    bad([](Json& j) { j[kSceneRenderSettings]["shadowMapResolution"] = 2048.5; }, "accepted a fractional shadow map size");
    bad([](Json& j) { j[kSceneRenderSettings]["superResolution"] = 3; }, "accepted an unknown super-resolution mode");
    bad([](Json& j) { j[kSceneRenderSettings]["gpuInstancingEnabled"] = 1; }, "accepted a non-boolean instancing flag");
    bad([](Json& j) { j[kSceneRenderSettings]["gpuDrivenEnabled"] = 1; }, "accepted a non-boolean GPU culling flag");
    bad([](Json& j) { j[kSceneRenderSettings]["clusterStreamingEnabled"] = 1; }, "accepted a non-boolean streaming flag");
    bad([](Json& j) { j[kSceneRenderSettings]["clusterStreamBudgetMiB"] = 0; }, "accepted an empty page pool");
    bad([](Json& j) { j[kSceneRenderSettings]["clusterStreamBudgetMiB"] = 97; }, "accepted an oversized page pool");
    bad([](Json& j) { j[kSceneRenderSettings]["clusterStreamBudgetMiB"] = 4.5; }, "accepted a fractional page pool");
    bad([](Json& j) { j[kSceneRenderSettings]["clusterLodEnabled"] = 1; }, "accepted a non-boolean cluster LOD flag");
    bad([](Json& j) { j[kSceneRenderSettings]["clusterLodPixelError"] = 0.24; }, "accepted too small a cluster LOD error");
    bad([](Json& j) { j[kSceneRenderSettings]["clusterLodPixelError"] = 4.01; }, "accepted too large a cluster LOD error");
    bad([](Json& j) { j[kSceneRenderSettings]["hlodEnabled"] = 1; }, "accepted a non-boolean HLOD flag");
    bad([](Json& j) { j[kSceneRenderSettings]["hlodPixelError"] = 0.0; }, "accepted a zero HLOD threshold");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["mode"] = -1; }, "accepted negative reflection mode");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["mode"] = 3; }, "accepted unknown reflection mode");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["mode"] = 1.5; }, "accepted fractional reflection mode");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["halfResolution"] = 1; }, "accepted numeric reflection resolution flag");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["maxRoughness"] = 0.04; }, "accepted low reflection roughness");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["maxRoughness"] = 0.81; }, "accepted high reflection roughness");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["maxDistance"] = 0.99; }, "accepted low reflection distance");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["maxDistance"] = 501; }, "accepted high reflection distance");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["strength"] = -0.01; }, "accepted negative reflection strength");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["strength"] = 2.01; }, "accepted excessive reflection strength");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["technique"] = 4; }, "accepted unknown RT technique");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["stableHistory"] = 49; }, "accepted excessive stabilized history");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["historySigma"] = .49; }, "accepted invalid RT history sigma");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["motionResponse"] = 1.01; }, "accepted excessive RT motion response");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["screenStability"] = -.01; }, "accepted negative SSR transition");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["material"] = -1; }, "accepted unknown RT texture quality");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["temporal"] = 1; }, "accepted numeric RT temporal flag");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["historyFrames"] = 33; }, "accepted excessive RT history");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["hybridSteps"] = 15; }, "accepted invalid hybrid steps");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["skinnedBudget"] = 999; }, "accepted low skin budget");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["skinnedBudget"] = 256001; }, "accepted high skin budget");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["skinned"] = "on"; }, "accepted invalid skin flag");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["mirrorRoughness"] = 0.26; }, "accepted invalid mirror cutoff");
    bad([](Json& j) { j[kSceneRenderSettings]["reflections"]["spatialStrength"] = -0.1; }, "accepted negative RT filter");
    bad([](Json& j) { j[kSceneRenderSettings]["ambientOcclusionMode"] = 2; }, "accepted an unknown AO mode");
    bad([](Json& j) { j[kSceneRenderSettings]["ssaoRadius"] = 0; }, "accepted an out-of-range SSAO radius");
    bad([](Json& j) { j[kSceneRenderSettings]["ssaoPower"] = 0.5; }, "accepted an out-of-range SSAO power");
    bad([](Json& j) { j[kSceneRenderSettings]["gtaoStrength"] = 2.5; }, "accepted an out-of-range GTAO strength");
    bad([](Json& j) { j[kSceneRenderSettings]["gtaoThickness"] = 1; }, "accepted an out-of-range GTAO thickness");
    bad([](Json& j) { j[kSceneRenderSettings]["gtaoMaxRadiusPixels"] = 257; }, "accepted an out-of-range GTAO screen radius");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["method"] = 3; }, "accepted an unknown GI method");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["skyMode"] = -1; }, "accepted negative SSGI sky mode");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["skyMode"] = 2; }, "accepted unknown SSGI sky mode");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["skyMode"] = "1"; }, "accepted string SSGI sky mode");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["skyIntensity"] = -0.01; }, "accepted negative SSGI sky intensity");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["skyIntensity"] = 8.01; }, "accepted excessive SSGI sky intensity");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["skyContribution"] = false; }, "accepted boolean SSGI sky contribution");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["skyContribution"] = -0.01; }, "accepted negative SSGI sky contribution");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["skyContribution"] = 1.01; }, "accepted excessive SSGI sky contribution");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["rc"]["cascadeCount"] = 0; }, "accepted an empty cascade chain");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["rc"]["cascadeCount"] = 6; }, "accepted too many cascades");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["rc"]["probeSpacing"] = 6; }, "accepted unsupported probe spacing");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["rc"]["baseDirections"] = 12; }, "accepted unsupported RC directions");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["rc"]["steps"] = 17; }, "accepted too many RC steps");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["rc"]["intervalScale"] = 1; }, "accepted a non-growing RC interval");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["rc"]["thickness"] = 0; }, "accepted zero RC thickness");
    bad([](Json& j) { j[kSceneRenderSettings]["ssgi"]["rc"]["temporalWeight"] = 1; }, "accepted excessive RC history weight");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["enabled"] = 1; }, "accepted a non-boolean DDGI flag");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["counts"] = {1, 16, 8}; }, "accepted a flat probe grid");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["counts"] = {8, 33, 8}; }, "accepted too many probes on one axis");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["counts"] = {8, 8, 8.5}; }, "accepted a fractional probe count");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["raysPerProbe"] = 129; }, "accepted too many rays per probe");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["probesPerFrame"] = 0; }, "accepted a zero probe budget");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["hysteresis"] = 1; }, "accepted frozen DDGI history");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["viewBias"] = -0.01; }, "accepted negative DDGI view bias");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["viewBias"] = 0.51; }, "accepted excessive DDGI view bias");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["center"] = {0, 1}; }, "accepted a malformed DDGI center");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["size"] = {10, 0, 4}; }, "accepted a zero DDGI volume");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["adaptLargeScenes"] = 1; }, "accepted numeric large-scene adaptation");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["restirDi"] = 1; }, "accepted numeric ReSTIR DI switch");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["restirCandidates"] = 0; }, "accepted zero ReSTIR candidates");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["restirHistory"] = 33; }, "accepted excessive ReSTIR history");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["restirNeighbors"] = 5; }, "accepted excessive ReSTIR neighbors");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["restirRadius"] = 0.5; }, "accepted undersized ReSTIR radius");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["relocation"] = "false"; }, "accepted string DDGI relocation");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["classification"] = 0; }, "accepted numeric DDGI classification");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["multiBounce"] = 1; }, "accepted numeric DDGI multi-bounce");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["feedback"] = 0.86; }, "accepted excessive DDGI feedback");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["feedback"] = -0.01; }, "accepted negative DDGI feedback");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["clearance"] = 0.01; }, "accepted insufficient DDGI clearance");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["clearance"] = 0.36; }, "accepted excessive DDGI clearance");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["nearField"] = 1; }, "accepted numeric DDGI near field");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["nearScale"] = 0.19; }, "accepted undersized DDGI near spacing");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["nearScale"] = 0.81; }, "accepted oversized DDGI near spacing");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["nearBudget"] = 0.19; }, "accepted insufficient DDGI near budget");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["nearBudget"] = 0.81; }, "accepted excessive DDGI near budget");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["fastResponse"] = "true"; }, "accepted string DDGI fast response");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["adaptiveUpdates"] = 1; }, "accepted numeric DDGI adaptive updates");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["convergenceThreshold"] = "0.025"; }, "accepted string DDGI threshold");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["convergenceThreshold"] = 0.0009; }, "accepted low DDGI threshold");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["convergenceThreshold"] = 0.101; }, "accepted high DDGI threshold");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["schedule"] = 2; }, "accepted unknown DDGI schedule");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["localBudget"] = 0.01; }, "accepted empty local reserve");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["localBudget"] = 1; }, "accepted a starved cyclic walk");
    bad([](Json& j) { j[kSceneRenderSettings]["rayAlphaTest"] = 1; }, "accepted numeric ray opacity");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skinnedOcclusion"] = "yes"; }, "accepted invalid skinned occlusion");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skinnedBounce"] = 1; }, "accepted invalid skinned bounce");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skinnedRadius"] = 0.49; }, "accepted low pose radius");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skinnedRadius"] = 4.01; }, "accepted high pose radius");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skinnedResponse"] = -0.1; }, "accepted low pose response");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skinnedResponse"] = 1.01; }, "accepted high pose response");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["localRadius"] = 0.5; }, "accepted incomplete interpolation support");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["localRadius"] = 4.1; }, "accepted excessive local padding");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["rapidRelight"] = "false"; }, "accepted string DDGI rapid relight");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skyMode"] = -1; }, "accepted negative DDGI sky mode");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skyMode"] = 2; }, "accepted unknown DDGI sky mode");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skyMode"] = "1"; }, "accepted string DDGI sky mode");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skyIntensity"] = -0.01; }, "accepted negative sky intensity");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skyIntensity"] = 8.01; }, "accepted excessive sky intensity");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skyContribution"] = false; }, "accepted boolean sky contribution");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skyContribution"] = -0.01; }, "accepted negative sky contribution");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skyContribution"] = 1.01; }, "accepted excessive sky contribution");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skyRadianceClamp"] = 0; }, "accepted zero sky radiance clamp");
    bad([](Json& j) { j[kSceneRenderSettings]["ddgi"]["skyRadianceClamp"] = 101; }, "accepted excessive sky radiance clamp");
    bad([](Json& j) { j[kSceneRenderSettings]["environment"]["tint"] = {1, 1}; }, "accepted a malformed IBL tint");
    bad([](Json& j) { j[kSceneRenderSettings]["environment"]["backgroundEv"] = 8.1; }, "accepted high background EV");
    bad([](Json& j) { j[kSceneRenderSettings]["environment"]["backgroundEv"] = -8.1; }, "accepted low background EV");
    bad([](Json& j) { j[kSceneRenderSettings]["environment"]["skyboxAsset"] = 1; }, "accepted numeric skybox path");
    for (const auto* path : {"../sky.png", "/sky.png", "D:/sky.hdr", "Skybox/../a.png", "Skybox/./a.png",
            "Skybox//a.jpg", "Skybox\\a.hdr", "Assets/Skybox/a.jpeg", "Skybox/a.txt", "Skybox/a:sky.png"})
        bad([&](Json& j) { j[kSceneRenderSettings]["environment"]["skyboxAsset"] = path; }, "accepted invalid skybox path");
    bad([](Json& j) { j[kSceneRenderSettings]["volumetricLighting"]["anisotropy"] = 1; },
        "accepted out-of-range volumetric scattering anisotropy");
    bad([](Json& j) { j[kSceneRenderSettings]["volumetricLighting"]["stepCount"] = 16.5; },
        "accepted a fractional volumetric ray step count");
    auto legacyRendering = valid;
    legacyRendering[kSceneRenderSettings] = {{"bloomExposure", 1.0}};
    const auto legacySettings = ReadSceneRenderSettings(legacyRendering);
    Require(legacySettings && legacySettings->environment.backgroundEv == 0 &&
        legacySettings->environment.skyboxAsset.empty(), "legacy scenes changed sky brightness or automatic selection");
    const auto legacyEnvironment = SerializeRenderSettings(*legacySettings).at("environment");
    Require(!legacyEnvironment.contains("skyboxAsset") && !legacyEnvironment.contains("backgroundEv") &&
        !legacyEnvironment.contains("sun") && legacySettings->environment.sun == SunSettings{} &&
        !legacyEnvironment.contains("atmosphere") && !legacySettings->environment.atmosphere.enabled,
        "default sky settings changed the existing serialized format");
    Require(legacySettings && legacySettings->gpuInstancingEnabled, "Existing scenes should enable rigid instancing by default");
    auto direct = *legacySettings;
    Require(direct.hlodEnabled && direct.hlodPixelError == 2.0f, "Existing scenes should use default spatial HLOD");
    Require(direct.gpuDrivenEnabled && direct.clusterLodEnabled && direct.clusterLodPixelError == 0.25f,
        "Legacy scenes should use the default GPU hierarchy");
    direct.gpuDrivenEnabled = false;
    Require(direct.clusterStreamingEnabled && direct.clusterStreamBudgetMiB == 40, "Invalid streaming defaults");
    direct.clusterStreamingEnabled = false;
    direct.clusterStreamBudgetMiB = 8;
    direct.clusterLodEnabled = false;
    direct.clusterLodPixelError = 1.5f;
    direct.hlodEnabled = false;
    direct.hlodPixelError = 1.25f;
    direct.gpuInstancingEnabled = false;
    Require(DeserializeRenderSettings(SerializeRenderSettings(direct)) == direct, "Direct draw override was not saved");
    for (bool enabled : {false, true}) {
        legacyRendering[kSceneRenderSettings]["lodEnabled"] = enabled;
        const auto migrated = ReadSceneRenderSettings(legacyRendering);
        Require(migrated && migrated == legacySettings && !SerializeRenderSettings(*migrated).contains("lodEnabled"),
            "legacy mesh LOD flags must be ignored on load and omitted on save");
    }
    Require(legacySettings && !legacySettings->ssgi.enabled &&
        legacySettings->ssgi.method == ScreenSpaceGiMethod::VisibilitySlices, "changed the default GI mode");
    Require(legacySettings->ddgi == DdgiSettings{} && !legacySettings->ddgi.enabled, "legacy scene activated DDGI");
    const RenderSettings defaults{};
    Require(defaults.contactShadows.mode == DirectionalShadowMode::Cascades &&
        legacySettings->contactShadows == defaults.contactShadows &&
        !SerializeRenderSettings(defaults).contains("contactShadows"), "contact shadows changed a legacy scene");
    auto contacts = defaults;
    contacts.contactShadows = {.mode = DirectionalShadowMode::Hybrid, .rayLength = 2.f, .maxDistance = 11.f,
        .strength = .6f, .normalBias = .015f, .halfResolution = false, .skinned = false};
    auto mask = contacts;
    mask.contactShadows.showMask = true;
    Require(DeserializeRenderSettings(SerializeRenderSettings(mask)) == contacts &&
        !SerializeRenderSettings(mask).at("contactShadows").contains("showMask"), "contact settings or transient mask roundtrip");
    Require(defaults.ssrEnabled && defaults.reflections.mode == ReflectionMode::Hybrid &&
        defaults.reflections.technique == ReflectionTechnique::Ggx && defaults.reflections.hybridSteps == 64 &&
        !defaults.reflections.skinned && defaults.reflections.skinnedBudget == 64000 &&
        legacySettings->reflections == defaults.reflections && !SerializeRenderSettings(*legacySettings).contains("reflections"),
        "New and unconfigured scenes must use Hybrid GGX with 64 SSR steps");
    const auto hybrid = DeserializeRenderSettings({{"ssrEnabled", false}, {"reflections", {{"mode", 1}, {"debug", 2}}}});
    Require(hybrid.reflections == defaults.reflections && !SerializeRenderSettings(hybrid).contains("reflections"),
        "Hybrid settings without a technique must inherit the default");
    const auto screen = DeserializeRenderSettings({{"reflections", {{"mode", 0}}}});
    Require(screen.reflections.mode == ReflectionMode::Ssr && DeserializeRenderSettings(SerializeRenderSettings(screen)) == screen,
        "Explicit SSR selection was lost");
    for (int technique : {0, 1, 2, 3}) {
        const auto quality = DeserializeRenderSettings({{"reflections", {{"mode", 1}, {"technique", technique},
            {"material", 3}, {"normalMaps", false}, {"alphaTest", true}, {"temporal", false}, {"spatial", false},
            {"historyFrames", 32}, {"hybridSteps", 16}, {"mirrorRoughness", .25f}, {"spatialStrength", .2f}}}});
        auto skin = quality;
        skin.reflections.skinned = true;
        skin.reflections.skinnedBudget = 36000;
        skin.reflections.refitTlas = !defaults.reflections.refitTlas;
        auto debug = skin;
        debug.reflections.debug = ReflectionDebug::Skinned;
        Require(quality.reflections.technique == static_cast<ReflectionTechnique>(technique) &&
            quality.reflections.hybridSteps == 16 && quality.reflections.material == ReflectionMaterial::Native && quality.reflections.alphaTest &&
            !quality.reflections.normalMaps && quality.reflections.historyFrames == 32 &&
            DeserializeRenderSettings(SerializeRenderSettings(quality)) == quality &&
            DeserializeRenderSettings(SerializeRenderSettings(debug)) == skin, "RT quality roundtrip or diagnostic leak");
    }
    Require(!hybrid.ssrEnabled && hybrid.reflections.debug == ReflectionDebug::Off &&
        DeserializeRenderSettings(SerializeRenderSettings(hybrid)) == hybrid,
        "partial reflection settings lost the master switch or restored a transient view");
    for (bool upper : {false, true}) {
        const auto stable = DeserializeRenderSettings({{"reflections", {{"technique", 3},
            {"stableHistory", upper ? 48 : 2}, {"historySigma", upper ? 4.0 : 0.5},
            {"motionResponse", upper ? 1 : 0}, {"screenStability", upper ? 1 : 0}}}});
        auto inspected = stable;
        inspected.reflections.debug = ReflectionDebug::Combined;
        Require(stable.reflections.Stabilized() && stable.reflections.HistoryLimit() == (upper ? 48 : 2) &&
            stable.reflections.historySigma == (upper ? 4.f : .5f) && stable.reflections.motionResponse == float(upper) &&
            stable.reflections.screenStability == float(upper) && DeserializeRenderSettings(SerializeRenderSettings(inspected)) == stable,
            "Stabilized reflection parameters or transient combined view failed round trip");
        const auto rt = DeserializeRenderSettings({{"reflections", {{"mode", 2},
            {"maxRoughness", upper ? 0.8 : 0.05}, {"maxDistance", upper ? 500 : 1}, {"strength", upper ? 2 : 0}}}});
        Require(rt.ssrEnabled && rt.reflections.mode == ReflectionMode::RayTraced &&
            DeserializeRenderSettings(SerializeRenderSettings(rt)) == rt, "reflection parameter bounds failed to round trip");
    }
    const auto partialDdgi = DeserializeRenderSettings({{"ddgi", {{"enabled", true}}}});
    Require(partialDdgi.ddgi == DdgiSettings{.enabled = true} && !partialDdgi.ssgi.enabled,
        "partial DDGI configuration lost defaults or changed the SSGI switch");
    Require(UsesDdgi(partialDdgi), "old enabled DDGI settings must bypass no master gate by default");
    auto pausedGi = partialDdgi;
    pausedGi.ssgi.enabled = true;
    pausedGi.ssgi.method = ScreenSpaceGiMethod::RadianceCascades;
    pausedGi.giEnabled = false;
    const auto reopenedGi = DeserializeRenderSettings(SerializeRenderSettings(pausedGi));
    Require(reopenedGi == pausedGi && !UsesDdgi(reopenedGi) && !UsesScreenSpaceGi(reopenedGi) && reopenedGi.iblEnabled,
        "GI master off must survive a round trip, preserve the method and fallback, and leave IBL enabled");
    Require(partialDdgi.ddgi.viewBias == 0.0f && !SerializeRenderSettings(partialDdgi).at("ddgi").contains("viewBias"),
        "legacy DDGI settings acquired a receiver view offset");
    Require(partialDdgi.ddgi.relocation && partialDdgi.ddgi.classification && partialDdgi.ddgi.multiBounce &&
        partialDdgi.ddgi.feedback == 0.5f && partialDdgi.ddgi.clearance == 0.12f && !partialDdgi.ddgi.showProbes,
        "existing DDGI scenes must use the default placement and feedback settings");
    Require(partialDdgi.ddgi.adaptLargeScenes && !partialDdgi.ddgi.nearField && partialDdgi.ddgi.nearScale == 0.5f &&
        partialDdgi.ddgi.nearBudget == 0.5f && partialDdgi.ddgi.fastResponse,
        "existing DDGI scenes must default to one grid with fast response");
    Require(partialDdgi.ddgi.adaptiveUpdates && partialDdgi.ddgi.convergenceThreshold == 0.025f &&
        partialDdgi.ddgi.rapidRelight, "existing DDGI scenes must use the adaptive update and relighting defaults");
    Require(partialDdgi.ddgi.skyMode == DdgiSkyMode::LegacyIbl && partialDdgi.ddgi.skyIntensity == 1.0f &&
        partialDdgi.ddgi.skyContribution == 1.0f && partialDdgi.ddgi.skyRadianceClamp == 10.0f &&
        !partialDdgi.ddgi.skyOnly && !partialDdgi.ddgi.skyOcclusion, "existing scenes must preserve legacy diffuse IBL");
    for (const bool upper : {false, true}) {
        const auto sky = DeserializeRenderSettings({{"ddgi", {{"skyMode", 1}, {"skyIntensity", upper ? 8 : 0},
            {"skyContribution", upper ? 1 : 0}, {"skyRadianceClamp", upper ? 100.0 : 0.1}}}});
        Require(sky.ddgi.skyMode == DdgiSkyMode::Ddgi && sky.ddgi.skyIntensity == (upper ? 8.f : 0.f) &&
            sky.ddgi.skyContribution == (upper ? 1.f : 0.f) && sky.ddgi.skyRadianceClamp == (upper ? 100.f : 0.1f) &&
            DeserializeRenderSettings(SerializeRenderSettings(sky)).ddgi == sky.ddgi,
            "DDGI sky settings must preserve both endpoints");
    }
    const auto defaultGrid = SerializeRenderSettings(partialDdgi).at("ddgi");
    Require(!partialDdgi.ddgi.restirDi && partialDdgi.ddgi.restirCandidates == 32 && partialDdgi.ddgi.restirHistory == 24 &&
        partialDdgi.ddgi.restirNeighbors == 4 && partialDdgi.ddgi.restirRadius == 2.f && !defaultGrid.contains("restirDi") &&
        !defaultGrid.contains("restirCandidates") && !defaultGrid.contains("restirHistory") &&
        !defaultGrid.contains("restirNeighbors") && !defaultGrid.contains("restirRadius"), "Legacy scene acquired ReSTIR settings");
    for (bool upper : {false, true}) {
        const auto opts = DeserializeRenderSettings({{"ddgi", {{"restirDi", true}, {"restirCandidates", upper ? 32 : 1},
            {"restirHistory", upper ? 32 : 0}, {"restirNeighbors", upper ? 4 : 0}, {"restirRadius", upper ? 8.f : 1.f}}}});
        const auto& d = opts.ddgi;
        Require(d.restirDi && d.restirCandidates == (upper ? 32 : 1) && d.restirHistory == (upper ? 32 : 0) &&
            d.restirNeighbors == (upper ? 4 : 0) && d.restirRadius == (upper ? 8.f : 1.f) &&
            DeserializeRenderSettings(SerializeRenderSettings(opts)).ddgi == d, "ReSTIR limits failed to round-trip");
    }
    Require(partialDdgi.ddgi.schedule == DdgiSchedule::RoundRobin && !defaultGrid.contains("schedule") &&
        !defaultGrid.contains("localBudget") && !defaultGrid.contains("localRadius"),
        "Unmodified scenes must preserve cyclic scheduling and their original document shape");
    for (const bool upper : {false, true}) {
        const auto local = DeserializeRenderSettings({{"ddgi", {{"schedule", 1},
            {"localBudget", upper ? 0.75 : 0.05}, {"localRadius", upper ? 4.0 : 1.0}}}});
        Require(local.ddgi.schedule == DdgiSchedule::LocalPriority &&
            local.ddgi.localBudget == (upper ? 0.75f : 0.05f) && local.ddgi.localRadius == (upper ? 4.f : 1.f) &&
            DeserializeRenderSettings(SerializeRenderSettings(local)).ddgi == local.ddgi,
            "DDGI local scheduling limits failed to round-trip");
    }
    Require(!partialDdgi.ddgi.skinnedOcclusion && !partialDdgi.ddgi.skinnedBounce && !partialDdgi.rayAlphaTest &&
        !defaultGrid.contains("skinnedOcclusion") && !defaultGrid.contains("skinnedBounce") &&
        !defaultGrid.contains("skinnedRadius") && !defaultGrid.contains("skinnedResponse") &&
        !SerializeRenderSettings(partialDdgi).contains("rayAlphaTest"), "Legacy scene acquired dynamic DDGI or cutouts");
    for (bool on : {false, true}) {
        const auto opts = DeserializeRenderSettings({{"rayAlphaTest", true}, {"ddgi", {
            {"skinnedOcclusion", on}, {"skinnedBounce", true}, {"skinnedRadius", on ? 4.0 : 0.5},
            {"skinnedResponse", on ? 1.0 : 0.0}}}});
        const auto copy = DeserializeRenderSettings(SerializeRenderSettings(opts));
        Require(opts.ddgi.skinnedOcclusion == on && opts.ddgi.skinnedBounce &&
            opts.ddgi.skinnedRadius == (on ? 4.f : .5f) && opts.ddgi.skinnedResponse == (on ? 1.f : 0.f) &&
            copy.ddgi == opts.ddgi && copy.rayAlphaTest && !copy.reflections.alphaTest && !copy.reflections.skinned,
            "Independent DDGI pose or opacity settings failed to round-trip");
    }
    for (double threshold : {0.001, 0.10}) {
        const auto boundary = DeserializeRenderSettings({{"ddgi", {{"convergenceThreshold", threshold}}}});
        Require(boundary.ddgi.convergenceThreshold == static_cast<float>(threshold) &&
            DeserializeRenderSettings(SerializeRenderSettings(boundary)).ddgi == boundary.ddgi,
            "DDGI convergence threshold must preserve both endpoints");
    }
    const auto limits = DeserializeRenderSettings({{"ddgi", {{"feedback", 0.85}, {"clearance", 0.02},
        {"nearScale", 0.20}, {"nearBudget", 0.80}}}}).ddgi;
    Require(limits.feedback == DdgiSettings::kMaxFeedback && limits.clearance == DdgiSettings::kMinClearance &&
        limits.nearScale == DdgiSettings::kMinNearScale && limits.nearBudget == DdgiSettings::kMaxNearBudget,
        "DDGI settings must accept the authored decimal endpoints");
    const auto slices = DeserializeRenderSettings({{"ssgi", {{"enabled", true}, {"method", 0}}}}).ssgi;
    const auto march = DeserializeRenderSettings({{"ssgi", {{"enabled", true}, {"method", 1}}}}).ssgi;
    Require(slices.method == ScreenSpaceGiMethod::VisibilitySlices && march.method == ScreenSpaceGiMethod::RayMarch &&
        slices.rc == RadianceCascadeSettings{} && march.rc == RadianceCascadeSettings{}, "changed legacy GI settings");
    const auto rc = DeserializeRenderSettings({{"ssgi", {{"method", 2}, {"rc", {{"cascadeCount", 1}}}}}}).ssgi;
    Require(rc.method == ScreenSpaceGiMethod::RadianceCascades && rc.rc == RadianceCascadeSettings{.cascadeCount = 1},
        "partial RC configuration lost its defaults");
    for (const auto& gi : {slices, march, rc}) {
        Require(gi.skyMode == SsgiSkyMode::LegacyIbl && gi.skyIntensity == 1.f && gi.skyContribution == 1.f &&
            !gi.SkyActive() && !gi.DebugOnly(), "existing SSGI scenes must preserve legacy diffuse IBL");
    }
    for (bool upper : {false, true}) {
        const auto sky = DeserializeRenderSettings({{"ssgi", {{"skyMode", 1}, {"skyIntensity", upper ? 8 : 0},
            {"skyContribution", upper ? 1 : 0}}}});
        Require(sky.ssgi.skyMode == SsgiSkyMode::Ssgi && sky.ssgi.SkyActive() == upper &&
            sky.ssgi.skyIntensity == (upper ? 8.f : 0.f) && sky.ssgi.skyContribution == (upper ? 1.f : 0.f) &&
            DeserializeRenderSettings(SerializeRenderSettings(sky)).ssgi == sky.ssgi,
            "SSGI sky settings must preserve both endpoints");
    }
    Require(legacySettings && legacySettings->shadowMapResolution == 4096, "legacy scenes must retain 4096 shadow maps");
    Require(ValidatedShadowMapResolution(0) == 4096 && ValidatedShadowMapResolution(8192) == 4096,
        "unsupported runtime shadow map sizes must fall back to 4096");
    for (uint32_t size : {1024u, 2048u, 4096u}) {
        RenderSettings settings;
        settings.shadowMapResolution = size;
        Require(DeserializeRenderSettings(SerializeRenderSettings(settings)).shadowMapResolution == size,
            "shadow map tier did not round trip");
    }
    Require(legacySettings && legacySettings->volumetricLighting == VolumetricLightingSettings{},
        "legacy render settings did not retain the volumetric defaults");
    legacyRendering[kSceneRenderSettings]["volumetricLighting"] = {{"enabled", true}};
    const auto partialSettings = ReadSceneRenderSettings(legacyRendering);
    Require(partialSettings && partialSettings->volumetricLighting == VolumetricLightingSettings{.enabled = true},
        "partial volumetric settings did not retain the omitted defaults");
    auto imported = valid;
    imported["models"].push_back({{"id","import1"},{"asset","Assets/Models/example.glb"},
        {"physicsType",0},{"mass",0},{"transform",Identity()}});
    imported["entities"][2]["model"]={{"instance","import1"},{"part",0}};
    imported["entities"][2]["status"]["physics"]=true;
    ValidateSceneDocument(imported);
    MaterialInstance instance;
    instance.baseColorFactor = {0.4f, 0.3f, 0.2f, 0.75f};
    instance.emissiveFactor = {1.25f, 0.05f, 0.1f};
    instance.metallicFactor = 0.2f;
    instance.roughnessFactor = 0.5f;
    instance.properties = {-0.8f, 0.7f, 2.1f, 0.35f, 1.4f, {1.2f, 0.75f, 0.5f}, true};
    auto phaseOne = SerializeMaterialInstance(instance);
    VisitMaterialExtensions(instance.properties, [&](const char* key, auto&) { phaseOne["properties"].erase(key); });
    Require(DeserializeMaterialInstance(phaseOne) == instance, "phase-one material acquired visible optical effects");
    auto partial = phaseOne;
    partial["properties"]["clearcoatFactor"] = 0.8f;
    auto onlyCoat = instance;
    onlyCoat.properties.clearcoatFactor = 0.8f;
    Require(DeserializeMaterialInstance(partial) == onlyCoat, "partial surface parameters lost their defaults");
    auto& p = instance.properties;
    p.fadeOutDistance = 22.f;
    p.clearcoatFactor = .9f; p.clearcoatRoughness = .25f; p.clearcoatNormalScale = -.75f;
    p.sheenColor = {.7f, .05f, .2f}; p.sheenRoughness = .6f;
    p.anisotropyStrength = .65f; p.anisotropyRotation = -1.9f;
    p.diffuseTransmissionFactor = .3f; p.diffuseTransmissionColor = {.1f, .9f, .5f};
    p.parallaxScale = .2f; p.parallaxSteps = 64; p.heightSource = 4;
    p.transmissionFactor = .75f; p.thickness = .2f; p.attenuationColor = {.3f, .8f, .7f};
    p.attenuationDistance = .7f; p.subsurfaceFactor = .45f; p.subsurfaceRadius = .07f;
    p.subsurfaceColor = {1.f, .5f, .1f};
    p.iridescenceFactor = .8f; p.iridescenceIor = 1.4f;
    p.iridescenceThicknessMin = 0; p.iridescenceThicknessMax = 630.f;
    p.useExtensionTextures = false;
    const auto serialized = SerializeMaterialInstance(instance);
    imported["entities"][2]["materialInstance"] = serialized;
    ValidateSceneDocument(imported);
    Require(DeserializeMaterialInstance(Json::parse(serialized.dump())) == instance,
        "material instance did not round trip");
    bad([&](Json& j) { j["entities"][2]["materialInstance"] = serialized; },
        "accepted a material instance without a model part");
    const auto badMaterial = [&](auto mutate) {
        auto invalid = imported;
        mutate(invalid["entities"][2]["materialInstance"]);
        Reject([&] { ValidateSceneDocument(invalid); }, "accepted an invalid material instance");
    };
    badMaterial([](Json& m) { m["baseColorFactor"] = {0, 0, 0}; });
    badMaterial([](Json& m) { m["roughnessFactor"] = true; });
    badMaterial([](Json& m) { m["properties"]["normalScale"] = std::numeric_limits<double>::infinity(); });
    badMaterial([](Json& m) { m["properties"]["specularColorFactor"][0] = -1; });
    badMaterial([](Json& m) { m["properties"]["ior"] = 0.9; });
    badMaterial([](Json& m) { m["properties"]["useSpecularTextures"] = 1; });
    badMaterial([](Json& m) { m["properties"].erase("emissiveStrength"); });
    badMaterial([](Json& m) { m["properties"]["fadeOutDistance"] = -1; });
    badMaterial([](Json& m) { m["properties"]["clearcoatFactor"] = -0.1; });
    badMaterial([](Json& m) { m["properties"]["sheenColor"][2] = 1.1; });
    badMaterial([](Json& m) { m["properties"]["anisotropyRotation"] = nullptr; });
    badMaterial([](Json& m) { m["properties"]["diffuseTransmissionColor"] = {1, 0}; });
    badMaterial([](Json& m) { m["properties"]["heightSource"] = 5; });
    badMaterial([](Json& m) { m["properties"]["parallaxSteps"] = 12.5; });
    badMaterial([](Json& m) { m["properties"]["parallaxSteps"] = 4294967320ULL; });
    badMaterial([](Json& m) { m["properties"]["parallaxSteps"] = 7; });
    badMaterial([](Json& m) { m["properties"]["parallaxScale"] = .21; });
    badMaterial([](Json& m) { m["properties"]["transmissionFactor"] = 1.01; });
    badMaterial([](Json& m) { m["properties"]["attenuationDistance"] = -1; });
    badMaterial([](Json& m) { m["properties"]["subsurfaceRadius"] = 0; });
    badMaterial([](Json& m) { m["properties"]["iridescenceThicknessMin"] = 720; });
    badMaterial([](Json& m) { m["properties"]["iridescenceIor"] = .5; });
    badMaterial([](Json& m) { m["properties"]["useExtensionTextures"] = 1; });
    auto snapshot = Json{{"Entities", Json::array({{{"Name","Mesh"}, {"Position",{0,0,0}},
        {"Rotation",{0,0,0}}, {"Scale",{1,1,1}}, {"MaterialInstance",serialized}}})}};
    ValidateSceneSnapshot(snapshot);
    snapshot["Entities"][0]["MaterialInstance"]["metallicFactor"] = 1.5;
    Reject([&] { ValidateSceneSnapshot(snapshot); }, "accepted an invalid native material instance");
    std::puts("PASS PBR phases 1-4: backward compatibility, all factors, generic and native snapshot validation");
    for (const char* path : {"../escape.glb", "Assets/../escape.glb", "C:/escape.glb", "Assets\\model.glb"}) {
        auto invalid = imported; invalid["models"][0]["asset"]=path;
        Reject([&] { ValidateSceneDocument(invalid); }, "accepted escaping model path");
    }
    auto duplicate = imported;
    duplicate["entities"].push_back(Entity("duplicate", "Duplicate"));
    duplicate["entities"].back()["model"]={{"instance","import1"},{"part",0}};
    Reject([&] { ValidateSceneDocument(duplicate); }, "accepted duplicate model part");
    std::puts("PASS scene schema: identity, hierarchy, matrix, camera and resource-reference validation");
}

static void AnimationDocuments() {
    auto document = Document();
    document["models"].push_back({{"id","actor"},{"asset","Assets/Models/character.glb"},
        {"physicsType",0},{"mass",1},{"transform",Identity()}});
    document["entities"][1]["model"] = {{"instance","actor"},{"part",1}};
    ValidateSceneDocument(document); // Schema 1 models may omit the animator entirely.
    Animator a;
    a.animIndex = 0;
    a.speed = -1.25f;
    a.playing = false;
    a.looping = false;
    a.rootMotionNode = 0;
    a.extractRootRotation = true;
    a.currentState = "Move";
    a.parameters = {{"speed", 0.7f}, {"grounded", 1.f}};
    a.states = {{"Move", 0, false, "speed", {{0.f, 0}, {1.5f, 1}}}, {"Idle", 1, true, "", {}}};
    a.transitions = {{"Move", "Idle", .25f, {{"speed", AnimatorCompare::Less, .15f},
        {"grounded", AnimatorCompare::Equal, 1.f}}}, {"Idle", "Move", 0, {}}};
    a.events = {{0, .5f, "Step"}, {1, 0, "Start"}};
    a.currentTime = .7f;
    a.firedEvents = {"Transient"};
    a.rootDelta = {2, 1, 0};
    a.rootRotationDelta = {0, 0, 1, 0};
    a.fade.duration = .5f;
    const std::vector<TwoBoneIK> chains{{0,1,2, {1,2,3}, {0,1,0}, .7f, true, true, true}};
    const std::vector<BoneConstraint> constraints{{1, {-30,-20,-10}, {5,10,15}, true}};
    auto& config = document["models"][0]["animator"];
    config = SerializeSceneAnimation(a, chains, constraints);
    ValidateSceneDocument(document);
    const auto saved = Json::parse(config.dump());
    auto legacy = saved;
    legacy.erase("extractRootRotation");
    Require(!DeserializeSceneAnimation(legacy).animator.extractRootRotation,
        "legacy animation unexpectedly extracted root rotation");
    auto decoded = DeserializeSceneAnimation(saved);
    Require(SerializeSceneAnimation(decoded.animator, decoded.chains, decoded.constraints) == saved,
        "animation configuration did not round trip");
    const auto& restored = decoded.animator;
    Require(restored.currentState == "Move" && restored.parameters == a.parameters && restored.speed == a.speed &&
        !restored.playing && !restored.looping && restored.rootMotionNode == 0 && restored.extractRootRotation &&
        restored.events.at(1).name == "Start" &&
        restored.states.at(0).blendTree.at(1).threshold == 1.5f &&
        restored.transitions.at(0).conditions.at(1).comparison == AnimatorCompare::Equal &&
        restored.transitions.at(1).conditions.empty() && decoded.chains.at(0).target == chains[0].target &&
        decoded.chains.at(0).worldSpace && decoded.chains.at(0).stretch &&
        decoded.constraints.at(0).maxDegrees == constraints[0].maxDegrees,
        "authored animator or rig values changed");
    Require(decoded.animator.currentTime == 0 && !decoded.animator.Fading() && decoded.animator.firedEvents.empty() &&
        decoded.animator.rootDelta == glm::vec3(0) && decoded.animator.rootRotationDelta == glm::quat(1, 0, 0, 0),
        "transient animation state was persisted");
    std::vector<EngineNode> nodes(3);
    nodes[1].parentIndex = 0;
    nodes[2].parentIndex = 1;
    std::vector<EngineAnimation> clips(2);
    clips[0].duration = 2.f;
    clips[1].duration = 1.f;
    const auto bind = [&](const SceneAnimation& s) {
        ValidateSceneAnimationBindings(s.animator, s.chains, s.constraints, nodes, clips);
    };
    bind(decoded);
    decoded.animator.Rewind(clips);
    Require(decoded.animator.currentTime == 2.f && !decoded.animator.playing,
        "reverse playback lost its starting phase or playing flag");
    const auto bad = [&](auto mutate) {
        auto invalid = document;
        mutate(invalid["models"][0]["animator"]);
        Reject([&] { ValidateSceneDocument(invalid); }, "accepted invalid animator configuration");
    };
    bad([](Json& j) { j.erase("events"); });
    bad([](Json& j) { j["playing"] = 1; });
    bad([](Json& j) { j["speed"] = std::numeric_limits<double>::infinity(); });
    bad([](Json& j) { j["rootMotionNode"] = -2; });
    bad([](Json& j) { j["rootMotionNode"] = -1; });
    bad([](Json& j) { j["extractRootRotation"] = 1; });
    bad([](Json& j) { j["animIndex"] = 4294967296ULL; });
    bad([](Json& j) { j["currentState"] = "Missing"; });
    bad([](Json& j) { j["parameters"]["speed"] = true; });
    bad([](Json& j) { j["states"][1]["name"] = "Move"; });
    bad([](Json& j) { j["states"][1]["animIndex"] = -1; });
    bad([](Json& j) { j["states"][0]["blendTree"][1]["threshold"] = 0; });
    bad([](Json& j) { j["states"][0]["blendParameter"] = ""; });
    bad([](Json& j) { j["states"][0]["blendParameter"] = "undeclared"; });
    bad([](Json& j) { j["parameters"].erase("grounded"); });
    bad([](Json& j) { j["transitions"][0]["conditions"][0]["comparison"] = 6; });
    bad([](Json& j) { j["transitions"][0]["fadeSeconds"] = -.1f; });
    bad([](Json& j) { j["transitions"][0]["to"] = "Unknown"; });
    bad([](Json& j) { j["events"][0]["time"] = -1; });
    bad([](Json& j) { j["events"][0]["name"] = ""; });
    bad([](Json& j) { j["chains"][0]["mid"] = -1; });
    bad([](Json& j) { j["chains"][0]["target"] = {1,2}; });
    bad([](Json& j) { j["chains"][0]["weight"] = 1.1f; });
    bad([](Json& j) { j["constraints"][0]["minDegrees"][0] = 6; });
    bad([](Json& j) { j["constraints"][0]["maxDegrees"][0] = 181; });
    const auto stale = [&](auto mutate) {
        auto invalid = decoded;
        mutate(invalid);
        Reject([&] { bind(invalid); }, "accepted animation binding to a missing GLB resource");
    };
    stale([](auto& s) { s.animator.events[0].time = 2.1f; });
    stale([](auto& s) { s.animator.rootMotionNode = 3; });
    stale([](auto& s) { s.animator.states[0].blendTree[0].animIndex = 2; });
    stale([](auto& s) { std::swap(s.chains[0].mid, s.chains[0].end); });
    stale([](auto& s) { s.constraints[0].node = 3; });
    config["chains"][0]["enabled"] = false;
    config["chains"][0]["mid"] = -1;
    config["constraints"][0]["enabled"] = false;
    config["constraints"][0]["node"] = -1;
    bind(DeserializeSceneAnimation(config));
    config = SerializeSceneAnimation(Animator{}, {}, {});
    ValidateSceneDocument(document);
    bind(DeserializeSceneAnimation(config));
    std::puts("PASS scene animator, graph, events, root motion, IK, constraints, transient isolation and GLB references");
}

static void SkyboxAssets() {
    Fixture fixture;
    const auto assets = fixture.root / "source/Assets";
    const auto file = fixture.root / "saved/Sky.steerproj";
    Write(assets / "Skybox/StandardCubeMap.png", "default");
    Write(assets / "Skybox/Main.png", "main");
    const auto source = fixture.root / fs::u8path("external/清晨.HDR");
    Write(source, "hdr fixture for resource path tests");
    const auto imported = asset_import::ImportFile(source, assets, assets / "Skybox");
    const std::string asset = "Skybox/清晨.HDR";
    Require(ResolveSkyboxAsset(assets, asset) == fs::canonical(imported), "HDR import failed to resolve a Unicode name");
    for (const auto* path : {"a.HDR", "a.pNg", "a.Jpg", "a.JPEG"}) ValidateSkyboxAsset(path);
    auto document = Document();
    RenderSettings settings;
    settings.environment.backgroundEv = -1.75f;
    document[kSceneRenderSettings] = SerializeRenderSettings(settings);
    const auto project = project_storage::Save(file, assets, document);
    const auto [copy, pinned] = project_storage::SaveSceneAs(project, project.assetRoot, "main", "Sky copy", document);
    const auto copied = copy.ReadScene(copy.scenes.back().id);
    Require(pinned == "Skybox/Main.png" && ReadSceneRenderSettings(copied)->environment.skyboxAsset == pinned &&
        copy.ReadScene("main") == document, "Save Scene As lost the filename-based sky or edited the original");
    settings.environment.skyboxAsset = asset;
    SkyboxStatus status{"Skybox/Main.png", {}, true, {}};
    const auto pending = SettingsForSave(settings, status);
    Require(pending.environment.skyboxAsset.empty() && pending.environment.backgroundEv == -1.75f &&
        settings.environment.skyboxAsset == asset, "pending selection changed the saved automatic sky or the live selection");
    status.activeSelection = status.activeAsset;
    Require(SettingsForSave(settings, status).environment.skyboxAsset == status.activeAsset,
        "pending selection replaced a published explicit sky");
    status.loading = false;
    Require(SettingsForSave(settings, status) == settings, "published skybox was not saved");
    document[kSceneRenderSettings] = SerializeRenderSettings(settings);
    const auto [explicitCopy, unchanged] = project_storage::SaveSceneAs(copy, copy.assetRoot, "main", "Dawn", document);
    const auto id = explicitCopy.scenes.back().id;
    Require(unchanged.empty() && ReadSceneRenderSettings(explicitCopy.ReadScene(id)) == settings,
        "Save Scene As changed an explicit HDR environment or EV");
    const auto exported = project_storage::Save(fixture.root / "saved/Export.steerproj", explicitCopy.assetRoot,
        document, &explicitCopy, id);
    Require(Read(ResolveSkyboxAsset(exported.assetRoot, asset)) == Read(source) &&
        ReadSceneRenderSettings(exported.ReadScene(id)) == settings, "Save Project As did not package an explicit skybox");
    const auto path = ResolveSkyboxAsset(exported.assetRoot, asset);
    Write(path, "");
    Reject([&] { exported.ReadScene(id); }, "accepted empty skybox");
    fs::remove(path);
    Reject([&] { exported.ReadScene(id); }, "accepted missing skybox");
    std::error_code error;
    fs::create_symlink(source, path, error);
    if (!error) Reject([&] { exported.ReadScene(id); }, "accepted skybox symlink outside the project");
    std::puts("PASS skybox assets: relative paths, HDR import, EV, legacy scene copy, explicit binding, relocation and preflight");
}

static void SunEffects() {
    const auto fromSun = [](const Json& sun) {
        return DeserializeRenderSettings({{"environment", {{"sun", sun}}}});
    };
    const auto defaults = fromSun(Json::object()).environment.sun;
    Require(defaults.diskEnabled && defaults.lensFlareEnabled && defaults.diameterDegrees == 0.53f,
        "default sun and camera flare should follow the primary light");
    SunSettings flareOnly;
    flareOnly.diskEnabled = false;
    Require(fromSun({{"diskEnabled", false}}).environment.sun == flareOnly,
        "disabling the sun disk also changed lens flare defaults");
    for (const auto& invalid : std::vector<Json>{
            Json::array(), nullptr, {{"diskEnabled", 1}}, {{"lensFlareEnabled", "true"}},
            {{"diameterDegrees", 0.09}}, {{"diameterDegrees", 5.01}}, {{"diskIntensity", 10.01}},
            {{"haloIntensity", 5.01}}, {{"flareIntensity", 5.01}}, {{"ghostIntensity", 3.01}},
            {{"streakIntensity", 3.01}}, {{"diskIntensity", -0.01}}, {{"flareIntensity", -0.01}},
            {{"streakIntensity", std::numeric_limits<double>::infinity()}}})
        Reject([&] { fromSun(invalid); }, "invalid sun settings accepted");
    auto settings = fromSun({{"lensFlareEnabled", false}, {"diameterDegrees", 0.1}, {"diskIntensity", 10.0},
        {"haloIntensity", 5.0}, {"flareIntensity", 5.0}, {"ghostIntensity", 0.0}, {"streakIntensity", 3.0}});
    const auto& sun = settings.environment.sun;
    Require(sun.diskEnabled && !sun.lensFlareEnabled && sun.diameterDegrees == 0.1f &&
        sun.diskIntensity == 10.f && sun.haloIntensity == 5.f && sun.flareIntensity == 5.f &&
        sun.ghostIntensity == 0.f && sun.streakIntensity == 3.f, "sun effect limits were not loaded");
    Require(DeserializeRenderSettings(SerializeRenderSettings(settings)) == settings,
        "image sky lost sun controls with flare disabled");
    std::puts("PASS sun disk and lens flare defaults, independent switches, numeric limits and round trip");
}

static void AtmosphereAssets() {
    const auto partial = DeserializeRenderSettings({{"environment", {{"atmosphere", {{"enabled", true}}}}}});
    AtmosphereSettings expected;
    expected.enabled = true;
    Require(partial.environment.atmosphere == expected, "a partial atmosphere did not inherit defaults");
    for (const auto& invalid : std::vector<Json>{
            false, Json::array(), {{"enabled", 1}}, {{"useTimeOfDay", "false"}}, {{"animateTime", 0}},
            {{"clouds", nullptr}}, {{"timeHours", -0.1}}, {{"timeHours", 24.1}}, {{"dayLengthSeconds", 6.99}},
            {{"overrideCycleSpeed", 1}}, {{"overrideDayLengthSeconds", 6.99}}, {{"overrideDayLengthSeconds", 86401}},
            {{"dayLengthSeconds", 86401}}, {{"latitude", 91}}, {{"northDegrees", -181}}, {{"dayOfYear", 0}},
            {{"dayOfYear", 366}}, {{"dayOfYear", 1.5}}, {{"sunIntensity", -1}}, {{"rayleigh", 0}},
            {{"mie", 5.01}}, {{"ozone", -0.01}}, {{"cloudCoverage", 1.01}}, {{"cloudDensity", -1}},
            {{"cloudHeight", 199}}, {{"windSpeed", 151}}, {{"windDegrees", 181}}, {{"cloudShadow", -0.1}},
            {{"sunIntensity", std::numeric_limits<double>::infinity()}}}) {
        Reject([&] { DeserializeRenderSettings({{"environment", {{"atmosphere", invalid}}}}); },
            "accepted invalid atmosphere settings");
    }
    Fixture fixture;
    const auto assets = fixture.root / "source/Assets";
    Write(assets / "Skybox/Main.png", "unused scene sky");
    auto settings = partial;
    settings.environment.skyboxAsset = "Skybox/Optional.hdr";
    settings.environment.sun.diskEnabled = false;
    settings.environment.sun.diameterDegrees = 5.f;
    settings.environment.sun.ghostIntensity = 3.f;
    auto& a = settings.environment.atmosphere;
    a.useTimeOfDay = a.animateTime = true;
    a.clouds = false;
    a.timeHours = 17.375f;
    a.dayLengthSeconds = 7.f;
    a.overrideDayLengthSeconds = 21.5f;
    Require(DeserializeRenderSettings(SerializeRenderSettings(settings)) == settings,
        "disabled speed override lost its saved length or rejected a seven-second day");
    a.overrideCycleSpeed = true;
    a.overrideDayLengthSeconds = 7.f;
    a.dayLengthSeconds = 86400.f;
    a.latitude = -90.f;
    a.northDegrees = 180.f;
    a.dayOfYear = 365;
    a.sunIntensity = 30.f;
    a.rayleigh = 0.1f;
    a.mie = 5.f;
    a.ozone = 0.f;
    a.cloudCoverage = 0.9f;
    a.cloudDensity = 4.f;
    a.cloudHeight = 200.f;
    a.windSpeed = 0.f;
    a.windDegrees = -180.f;
    a.cloudShadow = 1.f;
    SkyboxStatus status{};
    status.dynamicSky = status.updatingIbl = true;
    status.solarTime = 22.f;
    auto scene = Document();
    scene[kSceneRenderSettings] = SerializeRenderSettings(SettingsForSave(settings, status));
    auto project = project_storage::Save(fixture.root / "saved/Solar.steerproj", assets, scene);
    Require(ReadSceneRenderSettings(project.ReadScene("main")) == settings,
        "project round trip lost atmosphere settings or saved the advancing clock");
    const auto [copy, pinned] = project_storage::SaveSceneAs(project, project.assetRoot, "main", "Sunrise", scene);
    Require(pinned.empty() && ReadSceneRenderSettings(copy.ReadScene(copy.scenes.back().id)) == settings,
        "Save Scene As changed the atmosphere or its remembered image");
    auto noImage = scene;
    noImage[kSceneRenderSettings] = SerializeRenderSettings(partial);
    const auto [other, image] = project_storage::SaveSceneAs(copy, copy.assetRoot, "main", "Noon", noImage);
    Require(image.empty() && ReadSceneRenderSettings(other.ReadScene(other.scenes.back().id)) == partial,
        "Save Scene As assigned an unrelated scene image to the physical atmosphere");
    scene[kSceneRenderSettings]["environment"]["skyboxAsset"] = "../outside.hdr";
    Reject([&] { ValidateSceneDocumentAssets(scene, assets); }, "unsafe remembered sky path accepted");
    a.enabled = false;
    status.loading = true;
    status.activeSelection = "Skybox/Main.png";
    const auto pending = SettingsForSave(settings, status);
    Require(pending.environment.atmosphere.enabled && pending.environment.skyboxAsset == status.activeSelection &&
        !a.enabled && pending.environment.atmosphere.timeHours == a.timeHours,
        "an image pending upload replaced the active atmosphere when saving");
    scene[kSceneRenderSettings] = SerializeRenderSettings(settings);
    Require(ReadSceneRenderSettings(scene) == settings, "image mode forgot the atmosphere controls");
    Reject([&] { ValidateSceneDocumentAssets(scene, assets); }, "missing sky image accepted in image mode");
    std::puts("PASS atmosphere: solar clock, cloud settings, bounds, optional images and saved project");
}

static void GiLightingDocuments() {
    auto settings = DeserializeRenderSettings({{"ssgi", {{"enabled", true}, {"intensity", 3.5}}},
        {"ddgi", {{"enabled", true}, {"intensity", 8}, {"skyContribution", 0.65}}}});
    const auto legacy = SerializeRenderSettings(settings);
    Require(settings.giLighting.mode == GiLightingMode::Legacy && !legacy.contains("giLighting"),
        "legacy scene unexpectedly opted into unified GI");
    settings.giLighting.debugView = GiDebugView::Gains;
    Require(SerializeRenderSettings(settings) == legacy, "GI diagnostics changed a legacy snapshot");

    auto partial = legacy;
    partial["giLighting"] = {{"mode", 1}, {"debugView", 4}};
    auto unified = DeserializeRenderSettings(partial);
    const auto& defaults = unified.giLighting;
    Require(defaults.mode == GiLightingMode::Unified && defaults.quality == GiQuality::Balanced &&
        defaults.intensity == 1.f && defaults.skyIntensity == 1.f && defaults.multiBounce &&
        defaults.debugView == GiDebugView::Off, "partial GI lighting settings changed the defaults");
    for (const auto mode : {GiLightingMode::Legacy, GiLightingMode::Unified}) {
        unified.giLighting.mode = mode;
        unified.giLighting.quality = GiQuality::Low;
        unified.giLighting.intensity = 0.f;
        unified.giLighting.skyIntensity = GiLightingSettings::kMaxIntensity;
        unified.giLighting.multiBounce = false;
        auto preview = unified;
        preview.giLighting.debugView = GiDebugView::Gains;
        preview.ddgi.unifiedLighting = preview.ssgi.unifiedLighting = true;
        preview.ddgi.unifiedView = preview.ssgi.unifiedView = GiDebugView::Sky;
        const auto saved = SerializeRenderSettings(preview);
        Json native = {{"Entities", Json::array()}, {kSceneRenderSettings, saved}};
        ValidateSceneSnapshot(native);
        const auto restored = ReadSceneRenderSettings(native);
        Require(!saved.at("giLighting").contains("debugView") && restored == unified &&
            saved.at("ssgi") == legacy.at("ssgi") && saved.at("ddgi") == legacy.at("ddgi"),
            "GI lighting round trip lost saved settings or changed backend controls");
        const auto resolved = ResolveGiLighting(*restored);
        if (mode == GiLightingMode::Legacy)
            Require(resolved.ddgi == settings.ddgi && resolved.ssgi == settings.ssgi, "lost legacy GI after reload");
        else
            Require(resolved.ddgi.unifiedLighting && resolved.ssgi.unifiedLighting &&
                resolved.ddgi.intensity == 0.f && resolved.ssgi.intensity == 0.f &&
                resolved.ddgi.skyIntensity == GiLightingSettings::kMaxIntensity &&
                resolved.ssgi.skyIntensity == GiLightingSettings::kMaxIntensity && !resolved.ddgi.multiBounce,
                "unified GI controls were not applied after reload");
    }
    for (const auto& invalid : {Json(false), Json{{"mode", -1}}, Json{{"mode", 2}}, Json{{"quality", 1.5}},
         Json{{"quality", 3}}, Json{{"intensity", -0.01}}, Json{{"intensity", 4.01}},
         Json{{"skyIntensity", -0.01}}, Json{{"skyIntensity", 4.01}}, Json{{"skyIntensity", "1"}},
         Json{{"intensity", std::numeric_limits<double>::infinity()}}, Json{{"multiBounce", 1}}}) {
        auto scene = Document();
        scene[kSceneRenderSettings]["giLighting"] = invalid;
        Reject([&] { ValidateSceneDocument(scene); }, "scene accepted invalid GI lighting");
        Reject([&] { ValidateSceneSnapshot(scene); }, "snapshot accepted invalid GI lighting");
    }
    std::puts("PASS GI lighting defaults, saved backend controls, transient diagnostics and bounds");
}

static void IndependentEmitterDocuments() {
    auto settings = DeserializeRenderSettings({{"giEnabled", false}, {"ddgi", {{"emitterPolicy", 2},
        {"restirDi", true}, {"restirV2", true}, {"restirHistory", 9}}}});
    Require(!settings.giEnabled && !settings.independentEmitters && settings.emitterIntensity == 1.f &&
        settings.unifiedDi && settings.localLightShare == 0.5f &&
        settings.adaptiveUnifiedDi && settings.diImportance == 0.85f && settings.diStability == 0.8f &&
        settings.diVisibilityBudget == 2 && settings.enhancedEmitterDi && settings.emitterRange == 1.35f &&
        settings.emitterDirection == 0.65f && settings.emitterSpecular == 0.7f &&
        settings.emitterRoughness == 0.18f && settings.emitterCalibration == 0.5f &&
        settings.stableEmitterDi && settings.emitterSpecularImportance == .8f && settings.emitterSpecularHistory == 32 &&
        settings.emitterSpecularResponse == .8f && !settings.emitterOnly &&
        settings.localSpecularVisibility && settings.localVisibilityDistance == 32.f &&
        settings.localVisibilityBudget == 2 && !settings.localVisibilityOnly &&
        settings.localVisibilityMode == 3 && settings.localVisibilityReuse == .85f && settings.localLightRadius == .08f &&
        settings.localPenumbraAngle == .6f && settings.localPenumbraRefine &&
        settings.ddgi.emitterPolicy == DdgiEmitterPolicy::Off, "Old scene changed emitter defaults");
    const RenderSettings defaults;
    const auto blank = SerializeRenderSettings(defaults);
    Require(!blank.contains("independentEmitters") && !blank.contains("unifiedDi") &&
        !blank.contains("localSpecularVisibility") && !blank.contains("localVisibilityDistance") &&
        !blank.contains("localVisibilityBudget") && !blank.contains("localVisibilityOnly") &&
        !blank.contains("localVisibilityMode") && !blank.contains("localVisibilityReuse") && !blank.contains("localLightRadius") &&
        !blank.contains("localPenumbraAngle") && !blank.contains("localPenumbraRefine") &&
        !blank.contains("adaptiveUnifiedDi") && !blank.contains("enhancedEmitterDi") && !blank.contains("stableEmitterDi") &&
        !defaults.ddgi.restirDi && !defaults.ddgi.restirV2 && defaults.IndependentEmitterSettings().restirDi &&
        defaults.IndependentEmitterSettings().restirV2 && DeserializeRenderSettings(blank) == defaults,
        "New sampler modified integrated DDGI or lost the sparse default");
    for (bool enabled : {false, true}) {
        auto local = defaults;
        local.localSpecularVisibility = enabled;
        local.localVisibilityDistance = 48.5f;
        local.localVisibilityBudget = 3;
        local.localVisibilityMode = enabled ? 2 : 1;
        local.localVisibilityReuse = .5f;
        local.localLightRadius = .25f;
        local.localVisibilityOnly = true;
        auto saved = SerializeRenderSettings(local);
        Require(saved.at("localSpecularVisibility") == enabled && !saved.contains("localVisibilityOnly") &&
            saved.at("localVisibilityDistance") == 48.5f && saved.at("localVisibilityBudget") == 3,
            "Local visibility settings were not sparse");
        saved["localVisibilityOnly"] = true;
        local.localVisibilityOnly = false;
        Require(DeserializeRenderSettings(saved) == local, "Local visibility round trip changed settings");
    }
    const auto hard = DeserializeRenderSettings({{"localSpecularVisibility",true}});
    Require(hard.localSpecularVisibility && hard.localVisibilityMode == 0, "Lost legacy 12.6 selection");
    const auto parked = DeserializeRenderSettings({{"localVisibilityMode",2}});
    Require(!parked.localSpecularVisibility && parked.localVisibilityMode == 2, "Re-enabled disabled 12.8 shadows");
    for (int mode = 0; mode <= 3; ++mode) {
        for (bool visible : {false,true}) {
            auto preset = defaults;
            preset.localSpecularVisibility = visible;
            preset.localVisibilityMode = mode;
            const auto saved = SerializeRenderSettings(preset);
            const bool overrideSaved = !visible || mode != 3;
            Require(saved.contains("localSpecularVisibility") == overrideSaved &&
                saved.contains("localVisibilityMode") == overrideSaved &&
                DeserializeRenderSettings(saved) == preset, "Local shadow selection lost on save");
        }
    }
    auto budget = defaults;
    budget.localPenumbraAngle = 1.25f;
    budget.localPenumbraRefine = false;
    Require(DeserializeRenderSettings(SerializeRenderSettings(budget)) == budget, "Penumbra budget round trip");
    for (bool upper : {false, true}) {
        auto local = defaults;
        local.localVisibilityDistance = upper ? 151.f : 0.f;
        local.localVisibilityBudget = upper ? 5 : 0;
        local.localVisibilityMode = upper ? 4 : -1;
        local.localPenumbraAngle = upper ? 3.5f : -1.f;
        local.localVisibilityReuse = local.localLightRadius = upper ? 2.f : -1.f;
        const auto loaded = DeserializeRenderSettings({{"localVisibilityDistance", local.localVisibilityDistance},
            {"localVisibilityMode",local.localVisibilityMode},{"localVisibilityReuse",local.localVisibilityReuse},
            {"localLightRadius",local.localLightRadius},{"localPenumbraAngle",local.localPenumbraAngle},
            {"localVisibilityBudget", local.localVisibilityBudget}});
        const auto saved = SerializeRenderSettings(local);
        Require(loaded.localVisibilityDistance == (upper ? 150.f : 1.f) && loaded.localVisibilityBudget == (upper ? 4 : 1) &&
            saved.at("localVisibilityDistance") == loaded.localVisibilityDistance &&
            loaded.localPenumbraAngle == (upper ? 3.f : 0.f) && saved.at("localPenumbraAngle") == loaded.localPenumbraAngle &&
            loaded.localVisibilityMode == (upper ? 3 : 0) && loaded.localLightRadius == (upper ? 1.f : 0.f) &&
            loaded.localVisibilityReuse == loaded.localLightRadius && saved.at("localVisibilityMode") == loaded.localVisibilityMode &&
            saved.at("localLightRadius") == loaded.localLightRadius && saved.at("localVisibilityReuse") == loaded.localVisibilityReuse &&
            saved.at("localVisibilityBudget") == loaded.localVisibilityBudget, "Local visibility bounds not enforced");
    }
    // Simulate pre-12.5 sparse files, including 12.4 with no stable flag.
    for (int method = 0; method <= 6; ++method) {
        Json scene = {{"independentEmitters", true}};
        if (method >= 1) scene["ddgi"]["restirDi"] = true;
        if (method >= 2) scene["ddgi"]["restirV2"] = true;
        if (method >= 3) scene["unifiedDi"] = true;
        if (method >= 4) scene["adaptiveUnifiedDi"] = true;
        if (method >= 5) scene["enhancedEmitterDi"] = true;
        if (method >= 6) scene["stableEmitterDi"] = true;
        auto loaded = DeserializeRenderSettings(scene);
        Require(loaded.localSpecularVisibility && loaded.localVisibilityMode == 3,
            "Unspecified local shadows should use adaptive penumbra");
        Require(loaded.unifiedDi == (method >= 3) && loaded.adaptiveUnifiedDi == (method >= 4) &&
            loaded.enhancedEmitterDi == (method >= 5) && loaded.stableEmitterDi == (method == 6) &&
            loaded.IndependentEmitterSettings().restirDi == (method > 0) &&
            loaded.IndependentEmitterSettings().restirV2 == (method >= 2), "Saved emitter method overridden by default");
        for (bool on : {true, false}) {
            loaded.independentEmitters = on;
            Require(DeserializeRenderSettings(SerializeRenderSettings(loaded)) == loaded, "Emitter choice lost on toggle/save");
        }
    }
    settings.unifiedDi = settings.adaptiveUnifiedDi = settings.enhancedEmitterDi = settings.stableEmitterDi = false;
    for (bool enabled : {false, true}) {
        for (float intensity : {0.f, 1.f, 2.25f, 4.f}) {
            settings.independentEmitters = enabled;
            settings.emitterIntensity = intensity;
            settings.emitterOnly = true;
            auto saved = SerializeRenderSettings(settings);
            Require(saved.contains("independentEmitters") == enabled && saved.contains("emitterIntensity") == (intensity != 1.f) &&
                !saved.contains("emitterOnly"), "Emitter settings were not sparse");
            saved["emitterOnly"] = true;
            settings.emitterOnly = false;
            Require(ReadSceneRenderSettings({{kSceneRenderSettings, saved}}) == settings, "Lost emitter settings with GI off");
        }
    }
    for (bool unified : {false, true}) {
        settings.unifiedDi = unified;
        for (float share : {0.1f, 0.5f, 0.65f, 0.9f}) {
            settings.localLightShare = share;
            const auto saved = SerializeRenderSettings(settings);
            Require(saved.contains("unifiedDi") == unified && saved.contains("localLightShare") == (share != 0.5f) &&
                !saved.contains("adaptiveUnifiedDi") && !saved.contains("diImportance") &&
                !saved.contains("diStability") && !saved.contains("diVisibilityBudget") &&
                DeserializeRenderSettings(saved) == settings, "Unified DI sparse round trip failed");
        }
    }
    for (bool adaptive : {true, false}) {
        settings.adaptiveUnifiedDi = adaptive;
        settings.diImportance = 0.35f;
        settings.diStability = 0.7f;
        settings.diVisibilityBudget = 3;
        const auto saved = SerializeRenderSettings(settings);
        Require(saved.contains("adaptiveUnifiedDi") == adaptive && DeserializeRenderSettings(saved) == settings,
            "Adaptive unified DI lost tuning on round trip");
        for (const auto* key : {"enhancedEmitterDi", "emitterRange", "emitterDirection", "emitterSpecular",
             "emitterRoughness", "emitterCalibration", "stableEmitterDi", "emitterSpecularImportance",
             "emitterSpecularHistory", "emitterSpecularResponse"})
            Require(!saved.contains(key), "Default enhanced emitter settings were not sparse");
    }
    auto enhanced = settings;
    enhanced.adaptiveUnifiedDi = true;
    enhanced.emitterRange = 1.7f;
    enhanced.emitterDirection = 0.25f;
    enhanced.emitterSpecular = 0.f;
    enhanced.emitterRoughness = 0.32f;
    enhanced.emitterCalibration = 0.8f;
    enhanced.emitterSpecularImportance = 0.4f;
    enhanced.emitterSpecularHistory = 46;
    enhanced.emitterSpecularResponse = 0.6f;
    for (bool enabled : {true, false}) {
        enhanced.enhancedEmitterDi = enhanced.stableEmitterDi = enabled;
        const auto saved = SerializeRenderSettings(enhanced);
        Require(saved.contains("enhancedEmitterDi") == enabled && saved.contains("stableEmitterDi") == enabled &&
            DeserializeRenderSettings(saved) == enhanced,
            "Enhanced emitter tuning lost on round trip");
    }
    auto checkBounds = [&](const char* key, float RenderSettings::*field, float low, float high) {
        for (float input : {-1.f, 3.f}) {
            const float expected = input < 0.f ? low : high;
            enhanced.*field = input;
            Require(DeserializeRenderSettings({{key, input}}).*field == expected &&
                SerializeRenderSettings(enhanced).at(key).get<float>() == expected, key);
        }
    };
    checkBounds("emitterRange", &RenderSettings::emitterRange, 0.5f, 2.f);
    checkBounds("emitterDirection", &RenderSettings::emitterDirection, 0.f, 1.f);
    checkBounds("emitterSpecular", &RenderSettings::emitterSpecular, 0.f, 2.f);
    checkBounds("emitterRoughness", &RenderSettings::emitterRoughness, 0.06f, 0.6f);
    checkBounds("emitterCalibration", &RenderSettings::emitterCalibration, 0.f, 1.f);
    checkBounds("emitterSpecularImportance", &RenderSettings::emitterSpecularImportance, 0.f, 1.f);
    checkBounds("emitterSpecularResponse", &RenderSettings::emitterSpecularResponse, 0.f, 1.f);
    for (int value : {0, 85}) {
        enhanced.emitterSpecularHistory = value;
        const int expected = value == 0 ? 1 : 64;
        Require(DeserializeRenderSettings({{"emitterSpecularHistory", value}}).emitterSpecularHistory == expected &&
            SerializeRenderSettings(enhanced).at("emitterSpecularHistory") == expected, "Specular history not clamped");
    }
    for (bool upper : {false, true}) {
        settings.diImportance = upper ? 2.f : -1.f;
        settings.diStability = upper ? -1.f : 2.f;
        settings.diVisibilityBudget = upper ? 5 : 0;
        const auto loaded = DeserializeRenderSettings({{"diImportance", settings.diImportance},
            {"diStability", settings.diStability}, {"diVisibilityBudget", settings.diVisibilityBudget}});
        const auto saved = SerializeRenderSettings(settings);
        Require(loaded.diImportance == (upper ? 1.f : 0.f) && loaded.diStability == (upper ? 0.f : 1.f) &&
            loaded.diVisibilityBudget == (upper ? 4 : 1) && saved.at("diImportance") == loaded.diImportance &&
            saved.at("diStability") == loaded.diStability && saved.at("diVisibilityBudget") == loaded.diVisibilityBudget,
            "Adaptive unified DI bounds not enforced");
    }
    for (float share : {-1.f, 2.f}) {
        settings.localLightShare = share;
        const float expected = share < 0.f ? 0.1f : 0.9f;
        Require(DeserializeRenderSettings({{"localLightShare", share}}).localLightShare == expected &&
            SerializeRenderSettings(settings).at("localLightShare").get<float>() == expected, "Local light share not clamped");
    }
    for (const auto& invalid : {Json{{"independentEmitters", 1}}, Json{{"independentEmitters", "true"}},
         Json{{"unifiedDi", 1}}, Json{{"localLightShare", false}},
         Json{{"adaptiveUnifiedDi", 1}}, Json{{"diImportance", false}}, Json{{"diStability", "high"}},
         Json{{"diVisibilityBudget", 2.5}}, Json{{"stableEmitterDi", 1}}, Json{{"emitterSpecularImportance", true}},
         Json{{"emitterSpecularHistory", 4.5}}, Json{{"emitterSpecularResponse", "quick"}},
         Json{{"localVisibilityMode", 1.5}}, Json{{"localVisibilityReuse", false}}, Json{{"localLightRadius", "large"}},
         Json{{"localPenumbraAngle", "wide"}}, Json{{"localPenumbraRefine", 1}},
         Json{{"localSpecularVisibility", 1}}, Json{{"localVisibilityDistance", "32"}},
         Json{{"localVisibilityDistance", std::numeric_limits<double>::infinity()}}, Json{{"localVisibilityBudget", 2.5}},
         Json{{"enhancedEmitterDi", 1}}, Json{{"emitterRange", false}}, Json{{"emitterDirection", "high"}},
         Json{{"emitterSpecular", true}}, Json{{"emitterRoughness", "low"}}, Json{{"emitterCalibration", false}},
         Json{{"emitterIntensity", false}}, Json{{"emitterIntensity", -0.01}}, Json{{"emitterIntensity", 4.01}}}) {
        auto scene = Document();
        scene[kSceneRenderSettings] = invalid;
        Reject([&] { ValidateSceneDocument(scene); }, "scene accepted invalid independent emitters");
        Reject([&] { ValidateSceneSnapshot(scene); }, "snapshot accepted invalid independent emitters");
    }
    std::puts("PASS independent emitter compatibility, sparse settings, transient view and bounds");
}

static void EmitterPolicyDocuments() {
    using Policy = DdgiEmitterPolicy;
    for (bool restir : {false, true}) {
        auto settings = DeserializeRenderSettings({{"ddgi", {{"enabled", true}, {"restirDi", restir}}}});
        auto& d = settings.ddgi;
        Require(d.emitterPolicy == Policy::Auto && !SerializeRenderSettings(settings).at("ddgi").contains("emitterPolicy"),
            "Old DDGI scene acquired an emitter override");
        d.restirV2 = true;
        d.restirHistory = 9;
        settings.giLighting.mode = GiLightingMode::Unified;
        for (unsigned index : {0u, 1u, 2u}) {
            d.emitterPolicy = index == 0 ? Policy::Auto : index == 1 ? Policy::On : Policy::Off;
            auto saved = SerializeRenderSettings(settings);
            const auto& grid = saved.at("ddgi");
            Require(index ? grid.at("emitterPolicy") == index : !grid.contains("emitterPolicy"), "Wrong emitter policy encoding");
            Require(DeserializeRenderSettings(saved) == settings, "Emitter policy lost inactive ReSTIR settings");
            saved["ddgi"]["emitterPolicy"] = index;
            Require(DeserializeRenderSettings(saved) == settings, "Explicit emitter policy did not load");
            const auto resolved = ResolveGiLighting(settings).ddgi;
            Require(resolved.emitterPolicy == d.emitterPolicy, "Unified DDGI lost emitter policy");
            for (bool large : {false, true}) {
                const bool expected = index == 1 || (index == 0 && (large || restir));
                Require(d.UsesExplicitEmitters(large) == expected && resolved.UsesExplicitEmitters(large) == expected,
                    "Wrong explicit emitter decision");
            }
        }
        settings.rtgi.enabled = settings.rtgi.ddgiCache = true;
        Require(ResolveGiLighting(settings).ddgi.emitterPolicy == Policy::Auto &&
            ResolveRtgiCache(settings).emitterPolicy == Policy::Auto, "RTGI inherited standalone emitter policy");
    }
    for (const auto& invalid : {Json(-1), Json(3), Json(4294967296ULL), Json(1.0), Json(1.5), Json(true),
         Json("1"), Json(nullptr), Json::array(), Json::object()}) {
        auto scene = Document();
        scene[kSceneRenderSettings]["ddgi"]["emitterPolicy"] = invalid;
        Reject([&] { ValidateSceneDocument(scene); }, "scene accepted invalid emitter policy");
        Reject([&] { ValidateSceneSnapshot(scene); }, "snapshot accepted invalid emitter policy");
    }
    std::puts("PASS DDGI emitter policy compatibility, bounds, sampling rules and RTGI isolation");
}

static void RestirDiDocuments() {
    auto settings = DeserializeRenderSettings({{"ddgi", {{"enabled", true}, {"restirDi", true},
        {"restirCandidates", 3}, {"restirHistory", 7}, {"restirNeighbors", 2}, {"restirRadius", 4.f}}}});
    auto& d = settings.ddgi;
    Require(d.restirDi && !d.restirV2 && d.restirAdaptive && d.restirMinCandidates == 8 &&
        d.restirCorrection == 1.f && d.restirRecovery == 1.f, "old ReSTIR DI scene did not retain v1 defaults");
    const auto legacy = SerializeRenderSettings(RenderSettings{}).at("ddgi");
    auto expected = SerializeRenderSettings(settings).at("ddgi");
    for (const auto* key : {"restirV2", "restirAdaptive", "restirMinCandidates", "restirCorrection", "restirRecovery"})
        Require(!legacy.contains(key) && !expected.contains(key), "Legacy or v1 scene acquired DI 2 settings");
    d.restirV2 = true;
    expected["restirV2"] = true;
    Require(SerializeRenderSettings(settings).at("ddgi") == expected, "DI 2 wrote unused defaults or changed v1 tuning");

    settings.giLighting.mode = GiLightingMode::Unified;
    for (bool upper : {false, true}) {
        d.restirAdaptive = upper;
        d.restirMinCandidates = upper ? 32 : 1; // Preserve the authored minimum even above the runtime cap.
        d.restirCorrection = upper ? 1.f : 0.f;
        d.restirRecovery = upper ? 0.f : 1.f;
        auto scene = Document();
        scene[kSceneRenderSettings] = SerializeRenderSettings(settings);
        ValidateSceneDocument(scene);
        ValidateSceneSnapshot(scene);
        const auto restored = ReadSceneRenderSettings(scene).value();
        Require(restored == settings, "DI 2 limits failed to round-trip");
        const auto resolved = ResolveGiLighting(restored).ddgi;
        Require(resolved.restirDi && resolved.restirV2 && resolved.restirAdaptive == upper &&
            resolved.restirCandidates == 3 && resolved.restirMinCandidates == d.restirMinCandidates &&
            resolved.restirCorrection == d.restirCorrection && resolved.restirRecovery == d.restirRecovery &&
            resolved.restirHistory == 7 && resolved.restirNeighbors == 2 && resolved.restirRadius == 4.f,
            "Unified DDGI overwrote DI 2 tuning");
    }
    settings.rtgi.enabled = settings.rtgi.ddgiCache = true;
    const auto inactive = ResolveGiLighting(settings).ddgi;
    const auto cache = ResolveRtgiCache(settings);
    Require(!inactive.restirDi && !inactive.restirV2 && cache.enabled && !cache.restirDi && !cache.restirV2 &&
        DeserializeRenderSettings(SerializeRenderSettings(settings)) == settings, "RTGI inherited or lost standalone DI 2");

    settings.rtgi.enabled = false;
    d.restirDi = d.restirV2 = d.restirAdaptive = false;
    d.restirCorrection = .25f;
    d.restirRecovery = .75f;
    const auto saved = SerializeRenderSettings(settings);
    const auto& grid = saved.at("ddgi");
    Require(!grid.contains("restirDi") && !grid.contains("restirV2") && grid.at("restirAdaptive") == false &&
        grid.at("restirMinCandidates") == 32 && grid.at("restirCorrection") == .25f && grid.at("restirRecovery") == .75f &&
        DeserializeRenderSettings(saved) == settings, "Legacy sampling lost inactive DI 2 tuning");

    for (const auto& invalid : {Json{{"restirV2", 1}}, Json{{"restirAdaptive", "false"}},
         Json{{"restirMinCandidates", 0}}, Json{{"restirMinCandidates", 33}}, Json{{"restirMinCandidates", 8.5}},
         Json{{"restirCorrection", -.01}}, Json{{"restirCorrection", 1.01}}, Json{{"restirCorrection", false}},
         Json{{"restirCorrection", std::numeric_limits<double>::quiet_NaN()}}, Json{{"restirRecovery", -.01}},
         Json{{"restirRecovery", 1.01}}, Json{{"restirRecovery", "1"}}, Json{{"restirRecovery", std::numeric_limits<double>::infinity()}}}) {
        auto scene = Document();
        scene[kSceneRenderSettings]["ddgi"] = invalid;
        Reject([&] { ValidateSceneDocument(scene); }, "scene accepted invalid DI 2 settings");
        Reject([&] { ValidateSceneSnapshot(scene); }, "snapshot accepted invalid DI 2 settings");
    }
    std::puts("PASS ReSTIR DI 2 compatibility, sparse tuning, bounds, Unified DDGI and RTGI isolation");
}

static void RtgiDocuments() {
    const auto legacy = DeserializeRenderSettings({{"ddgi", {{"enabled", true}, {"intensity", 2.5}}}});
    auto partial = SerializeRenderSettings(legacy);
    Require(legacy.rtgi == RtgiSettings{} && !partial.contains("rtgi") && !UsesRtgi(legacy) && UsesDdgi(legacy),
        "legacy scene unexpectedly opted into RTGI");
    partial["rtgi"] = {{"enabled", true}};
    const auto enabled = DeserializeRenderSettings(partial);
    Require(enabled.rtgi == RtgiSettings{.enabled = true} && enabled.ddgi == legacy.ddgi &&
        enabled.ssgi == legacy.ssgi && enabled.giLighting == legacy.giLighting &&
        UsesRtgi(enabled) && !UsesDdgi(enabled) && UsesScreenSpaceGi(enabled),
        "partial RTGI configuration lost defaults or overwrote the original GI selection");
    const auto& defaults = enabled.rtgi;
    Require(defaults.geometryUpsampling && defaults.planeTolerance == .0025f && defaults.upsampleNormalThreshold == .65f,
        "Legacy RTGI settings lost the geometry upsampling defaults");
    Require(!defaults.hybridBounce && defaults.secondBounceBudget == 25 && defaults.secondBounceHistory == .90f &&
        defaults.secondBounceGain == 1.f && defaults.bounceView == RtgiBounceView::Combined,
        "Legacy RTGI configuration changed hybrid defaults");
    Require(!defaults.ddgiCache && !defaults.cacheOnly && defaults.cacheStrength == .65f &&
        defaults.cacheProbesPerFrame == 96 && defaults.cacheRaysPerProbe == 32 && defaults.cacheFeedback == .5f &&
        defaults.cachePreviewEv == 0,
        "legacy RTGI settings did not use the disabled cache defaults");
    const auto saved = SerializeRenderSettings(enabled);
    for (const auto* key : {"geometryUpsampling", "planeTolerance", "upsampleNormalThreshold"})
        Require(!saved.at("rtgi").contains(key), "Default upsampling settings changed legacy RTGI documents");
    for (const auto* key : {"hybridBounce", "secondBounceBudget", "secondBounceHistory", "secondBounceGain", "bounceView"})
        Require(!saved.at("rtgi").contains(key), "Hybrid defaults changed legacy RTGI documents");
    for (const auto* key : {"ddgiCache", "cacheStrength", "cacheProbesPerFrame", "cacheRaysPerProbe", "cacheFeedback", "cacheOnly", "cachePreviewEv"})
        Require(!saved.at("rtgi").contains(key), "default cache settings changed the RTGI document");
    auto diagnostic = legacy;
    diagnostic.rtgi.cacheOnly = true;
    diagnostic.rtgi.cachePreviewEv = 4;
    diagnostic.rtgi.bounceView = RtgiBounceView::History;
    Require(!SerializeRenderSettings(diagnostic).contains("rtgi") &&
        !DeserializeRenderSettings({{"rtgi", {{"cacheOnly", true}}}}).rtgi.cacheOnly,
        "cache-only diagnosis created an RTGI block or loaded from a scene");

    for (bool upper : {false, true}) {
        auto settings = enabled;
        settings.ssgi.enabled = upper;
        settings.rtgi = {.enabled = true, .fallback = !upper, .halfResolution = false, .sunShadows = false,
            .samples = upper ? 4 : 1, .maxDistance = upper ? 500.f : 1.f, .normalBias = upper ? 0.2f : 0.001f,
            .radianceClamp = upper ? 50.f : 0.1f, .historyWeight = upper ? 0.98f : 0.f};
        auto& rt = settings.rtgi;
        rt.geometryUpsampling = upper;
        rt.planeTolerance = upper ? .01f : .0005f;
        rt.upsampleNormalThreshold = upper ? .95f : .25f;
        rt.technique = upper ? RtgiTechnique::VarianceGuided : RtgiTechnique::Classic;
        rt.varianceStrength = rt.poseResponse = upper ? 1.f : 0.f;
        rt.sampleEmitters = rt.skinnedOcclusion = rt.skinnedBounce = rt.adaptive = upper;
        rt.emitterCandidates = upper ? RtgiSettings::kMaxCandidates : 1;
        rt.emitterRate = rt.stableRate = upper ? 4 : 1;
        rt.noiseThreshold = upper ? RtgiSettings::kMaxNoise : RtgiSettings::kMinNoise;
        rt.ddgiCache = upper;
        rt.cacheStrength = upper ? 1.f : 0.f;
        rt.cacheProbesPerFrame = upper ? RtgiSettings::kMaxCacheBudget : DdgiSettings::kMinBudget;
        rt.cacheRaysPerProbe = upper ? DdgiSettings::kMaxRays : DdgiSettings::kMinRays;
        rt.cacheFeedback = upper ? DdgiSettings::kMaxFeedback : 0.f;
        auto scene = Document();
        scene[kSceneRenderSettings] = SerializeRenderSettings(settings);
        const auto& block = scene.at(kSceneRenderSettings).at("rtgi");
        Require(block.contains("geometryUpsampling") == !upper && block.at("planeTolerance") == rt.planeTolerance &&
            block.at("upsampleNormalThreshold") == rt.upsampleNormalThreshold,
            "Full-resolution RTGI lost the saved half-resolution upsampling preferences");
        Require(block.contains("ddgiCache") == upper && block.at("cacheStrength") == rt.cacheStrength &&
            block.at("cacheProbesPerFrame") == rt.cacheProbesPerFrame &&
            block.contains("cacheRaysPerProbe") == upper && (!upper || block.at("cacheRaysPerProbe") == rt.cacheRaysPerProbe) &&
            block.at("cacheFeedback") == rt.cacheFeedback && !block.contains("cacheOnly"),
            "RTGI cache bounds were not saved under the expected keys");
        rt.debug = RtgiDebug::Sampling;
        rt.cacheOnly = true;
        rt.cachePreviewEv = RtgiSettings::kMaxCachePreviewEv;
        Require(scene.at(kSceneRenderSettings) == SerializeRenderSettings(settings),
            "Viewport-only RTGI diagnosis leaked into the saved scene");
        rt.debug = RtgiDebug::Off;
        rt.cacheOnly = false;
        rt.cachePreviewEv = 0;
        ValidateSceneDocument(scene);
        ValidateSceneSnapshot(scene);
        auto restored = ReadSceneRenderSettings(scene).value();
        const auto resolved = ResolveGiLighting(restored);
        Require(restored == settings && !resolved.ddgi.enabled && resolved.ssgi.unifiedLighting &&
            resolved.ssgi.enabled == settings.rtgi.fallback && UsesScreenSpaceGi(restored) == settings.rtgi.fallback,
            "RTGI lost authored settings or applied the wrong fallback or calibration");
        restored.giEnabled = false;
        Require(!UsesRtgi(restored) && !UsesScreenSpaceGi(restored) && !UsesDdgi(restored),
            "GI master switch left RTGI or its fallback active");
        restored.giEnabled = true;
        restored.rtgi.enabled = false;
        const auto disabled = DeserializeRenderSettings(SerializeRenderSettings(restored));
        Require(disabled == restored && UsesDdgi(disabled) && UsesScreenSpaceGi(disabled) == settings.ssgi.enabled &&
            ResolveGiLighting(disabled).ddgi == legacy.ddgi, "disabling RTGI lost settings or changed legacy GI");
        rt.technique = RtgiTechnique::RestirGi;
        const auto reused = SerializeRenderSettings(settings);
        Require(reused.at("rtgi").at("technique") == 2 && DeserializeRenderSettings(reused) == settings,
            "ReSTIR GI did not preserve guided and cache settings");
        rt.hybridBounce = true;
        rt.secondBounceBudget = upper ? 100 : 0;
        rt.secondBounceHistory = upper ? .98f : 0.f;
        rt.secondBounceGain = upper ? 2.f : 0.f;
        rt.bounceView = RtgiBounceView::Second;
        auto hybrid = SerializeRenderSettings(settings);
        auto& fields = hybrid.at("rtgi");
        Require(fields.at("hybridBounce") == true && fields.at("secondBounceBudget") == rt.secondBounceBudget &&
            fields.at("secondBounceHistory") == rt.secondBounceHistory && fields.at("secondBounceGain") == rt.secondBounceGain &&
            !fields.contains("bounceView"), "Hybrid settings or viewport view encoded incorrectly");
        rt.bounceView = RtgiBounceView::Combined;
        Require(DeserializeRenderSettings(hybrid) == settings, "Hybrid bounds or cache preference lost on round trip");
        fields["bounceView"] = 2;
        Require(DeserializeRenderSettings(hybrid) == settings, "Loaded a viewport-only bounce view");
    }
    for (const auto& invalid : {Json(false), Json{{"enabled", 1}}, Json{{"fallback", "true"}},
         Json{{"geometryUpsampling", 1}}, Json{{"planeTolerance", .0004}}, Json{{"planeTolerance", .011}},
         Json{{"upsampleNormalThreshold", .24}}, Json{{"upsampleNormalThreshold", .96}},
         Json{{"halfResolution", 0}}, Json{{"sunShadows", nullptr}}, Json{{"samples", 1.5}},
         Json{{"samples", 0}}, Json{{"samples", 5}}, Json{{"maxDistance", 0.99}}, Json{{"maxDistance", 501}},
         Json{{"normalBias", 0.0009}}, Json{{"normalBias", 0.201}}, Json{{"radianceClamp", 0.09}},
         Json{{"radianceClamp", 50.1}}, Json{{"historyWeight", -0.01}}, Json{{"historyWeight", 0.99}},
         Json{{"technique", 3}}, Json{{"sampleEmitters", 1}}, Json{{"emitterCandidates", 9}},
         Json{{"emitterRate", 0}}, Json{{"emitterRate", 5}}, Json{{"varianceStrength", 1.1}},
         Json{{"skinnedOcclusion", 1}}, Json{{"skinnedBounce", 0}}, Json{{"poseResponse", -0.1}},
         Json{{"adaptive", 1}}, Json{{"stableRate", 5}}, Json{{"noiseThreshold", .009}},
         Json{{"ddgiCache", 1}}, Json{{"cacheStrength", -.01}}, Json{{"cacheStrength", 1.01}},
         Json{{"hybridBounce", 1}}, Json{{"secondBounceBudget", 1.5}}, Json{{"secondBounceBudget", -1}},
         Json{{"secondBounceBudget", 101}}, Json{{"secondBounceHistory", -.01}}, Json{{"secondBounceHistory", .99}},
         Json{{"secondBounceGain", -.01}}, Json{{"secondBounceGain", 2.01}},
         Json{{"cacheStrength", std::numeric_limits<double>::quiet_NaN()}},
         Json{{"cacheProbesPerFrame", 128.5}}, Json{{"cacheProbesPerFrame", DdgiSettings::kMinBudget - 1}},
         Json{{"cacheProbesPerFrame", RtgiSettings::kMaxCacheBudget + 1}},
         Json{{"cacheRaysPerProbe", 32.5}}, Json{{"cacheRaysPerProbe", DdgiSettings::kMinRays - 1}},
         Json{{"cacheRaysPerProbe", DdgiSettings::kMaxRays + 1}},
         Json{{"cacheFeedback", -.01}}, Json{{"cacheFeedback", DdgiSettings::kMaxFeedback + .01f}},
         Json{{"cacheFeedback", std::numeric_limits<double>::infinity()}},
         Json{{"historyWeight", std::numeric_limits<double>::quiet_NaN()}}}) {
        auto scene = Document();
        scene[kSceneRenderSettings]["rtgi"] = invalid;
        Reject([&] { ValidateSceneDocument(scene); }, "scene accepted invalid RTGI settings");
        Reject([&] { ValidateSceneSnapshot(scene); }, "snapshot accepted invalid RTGI settings");
    }
    std::puts("PASS RTGI defaults, priority, independent fallback, retained settings and bounds");
}

static void SaveRoundTrip() {
    Fixture fixture;
    const auto source = fixture.root / "source/Assets";
    const auto requested = fixture.root / fs::u8path("saved/测试工程.steerproj");
    auto scene = Document();
    scene["entities"][2]["parent"]="parent";
    RenderSettings settings;
    settings.bloomExposure = 0.8f;
    settings.shadowMapResolution = 2048;
    settings.superResolution = SuperResolution::Dlaa;
    settings.environment.tint = {1.125f, 0.6f, 0.8f};
    settings.reflections = {.mode = ReflectionMode::RayTraced, .halfResolution = false,
        .maxRoughness = 0.6f, .maxDistance = 85.f, .strength = 1.25f};
    settings.ambientOcclusionMode = AmbientOcclusionMode::Gtao;
    settings.ssaoHalfResolution = false;
    settings.ssao = {.radius = 1.25f, .strength = 0.5f, .bias = 0.07f, .power = 6.0f};
    settings.gtao = {.radius = 2.25f, .strength = 1.5f, .bias = 0.025f, .thickness = 0.55f, .maxRadiusPixels = 80.0f};
    settings.giLighting.mode = GiLightingMode::Unified;
    settings.giLighting.quality = GiQuality::High;
    settings.giLighting.intensity = 1.75f;
    settings.giLighting.skyIntensity = 0.4f;
    settings.rtgi.samples = 2;
    settings.ssgi.enabled = true;
    settings.ssgi.method = ScreenSpaceGiMethod::RadianceCascades;
    settings.ssgi.rc = {.cascadeCount = 5, .probeSpacing = 8, .baseDirections = 16, .steps = 16,
        .intervalScale = 4.0f, .thickness = 0.05f, .temporalWeight = 0.95f};
    settings.ssgi.skyMode = SsgiSkyMode::Ssgi;
    settings.ssgi.skyIntensity = 1.25f;
    settings.ssgi.skyContribution = 0.7f;
    settings.ddgi = {.enabled = true, .indirectOnly = true, .intensity = 1.5f, .counts = {24, 10, 14},
        .raysPerProbe = 96, .probesPerFrame = 512, .schedule = DdgiSchedule::LocalPriority,
        .localBudget = 0.35f, .localRadius = 1.75f, .hysteresis = 0.75f, .normalBias = 0.1f,
        .viewBias = 0.25f,
        .visibilityPower = 4.0f, .radianceClamp = 16.0f, .autoBounds = false, .adaptLargeScenes = false,
        .center = {-2.25f, 7.5f, 0.75f}, .size = {18.5f, 12.0f, 14.75f},
        .relocation = false, .classification = false, .multiBounce = false, .feedback = 0.0f, .clearance = 0.35f,
        .nearField = true, .nearScale = 0.8f, .nearBudget = 0.2f, .fastResponse = false,
        .adaptiveUpdates = false, .convergenceThreshold = 0.015f, .rapidRelight = false,
        .skyMode = DdgiSkyMode::Ddgi, .skyIntensity = 1.75f, .skyContribution = 0.65f, .skyRadianceClamp = 5.5f};
    auto diagnostics = settings;
    diagnostics.reflections.debug = ReflectionDebug::Source;
    diagnostics.ddgi.showProbes = diagnostics.ddgi.showInactive = true;
    diagnostics.ddgi.showLocalUpdates = true;
    Require(diagnostics.ddgi.DebugView() == 1, "DDGI isolation did not select the indirect view");
    diagnostics.ddgi.skyOnly = true;
    Require(diagnostics.ddgi.DebugView() == 2, "DDGI sky isolation did not select the sky view");
    diagnostics.ddgi.skyOcclusion = true;
    Require(diagnostics.ddgi.DebugView() == 3, "DDGI sky visibility did not select the occlusion view");
    const auto snapshot = SerializeRenderSettings(diagnostics);
    Require(!snapshot.at("reflections").contains("debug") && DeserializeRenderSettings(snapshot).reflections == settings.reflections,
        "reflection diagnostics must stay out of saved scenes");
    Require(!snapshot.at("ddgi").contains("showProbes") && !snapshot.at("ddgi").contains("showInactive") &&
        !snapshot.at("ddgi").contains("showLocalUpdates") && !snapshot.at("ddgi").contains("skyOnly") &&
        !snapshot.at("ddgi").contains("skyOcclusion") && DeserializeRenderSettings(snapshot).ddgi == settings.ddgi,
        "DDGI probe markers and sky diagnostics must stay out of saved scenes");
    diagnostics.ddgi.skyMode = DdgiSkyMode::LegacyIbl;
    diagnostics.ddgi.indirectOnly = false;
    Require(diagnostics.ddgi.DebugView() == 0, "legacy IBL retained DDGI sky diagnostics");
    diagnostics.ddgi = settings.ddgi;
    diagnostics.ssgi.indirectOnly = true;
    Require(diagnostics.ssgi.DebugView() == 1 && diagnostics.ssgi.DebugOnly(), "missing SSGI indirect view");
    diagnostics.ssgi.indirectOnly = false;
    diagnostics.ssgi.skyOnly = true;
    Require(diagnostics.ssgi.DebugView() == 2 && diagnostics.ssgi.DebugOnly(), "missing SSGI sky view");
    diagnostics.ssgi.skyOcclusion = true;
    Require(diagnostics.ssgi.DebugView() == 3 && diagnostics.ssgi.DebugOnly(), "missing SSGI sky visibility view");
    const auto skySnapshot = SerializeRenderSettings(diagnostics);
    Require(!skySnapshot.at("ssgi").contains("skyOnly") && !skySnapshot.at("ssgi").contains("skyOcclusion") &&
        DeserializeRenderSettings(skySnapshot).ssgi == settings.ssgi, "saved transient SSGI diagnostics");
    diagnostics.ssgi.skyMode = SsgiSkyMode::LegacyIbl;
    Require(!diagnostics.ssgi.DebugOnly(), "legacy IBL retained SSGI sky diagnostics");
    diagnostics.ssgi.skyMode = SsgiSkyMode::Ssgi;
    diagnostics.ssgi.skyContribution = 0.f;
    Require(!diagnostics.ssgi.DebugOnly(), "zero sky contribution retained SSGI sky diagnostics");
    diagnostics.ssgi.skyContribution = settings.ssgi.skyContribution;
    diagnostics.ssgi.rc.debugView = 3;
    diagnostics.ssgi.rc.debugCascade = 2;
    Require(diagnostics.ssgi.DebugView() == 0 && diagnostics.ssgi.DebugOnly(), "sky view overrode RC diagnostics");
    diagnostics.ssgi.skyOcclusion = diagnostics.ssgi.skyOnly = false;
    Require(diagnostics.ssgi.DebugOnly() && SerializeRenderSettings(diagnostics) == SerializeRenderSettings(settings),
        "RC diagnostics must be active only during inspection and omitted from scene files");
    diagnostics.ssgi.method = ScreenSpaceGiMethod::VisibilitySlices;
    Require(!diagnostics.ssgi.DebugOnly(), "returning to SSGI retained the RC diagnostic view");
    settings.volumetricLighting = {.enabled = true, .density = 0.03f, .scatteringStrength = 1.75f,
        .anisotropy = -0.25f, .maxDistance = 75.0f, .stepCount = 24};
    settings.sceneScanner = {.gaussianSampleCount = 1'000'000, .restrictedMinRadiusPixels = 5.0f,
        .gaussianScanTemplate = GaussianScanTemplate::Spiral, .gaussianCenterDensity = 0.62f};
    scene[kSceneRenderSettings] = SerializeRenderSettings(settings);
    auto legacySettings = scene[kSceneRenderSettings];
    legacySettings["superResolution"] = 1;
    Require(DeserializeRenderSettings(legacySettings).superResolution == SuperResolution::DlssQuality,
        "existing scenes must retain the DLSS Quality mode");
    for (const char* key : {"ssaoHalfResolution", "ambientOcclusionMode", "ssaoRadius", "ssaoStrength", "ssaoBias",
            "ssaoPower", "gtaoRadius", "gtaoStrength", "gtaoBias", "gtaoThickness", "gtaoMaxRadiusPixels", "sceneScanner"})
        legacySettings.erase(key);
    const auto legacyAo = DeserializeRenderSettings(legacySettings);
    Require(legacyAo.ambientOcclusionMode == AmbientOcclusionMode::Ssao,
        "legacy scenes must use SSAO by default");
    Require(legacyAo.ssao == SsaoSettings{} && legacyAo.gtao == GtaoSettings{},
        "legacy scenes must use default SSAO and GTAO parameters");
    const auto firstGtao = DeserializeRenderSettings({{"ambientOcclusionMode", 1}, {"gtaoStrength", 1.5f}});
    Require(firstGtao.ambientOcclusionMode == AmbientOcclusionMode::Gtao && firstGtao.gtao == GtaoSettings{.strength = 1.5f},
        "the original GTAO strength key must retain its value and default the new parameters");
    Require(legacyAo.ssaoHalfResolution,
        "legacy scenes must use the default SSAO resolution");
    Require(DeserializeRenderSettings(legacySettings).sceneScanner == SceneScannerSettings{950'000, 3.0f},
        "legacy scenes must use 950,000 samples and a 3 px scanner radius by default");
    legacySettings["sceneScanner"] = {{"gaussianDensity", 15}, {"restrictedMinRadiusPixels", 2.45f}};
    Require(DeserializeRenderSettings(legacySettings).sceneScanner == SceneScannerSettings{291600, 2.45f},
        "scenes saved with the old density setting must retain their requested sample count");
    legacySettings["sceneScanner"]["gaussianScanTemplate"] = 99;
    Require(DeserializeRenderSettings(legacySettings).sceneScanner.gaussianScanTemplate == GaussianScanTemplate::Horizontal,
        "unknown scan templates must fall back to horizontal rows");
    Require(DeserializeRenderSettings(legacySettings).sceneScanner.gaussianCenterDensity == 0.35f,
        "scenes without a center density must default to 0.35");
    for (const double density : {0.0, 0.8}) {
        legacySettings["sceneScanner"]["gaussianCenterDensity"] = density;
        Require(DeserializeRenderSettings(legacySettings).sceneScanner.gaussianCenterDensity == static_cast<float>(density),
            "center density must accept both endpoints");
    }
    for (const double density : {-0.01, 0.81}) {
        legacySettings["sceneScanner"]["gaussianCenterDensity"] = density;
        Reject([&] { DeserializeRenderSettings(legacySettings); }, "accepted an out-of-range center density");
    }
    const auto originalCwd = fs::current_path();
    const auto saved = project_storage::Save(requested, source, scene);
    Require(fs::current_path()==originalCwd, "save changed process resource root");
    Require(saved.name=="测试工程" && saved.contentModule=="scene", "Unicode project identity lost");
    Require(Json::parse(Read(saved.snapshotPath))==scene, "scene did not round-trip through storage");
    Require(ReadSceneRenderSettings(Json::parse(Read(saved.snapshotPath))) == settings,
        "saved rendering values were altered by the project round trip");
    Require(Read(saved.assetRoot/"Models/example.glb")==Read(source/"Models/example.glb"), "resource not packaged");
    Require(fs::is_regular_file(saved.assetRoot/"Shaders/example.spv"), "shader resource not packaged");
    scene["entities"][1]["transform"][12]=42;
    Write(source/"Models/later.glb", "new resource");
    project_storage::Save(requested, source, scene);
    Require(Json::parse(Read(saved.snapshotPath))==scene, "ordinary Save lost changed transform");
    Require(Read(saved.assetRoot/"Models/later.glb")=="new resource", "ordinary Save missed new resource");
    project_storage::Save(requested, saved.assetRoot, scene);
    Require(Json::parse(Read(saved.snapshotPath))==scene, "saving an opened packaged project failed");
    const auto destination=fixture.root/"moved";
    fs::rename(fixture.root/"saved",destination);
    const auto moved=ProjectDescriptor::Load(destination/requested.filename());
    Require(Json::parse(Read(moved.snapshotPath))==scene && fs::exists(moved.assetRoot/"Models/later.glb"),
        "portable project references did not survive relocation");
    std::puts("PASS Unicode Save As, repeated Save, new assets, own-root Save and relocated reopen");
}

static void MultipleScenesRoundTrip() {
    Fixture fixture;
    const auto path = fixture.root / "saved/World.steerproj";
    const auto package = fixture.root / "saved/World.steer";
    const auto mainScene = Document();
    // A genuine single-scene project, independent of the current writer.
    Write(package / "Assets/Shaders/example.spv", "shared shader");
    Write(package / ".steer-project.json", R"({"schemaVersion":1,"project":"World.steerproj"})");
    Write(package / "Scenes/Main.scene.json", mainScene.dump());
    Write(path, R"({"schemaVersion":1,"contentModule":"scene","name":"World","startupScene":"main",
        "assetRoot":"World.steer/Assets","sceneSnapshot":"World.steer/Scenes/Main.scene.json"})");
    const auto legacy = ProjectDescriptor::Load(path);
    Require(legacy.scenes.size() == 1 && legacy.Scene("main").name == "Main" &&
        legacy.Scene("main").path == legacy.snapshotPath && legacy.ReadScene("main") == mainScene,
        "legacy project did not provide its original Main scene");

    auto level = mainScene;
    level["entities"][1]["name"] = "第一关入口";
    const auto upgraded = project_storage::AddScene(legacy, legacy.assetRoot, "  第一关  ", level);
    const auto manifest = Json::parse(Read(path));
    Require(manifest.at("schemaVersion") == 2 && !manifest.contains("sceneSnapshot") &&
        upgraded.scenes.size() == 2 && upgraded.scenes.back().name == "第一关" &&
        upgraded.startupScene == "main" && upgraded.snapshotPath == legacy.snapshotPath,
        "adding a named scene failed to migrate the legacy project or changed startup");
    const auto levelId = upgraded.scenes.back().id;
    Require(upgraded.Scene(levelId).path != legacy.snapshotPath && upgraded.ReadScene(levelId) == level &&
        upgraded.ReadScene("main") == mainScene, "Save Scene As overwrote the source scene");
    const auto branched = project_storage::AddScene(upgraded, upgraded.assetRoot, "夜间版本", level);
    const auto variantId = branched.scenes.back().id;
    auto variant = level;
    variant["entities"][1]["transform"][12] = 24;
    project_storage::Save(path, branched.assetRoot, variant, &branched, variantId);
    const auto edited = ProjectDescriptor::Load(path);
    Require(edited.startupScene == "main" && edited.ReadScene("main") == mainScene &&
        edited.ReadScene(levelId) == level && edited.ReadScene(variantId) == variant,
        "editing a copy overwrote another level or changed the startup scene");
    project_storage::SetStartupScene(edited, levelId);
    const auto reopened = ProjectDescriptor::Load(path);
    Require(reopened.startupScene == levelId && reopened.snapshotPath == reopened.Scene(levelId).path &&
        reopened.ReadScene(levelId) == level && reopened.ReadScene(variantId) == variant,
        "reopening did not select the requested startup scene with its saved content");

    const auto destination = fixture.root / "export";
    fs::create_directory(destination);
    const auto copyName = fs::u8path("副本.steerproj");
    auto pending = variant;
    pending["entities"][2]["name"] = "仅在副本中";
    project_storage::Save(destination / copyName, reopened.assetRoot, pending, &reopened, variantId);
    Require(reopened.ReadScene(variantId) == variant, "Save Project As modified the original scene");
    const auto moved = fixture.root / "moved";
    fs::rename(destination, moved);
    fs::rename(package, fixture.root / "original-assets-offline");
    const auto copy = ProjectDescriptor::Load(moved / copyName);
    Require(copy.scenes.size() == 3 && copy.startupScene == levelId && copy.Scene(variantId).name == "夜间版本" &&
        copy.ReadScene("main") == mainScene && copy.ReadScene(levelId) == level && copy.ReadScene(variantId) == pending &&
        Read(copy.assetRoot / "Shaders/example.spv") == "shared shader",
        "relocated Save Project As lost a level, unsaved edit, shared asset, name, or startup choice");
    std::puts("PASS legacy migration, independent scene edits, Unicode names, startup choice and multi-scene Save As");
}

static void MultipleSceneFailures() {
    Fixture fixture;
    const auto path = fixture.root / "saved/World.steerproj";
    const auto mainScene = Document();
    const auto original = project_storage::Save(path, fixture.root / "source/Assets", mainScene);
    const auto project = project_storage::AddScene(original, original.assetRoot, "Bridge", mainScene);
    const auto other = project.scenes.back();
    const auto manifest = Read(path);
    const auto mainFile = Read(project.snapshotPath);
    const auto otherFile = Read(other.path);
    for (const char* name : {"   ", "bridge", "  MAIN ", "../main", "a\\b", "a##b", ".", "..", "a\nb"})
        Reject([&] { project_storage::AddScene(project, project.assetRoot, name, mainScene); }, "accepted an invalid or duplicate name");
    Reject([&] { project_storage::AddScene(project, project.assetRoot, std::string(129, 'x'), mainScene); }, "accepted oversized name");
    Reject([&] { project_storage::SetStartupScene(project, "missing"); }, "accepted an unknown startup ID");
    Reject([&] { project_storage::Save(path, project.assetRoot, mainScene, &project, "missing"); }, "saved to an unknown scene ID");
    Require(Read(path) == manifest && Read(project.snapshotPath) == mainFile && Read(other.path) == otherFile,
        "failed scene operation changed a saved project");

    const auto rejectManifest = [&](auto mutate, const char* message) {
        auto value = Json::parse(manifest);
        mutate(value);
        Write(path, value.dump());
        Reject([&] { ProjectDescriptor::Load(path); }, message);
    };
    rejectManifest([](Json& j) { j["startupScene"] = "missing"; }, "accepted unknown startup scene");
    rejectManifest([](Json& j) { j["scenes"].clear(); }, "accepted empty scene list");
    rejectManifest([](Json& j) { j["scenes"][1]["id"] = j["scenes"][0]["id"]; }, "accepted duplicate scene ID");
    rejectManifest([](Json& j) { j["scenes"][1]["name"] = "MAIN"; }, "accepted duplicate scene name");
    rejectManifest([](Json& j) { j["scenes"][1]["path"] = j["scenes"][0]["path"]; }, "accepted aliased scene files");
    rejectManifest([](Json& j) { j["scenes"][1]["path"] = "../Outside.scene.json"; }, "accepted scene outside project");
    rejectManifest([&](Json& j) { j["scenes"][1]["path"] = ProjectPathText(other.path); }, "accepted absolute scene path");
    Write(path, manifest);

    Write(other.path, "{broken");
    const auto damaged = ProjectDescriptor::Load(path);
    Require(damaged.ReadScene("main") == mainScene, "a damaged inactive scene blocked the startup scene");
    Reject([&] { damaged.ReadScene(other.id); }, "opened a corrupt inactive scene");
    Reject([&] { project_storage::SetStartupScene(damaged, other.id); }, "made a corrupt scene the startup scene");
    Require(Read(path) == manifest, "failed startup change broke the last valid startup selection");
    Write(other.path, otherFile);
#ifdef _WIN32
    // Fail at the final manifest replacement, after the extra scene has been staged.
    const auto attributes = GetFileAttributesW(path.c_str());
    Require(SetFileAttributesW(path.c_str(), attributes | FILE_ATTRIBUTE_READONLY) != 0, "cannot mark project read-only");
    struct RestoreProjectAttributes {
        fs::path path; DWORD attributes;
        ~RestoreProjectAttributes() { SetFileAttributesW(path.c_str(), attributes); }
    } restore{path, attributes};
    Reject([&] { project_storage::AddScene(project, project.assetRoot, "Uncommitted", mainScene); }, "overwrote read-only manifest");
    Require(Read(path) == manifest && Read(project.snapshotPath) == mainFile && Read(other.path) == otherFile,
        "failed scene commit changed an existing file");
    for (const auto& item : fs::directory_iterator(other.path.parent_path()))
        Require(item.path() == other.path || item.path() == project.snapshotPath, "failed scene commit left an orphan file");
#endif
    std::puts("PASS scene catalog validation, lazy scene checks and rollback of a failed scene addition");
}

static void ResourcePreflight() {
    Fixture fixture;
    const auto assets=fixture.root/"source/Assets";
    auto document=Document();
    document["models"].push_back({{"id","asset1"},{"asset","Assets/Models/example.glb"},
        {"physicsType",0},{"mass",0},{"transform",Identity()}});
    document["entities"][2]["model"]={{"instance","asset1"},{"part",0}};
    document["entities"][2]["status"]["physics"]=true;
    Reject([&] { ValidateSceneDocumentAssets(document,assets); }, "accepted malformed GLB header");
    const auto glb=[&](const char* uri) {
        std::string chunk=Json({{"asset",{{"version","2.0"}}},{"buffers",Json::array({{{"uri",uri},{"byteLength",4}}})}}).dump();
        while (chunk.size()%4) chunk.push_back(' ');
        std::ofstream stream(assets/"Models/example.glb",std::ios::binary|std::ios::trunc);
        const std::uint32_t header[]={0x46546c67,2,static_cast<std::uint32_t>(20+chunk.size()),
            static_cast<std::uint32_t>(chunk.size()),0x4e4f534a};
        stream.write(reinterpret_cast<const char*>(header),sizeof(header));
        stream.write(chunk.data(),static_cast<std::streamsize>(chunk.size()));
    };
    Write(assets/"Models/mesh.bin","data");
    glb("mesh.bin");
    ValidateSceneDocumentAssets(document,assets);
    const auto repairPath=fixture.root/"saved/Repair.steerproj";
    const auto repairProject=project_storage::Save(repairPath,assets,document);
    fs::remove(repairProject.assetRoot/"Models/example.glb");
    auto repaired=document;
    repaired["models"]=Json::array();
    repaired["entities"].erase(2);
    project_storage::Save(repairPath,repairProject.assetRoot,repaired);
    Require(Json::parse(Read(ProjectDescriptor::Load(repairPath).snapshotPath))==repaired,
        "Save could not repair an old document after deleting a referenced asset and its entities");
    glb("missing.bin");
    Reject([&] { ValidateSceneDocumentAssets(document,assets); }, "accepted missing GLB buffer");
    Write(fixture.root/"source/outside.bin","data");
    glb("../../outside.bin");
    Reject([&] { ValidateSceneDocumentAssets(document,assets); }, "accepted external dependency outside Assets");
    glb("%2e%2e/%2e%2e/outside.bin");
    Reject([&] { ValidateSceneDocumentAssets(document,assets); }, "accepted encoded external dependency escape");
    auto shear=document;
    shear["entities"][2]["transform"][4]=0.5;
    Reject([&] { ValidateSceneDocument(shear); }, "accepted physical shear with mismatched collision shape");
    std::puts("PASS GLB dependencies, removal repair, encoded traversal and physical-shear rejection");
}

static void FailurePreservesFiles() {
    Fixture fixture;
    const auto source=fixture.root/"source/Assets";
    const auto path=fixture.root/"saved/World.steerproj";
    const auto saved=project_storage::Save(path,source,Document());
    const auto oldManifest=Read(path), oldScene=Read(saved.snapshotPath);
    auto invalid=Document(); invalid["entities"][2]["parent"]="missing";
    Reject([&] { project_storage::Save(path,source,invalid); }, "saved invalid scene");
    Require(Read(path)==oldManifest && Read(saved.snapshotPath)==oldScene, "invalid save changed existing files");
    Write(fixture.root/"saved/Occupied.steer/keep.txt","unrelated content");
    Reject([&] { project_storage::Save(fixture.root/"saved/Occupied.steerproj",source,Document()); }, "overwrote unowned data directory");
    Require(Read(fixture.root/"saved/Occupied.steer/keep.txt")=="unrelated content", "unowned content changed");
    Reject([&] { project_storage::Save(source/"recursive.steerproj",source,Document()); }, "accepted recursive asset destination");
    Reject([&] { project_storage::Save(fixture.root/"saved/Wrong.txt",source,Document()); }, "accepted wrong extension");
    // Force a commit-time failure after an asset replacement has succeeded.
    Write(source/"Models/example.glb","changed asset content of a different length");
    const auto originalAsset=Read(saved.assetRoot/"Models/example.glb");
#ifdef _WIN32
    const auto attributes=GetFileAttributesW(saved.snapshotPath.c_str());
    Require(SetFileAttributesW(saved.snapshotPath.c_str(), attributes|FILE_ATTRIBUTE_READONLY)!=0,
        "cannot create read-only scene fixture");
    struct RestoreAttributes {
        fs::path path; DWORD attributes;
        ~RestoreAttributes() { SetFileAttributesW(path.c_str(), attributes); }
    } restore{saved.snapshotPath,attributes};
    Reject([&] { project_storage::Save(path,source,Document()); }, "overwrote read-only scene");
    Require(Read(saved.assetRoot/"Models/example.glb")==originalAsset && Read(path)==oldManifest,
        "failed save altered old project or model");
    Require(Read(saved.snapshotPath)==oldScene,"failed save lost original scene");
#endif
    std::puts("PASS failed saves preserve existing project/assets and refuse unrelated destinations");
}

static void ImportExternalAssets() {
    Fixture fixture;
    const auto assets = fixture.root / "source/Assets";
    const auto external = fixture.root / fs::u8path("外部资源");
    const auto destination = assets / fs::u8path("Models/导入");
    fs::create_directories(destination);
    const auto image = external / fs::u8path("纹理.png");
    Write(image, "external image");
    Write(destination / image.filename(), "existing image");
    const auto importedImage = asset_import::ImportFile(image, assets, destination);
    Require(importedImage.filename() == fs::u8path("纹理 (1).png"), "asset name collision did not get a new name");
    Require(Read(importedImage) == "external image" && Read(destination / image.filename()) == "existing image" &&
        Read(image) == "external image", "copy modified the source or existing asset");
    Require(asset_import::ImportFile(importedImage, assets, destination) == importedImage,
        "an asset already in this folder was duplicated");
    Reject([&] { asset_import::ImportFile(image, assets, external); }, "allowed an import outside Assets");
    Reject([&] { asset_import::ImportFile(external, assets, destination); }, "accepted a directory as an asset file");

    const auto model = external / fs::u8path("大厅.GLB");
    const auto writeModel = [&](const char* uri) {
        std::string chunk = Json{{"asset", {{"version", "2.0"}}}, {"buffers", Json::array({{{"uri", uri}, {"byteLength", 4}}})},
            {"images", Json::array({{{"uri", "maps/albedo%20test.png"}}})}}.dump();
        while (chunk.size() % 4) chunk.push_back(' ');
        const std::uint32_t header[]{0x46546c67, 2, static_cast<std::uint32_t>(20 + chunk.size()),
            static_cast<std::uint32_t>(chunk.size()), 0x4e4f534a};
        Write(model, std::string(reinterpret_cast<const char*>(header), sizeof(header)) + chunk);
    };
    Write(external / "maps/albedo test.png", "external texture");
    Write(external / "mesh.bin", "mesh");
    writeModel("mesh.bin");
    const auto importedModel = asset_import::ImportFile(model, assets, destination);
    Require(importedModel.parent_path().filename() == model.stem() && importedModel.filename() == model.filename(),
        "GLB sidecars did not get an independent model folder");
    Require(Read(importedModel.parent_path() / "mesh.bin") == "mesh" &&
        Read(importedModel.parent_path() / "maps/albedo test.png") == "external texture", "missing imported GLB dependencies");

    auto scene = Document();
    const auto reference = ProjectPathText(fs::path("Assets") / fs::relative(importedModel, assets));
    scene["models"].push_back({{"id", "external"}, {"asset", reference}, {"physicsType", 0}, {"mass", 0}, {"transform", Identity()}});
    scene["entities"][2]["model"] = {{"instance", "external"}, {"part", 0}};
    const auto saved = project_storage::Save(fixture.root / "saved/Imported.steerproj", assets, scene);
    fs::remove(external / "mesh.bin");
    Require(ProjectDescriptor::Load(saved.filePath).snapshotPath == saved.snapshotPath,
        "project reopen depended on the original external files");
    Reject([&] { asset_import::ImportFile(model, assets, destination); }, "accepted a GLB with a missing dependency");
    Write(fixture.root / "outside.bin", "data");
    writeModel("%2e%2e/outside.bin");
    Reject([&] { asset_import::ImportFile(model, assets, destination); }, "imported an escaping GLB dependency");
    writeModel("%E5%A4%A7%E5%8E%85.GLB");
    Reject([&] { asset_import::ImportFile(model, assets, destination); }, "imported a dependency that conflicts with its model filename");
    Require(!fs::exists(destination / fs::u8path("大厅 (1)")), "failed import left an incomplete asset folder");
    for (const auto& entry : fs::directory_iterator(destination))
        Require(!ProjectPathText(entry.path().filename()).starts_with(".steer-import-"), "import staging data was left behind");
    std::puts("PASS external imports: Unicode, no overwrite, GLB sidecars, portable reopen and failure cleanup");
}

static void RecentProjectHistory() {
    Fixture fixture;
    const auto settings = fixture.root / "editor/RecentProjects.json";
    apps::RecentProjects history(settings);
    Require(history.Projects().empty(), "missing recent-history file must start with an empty list");

    const auto singleFile = fixture.root / "source/Single.steerproj";
    const auto multiFile = fixture.root / fs::u8path("source/多关卡.steerproj");
    const Json single{{"schemaVersion", 1}, {"name", "Single"}, {"contentModule", "scene"}, {"assetRoot", "Assets"},
        {"startupScene", "main"}, {"sceneSnapshot", "Scenes/Main.scene.json"}};
    Json multi{{"schemaVersion", 2}, {"name", "Multi"}, {"contentModule", "scene"}, {"assetRoot", "Assets"},
        {"startupScene", "main"}, {"scenes", Json::array({
            {{"id", "main"}, {"name", "First"}, {"path", "Scenes/Main.scene.json"}},
            {{"id", "alt"}, {"name", "Second"}, {"path", "Scenes/Alt.scene.json"}}})}};
    Write(singleFile, single.dump());
    Write(multiFile, multi.dump());
    history.Record(singleFile);
    history.Record(multiFile);
    history.Record(singleFile.parent_path() / ".." / "source" / singleFile.filename());

    auto list = apps::RecentProjects(settings).Projects();
    Require(list.size() == 2 && list[0].name == "Single" && list[1].path == ProjectPathText(fs::canonical(multiFile)),
        "MRU should persist newest first without duplicate paths and keep Unicode filenames");
    Require(list[0].error.empty() && list[0].scenes.size() == 1 && list[1].error.empty() && list[1].scenes.size() == 2 &&
        list[1].startupScene == "main" && list[1].scenes[1].id == "alt", "history must list scenes without reading missing scene files");

    multi["scenes"][1]["name"] = "Renamed";
    Write(multiFile, multi.dump());
    list = history.Projects();
    Require(list[1].scenes[1].name == "Renamed", "history still showed cached scene metadata after a manifest change");
    fs::remove(singleFile);
    list = history.Projects();
    Require(!list[0].error.empty() && list[1].error.empty(), "missing manifest must flag only its own entry");

    for (std::size_t i = 0; i <= apps::RecentProjects::Capacity; ++i) {
        const auto file = fixture.root / "source" / ("Recent-" + std::to_string(i) + ".steerproj");
        Write(file, single.dump());
        history.Record(file);
    }
    list = apps::RecentProjects(settings).Projects();
    Require(list.size() == apps::RecentProjects::Capacity &&
        list.front().path.ends_with("Recent-" + std::to_string(apps::RecentProjects::Capacity) + ".steerproj") &&
        list.back().path.ends_with("Recent-1.steerproj"), "MRU cap should discard the oldest history entries");

    Write(settings, "incomplete JSON");
    apps::RecentProjects recovered(settings);
    Require(recovered.Projects().empty(), "corrupted history must be ignored");
    recovered.Record(multiFile);
    Require(apps::RecentProjects(settings).Projects().size() == 1, "history did not recover after recording a project");

    const auto readOnlyParent = fixture.root / "blocked";
    Write(readOnlyParent, "A file blocks creating the settings directory");
    apps::RecentProjects inMemory(readOnlyParent / "RecentProjects.json");
    inMemory.Record(multiFile);
    Require(inMemory.Projects().size() == 1 && Read(readOnlyParent) == "A file blocks creating the settings directory",
        "a history write failure must preserve the in-memory list and unrelated files");
    std::puts("PASS recent projects: persisted MRU, Unicode paths, live scene catalog, missing files and recovery");
}

static void PathTracingDocuments() {
    auto legacy = DeserializeRenderSettings({{"path", 0}, {"msaaSamples", 4}});
    Require(legacy.path == RenderPath::Forward && RequestedSceneSamples(legacy) == 4 &&
        legacy.pathTracing == PathTracingSettings{4, 1, 256, 0, 0} && !SerializeRenderSettings(legacy).contains("pathTracing"),
        "Path tracing changed legacy defaults");
    legacy.path = RenderPath::Deferred;
    auto match = legacy;
    match.pathTracing.mode = PathTracingMode::SceneMatch;
    const auto modeOnly = SerializeRenderSettings(match);
    Require(modeOnly.at("pathTracing") == Json{{"mode", 1}} && DeserializeRenderSettings(modeOnly) == match,
        "Inactive scene match mode did not round trip on its own");
    match.pathTracing.mode = static_cast<PathTracingMode>(2);
    Reject([&] { SerializeRenderSettings(match); }, "Saved an invalid path tracing mode");
    legacy.pathTracing.maxBounces = 0;
    Require(RequestedSceneSamples(legacy) == 1 && DeserializeRenderSettings(SerializeRenderSettings(legacy)) == legacy,
        "Deferred lost inactive path tracing settings");
    for (bool upper : {false, true}) {
        auto settings = DeserializeRenderSettings({{"path", 2}, {"msaaSamples", 8}});
        Require(settings.path == RenderPath::PathTracing && RequestedSceneSamples(settings) == 1,
            "Path tracing must use one scene sample");
        settings.pathTracing = {upper ? 8 : 0, upper ? 4 : 1, upper ? 4096 : 1, 4, 7};
        if (upper) settings.pathTracing.mode = PathTracingMode::SceneMatch;
        auto saved = SerializeRenderSettings(settings);
        auto& pt = saved.at("pathTracing");
        Require(pt.contains("mode") == upper && (upper || DeserializeRenderSettings(saved).pathTracing.mode == PathTracingMode::Reference),
            "Legacy path tracing documents must omit mode and default to Reference");
        Require(!pt.contains("debugView") && !pt.contains("resetSequence"), "Saved transient path tracing state");
        pt["debugView"] = 4;
        pt["resetSequence"] = 7;
        settings.pathTracing.debugView = 0;
        settings.pathTracing.resetSequence = 0;
        Require(DeserializeRenderSettings(saved) == settings, "Path tracing bounds or transient state failed round trip");
    }
    Reject([] { DeserializeRenderSettings({{"path", 3}}); }, "Accepted unknown render path");
    for (const auto& invalid : {Json{{"maxBounces", -1}}, Json{{"maxBounces", 9}}, Json{{"samplesPerFrame", 0}},
        Json{{"samplesPerFrame", 5}}, Json{{"targetSamples", 0}}, Json{{"targetSamples", 4097}},
        Json{{"mode", -1}}, Json{{"mode", 2}}, Json{{"mode", 0.5}}, Json{{"mode", true}}})
        Reject([&] { DeserializeRenderSettings({{"pathTracing", invalid}}); }, "Accepted invalid path tracing settings");
}

int main() try {
    PathTracingDocuments();
    GiLightingDocuments();
    EmitterPolicyDocuments();
    IndependentEmitterDocuments();
    RestirDiDocuments();
    RtgiDocuments();
    ValidateDocuments(); AnimationDocuments(); SkyboxAssets(); SunEffects(); AtmosphereAssets(); SaveRoundTrip(); ResourcePreflight(); FailurePreservesFiles();
    MultipleScenesRoundTrip(); MultipleSceneFailures();
    ImportExternalAssets();
    RecentProjectHistory();
    std::puts("All generic project storage and schema tests passed.");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"FAIL: %s\n",error.what()); return 1;
}
