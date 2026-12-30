// Extra release-GPU suite selected by run-ray-reflection-integration-tests.ps1 -Quality.
// Both hosts use the same viewport, readback, camera path and GPU timestamp collection.
#include "Runtime/Physics/PhysicsSystem.hpp"
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
namespace {
void ConfigureComparison(RenderSystem& renderer, VkExtent2D extent = {1280,720}) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& render = state.render;
    render.path = RenderPath::Deferred;
    render.vsyncEnabled = render.taaEnabled = false;
    render.superResolution = SuperResolution::Off;
    render.ssrEnabled = true;
    render.environment.atmosphere.animateTime = false;
    state.editor.editorViewportGrid = state.editor.editorViewportBackdrop = false;
    state.editor.editorViewportSkybox = true;
    renderer.SetFrameGraphProfiling(true);
    auto* window = renderer.GetGLFWWindow();
    glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_FALSE);
    glfwSetWindowSize(window, int(extent.width), int(extent.height));
}

void CompareReflections(RenderSystem& renderer, const fs::path& output, const std::string& id, glm::mat4 camera) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& scene = RayQueryTestAccess::Scene(renderer);
    auto& render = state.render;
    auto& rt = render.reflections;
    auto& status = state.capabilities.reflections;
    const auto& graph = renderer.GetFrameGraph();
    const glm::mat4 home = camera;
    auto tick = [&] {
        glfwPollEvents();
        renderer.BeginGameFrame();
        // The live wheel animation advances per update, even at dt=0.
        // Freeze the exact gameplay transforms for the A/B and pan runs.
        if (id != "bikers") scene.Update(0.f);
        state.camera.RequestFree();
        Require(state.camera.SetFreeTransform(camera), "Quality camera rejected");
        renderer.Update(0.f);
    };
    auto warm = [&](int count) { for (int i = 0; i < count; ++i) tick(); };
    auto image = [&](const std::string& name) {
        return RayQueryTestAccess::Read(renderer, output / (id + "-" + name + ".png"));
    };
    auto check = [&] {
        const bool ray = rt.mode != ReflectionMode::Ssr;
        const bool filter = ray && rt.technique != ReflectionTechnique::Legacy;
        if (status.active != ray) std::cerr << status.message << std::endl;
        Require(status.active == ray && HasPass(graph, "RT reflections trace") == ray &&
            HasPass(graph, "RT reflections filter") == filter &&
            HasPass(graph, "SSR") == (rt.mode != ReflectionMode::RayTraced), "Quality pass graph mismatch");
        Require((status.filterBytes > 0) == filter, "Unexpected history allocation");
        for (const auto& warning : graph.warnings) std::cerr << warning << std::endl;
        Require(graph.warnings.empty(), "Quality frame graph warnings");
    };
    rt.halfResolution = true;
    rt.debug = ReflectionDebug::Off;
    warm(16);
    RayQueryTestAccess::EnableCapture(renderer);
    std::cout << graph.profileContext.device << " " << id << " entities=" << scene.get_entity_count()
        << " maxDistance=" << rt.maxDistance << " strength=" << rt.strength << " maxRoughness=" << rt.maxRoughness
        << " DDGI=" << state.capabilities.ddgi.active << std::endl;
    if (id == "color-room") {
        image("authored");
        render.environment.atmosphere.timeHours = 12.f;
        // Let the sky, its filtered mips and the probe atlas settle before measuring.
        warm(72);
        image("daylight");
        // All the shipped room surfaces exceed the reflection cutoff.
        // Only change this test instance after preserving the authored views.
        auto floor = scene.find_entity("Color Room::Floor");
        Require(IsEntityAlive(floor) && floor.has<MaterialComponent>(), "Missing Color Room floor");
        auto& surface = floor.get_mut<MaterialComponent>().instance.emplace();
        surface.baseColorFactor = {.72f, .72f, .72f, 1.f};
        surface.metallicFactor = 1.f;
        surface.roughnessFactor = .24f;
        floor.modified<MaterialComponent>();
        render.bloomExposure = .8f;
        warm(48);
    }
    struct Case { const char* name; ReflectionMode mode; ReflectionTechnique technique; int steps = 64; };
    using M = ReflectionMode;
    using T = ReflectionTechnique;
    constexpr Case cases[]{
        {"ssr", M::Ssr, T::Legacy}, {"legacy-hybrid", M::Hybrid, T::Legacy}, {"legacy-rt", M::RayTraced, T::Legacy},
        {"stable-hybrid", M::Hybrid, T::Stable}, {"stable-rt", M::RayTraced, T::Stable},
        {"ggx-hybrid", M::Hybrid, T::Ggx}, {"ggx-fast", M::Hybrid, T::Ggx, 32},
        {"ggx-rt", M::RayTraced, T::Ggx}};
    for (const auto& test : cases) {
        rt.mode = test.mode;
        rt.technique = test.technique;
        rt.hybridSteps = test.steps;
        warm(24);
        check();
        Measure(graph, output, id + "-" + test.name, tick, 96);
        image(test.name);
        if (test.technique == T::Ggx && test.mode == M::Hybrid && test.steps == 64) {
            rt.debug = ReflectionDebug::Source;
            warm(15);
            image("source");
            rt.debug = ReflectionDebug::Off;
        }
    }
    std::cout << id << " indexed=" << status.textured << " textures=" << status.textureCount
        << " filter_bytes=" << status.filterBytes << " instances=" << state.capabilities.rayQuery.instanceCount << std::endl;
    rt.material = ReflectionMaterial::High;
    rt.alphaTest = true;
    warm(20);
    check();
    image("high-alpha");
    Measure(graph, output, id + "-high-alpha", tick, 96);
    rt.material = ReflectionMaterial::Balanced;
    rt.alphaTest = false;
    for (auto [view, name] : {std::pair{ReflectionDebug::Raw, "raw"}, {ReflectionDebug::Filtered, "filtered"},
            {ReflectionDebug::History, "history"}, {ReflectionDebug::Rejection, "rejection"}}) {
        rt.debug = view;
        warm(20);
        image(name);
    }
    rt.debug = ReflectionDebug::Off;
    // Identical, frame-indexed camera moves. Keep time at zero to isolate
    // movement of the receiver from gameplay, animated skies and exposure.
    for (auto [technique, name] : {std::pair{T::Legacy, "legacy"}, {T::Stable, "stable"}, {T::Ggx, "ggx"}}) {
        rt.technique = technique;
        camera = home;
        warm(16);
        for (int i = 1; i <= 24; ++i) {
            float x = float(i) / 24.f;
            camera = glm::rotate(glm::translate(home, glm::vec3(.32f * x,0,0)), .14f * x, glm::vec3(0,1,0));
            tick();
            if (i == 12 || i == 24) image(std::string(name) + "-pan-" + std::to_string(i));
        }
        check();
    }
    camera = home;
    rt.debug = ReflectionDebug::Rejection;
    warm(16);
    camera = glm::rotate(home, 1.3f, glm::vec3(0,1,0));
    tick();
    const auto cut = image("cut");
    size_t reused = 0;
    for (size_t i = 0; i < cut.rgb.size(); i += 3) reused += cut.rgb[i+1] > cut.rgb[i]+40;
    Require(reused == 0, "Camera cut reused old reflections");
    rt.debug = ReflectionDebug::Off;
    camera = home;
    render.taaEnabled = true;
    warm(20);
    check();
    auto checkMotion = [&] {
        const auto count = std::count_if(graph.passes.begin(), graph.passes.end(),
            [](const auto& pass) { return pass.name == "TAA motion vectors"; });
        Require(count == 1, "The RT filter duplicated or lost the motion pass");
    };
    checkMotion();
    image("taa");
    render.taaEnabled = false;
    for (const auto mode : {SuperResolution::Dlaa, SuperResolution::DlssQuality}) {
        render.superResolution = mode;
        warm(10);
        if (!state.capabilities.dlssActive) {
            std::cout << id << " NGX unavailable " << state.capabilities.dlssStatus << std::endl;
            continue;
        }
        RayQueryTestAccess::EnableCapture(renderer);
        warm(16);
        check();
        checkMotion();
        image(mode == SuperResolution::Dlaa ? "dlaa" : "dlss");
        std::cout << "PASS " << id << " " << state.capabilities.dlssStatus << " with GGX" << std::endl;
    }
    render.superResolution = SuperResolution::Off;
    warm(10);
    RayQueryTestAccess::EnableCapture(renderer);
    warm(5);
    if (id == "main") {
        // Only a small fraction of the shipped fabric and stone passes
        // the gloss cutoff. Add a witness panel *after* the native run.
        auto [panel, card] = RayQueryTestAccess::AddTargets(renderer, scene, home, "atrium");
        card.destruct();
        auto& m = panel.get_mut<MaterialComponent>().instance.emplace();
        m.metallicFactor = 1.f;
        m.roughnessFactor = .035f;
        panel.modified<MaterialComponent>();
        rt.mode = M::RayTraced;
        for (auto [technique, name] : {std::pair{T::Legacy, "legacy"}, {T::Stable, "stable"}, {T::Ggx, "ggx"}}) {
            rt.technique = technique;
            warm(20);
            const auto smooth = image(std::string(name) + "-mirror");
            if (technique == T::Stable && status.textured) {
                rt.normalMaps = false;
                warm(16);
                const auto flat = image("stable-no-normal");
                const auto difference = MeanDelta(smooth, flat);
                std::cout << "Main reflected normal map effect RGB8=" << difference << std::endl;
                Require(difference > .005, "Removing hit normals had no effect on the mirror");
                rt.normalMaps = true;
            }
            panel.get_mut<MaterialComponent>().instance->roughnessFactor = .26f;
            panel.modified<MaterialComponent>();
            warm(24);
            image(std::string(name) + "-brushed");
            panel.get_mut<MaterialComponent>().instance->roughnessFactor = .035f;
            panel.modified<MaterialComponent>();
        }
    }
    std::cout << "PASS " << id << " quality modes, diagnostics, pan, cut and TAA" << std::endl;
}

