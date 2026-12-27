#include "Applications/ApplicationPaths.hpp"
#include "Runtime/Project/ProjectDescriptor.hpp"
#include "Runtime/Project/SceneDocument.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Scene/model_loader/stb_image_write.h"
#include "Runtime/UserState/UserState.hpp"
#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace engine;
namespace fs = std::filesystem;

static void Require(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

static void Check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(operation) + " failed: " + std::to_string(result));
}

namespace engine {
struct RayQueryTestAccess {
    static SkyEnvironment::Views Views(const RenderSystem& renderer) {
        auto v = renderer.mSkyEnvironment.Current();
        Require(v.cube && v.irradiance && v.sampler && v.scene && v.sky &&
            renderer.mSceneDescriptors == v.scene, "Incomplete sky/IBL descriptor publication");
        return v;
    }

    // The production RGBA16F composite already supports transfer reads. This
    // avoids modifying the viewport or its descriptors during a hot swap.
    static glm::dvec3 Capture(const RenderSystem& renderer, const char* name, glm::dvec3* center = nullptr) {
        const auto& window = renderer.mWindow;
        const auto& allocator = renderer.mAllocator;
        const auto image = renderer.mCompositeOutputImage.image;
        const auto size = renderer.mSceneOutputExtent;
        const auto count = size_t(size.width) * size.height;
        Require(count > 0, "Missing composite");
        std::vector<uint64_t> rgba(count);
        const auto bytes = rgba.size() * sizeof(uint64_t);
        auto readback = lut::create_buffer(allocator, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
        auto pool = lut::create_command_pool(window);
        auto command = lut::alloc_command_buffer(window, pool.handle);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        Check(vkBeginCommandBuffer(command, &begin), "begin readback");
        constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        constexpr auto src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        constexpr VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        lut::image_barrier(command, image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_MEMORY_READ_BIT, sampled,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, src, range);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {size.width, size.height, 1};
        vkCmdCopyImageToBuffer(command, image, src, readback.buffer, 1, &copy);
        lut::buffer_barrier(command, readback.buffer, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
        lut::image_barrier(command, image, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, src,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT, sampled, range);
        Check(vkEndCommandBuffer(command), "end readback");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        Check(vkQueueSubmit(window.graphicsQueue, 1, &submit, VK_NULL_HANDLE), "submit readback");
        Check(vkQueueWaitIdle(window.graphicsQueue), "finish readback");
        Check(vmaCopyAllocationToMemory(allocator.allocator, readback.allocation, 0, rgba.data(), bytes), "map readback");

        const bool linear = window.swapchainFormat == VK_FORMAT_B8G8R8A8_SRGB ||
            window.swapchainFormat == VK_FORMAT_R8G8B8A8_SRGB;
        glm::dvec3 total(0);
        std::vector<uint8_t> rgb(count * 3);
        for (size_t i = 0; i < count; ++i) {
            const auto pixel = glm::unpackHalf4x16(rgba[i]);
            for (int c = 0; c < 3; ++c) {
                Require(std::isfinite(pixel[c]), "Nonfinite sky pixel");
                const float x = std::clamp(pixel[c], 0.f, 1.f);
                const float s = !linear ? x : x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1.f/2.4f) - 0.055f;
                total[c] += rgb[3*i + c] = uint8_t(s * 255.f + 0.5f);
            }
        }
        Require(stbi_write_png(name, int(size.width), int(size.height), 3, rgb.data(), 0), "Write capture");
        if (center) {
            const size_t i = 3 * (size_t(size.height / 2) * size.width + size.width / 2);
            *center = glm::dvec3(rgb[i], rgb[i + 1], rgb[i + 2]);
        }
        total /= double(count);
        std::cout << name << " mean RGB8 " << total.r << " " << total.g << " " << total.b << std::endl;
        return total;
    }
};
} // namespace engine

static void WriteHdr(int channel) {
    constexpr int w = 132, h = 66; // Non-power-of-two cube faces.
    std::vector<float> pixels(w * h * 3);
    for (int i = 0; i < w * h; ++i) pixels[3*i + channel] = 4.f;
    Require(stbi_write_hdr("Assets/Skybox/Live.hdr", w, h, 3, pixels.data()), "Write test HDR");
}

static void WritePng(const char* name, int channel) {
    constexpr int w = 64, h = 48;
    std::vector<uint8_t> pixels(w * h * 3);
    for (int i = 0; i < w * h; ++i) pixels[3*i + channel] = 255;
    Require(stbi_write_png(name, w, h, 3, pixels.data(), 0), "Write test PNG");
}

static bool SameViews(SkyEnvironment::Views a, SkyEnvironment::Views b) {
    return a.cube == b.cube && a.irradiance == b.irradiance && a.sampler == b.sampler &&
        a.scene == b.scene && a.sky == b.sky;
}

int main(int argc, char** argv) try {
    const auto args = apps::CommandLinePaths(argc, argv);
    const auto output = fs::absolute(args.at(1));
    const bool sponza = args.at(2) == "sponza";
    const bool procedural = args.at(2) == "procedural";
    const bool hardware = sponza || args.at(2) == "hardware";
    apps::UseRepositoryAssets(args.front());
    const auto project = ProjectDescriptor::Load("Projects/Sponza/Sponza.steerproj");
    const auto sceneId = sponza ? "main" : "color-room";
    auto document = project.ReadScene(sceneId);
    if (!sponza) for (auto& entity : document["entities"])
        if (entity.contains("light")) entity["light"]["intensity"] = 0.f;

    // Never write to a project or a previously populated Assets tree.
    Require(fs::create_directory(output / "Assets"), "Expected a fresh test output directory");
    fs::current_path(output);
    for (auto name : {"Textures", "Fonts", "icons"})
        fs::copy(project.assetRoot / name, fs::path("Assets") / name, fs::copy_options::recursive);
    fs::create_directories("Assets/Models");
    fs::create_directories("Assets/Skybox");
    // Both the atrium and Color Room reference the beacon mesh.
    fs::copy_file(project.assetRoot / "Models/Beacon.glb", "Assets/Models/Beacon.glb");
    if (sponza) {
        for (auto name : {"Models/sponza.glb", "Skybox/StandardCubeMap.png"})
            fs::copy_file(project.assetRoot / name, fs::path("Assets") / name);
    } else {
        fs::copy_file(project.assetRoot / "Models/ColorRoom.glb", "Assets/Models/ColorRoom.glb");
        if (!procedural) {
            WriteHdr(0);
            WritePng("Assets/Skybox/Green.png", 1);
            WritePng("Assets/Skybox/ColorRoom.png", 2);
            std::ofstream("Assets/Skybox/Broken.hdr", std::ios::binary) << "not an image";
        }
    }

    constexpr auto live = "Skybox/Live.hdr";
    constexpr auto green = "Skybox/Green.png";
    constexpr auto fallback = "Skybox/ColorRoom.png";
    UserState state;
    auto& render = state.render;
    auto& asset = render.environment.skyboxAsset;
    auto& reload = state.editor.skyboxReloadSequence;
    const auto& status = state.capabilities.skybox;
    const auto& probes = state.capabilities.ddgi;
    asset = live;
    render.environment.atmosphere.enabled = procedural;
    render.path = RenderPath::Deferred;
    render.vsyncEnabled = render.particlesEnabled = render.ssgi.enabled = render.taaEnabled = false;
    render.ssaoEnabled = render.ssrEnabled = render.volumetricLighting.enabled = render.bloomEnabled = false;
    render.eyeAdaptation.enabled = false;
    render.superResolution = SuperResolution::Off;
    render.bloomExposure = 1.f;
    render.iblEnabled = render.environment.ignoreSceneOverride = true;
    render.environment.diffuseIntensity = 1.f;
    render.ddgi.enabled = true;
    render.ddgi.skyMode = DdgiSkyMode::Ddgi;
    render.ddgi.skyOnly = hardware;
    render.ddgi.convergenceThreshold = 0.08f;
    if (sponza) {
        render = ReadSceneRenderSettings(document).value();
        render.environment.skyboxAsset.clear();
        render.environment.backgroundEv = 0.f;
        render.eyeAdaptation.enabled = render.taaEnabled = render.bloomEnabled = false;
        render.superResolution = SuperResolution::Off;
        render.ddgi.enabled = render.ddgi.adaptiveUpdates = true;
        render.ddgi.skyMode = DdgiSkyMode::Ddgi;
        render.ddgi.convergenceThreshold = 0.08f;
    }
    state.editor.editorViewportGrid = state.editor.editorViewportBackdrop = false;
    state.editor.editorViewportSkybox = true;
    auto rendererState = state.Renderer();
    auto sceneState = state.Scene();
    SceneManager scene;
    scene.SetState(&sceneState);
    scene.Init();
    bool running = true;
    RenderSystem renderer(running, &scene);
    renderer.SetState(&rendererState);
    renderer.ConfigureHost(false, false, false);
    renderer.SetSkyboxPath(SceneSkyboxPath("Assets", project.Scene(sceneId).path));
    renderer.Init();
    ImGui::GetIO().IniFilename = nullptr;
    auto window = renderer.GetGLFWWindow();
    glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_FALSE);
    glfwSetWindowSize(window, sponza ? 1280 : 640, sponza ? 720 : 360);
    renderer.SetFrameGraphProfiling(true);
    InstantiateSceneDocument(document, scene, renderer, false);
    Require(state.capabilities.rayQueryEnabled == hardware, "Unexpected ray query capability");
    Require(status.activeAsset == (procedural ? "Atmosphere" : sponza ? "Skybox/StandardCubeMap.png" : live) &&
        !status.loading && status.error.empty(), "Wrong startup sky");