// Compare identical sequences using a fully offscreen emissive checkerboard.
// Quantify temporal variation inside the mirror independently of the UI,
// camera animation, DDGI, bloom and the rest of the scene.
void CheckGlossyChart(RenderSystem& renderer, SceneManager& scene, const fs::path& output, bool stabilized = false) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& render = state.render;
    render = {};
    ConfigureComparison(renderer);
    render.environment.ignoreSceneOverride = true;
    render.volumetricLighting.enabled = render.ssaoEnabled = render.ssgi.enabled = render.ddgi.enabled = false;
    render.eyeAdaptation.enabled = render.bloomEnabled = false;
    render.bloomExposure = 1.f;
    render.environment.specularIntensity = .12f;
    auto& rt = render.reflections;
    rt.mode = ReflectionMode::RayTraced;
    rt.technique = ReflectionTechnique::Stable;
    auto camera = glm::mat4(1.f);
    auto tick = [&] {
        glfwPollEvents();
        renderer.BeginGameFrame();
        scene.Update(0.f);
        state.camera.RequestFree();
        Require(state.camera.SetFreeTransform(camera), "Chart camera rejected");
        renderer.Update(0.f);
    };
    for (int i=0;i<5;++i) tick();
    auto [mirror, card] = RayQueryTestAccess::AddTargets(renderer, scene, camera, "chart", true);
    auto rough = [&](float r) {
        auto& m = mirror.get_mut<MaterialComponent>().instance.emplace();
        m.metallicFactor = 1.f;
        m.roughnessFactor = r;
        mirror.modified<MaterialComponent>();
    };
    auto read = [&](const std::string& name, int count = 1) {
        for (int i=0; i<count; ++i) tick();
        Require(state.capabilities.reflections.active, "Chart did not use RT");
        return RayQueryTestAccess::Read(renderer, name.empty() ? fs::path{} : output / ("chart-" + name + ".png"));
    };
    rough(.025f);
    for (int i=0;i<8;++i) tick();
    RayQueryTestAccess::EnableCapture(renderer);
    const bool indexed = state.capabilities.reflections.textured;
    const auto crisp = read("stable", 16);
    const auto glossy = stabilized ? ReflectionTechnique::StabilizedGgx : ReflectionTechnique::Ggx;
    rt.technique = glossy;
    const auto ggx = read("mirror", 16);
    Require(MeanDelta(crisp, ggx) < .5, "Smooth mirror was blurred by GGX");
    auto patch = [](const Capture& a, const Capture& b) {
        double delta = 0;
        for (int y=324; y<396; ++y) for (int x=556; x<724; ++x) {
            size_t i = 3 * (1280*y+x);
            for (int c=0; c<3; ++c) delta += std::abs(int(a.rgb[i+c])-int(b.rgb[i+c]));
        }
        return delta/(72*168*3);
    };
    rt.material = ReflectionMaterial::Proxy;
    const auto proxy = read("proxy", 12);
    const auto detail = patch(proxy, crisp);
    if (indexed) Require(detail > 12, "Texture precision did not restore chart detail");
    rt.material = ReflectionMaterial::Native;
    rt.debug = ReflectionDebug::Source;
    const auto opaque = read("opaque", 8);
    rt.alphaTest = true;
    const auto cutout = read("cutout", 8);
    if (indexed) Require(opaque.center.r > opaque.center.b + 60 && cutout.center.b > cutout.center.r + 60,
        "Masked card was not cut out in RT");
    rt.alphaTest = false;
    rt.material = ReflectionMaterial::Balanced;
    rt.debug = ReflectionDebug::Off;
    rough(.26f);
    auto variation = [&](const std::string& name, bool spatial, bool temporal) {
        rt.spatial = spatial;
        rt.temporal = temporal;
        auto prev = read(name, 24);
        double delta = 0.0;
        for (int i=0; i<16; ++i) {
            auto next = read("");
            delta += patch(prev, next);
            prev = std::move(next);
        }
        return delta / 16.0;
    };
    const auto raw = variation("unfiltered", false, false);
    const auto spatial = variation("spatial", true, false);
    rt.technique = ReflectionTechnique::Ggx;
    const auto original = variation("ggx", true, true);
    rt.technique = glossy;
    const auto filtered = stabilized ? variation("stabilized", true, true) : original;
    std::cout << "Chart detail RGB8=" << detail << " variation raw=" << raw << " spatial=" << spatial
        << " ggx=" << original << " denoised=" << filtered << std::endl;
    if (indexed) Require(raw > 3 && spatial < raw && filtered < .45*raw,
        "Glossy denoising did not reduce temporal variation");
    rt.technique = ReflectionTechnique::Stable;
    const auto stable = read("brushed-control", 16);
    Require(!indexed || patch(stable, read("")) < .1, "Stable mirror flickers when static");
    rt.technique = glossy;
    read("before-move", 24);
    const auto initial = card.get<WorldTransform>().matrix;
    auto moved = initial;
    moved[3].x += 4.f;
    card.set<LocalTransform>({moved}).set<WorldTransform>({moved});
    const auto after = read("after-move");
    const auto settled = read("settled", 20);
    const double ghost = patch(after, settled);
    std::cout << "Chart first disoccluded frame MAE=" << ghost << std::endl;
    Require(ghost < 5, "The disappearing card left a trail");
    rt.debug = ReflectionDebug::Rejection;
    read("", 12);
    card.set<LocalTransform>({initial}).set<WorldTransform>({initial});
    rough(.025f);
    const auto reset = read("reset");
    const auto reused = read("reused", 8);
    Require(reset.center.r > 100 && reused.center.g > 100, "History reset/reuse was not observable");
    // Translate laterally by a sub-texel amount for the virtual image.
    // An incorrect receiver-only reprojection lags the checker by several
    // texels. Compare with a fresh ray at the same final camera pose.
    rt.debug = ReflectionDebug::Off;
    read("", 16);
    for (int i=1; i<=15; ++i) {
        camera[3].x = .008f * i;
        tick();
    }
    camera[3].x = .008f * 16;
    const auto pan = read("pan");
    rt.temporal = false;
    const auto reference = read("pan-reference", 2);
    const auto panError = patch(pan, reference);
    std::cout << "Smooth moving mirror MAE=" << panError << std::endl;
    Require(panError < 8, "Reprojection smeared the moving mirror");
    rt.temporal = true;

    // A real swapchain recreation exercises both odd border cells and
    // history invalidation. The center should still accumulate normally.
    rt.debug = ReflectionDebug::Rejection;
    auto resize = [&](VkExtent2D extent, const char* name) {
        glfwSetWindowSize(renderer.GetGLFWWindow(), int(extent.width), int(extent.height));
        for (int i=0; i<16; ++i) tick();
        RayQueryTestAccess::EnableCapture(renderer);
        tick();
        auto frame = RayQueryTestAccess::Read(renderer, output / name, extent);
        Require(state.capabilities.reflections.filterBytes ==
                ((extent.width+1)/2)*((extent.height+1)/2)*40u &&
            frame.center.g > 100 && renderer.GetFrameGraph().warnings.empty(),
            "Invalid history or guide allocation after resizing");
    };
    resize({923,517}, "chart-odd.png");
    resize({1280,720}, "chart-restored.png");
    std::ofstream results(output / "chart.csv");
    results << "detail,raw,spatial,denoised,disocclusion,pan,original\n" << detail << ',' << raw << ',' << spatial << ','
        << filtered << ',' << ghost << ',' << panError << ',' << original << '\n';
    if (stabilized && indexed)
        Require(filtered < .8 * original, "Stabilized GGX did not improve the glossy chart");
    if (stabilized) {
        // A moving reflected object can reveal another hit at the same
        // receiver. Unlike a miss, this has no coverage change to reject.
        // Keep a second card behind the first and compare the first exposed
        // frame with the settled blue background and a fully reset history.
        rt.debug = ReflectionDebug::Off;
        camera = glm::mat4(1);
        rough(.26f);
        // Also compare like-for-like history lengths on the same sequence.
        std::ofstream history(output / "history.csv");
        history << "history,original,stabilized\n";
        for (int cap : {12,32}) {
            rt.historyFrames = rt.stableHistory = cap;
            rt.technique = ReflectionTechnique::Ggx;
            renderer.ResetTemporalHistory();
            const auto old = variation("original-" + std::to_string(cap), true, true);
            rt.technique = ReflectionTechnique::StabilizedGgx;
            renderer.ResetTemporalHistory();
            const auto current = variation("stabilized-" + std::to_string(cap), true, true);
            history << cap << ',' << old << ',' << current << '\n';
            Require(!indexed || current < 1.05 * old, "Regression at equal reflection history limits");
            std::cout << "History " << cap << " old/new " << old << '/' << current << std::endl;
        }
        history.flush();
        Require(history.good(), "Failed to save equal-history comparisons");
        rt.historyFrames = ReflectionSettings{}.historyFrames;
        rt.stableHistory = ReflectionSettings{}.stableHistory;
        // A GGX lobe just above the mirror threshold can alternate between
        // objects while its receiver remains still. Check both sides of
        // the boundary, including the narrow-lobe case from Bikers windows.
        std::ofstream lobes(output / "roughness.csv");
        lobes << "roughness,original,stabilized\n";
        for (float value : {.075f,.095f,.12f,.16f}) {
            rough(value);
            rt.technique = ReflectionTechnique::Ggx;
            renderer.ResetTemporalHistory();
            const auto old = variation("ggx-rough-" + std::to_string(value), true, true);
            rt.technique = ReflectionTechnique::StabilizedGgx;
            renderer.ResetTemporalHistory();
            const auto current = variation("stabilized-rough-" + std::to_string(value), true, true);
            lobes << value << ',' << old << ',' << current << '\n';
            if (value <= rt.mirrorRoughness) Require(current < .1, "Static mirror gained stochastic noise");
            else Require(!indexed || current < old * 1.1 + .05, "Glossy transition increased flicker");
        }
        lobes.flush();
        Require(lobes.good(), "Failed to save roughness sweep");
        rough(.26f);
        auto backdrop = glm::scale(initial, glm::vec3(4.f,4.f,1.f));
        backdrop[3].z += .5f;
        auto back = scene.create_dynamic_entity(nullptr, card.get<MeshComponent>().meshIndex,
            card.get<MaterialComponent>().materialIndex, backdrop);
        auto tint = [](flecs::entity entity, glm::vec3 color) {
            auto& m = entity.get_mut<MaterialComponent>().instance.emplace();
            m.baseColorFactor = glm::vec4(0,0,0,1);
            m.emissiveFactor = color;
            m.properties.emissiveStrength = 3.f;
            entity.modified<MaterialComponent>();
        };
        tint(card, {1,0,0});
        tint(back, {0,0,1});
        // Move the red card outside ray range, preventing genuine red
        // observations in the tails of the GGX distribution.
        auto displaced = moved;
        displaced[3].x += rt.maxDistance;
        std::ofstream csv(output / "occlusion.csv");
        csv << "mode,red_before,red_after,red_settled,blue_after,blue_settled,first_error,reset_error,remote_motion\n";
        for (bool test : {false,true}) {
            const std::string prefix = test ? "stabilized-" : "original-";
            rt.technique = test ? ReflectionTechnique::StabilizedGgx : ReflectionTechnique::Ggx;
            card.set<LocalTransform>({initial}).set<WorldTransform>({initial});
            const auto covered = read(prefix + "covered", 56);
            card.set<LocalTransform>({displaced}).set<WorldTransform>({displaced});
            const auto clear = read(prefix + "exposed");
            const auto blue = read(prefix + "blue", 52);
            renderer.ResetTemporalHistory();
            const auto fresh = read(prefix + "fresh");
            // Repeating an identical jitter sequence, motion beyond the
            // maximum ray range must not change the stationary background.
            auto remote = displaced;
            remote[3].x += 2.f;
            card.set<LocalTransform>({remote}).set<WorldTransform>({remote});
            read("", 4);
            renderer.ResetTemporalHistory();
            const auto control = read("", 48);
            renderer.ResetTemporalHistory();
            read("", 47);
            remote[3].x += 1.f;
            card.set<LocalTransform>({remote}).set<WorldTransform>({remote});
            const double unrelated = patch(control, read(""));
            const double first = patch(clear,blue), baseline = patch(fresh,blue);
            std::cout << prefix << "replacement red " << covered.center.r << " -> " << clear.center.r
                << " -> " << blue.center.r << ", first MAE " << first << ", fresh " << baseline
                << ", remote " << unrelated << std::endl;
            csv << (test ? "stabilized" : "ggx") << ',' << covered.center.r << ',' << clear.center.r << ','
                << blue.center.r << ',' << clear.center.b << ',' << blue.center.b << ',' << first << ','
                << baseline << ',' << unrelated << '\n';
            Require(covered.center.r > 120 && blue.center.b > 120 && blue.center.r < 8,
                "Failed to reflect the replacement cards");
            if (test) Require(clear.center.r < 12 && clear.center.b > 150 && first < baseline + 4.0,
                "Stabilized GGX left a stale color on newly exposed geometry");
            Require(unrelated < .05, "Unrelated rigid motion affected stationary reflections");
        }
        csv.flush();
        Require(csv.good(), "Failed to save replacement test results");

        // Test the reverse transition too. A newly arriving highlight
        // over black or dim red cannot be detected by missing old hues.
        std::ofstream arrival(output / "arrival.csv");
        arrival << "background,mode,before_red,first_red,second_red,settled_red,first_error,second_error,reset_error\n";
        for (auto [label, color] : std::array{
                std::pair{"blue", glm::vec3(0,0,1)}, std::pair{"black", glm::vec3(0)},
                std::pair{"dim-red", glm::vec3(.08f,0,0)}}) {
            tint(back, color);
            double originalError = 0;
            for (bool test : {false,true}) {
                const std::string mode = test ? "stabilized" : "ggx";
                rt.technique = test ? ReflectionTechnique::StabilizedGgx : ReflectionTechnique::Ggx;
                card.set<LocalTransform>({displaced}).set<WorldTransform>({displaced});
                renderer.ResetTemporalHistory();
                const auto before = read("", 44);
                card.set<LocalTransform>({initial}).set<WorldTransform>({initial});
                const auto hit = read(mode + "-arrival-" + label);
                const auto second = read("");
                const auto settledCard = read("", 45);
                renderer.ResetTemporalHistory();
                const auto fresh = read("");
                const double error = patch(hit, settledCard), noise = patch(fresh, settledCard);
                arrival << label << ',' << mode << ',' << before.center.r << ',' << hit.center.r << ','
                        << second.center.r << ',' << settledCard.center.r << ',' << error << ','
                        << patch(second, settledCard) << ',' << noise << '\n';
                if (!test) originalError = error;
                else if (indexed) Require(settledCard.center.r > before.center.r + 60.0 &&
                    error < originalError && error < noise + 10.0,
                    "Stabilized GGX suppressed an incoming reflected light");
            }
        }
        arrival.flush();
        Require(arrival.good(), "Failed to save arrival test results");
    }
    std::cout << "PASS controlled material, mask, GGX noise and disocclusion checks" << std::endl;
}

#include "ReflectionSkinnedTests.inl"
#include "ContactShadowTests.inl"
#include "DdgiSchedulingTests.inl"
#include "DdgiCharacterTests.inl"
#include "DdgiCharacterTiming.inl"
#include "DdgiCharacterScenes.inl"
#include "DdgiCornerTests.inl"
#include "GiLightingTests.inl"
#include "RtgiTests.inl"
#include "RestirDiTests.inl"
#include "RtgiMemoryTests.inl"
#include "RtgiStabilityTests.inl"
#include "RtgiNightTests.inl"
#include "HybridStabilityTests.inl"

enum class SponzaSuite { Reflections, ReflectionChart, Skinned, Contacts, ContactChart, LocalChart, LocalDdgi, CharacterChart, Characters, GiLighting, Rtgi, CacheResponse, RtgiStability, HybridStability, HybridChart, LocalHits, TinyEmitters, RestirGi };

int CheckSponzaQuality(const fs::path& output, SponzaSuite suite = SponzaSuite::Reflections, bool timings = true,
                      bool baseline = false) {
    const auto riderFile = fs::absolute("Assets/Models/character.glb").string();
    const auto project = ProjectDescriptor::Load("Projects/Sponza/Sponza.steerproj");
    fs::current_path(project.assetRoot.parent_path());
    UserState state;
    auto rendererState = state.Renderer();
    auto sceneState = state.Scene();
    SceneManager scene;
    scene.SetState(&sceneState);
    scene.Init();
    bool running = true;
    RenderSystem renderer(running, &scene);
    renderer.SetState(&rendererState);
    renderer.ConfigureHost(false, false, false);
    renderer.SetSkyboxPath(SceneSkyboxPath(project.assetRoot, project.Scene("main").path));
    renderer.Init();
    ImGui::GetIO().IniFilename = nullptr;
    for (const std::string id : {"main", "pbr-studio", "color-room"}) {
        if (suite == SponzaSuite::ReflectionChart || suite == SponzaSuite::HybridChart || suite == SponzaSuite::ContactChart ||
            suite == SponzaSuite::LocalChart || suite == SponzaSuite::CharacterChart || suite == SponzaSuite::CacheResponse ||
            suite == SponzaSuite::LocalHits || suite == SponzaSuite::TinyEmitters || suite == SponzaSuite::RestirGi) break;
        if (id != "main") {
            renderer.ClearSceneTransientResources();
            scene.Shutdown();
            scene.Init();
            renderer.SetActiveScene(&scene, nullptr);
        }
        const auto document = project.ReadScene(id);
        InstantiateSceneDocument(document, scene, renderer);
        if (suite == SponzaSuite::RtgiStability) {
            CheckRtgiStability(renderer,output);
            break;
        }
        glm::mat4 camera(1.f);
        bool found = false;
        for (const auto& entity : document.at("entities")) {
            if (!entity.contains("camera")) continue;
            const auto& transform = entity.at("camera").at("freeTransform");
            for (int i = 0; i < 16; ++i) camera[i/4][i%4] = transform.at(i).get<float>();
            found = true;
            break;
        }
        Require(found, "Missing project camera");
        const bool reflections = state.render.ssrEnabled;
        ConfigureComparison(renderer);
        if (suite == SponzaSuite::HybridStability) {
            ConfigureHybridTest(state.render);
            for (int i = 0; i < 48; ++i) SunTick(renderer, camera);
            RayQueryTestAccess::EnableCapture(renderer);
            CheckHybridStability(renderer, output, id, camera);
            // Keep the authored, perfectly smooth mirror as a control above.
            // Change only its roughness in memory for a noisy floor.
            if (id == "color-room") {
                auto floor = scene.find_entity("Color Room::Floor");
                Require(IsEntityAlive(floor) && floor.has<MaterialComponent>(), "Missing Color Room floor");
                auto& material = floor.get_mut<MaterialComponent>().instance;
                Require(material && material->roughnessFactor == 0.f, "Expected the authored mirror floor");
                material->roughnessFactor = .24f;
                floor.modified<MaterialComponent>();
                for (int i=0; i<12; ++i) SunTick(renderer, camera);
                CheckHybridStability(renderer, output, "color-floor", camera);
                floor.get_mut<MaterialComponent>().instance->roughnessFactor = .12f;
                floor.modified<MaterialComponent>();
                for (int i=0; i<12; ++i) SunTick(renderer, camera);
                CheckHybridTransition(renderer, output, camera);
            }
        } else if (suite == SponzaSuite::GiLighting || suite == SponzaSuite::Rtgi) {
            state.render.ssrEnabled = reflections;
            state.render.rtgi.enabled = false;
            for (int i = 0; i < 48; ++i) SunTick(renderer, camera);
            RayQueryTestAccess::EnableCapture(renderer);
            if (suite == SponzaSuite::Rtgi) CheckRtgi(renderer, output, id);
            else if (restirTest) CheckRestirDi(renderer, output, id);
            else CheckGiLighting(renderer, output, id);
            if (cacheRtgi && suite == SponzaSuite::Rtgi && id == "main") {
                // Keep the authored camera and add the unobstructed aisle from
                // the high-gain test, still using the same unified GI preset.
                const glm::vec3 eye(-15.1f, 3.8f, -.2f);
                const auto view = glm::lookAt(eye, eye + glm::vec3(1,.13f,-.02f), glm::vec3(0,1,0));
                SunTick(renderer, glm::inverse(view));
                CheckRtgiCache(renderer, output / "aisle", "aisle");
            }
        } else if (suite == SponzaSuite::Characters) {
            state.render.ssrEnabled = reflections;
            CheckCharacterSponza(renderer,output,id,camera,riderFile,timings);
        } else if (suite == SponzaSuite::LocalDdgi) {
            state.render.ssrEnabled = reflections;
            CheckLocalScene(renderer,output,id,camera);
        } else if (suite == SponzaSuite::Contacts) {
            state.render.ssrEnabled = reflections;
            CheckContactScene(renderer, output, id, camera);
        } else if (suite == SponzaSuite::Skinned) CheckSkinnedScene(renderer, output, id, camera);
        else CompareReflections(renderer, output, id, camera);
        Require(running, "Sponza renderer stopped early");
    }
    renderer.ClearSceneTransientResources();
    scene.Shutdown();
    scene.Init();
    renderer.SetActiveScene(&scene, nullptr);
    if (suite == SponzaSuite::CharacterChart) {
        CheckCharacterChart(renderer, scene, output);
        renderer.ClearSceneTransientResources();
        scene.Shutdown();
        scene.Init();
        renderer.SetActiveScene(&scene, nullptr);
        CheckRiderLight(renderer,scene,output,riderFile);
    }
    if (suite == SponzaSuite::CacheResponse) CheckCacheResponse(renderer, output);
    if (suite == SponzaSuite::RestirGi) CheckRestirGi(renderer, output);
    if (suite == SponzaSuite::LocalHits) CheckRtgiLocalLights(renderer, output, baseline);
    if (suite == SponzaSuite::TinyEmitters) CheckRtgiTinyEmitters(renderer, output, baseline);
    if (suite == SponzaSuite::LocalChart) CheckLocalChart(renderer, scene, output);
    if (suite == SponzaSuite::ContactChart) CheckContactChart(renderer, scene, output);
    if (suite == SponzaSuite::Reflections || suite == SponzaSuite::ReflectionChart)
        CheckGlossyChart(renderer, scene, output);
    if (suite == SponzaSuite::HybridChart) CheckGlossyChart(renderer, scene, output, true);
    renderer.Shutdown();
    scene.Shutdown();
    return 0;
}