    const glm::vec3 eye(-3.4663f, 5.7572f, -5.3805f);
    const auto room = glm::inverse(glm::lookAt(eye, eye + glm::vec3(0.6053f, -0.055f, -0.794f), glm::vec3(0,1,0)));
    const auto exterior = glm::inverse(glm::lookAt(glm::vec3(0,100,0), glm::vec3(0,105,1), glm::vec3(0,1,0)));
    auto camera = room;
    auto tick = [&](float dt = 0.f) {
        glfwPollEvents();
        scene.Update(0);
        state.camera.RequestFree();
        Require(state.camera.SetFreeTransform(camera), "Set camera");
        renderer.Update(dt);
        Require(running && renderer.GetFrameGraph().warnings.empty(), "Frame graph or renderer failure");
    };
    auto views = [&] { return RayQueryTestAccess::Views(renderer); };
    auto& atmosphere = render.environment.atmosphere;
    auto settleSky = [&] {
        for (int i = 0; i < 360; ++i) {
            tick();
            Require(status.error.empty(), "Atmosphere filtering failed");
            if (status.dynamicSky && !status.updatingIbl && (!hardware || probes.sleeping)) return;
        }
        throw std::runtime_error("Atmosphere or probe update did not settle");
    };
    if (procedural) {
        Require(status.dynamicSky && fs::is_empty("Assets/Skybox"), "Expected image-free startup");
        settleSky();
        const auto sun = scene.GetLightingData().directional;
        Require(sun.entityId != 0 && glm::length(glm::vec3(views().skySnapshot.sun - sun.light.position)) < 1.e-4f,
            "Atmosphere did not follow the authored directional light");
        atmosphere.enabled = false;
        tick();
        for (int i = 0; i < 90 && status.loading; ++i) tick();
        Require(status.dynamicSky && !status.loading && atmosphere.enabled && !status.error.empty(),
            "Missing file did not restore the procedural sky");
        std::cout << "PASS image-free atmosphere startup, primary light tracking and rollback" << std::endl;
        renderer.Shutdown();
        scene.Shutdown();
        return 0;
    }
    if (sponza) {
        const glm::vec3 pos(-20.5f, 3.5f, -2.5f);
        camera = glm::inverse(glm::lookAt(pos, pos + glm::vec3(1.f, .62f, .16f), glm::vec3(0,1,0)));
        for (int i = 0; i < 360 && !probes.sleeping; ++i) tick();
        Require(probes.active && probes.sleeping, "Sponza sky probes did not settle");
        const auto initial = views();
        const auto base = RayQueryTestAccess::Capture(renderer, "sponza-ev0.png");
        render.environment.backgroundEv = -2.f;
        for (int i = 0; i < 8; ++i) tick();
        const auto dim = RayQueryTestAccess::Capture(renderer, "sponza-ev-minus2.png");
        Require(base.b > dim.b && probes.sleeping && SameViews(initial, views()),
            "Sponza background exposure did not preserve the cached environment");
        std::cout << "PASS Sponza default PNG and background EV with converged probes" << std::endl;
        // MainSun is rotated by its entity transform. Aim at the final light,
        // irrespective of the image's orientation. Isolate optics from fog.
        const auto mainSun = scene.GetLightingData().directional;
        Require(mainSun.entityId && mainSun.light.color.a > 0.f, "Expected an active MainSun");
        const auto direction = glm::vec3(mainSun.light.position);
        const glm::vec3 above(0, 80, 0);
        camera = glm::inverse(glm::lookAt(above, above + direction, glm::vec3(0,1,0)));
        const auto fog = render.volumetricLighting.enabled;
        render.volumetricLighting.enabled = false;
        auto& sun = render.environment.sun;
        sun.lensFlareEnabled = sun.diskEnabled = false;
        for (int i = 0; i < 8; ++i) tick();
        glm::dvec3 centerOff, centerOn;
        RayQueryTestAccess::Capture(renderer, "sponza-image.png", &centerOff);
        sun.diskEnabled = true;
        tick();
        RayQueryTestAccess::Capture(renderer, "sponza-image-sun.png", &centerOn);
        Require(centerOn.r > centerOff.r + 10, "MainSun did not appear over the image sky");
        const auto right = glm::normalize(glm::cross(direction, glm::vec3(0,1,0)));
        camera = glm::inverse(glm::lookAt(above, above + direction + .57f * right, glm::vec3(0,1,0)));
        tick();
        const auto noFlare = RayQueryTestAccess::Capture(renderer, "sponza-disk.png");
        sun.lensFlareEnabled = true;
        tick();
        const auto flare = RayQueryTestAccess::Capture(renderer, "sponza-lens-flare.png");
        Require(flare.r > noFlare.r + .1 && SameViews(initial, views()),
            "MainSun optics did not brighten the image or caused an unexpected IBL rebake");
        render.volumetricLighting.enabled = fog;
        std::cout << "PASS transformed MainSun over image sky, independent lens flare and IBL" << std::endl;
        render.environment.backgroundEv = 0.f;
        atmosphere.enabled = atmosphere.useTimeOfDay = true;
        atmosphere.dayOfYear = 172;
        atmosphere.northDegrees = -57.f;
        atmosphere.windSpeed = 0.f;
        atmosphere.timeHours = 10.5f;
        atmosphere.cloudCoverage = .33f;
        camera = glm::inverse(glm::lookAt(pos, pos + glm::vec3(1.f, .18f, .12f), glm::vec3(0,1,0)));
        settleSky();
        const auto day = RayQueryTestAccess::Capture(renderer, "sponza-day.png");
        Require(status.sunElevation > 20 && !SameViews(initial, views()), "Missing morning sun or IBL");
        atmosphere.timeHours = 19.9f;
        settleSky();
        RayQueryTestAccess::Capture(renderer, "sponza-evening.png");
        atmosphere.timeHours = 0.f;
        settleSky();
        const auto night = RayQueryTestAccess::Capture(renderer, "sponza-night.png");
        Require(status.sunElevation < 0 && day.r > night.r + 1 && day.b > night.b + 1,
            "Sponza did not darken at night");
        std::cout << "PASS Sponza morning, evening and night with converged DDGI" << std::endl;
        // The courtyard has very little visible sky. Check the unobstructed
        // sky separately, at the project's exposure, including the moon.
        const glm::vec3 roof(-16.f, 36.f, 0.f);
        auto skyView = [&](float hour, const char* file) {
            atmosphere.timeHours = hour;
            auto d = SolarDirection(atmosphere, hour);
            if (d.y < 0.f) d = -d;
            d.y = .48f;
            camera = glm::inverse(glm::lookAt(roof, roof + d, glm::vec3(0,1,0)));
            settleSky();
            return RayQueryTestAccess::Capture(renderer, file);
        };
        const auto dusk = skyView(20.12f, "sunset.png");
        const auto moon = skyView(0.f, "moon.png");
        Require(dusk.r > dusk.b && moon.b > moon.r, "Dusk and moonlight lost their color contrast");
        const auto nightViews = views();
        render.environment.backgroundEv = 2.f;
        for (int i = 0; i < 12; ++i) tick();
        const auto brighter = RayQueryTestAccess::Capture(renderer, "moon-plus2.png");
        Require(brighter.b > moon.b && SameViews(nightViews, views()) && probes.sleeping,
            "Atmospheric background EV changed lighting or failed to brighten the night sky");
        std::cout << "PASS atmospheric dusk and moonlight, independent background exposure" << std::endl;
        renderer.Shutdown();
        scene.Shutdown();
        return 0;
    }
    auto expectColor = [&](const char* name, int channel, bool background = false) {
        for (int i = 0; i < 300; ++i) {
            tick();
            if (i >= 7 && (!hardware || probes.sleeping)) break;
        }
        Require(hardware ? probes.active && probes.sleeping : !probes.active, "Probes failed to settle");
        const auto image = RayQueryTestAccess::Capture(renderer, name);
        Require(image[channel] > std::max(image[(channel+1)%3], image[(channel+2)%3]) + (background ? 100 : 0.1),
            "Composite did not follow the selected sky color");
        if (hardware && !background)
            Require(std::max(image[(channel+1)%3], image[(channel+2)%3]) < 0.1,
                "Converged DDGI retained color from a previous environment");
        return image;
    };
    auto change = [&](const std::string& next, bool supersede = false, bool failure = false) {
        const auto previous = views();
        const auto previousAsset = asset;
        const auto previousLabel = status.activeAsset;
        if (supersede) {
            // Start a different decode, then supersede it and coalesce reloads.
            asset = live;
            ++reload;
            tick();
            Require(status.loading && SameViews(previous, views()), "Stale request was published");
            ++reload;
        }
        asset = next;
        if (asset == previousAsset) ++reload;
        for (int i = 0; i < 480; ++i) {
            tick();
            if (!status.loading) break;
            Require(status.activeAsset == previousLabel && SameViews(previous, views()), "Partial sky publication");
            Require(renderer.GetSaveRenderSettings().environment.skyboxAsset == previousAsset,
                "A pending selection escaped into the saved scene");
            if (supersede && i == 1) ++reload;
        }
        Require(!status.loading, "Timed out loading the environment");
        const auto current = views();
        if (failure) {
            Require(!status.error.empty() && asset == previousAsset && status.activeAsset == previousLabel &&
                SameViews(previous, current), "Invalid asset did not roll back");
            return;
        }
        if (!status.error.empty()) throw std::runtime_error(status.error);
        Require(asset == next && status.activeAsset == (next.empty() ? fallback : next), "Wrong active environment");
        Require(previous.cube != current.cube && previous.irradiance != current.irradiance &&
            previous.scene != current.scene && previous.sky != current.sky, "Sky and IBL were not replaced together");
        Require(!hardware || (probes.active && !probes.sleeping && probes.updated), "Source replacement did not wake DDGI");
    };