enum class LiveMode { GgxHybrid, GgxFast, GgxRt, LegacyHybrid, Skinned, Fallback, Contacts, ContactFallback,
    DdgiOne, DdgiTwo, DdgiFallback, DdgiCorners, GiOne, GiTwo, GiFallback, RtgiOne, RtgiTwo, RtgiFallback, RtgiMemory,
    HybridOne, HybridCourt, HybridTwo, HybridFallback, RtgiNight };

int CheckBikersQuality(const fs::path& output, LiveMode mode, bool rigidOnly = false,
                       bool characters = false, bool timings = true, CharacterReplaySettings profile = {}, bool orbit = false) {
    const bool night = mode == LiveMode::RtgiNight;
    const VkExtent2D extent = night ? VkExtent2D{800,512} :
        profile.height==1080 ? VkExtent2D{1920,1080} : VkExtent2D{1280,720};
    const auto project = ProjectDescriptor::Load("Projects/Bikers/Bikers.steerproj");
    const bool ddgi = mode == LiveMode::DdgiOne || mode == LiveMode::DdgiTwo || mode == LiveMode::DdgiFallback;
    const bool liveRtgi = mode == LiveMode::RtgiOne || mode == LiveMode::RtgiTwo;
    const bool court = mode == LiveMode::HybridCourt;
    const bool hybrid = mode == LiveMode::HybridOne || mode == LiveMode::HybridTwo || court;
    const bool memory = mode == LiveMode::RtgiMemory;
    const bool rtgi = liveRtgi || mode == LiveMode::RtgiFallback || memory;
    const bool giLighting = rtgi || mode == LiveMode::GiOne || mode == LiveMode::GiTwo || mode == LiveMode::GiFallback;
    const bool leeds = mode == LiveMode::DdgiTwo || mode == LiveMode::GiTwo || mode == LiveMode::RtgiTwo ||
        mode == LiveMode::HybridTwo || memory || night;
    const std::string level = leeds ? "level2" : "level1";
    auto options = bikers::CreateOptions(project, false, level);
    options.imguiIniPath = (output / "game-layout.ini").string();
    options.startPlaying = true;
    RenderSystem* renderer{};
    auto configure = options.configureRenderer;
    options.configureRenderer = [&](RenderSystem& r) { configure(r); renderer = &r; };
    auto audio = options.initializeAudio;
    options.initializeAudio = [audio](AudioSystem& system) {
        system.SetMasterVolume(0.f);
        audio(system);
        system.SetMasterVolume(0.f);
    };
    int played = 0, frames = 0, liveSamples = 0;
    const bool contacts = mode == LiveMode::Contacts || mode == LiveMode::ContactFallback;
    RiderReplay replay;
    RtgiMotion motion;
    RtgiMemoryTest residency;
    bool complete = false;
    float peakSpeed = 0.f;
    std::ofstream route;
    if (orbit) {
        route.open(output / "orbit.csv");
        route << "frame,x,y,z,bike_speed,camera_x,camera_y,camera_z,forward_x,forward_y,forward_z\n";
    }
    std::ofstream live(output / "bikers-live-timings.csv");
    live << "frame,bike_speed,as_ms,ssr_ms,trace_ms,filter_ms,resolve_ms,gi_correction_ms,total_ms,frame_ms,game_frame";
    if (contacts) live << ",contact_ms,lighting_ms,skin_ms";
    if (ddgi) live << ",priority,local,wait,placement,scrolled,full,schedule_us";
    if (characters) live << ",skinned_draws,pose,primary,pending,masked";
    live << '\n';
    const auto update = options.updateAudio;
    options.updateAudio = [&](AudioSystem& system, const PlayerState& player, const FrameExecution& frame) {
        update(system, player, frame);
        Require(++frames < 300, "Bikers did not enter gameplay");
        if (!frame.runGameplay || !renderer->HasPresentedFrame() || complete) return;
        ++played;
        auto& state = RayQueryTestAccess::State(*renderer);
        const auto leedsNightCamera = [] {
            // Across the street from the clock tower, beside Coffee Rand.
            const glm::vec3 eye(-322.2f, 38.15f, -854.3f);
            return glm::inverse(glm::lookAt(eye, eye + glm::vec3(-.671f,.12f,-.741f), glm::vec3(0,1,0)));
        };
        if (night) {
            if (played == 12) RayQueryTestAccess::EnableCapture(*renderer);
            if (played == 140) {
                CheckRtgiNight(*renderer, output, leedsNightCamera());
                complete = true;
                glfwSetWindowShouldClose(renderer->GetGLFWWindow(), GLFW_TRUE);
            }
            return;
        }
        if (restirTest && played == 12) {
            ConfigureRestirDi(state.render,true);
            state.render.ssgi.enabled = true;
        }
        if (restirTest && played >= 79 && mode != LiveMode::GiFallback) {
            const auto& d = state.capabilities.ddgi;
            Require(d.active && !d.restirFallback && (!leeds || d.restirActive), "Live Bikers GI unavailable");
        }
        if (liveRtgi) motion.Record(*renderer, level, played, player);
        // Record an independent camera sweep on the moving bike. Keep the
        // normal follow run intact for the slow parallax comparison.
        if (orbit && played >= 79 && played <= 140) {
            const float phase = std::min(1.f, (played - 79) / 60.f);
            state.camera.SetOrbit(player.bikeYaw + glm::radians(-20.f + 44.f * phase), .105f, 4.2f, true);
            Require(state.camera.RefreshFollowPreview(player), "Hybrid orbit camera unavailable");
            const auto& c = renderer->GetGameCameraState().camera2world;
            route << played << ',' << player.position.x << ',' << player.position.y << ',' << player.position.z
                  << ',' << player.bikeSpeed << ',' << c[3].x << ',' << c[3].y << ',' << c[3].z << ','
                  << -c[2].x << ',' << -c[2].y << ',' << -c[2].z << '\n';
        }
        if ((hybrid || (liveRtgi && guidedRtgi)) && played >= 79 && played < 140) replay.Record(*renderer);
        if (hybrid && played == 140) {
            Require(player.isAlive && peakSpeed > 1.f && RayQueryTestAccess::Scene(*renderer).get_entity_count() > 100,
                "Hybrid test did not run the Bikers game");
            if (orbit) {
                route.flush();
                Require(route.good() && replay.frames.size() == 61, "Incomplete gameplay orbit");
                const auto a = glm::vec3(replay.frames.front().camera[2]);
                const auto b = glm::vec3(replay.frames.back().camera[2]);
                const float angle = glm::degrees(std::acos(std::clamp(glm::dot(a,b),-1.f,1.f)));
                Require(angle > 25.f, "Bikers orbit did not rotate the gameplay camera");
                std::cout << "Recorded Hybrid orbit " << angle << " degrees" << std::endl;
            }
            const auto camera = renderer->GetGameCameraState().camera2world;
            CheckHybridStability(*renderer, output, court ? "level1-court" : level, camera, &replay, extent);
            complete = true;
            glfwSetWindowShouldClose(renderer->GetGLFWWindow(), GLFW_TRUE);
            return;
        }
        if (memory) residency.Live(*renderer, played, player);
        if (giLighting && played == 140) {
            // The same physical bike and follow controller as the reflection replay.
            // Keep this pose for every solver/lighting combination.
            Require(player.isAlive && peakSpeed > 1.f && RayQueryTestAccess::Scene(*renderer).get_entity_count() > 100,
                "Missing live Bikers gameplay");
            if (liveRtgi) motion.Finish();
            const auto compare = rtgi ? CheckRtgi : restirTest ? CheckRestirDi : CheckGiLighting;
            if (memory) residency.Finish(*renderer);
            else if (restirGiTest && liveRtgi) RayQueryTestAccess::EnableCapture(*renderer);
            else compare(*renderer, output, level, mode == LiveMode::GiFallback || mode == LiveMode::RtgiFallback);
            if (!restirTest && (mode == LiveMode::GiOne || mode == LiveMode::RtgiOne)) {
                const auto wall = glm::inverse(glm::lookAt(glm::vec3(151,4,152), glm::vec3(158.044f,.84f,152), glm::vec3(0,1,0)));
                state.camera.RequestFree();
                Require(state.camera.SetFreeTransform(wall), "Missing wall camera");
                compare(*renderer, output, "corner", false);
            }
            if (liveRtgi && guidedRtgi) CheckRtgiReplay(*renderer, output / level, replay);
            if ((cacheRtgi && mode == LiveMode::RtgiTwo) || (restirTest && mode == LiveMode::GiTwo)) {
                // After both ride replays, repeat the comparison at midnight.
                // Only change the in-memory time and camera. Keep 720p and 1/1 gains.
                const CameraSettings lens{.mode = CameraMode::Free, .automaticFov = false, .fov = 75.f};
                Require(state.camera.ApplySettings(lens, leedsNightCamera(), PlayerState{}), "Missing night camera");
                auto& sky = state.render.environment.atmosphere;
                const auto original = sky;
                sky.enabled = sky.useTimeOfDay = true;
                sky.animateTime = false;
                sky.timeHours = 0.f;
                if (restirTest) CheckRestirDi(*renderer, output, "leeds-night");
                else CheckRtgiCache(*renderer, output / "leeds-night", "leeds-night");
                sky = original;
            }
            complete = true;
            glfwSetWindowShouldClose(renderer->GetGLFWWindow(), GLFW_TRUE);
            return;
        }
        if (mode == LiveMode::DdgiCorners) {
            if (played == 24) {
                RayQueryTestAccess::EnableCapture(*renderer);
                CheckDdgiCorners(*renderer, output);
                complete = true;
                glfwSetWindowShouldClose(renderer->GetGLFWWindow(), GLFW_TRUE);
            }
            return;
        }
        if ((mode == LiveMode::Fallback || mode == LiveMode::HybridFallback ||
             mode == LiveMode::ContactFallback || mode == LiveMode::DdgiFallback) && played >= 12) {
            const auto& rays = state.capabilities.rayQuery;
            const auto& graph = renderer->GetFrameGraph();
            Require(!state.capabilities.rayQueryEnabled && (contacts || state.render.reflections.skinned || characters) &&
                !state.capabilities.contactShadows.active && !HasPass(graph,kContactTrace) &&
                !rays.skinnedBytes && !rays.bytes && !state.capabilities.reflections.active && HasPass(graph, "SSR") &&
                !HasPass(graph, "Ray Query skinning") && !HasPass(graph, "RT reflections trace"),
                "Unavailable device retained skin or ray work");
            if (characters) Require(!rays.cutoutBytes && !state.capabilities.ddgi.skinnedDraws,
                "Fallback retained cutout or pose state");
            if (ddgi) Require(!state.capabilities.ddgi.active && !HasPass(graph,"DDGI trace") &&
                UsesScreenSpaceGi(state.render), "Local DDGI did not retain SSGI fallback");
            if (played == 12) RayQueryTestAccess::EnableCapture(*renderer);
            if (played == 32) {
                RayQueryTestAccess::Read(*renderer, output / "bikers-ssr.png");
                std::cout << "PASS Bikers fallback retained SSR without skin allocations" << std::endl;
                complete = true;
                glfwSetWindowShouldClose(renderer->GetGLFWWindow(), GLFW_TRUE);
            }
            return;
        }
        if (contacts && played >= 24) CheckSunPass(*renderer,true);
        if (ddgi && played >= 24)
            Require(state.capabilities.ddgi.active && state.render.ddgi.schedule == DdgiSchedule::LocalPriority,
                "Live Bikers did not request local DDGI");
        if (characters && played>=24)
            Require(state.capabilities.ddgi.skinnedDraws>=2 && state.capabilities.ddgi.rayCount<=16384 &&
                state.capabilities.rayQuery.cutoutMessage.empty() && !state.render.contactShadows.skinned &&
                !state.render.reflections.skinned, "Rider did not participate in live DDGI independently");
        if ((mode == LiveMode::Skinned || contacts || ddgi) && played >= 128) replay.Record(*renderer);
        if (played == 2) {
            // Native snapshots may restore a free editor camera.
            state.camera.ResetFollow();
            state.camera.SetOrbit(player.bikeYaw + .16f, .085f, 4.2f, true);
            Require(state.camera.RefreshFollowPreview(player), "Missing gameplay follow camera");
        }
        if (played == 12 || (orbit && (played == 76 || played == 98 || played == 120))) {
            if (played == 12) RayQueryTestAccess::EnableCapture(*renderer);
            // On the orbit route the initial push can decay before recording.
            // Keep the same compound body rolling during the camera sweep.
            auto& scene = RayQueryTestAccess::Scene(*renderer);
            auto bike = scene.find_entity("Bike_0");
            Require(IsEntityAlive(bike) && bike.has<CompoundParent>(), "Missing live bike");
            auto& bodies = scene.get_physics_system()->GetJoltSystem()->GetBodyInterface();
            const JPH::BodyID chassis(bike.get<CompoundParent>().bodyID);
            Require(bodies.IsAdded(chassis), "Bike body is inactive");
            bodies.SetLinearVelocity(chassis, bodies.GetRotation(chassis).RotateAxisZ() * 6.f);
        }
        const auto& graph = renderer->GetFrameGraph();
        peakSpeed = std::max(peakSpeed, player.bikeSpeed);
        // The optional outdoor route uses the existing course warp once,
        // well before recording, then retains the gameplay follow controller.
        if (hybrid && !(court && played == 24)) return;
        if (!giLighting && ((played >= 48 && played <= 104) || played >= 128) &&
            graph.timingState == FrameGraph::TimingState::Ready) {
            const ReflectionTimings t(graph);
            Require(t.trace > 0 && t.resolve > 0 && (t.ssr > 0) == (mode != LiveMode::GgxRt) &&
                (t.filter > 0) == (mode != LiveMode::LegacyHybrid) && graph.warnings.empty(),
                "Unexpected reflection passes or frame graph warning during gameplay");
            ++liveSamples;
            live << graph.frame << ',' << player.bikeSpeed << ',' << t.builds << ',';
            t.Write(live);
            live << ',' << graph.gpu.milliseconds.value_or(0) << ',' << played;
            if (contacts) {
                const auto sun = SunPassTimes(graph);
                Require(sun.contact > 0 && sun.lighting > 0, "Missing live sun pass");
                live << ',' << sun.contact << ',' << sun.lighting << ',' << t.skinning;
            }
            if (ddgi) {
                const auto& s = state.capabilities.ddgi;
                live << ',' << s.prioritized << ',' << s.localUpdated << ',' << s.oldestPending
                    << ',' << s.placementRays << ',' << s.scrolled << ',' << s.fullPlacement << ',' << s.scheduleUs;
                if (characters) live << ',' << s.skinnedDraws << ',' << s.skinnedUpdated << ',' << s.rayCount
                    << ',' << s.localPending << ',' << state.capabilities.rayQuery.cutoutInstances;
            }
            live << '\n';
        }
        if (!giLighting && !hybrid && (played == 24 || played == 60 || played == 104 || played == 140 || played == 188)) {
            Require(state.capabilities.reflections.active && RayQueryTestAccess::Scene(*renderer).get_entity_count() > 100,
                "Native Bikers did not render its gameplay world");
            RayQueryTestAccess::Read(*renderer, output / ("bikers-live-" + std::to_string(played) + ".png"),extent);
            std::cout << "Bikers live game frame=" << played << " bikeSpeed=" << player.bikeSpeed
                << " TLAS builds=" << state.capabilities.rayQuery.tlasBuilds << std::endl;
        }
        if (!leeds && (played == 24 || played == 104)) {
            // Cover two distinct areas outside the starting room. Use the
            // actual colliders at the tower and the lower arena.
            auto& scene = RayQueryTestAccess::Scene(*renderer);
            auto& world = *scene.get_physics_system()->GetJoltSystem();
            auto& bodies = world.GetBodyInterface();
            const JPH::BodyID chassis(scene.find_entity("Bike_0").get<CompoundParent>().bodyID);
            const auto origin = played == 24 && !court ? JPH::RVec3(218.83f, 91.f, -197.74f)
                                             : JPH::RVec3(-63.f, 6.f, -4.f);
            JPH::RRayCast down{origin, JPH::Vec3(0,-12,0)};
            JPH::RayCastResult hit;
            Require(world.GetNarrowPhaseQuery().CastRay(down, hit), "Missing outdoor course");
            const auto p = down.GetPointOnRay(hit.mFraction);
            bodies.SetPositionAndRotation(chassis, p + JPH::Vec3(0,.3f,0),
                bodies.GetRotation(chassis), JPH::EActivation::Activate);
            bodies.SetLinearVelocity(chassis, bodies.GetRotation(chassis).RotateAxisZ() * 6.f);
            std::cout << "Outdoor course ground Y=" << p.GetY() << std::endl;
        }
        if (leeds && (played == 28 || played == 90 || played == 126)) {
            const auto bike = RayQueryTestAccess::Scene(*renderer).find_entity("Bike_0");
            auto& world = *RayQueryTestAccess::Scene(*renderer).get_physics_system()->GetJoltSystem();
            world.GetBodyInterface().SetLinearVelocity(JPH::BodyID(bike.get<CompoundParent>().bodyID),JPH::Vec3(0,0,7));
        }
        if (played == 26 || played == 106) {
            state.camera.SetOrbit(player.bikeYaw + (played == 26 ? .29f : .56f), .065f, 3.8f, true);
            state.camera.RefreshFollowPreview(player);
        }
        if (played == 188) {
            Require(peakSpeed > 1.f && player.isAlive, "No moving bike in native gameplay");
            std::cout << "Bikers live GPU timestamp samples=" << liveSamples << std::endl;
            // Pause scene evolution at one real gameplay frame while varying only
            // rendering settings. No model substitutes, scene saves or UI input.
            if (mode == LiveMode::GgxHybrid)
                CompareReflections(*renderer, output, "bikers", renderer->GetGameCameraState().camera2world);
            if (mode == LiveMode::Skinned) replay.Compare(*renderer, output);
            if (contacts) CheckBikersContacts(*renderer,output,replay);
            if (characters) CheckCharacterRide(*renderer,output,level,replay,timings,profile);
            else if (ddgi) CheckRiderDdgi(*renderer,output,level,replay,rigidOnly);
            complete = true;
            glfwSetWindowShouldClose(renderer->GetGLFWWindow(), GLFW_TRUE);
        }
    };
    Application game(std::move(options));
    Require(renderer != nullptr, "Bikers renderer was not configured");
    const bool authoredReflections = RayQueryTestAccess::State(*renderer).render.ssrEnabled;
    ConfigureComparison(*renderer,extent);
    if (night) {
        auto& r = RayQueryTestAccess::State(*renderer).render;
        ConfigureRtgiComparison(r, RtgiPath::Rtgi);
        r.ssrEnabled = authoredReflections;
        game.Run();
        Require(complete, "Night RTGI gameplay capture interrupted");
        return 0;
    }
    if (hybrid || mode == LiveMode::HybridFallback) {
        auto& r = RayQueryTestAccess::State(*renderer).render;
        ConfigureHybridTest(r);
        if (!hybrid) r.reflections.skinned = true;
        game.Run();
        Require(complete, "Hybrid gameplay capture interrupted");
        return 0;
    }
    if (giLighting) {
        auto& settings = RayQueryTestAccess::State(*renderer).render;
        settings.ssrEnabled = authoredReflections;
        if (liveRtgi) motion.Begin(settings, output / level);
        else if (memory) residency.Begin(*renderer, output / level, extent);
        else settings.rtgi.enabled = false;
        game.Run();
        Require(complete, "GI lighting gameplay capture was interrupted");
        return 0;
    }
    auto& rt = RayQueryTestAccess::State(*renderer).render.reflections;
    rt.mode = mode == LiveMode::GgxRt ? ReflectionMode::RayTraced : ReflectionMode::Hybrid;
    rt.technique = mode == LiveMode::LegacyHybrid ? ReflectionTechnique::Legacy : ReflectionTechnique::Ggx;
    rt.hybridSteps = mode == LiveMode::GgxFast ? 32 : 64;
    rt.skinned = mode == LiveMode::Skinned || mode == LiveMode::Fallback || ddgi;
    if (ddgi) {
        auto& r = RayQueryTestAccess::State(*renderer).render;
        std::cout << level << " loaded DDGI=" << UsesDdgi(r) << " strength=" << r.ddgi.intensity << std::endl;
        r.giEnabled = r.ddgi.enabled = r.ssgi.enabled = true;
        r.ddgi.schedule = DdgiSchedule::LocalPriority;
        r.contactShadows.mode = DirectionalShadowMode::Hybrid;
        if (characters) {
            characterModes[2].Set(r);
            r.rayAlphaTest = true;
        }
    }
    if (contacts) {
        auto& c = RayQueryTestAccess::State(*renderer).render.contactShadows;
        c = {};
        c.mode = DirectionalShadowMode::Hybrid;
    }
    game.Run();
    Require(complete, "Bikers gameplay capture was interrupted");
    return 0;
}
} // namespace