    expectColor("startup-hdr.png", 0);
    change(green);
    const auto before = expectColor("green.png", 1);
    change("Skybox/Broken.hdr", false, true);
    const auto after = expectColor("rollback.png", 1);
    Require(!status.loading && !status.error.empty() && glm::length(before - after) < 0.1, "Rollback disturbed the image");
    std::cout << "PASS explicit HDR startup, PNG switch and invalid-image rollback" << std::endl;
    change("", true);
    expectColor("scene-default.png", 2);
    render.ddgi.skyOnly = false;
    camera = exterior;
    const auto sky = expectColor("background.png", 2, true);
    const auto stable = views();
    render.environment.backgroundEv = -1.f;
    tick();
    Require(!status.loading && SameViews(stable, views()) && (!hardware || probes.sleeping),
        "Background EV caused an environment rebuild or woke DDGI");
    const auto dim = expectColor("background-minus-one.png", 2, true);
    Require(dim.b < sky.b - 10, "Background EV had no effect");
    render.environment.backgroundEv = 0.f;
    camera = room;
    render.ddgi.skyOnly = hardware;
    change(live);
    expectColor("reselected-hdr.png", 0);
    WriteHdr(1);
    change(live);
    expectColor("reloaded-hdr.png", 1);
    std::cout << "PASS coalesced selections, default sky, visible background and same-path reload" << std::endl;
    camera = glm::inverse(glm::lookAt(glm::vec3(0,100,0), glm::vec3(1,100.35f,0), glm::vec3(0,1,0)));
    render.ddgi.skyOnly = false;
    atmosphere.enabled = atmosphere.useTimeOfDay = true;
    atmosphere.windSpeed = 0.f;
    atmosphere.dayOfYear = 81;
    atmosphere.timeHours = 12.f;
    atmosphere.clouds = false;
    settleSky();
    const auto clear = RayQueryTestAccess::Capture(renderer, "clear.png");
    Require(clear.b > clear.r && status.sunElevation > 35, "Expected blue sky at midday");
    const auto noon = views();
    for (int i = 0; i < 12; ++i) tick();
    Require(!status.updatingIbl && SameViews(noon, views()), "Static sky should reuse filtered maps");
    atmosphere.clouds = true;
    settleSky();
    const auto cloudy = RayQueryTestAccess::Capture(renderer, "clouds.png");
    Require(glm::length(cloudy - clear) > 1.0 && !SameViews(noon, views()), "Cloud layer had no effect");
    atmosphere.windSpeed = 40.f;
    const auto still = views();
    for (int i = 0; i < 12; ++i) tick(.05f);
    settleSky();
    Require(!SameViews(still, views()) && glm::length(views().skySnapshot.wind) >= 18.f, "Wind did not refresh IBL");
    atmosphere.timeHours = 6.3f;
    settleSky();
    RayQueryTestAccess::Capture(renderer, "sunrise.png");
    atmosphere.timeHours = 23.99f;
    atmosphere.animateTime = true;
    atmosphere.dayLengthSeconds = 120.f;
    for (int i = 0; i < 12; ++i) tick(.05f);
    settleSky();
    const auto night = RayQueryTestAccess::Capture(renderer, "night.png");
    Require(status.solarTime > 0.f && status.solarTime < 0.2f && status.sunElevation < 0.f &&
        renderer.GetSaveRenderSettings().environment.atmosphere.timeHours == 23.99f && clear.b > night.b + 20,
        "Clock crossing midnight changed authored time or left the sun up");
    const float start = status.solarTime;
    atmosphere.overrideCycleSpeed = true;
    for (int i = 0; i < 70; ++i) tick(.05f);
    Require(std::abs(status.solarTime - start - 12.f) < .001f && status.sunElevation > 35.f,
        "Fast cycle did not move the sun through half a day in 3.5 seconds");
    for (int i = 0; i < 70; ++i) tick(.05f);
    Require(std::abs(status.solarTime - start) < .001f && status.sunElevation < 0.f,
        "Fast cycle did not complete a day in seven seconds");
    atmosphere.overrideCycleSpeed = false;
    tick(.05f);
    Require(std::abs(status.solarTime - start - .01f) < .001f, "Restoring day length reset the sun");
    std::cout << "PASS seven-second solar cycle and live speed switching" << std::endl;
    // Above the room and free of clouds, both discs must be centred on the
    // same world direction used by the CPU light and published environment.
    atmosphere.animateTime = atmosphere.clouds = false;
    for (const float hour : {0.f, 12.f}) {
        atmosphere.timeHours = hour;
        const auto sun = SolarDirection(atmosphere, hour);
        const auto eyeAboveRoom = glm::vec3(0.f, 100.f, 0.f);
        camera = glm::inverse(glm::lookAt(eyeAboveRoom, eyeAboveRoom + (hour ? sun : -sun), glm::vec3(0,1,0)));
        settleSky();
        glm::dvec3 center;
        const auto mean = RayQueryTestAccess::Capture(renderer, hour ? "solar-disc.png" : "lunar-disc.png", &center);
        Require(center.r > mean.r + 50 && glm::length(glm::vec3(views().skySnapshot.sun) - sun) < 1.e-4f,
            "Visible disc did not match the CPU and IBL sun direction");
    }
    atmosphere.enabled = false;
    for (int i = 0; i < 180 && status.dynamicSky; ++i) tick();
    Require(!status.dynamicSky && !status.loading && status.activeAsset == live && status.error.empty(),
        "Could not switch from atmosphere back to file");
    std::cout << "PASS physical sky, advection, midnight and HDR restoration" << std::endl;
    renderer.Shutdown();
    scene.Shutdown();
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL " << error.what() << std::endl;
    return 1;
}
