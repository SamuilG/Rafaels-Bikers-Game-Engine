#include "Applications/ApplicationPaths.hpp"
#include "Runtime/Project/ProjectDescriptor.hpp"
#include "Runtime/Project/SceneDocument.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Rhi/commands.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include "Runtime/Scene/model_loader/stb_image_write.h"
#include "Runtime/UserState/UserState.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace engine;
namespace fs = std::filesystem;

static void Require(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

namespace engine {
struct RayQueryTestAccess {
    static int Flights(RenderSystem& r) { return int(r.mPassGraphs.size()); }
    static const FrameGraph& Submitted(RenderSystem& r) { return r.mPassGraphs.at(r.mFrameIndex).value(); }
    static const auto& Completed(RenderSystem& r) { return r.mCompletedPasses.value(); }

    // Only the test viewport is a transfer source. Capture after tone mapping
    // and outside all timing windows, just like the reflection integration tests.
    static void EnableCapture(RenderSystem& r) {
        r.WaitForGpuIdle();
        r.mFinalScene = create_offscreen_buffer(r.mWindow, r.mAllocator, r.mSceneOutputExtent,
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT, r.mWindow.swapchainFormat);
        const VkDescriptorImageInfo image{r.mDefaultSampler.handle, r.mFinalScene.view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr,
            r.m_sceneViewportTexId, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &image};
        vkUpdateDescriptorSets(r.mWindow.device, 1, &write, 0, nullptr);
    }

    static void Save(RenderSystem& r, const fs::path& path, VkExtent2D size) {
        Require(size.width == r.mSceneOutputExtent.width && size.height == r.mSceneOutputExtent.height,
            "Unexpected viewport dimensions");
        const auto format = r.mWindow.swapchainFormat;
        const bool bgra = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
        Require(bgra || format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM,
            "Unsupported viewport format");
        std::vector<uint8_t> pixels(size_t(size.width) * size.height * 4);
        auto dst = lut::create_buffer(r.mAllocator, pixels.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
        auto pool = lut::create_command_pool(r.mWindow);
        lut::UploadBatch copy(r.mWindow, pool.handle, r.mAllocator);
        const auto cmd = copy.Commands();
        const auto image = r.mFinalScene.image;
        constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        constexpr auto src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        constexpr VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        lut::image_barrier(cmd, image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_MEMORY_READ_BIT, sampled,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, src, range);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {size.width, size.height, 1};
        vkCmdCopyImageToBuffer(cmd, image, src, dst.buffer, 1, &region);
        lut::buffer_barrier(cmd, dst.buffer, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
        lut::image_barrier(cmd, image, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, src,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT, sampled, range);
        copy.Finish();
        Require(vmaCopyAllocationToMemory(r.mAllocator.allocator, dst.allocation, 0, pixels.data(), pixels.size())
            == VK_SUCCESS, "Viewport readback failed");
        // Compact in place. Read each complete texel before overwriting it.
        for (size_t i = 0; i < pixels.size()/4; ++i) {
            const auto red = pixels[4*i+(bgra ? 2 : 0)], green = pixels[4*i+1], blue = pixels[4*i+(bgra ? 0 : 2)];
            pixels[3*i] = red;
            pixels[3*i+1] = green;
            pixels[3*i+2] = blue;
        }
        std::ofstream png(path, std::ios::binary);
        const auto write = [](void* file, void* data, int length) {
            static_cast<std::ofstream*>(file)->write(static_cast<const char*>(data), length);
        };
        Require(stbi_write_png_to_func(write, &png, size.width, size.height, 3, pixels.data(), 0)
            && png.good(), "PNG capture failed");
    }
};
} // namespace engine

static void Benchmark(RenderSystem& renderer, SceneManager& scene, UserState& user, bool& running,
    const fs::path& output, int target, VkExtent2D size) {
    auto& r = user.render;
    const auto& caps = user.capabilities;
    const auto& pt = caps.pathTracing;
    const auto& rt = caps.rtgi;
    r.vsyncEnabled = r.eyeAdaptation.enabled = r.environment.atmosphere.animateTime = false;
    r.bloomExposure = 4.5f;
    r.path = RenderPath::Deferred;
    r.superResolution = SuperResolution::Dlaa;
    r.taaEnabled = false;
    r.rtgi.samples = 4;
    r.rtgi.halfResolution = r.rtgi.enabled = r.giEnabled = true;
    r.rtgi.technique = RtgiTechnique::RestirGi;
    r.rtgi.ddgiCache = r.rtgi.hybridBounce = false;
    r.rtgi.secondBounceBudget = 25;
    user.editor.editorViewportGrid = user.editor.editorViewportBackdrop = false;
    user.editor.editorViewportSkybox = true;
    renderer.SetFrameGraphProfiling(true);
    auto* win = renderer.GetGLFWWindow();
    glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_FALSE);
    glfwSetWindowSize(win, size.width, size.height);
    const glm::vec3 eye(-14.67f, 8.18f, -6.57f), direction(.85518f, .14473f, .49772f);
    auto camera = glm::inverse(glm::lookAt(eye, eye+direction, glm::vec3(0,1,0)));
    CameraSettings settings;
    settings.mode = CameraMode::Free;
    settings.automaticFov = false;
    settings.fov = 75.f;
    Require(user.camera.ApplySettings(settings, camera, user.player.State()), "Camera setup failed");
    const auto tick = [&] {
        glfwPollEvents();
        renderer.BeginGameFrame();
        scene.Update(0.f);
        user.camera.RequestFree();
        Require(user.camera.SetFreeTransform(camera), "Rejected camera pose");
        renderer.Update(0.f);
        Require(running && renderer.GetFrameGraph().warnings.empty(), "Invalid benchmark frame");
    };
    for (int i = 0; i < 12; ++i) tick();
    if (const char* disabled = std::getenv("STEER_DISABLE_RAY_QUERY"); disabled && std::string(disabled) == "1") {
        r.path = RenderPath::PathTracing;
        for (int i = 0; i < 8; ++i) tick();
        Require(!caps.rayQueryEnabled && !pt.active && pt.samples == 0, "Unexpected hardware PT on fallback");
        for (const auto& p : RayQueryTestAccess::Submitted(renderer).passes)
            Require(p.category != "Path tracing", "PT dispatched without ray query support");
        std::cout << "PASS no-ray-query fallback " << pt.message << std::endl;
        return;
    }
    Require(caps.rayQueryEnabled && caps.gpuTimestampsSupported, "Ray queries and GPU timestamps are required");
    RayQueryTestAccess::EnableCapture(renderer);
    std::ofstream csv(output/"passes.csv"), images(output/"captures.csv");
    csv << "name,frame,spp,frame_ms,pt_ms,rtgi_ms,ddgi_ms,gi_ms\n";
    images << "name,spp,image,width,height\n";
    const auto save = [&](const std::string& name, int spp, const std::string& image) {
        RayQueryTestAccess::Save(renderer, output/image, size);
        images << name << ',' << spp << ',' << image << ',' << size.width << ',' << size.height << std::endl;
        std::cout << "Saved " << image << std::endl;
    };
    const auto checkSamples = [&](int expected) {
        Require(pt.active && !rt.active && !rt.cache.active && !caps.dlssActive && pt.samples == uint32_t(expected),
            "Expected PT samples " + std::to_string(expected) + ", got " + std::to_string(pt.samples) + " " + pt.message);
    };
    const auto time = [&](const std::string& name, bool tracing) {
        const int lag = RayQueryTestAccess::Flights(renderer);
        std::vector<FrameGraph> slots(lag);
        FrameGraphProfiling timing;
        const int start = int(pt.samples);
        for (int i = 0; i < 64+lag; ++i) {
            tick();
            if (tracing) checkSamples(start+i+1);
            auto& graph = slots[i%lag];
            // Match retired timestamps with the graph submitted to that flight slot.
            if (i >= lag) {
                timing.Complete(graph, RayQueryTestAccess::Completed(renderer));
                Require(graph.gpu.milliseconds.value_or(0) > 0, "Missing GPU timestamps");
                double path = 0, gi = 0, dd = 0;
                for (const auto& pass : graph.passes) {
                    const auto ms = pass.gpu.milliseconds.value_or(0);
                    if (pass.category == "Path tracing") path += ms;
                    if (pass.category == "RTGI") gi += ms;
                    if (pass.category == "DDGI") dd += ms;
                }
                Require(tracing ? path > 0 && gi+dd == 0 : path == 0 && gi > 0, "Unexpected lighting passes");
                csv << name << ',' << graph.frame << ',' << (tracing ? start+i-lag+1 : 4) << ','
                    << *graph.gpu.milliseconds << ',' << path << ',' << gi << ',' << dd << ',' << gi+dd << '\n';
            }
            const auto& now = RayQueryTestAccess::Submitted(renderer);
            graph.frame = now.frame;
            graph.passes = now.passes;
            graph.profileContext = now.profileContext;
        }
        csv.flush();
    };
    const auto baseline = r;
    for (const std::string name : {"single", "hybrid25", "neutral"}) {
        const bool hybrid = name != "single";
        if (name == "neutral") {
            r.giLighting.intensity = r.giLighting.skyIntensity = 1.f;
            r.environment.diffuseIntensity = r.environment.specularIntensity = 1.f;
            r.volumetricLighting.enabled = r.ssaoEnabled = false;
        }
        r.rtgi.hybridBounce = hybrid;
        ++user.editor.ddgiResetSequence;
        renderer.ResetTemporalHistory();
        for (int i = 0; i < 192; ++i) tick();
        Require(!pt.active && rt.active && rt.cache.active == hybrid && rt.rayBudget == uint64_t(rt.width)*rt.height*4,
            "Incorrect ReSTIR GI mode");
        std::cout << name << " DLAA=" << caps.dlssActive << " trace=" << rt.width << 'x' << rt.height << std::endl;
        time(name, false);
        tick();
        save(name, 4, name+".png");
    }
    // Leave GI and reflection preferences intact. The PT path must bypass them.
    r = baseline;
    r.rtgi.hybridBounce = true;
    r.path = RenderPath::PathTracing;
    r.taaEnabled = true; // Even saved DLAA / TAA preferences must not jitter the PT camera.
    auto& p = r.pathTracing;
    p.samplesPerFrame = 1;
    p.debugView = 0;
    for (int depth : {1,2,4,8}) {
        const std::string name = "pt"+std::to_string(depth);
        p.maxBounces = depth;
        p.targetSamples = 256;
        // Warm up the path and allow scene resources to settle before timing.
        for (int i = 0; i < 32; ++i) {
            tick();
            if (i == 0) checkSamples(1);
        }
        time(name, true);
        // Reset explicitly so all sampling checkpoints come from one uninterrupted history.
        p.targetSamples = target;
        ++p.resetSequence;
        for (int i = 1; i <= target; ++i) {
            tick();
            checkSamples(i);
            if (i == 1 || i == 16 || i == 64 || i == 256 || i == target)
                save(name, i, name+"-"+std::to_string(i)+".png");
        }
        tick();
        checkSamples(target);
    }
    p.targetSamples = 7;
    p.samplesPerFrame = 3;
    ++p.resetSequence;
    for (int expected : {3,6,7,7}) { tick(); checkSamples(expected); }
    camera[3].x += .25f;
    tick(); checkSamples(3);
    tick(); checkSamples(6);
    p.maxBounces = 0;
    tick(); checkSamples(3);
    tick(); checkSamples(6);
    scene.get_world().each([](LightComponent& light) { light.intensity *= .5f; });
    tick(); checkSamples(3);
    tick(); checkSamples(6);
    for (int view : {1,2,3,4,0}) {
        p.debugView = view;
        tick(); checkSamples(3);
        tick(); checkSamples(6);
    }
    r.path = RenderPath::Deferred;
    for (int i = 0; i < 4; ++i) tick();
    Require(!pt.active && rt.active && csv.good() && images.good(), "Renderer switch or CSV write failed");
    std::cout << "PASS Sponza Main Path Tracing" << std::endl;
}

int main(int argc, char** argv) try {
    const auto args = apps::CommandLinePaths(argc, argv);
    Require(args.size() >= 2 && args.size() <= 5, "Expected output [targetSPP] [width] [height]");
    const auto output = fs::absolute(args[1]);
    const int spp = args.size() > 2 ? std::stoi(args[2].string()) : 256;
    const int width = args.size() > 3 ? std::stoi(args[3].string()) : 1280;
    const int height = args.size() > 4 ? std::stoi(args[4].string()) : 800;
    Require(spp >= 1 && spp <= 4096 && width > 0 && height > 0, "Invalid target samples or dimensions");
    fs::create_directories(output);
    apps::UseRepositoryAssets(args.front());
    const auto project = ProjectDescriptor::Load("Projects/Sponza/Sponza.steerproj");
    fs::current_path(project.assetRoot.parent_path());
    UserState user;
    auto rs = user.Renderer();
    auto sc = user.Scene();
    SceneManager scene;
    scene.SetState(&sc);
    scene.Init();
    bool running = true;
    RenderSystem renderer(running, &scene);
    renderer.SetState(&rs);
    renderer.ConfigureHost(false, false, false);
    renderer.SetSkyboxPath(SceneSkyboxPath(project.assetRoot, project.Scene("main").path));
    renderer.Init();
    try {
        ImGui::GetIO().IniFilename = nullptr;
        InstantiateSceneDocument(project.ReadScene("main"), scene, renderer);
        Benchmark(renderer, scene, user, running, output, spp, {uint32_t(width),uint32_t(height)});
    } catch (...) {
        renderer.Shutdown();
        scene.Shutdown();
        throw;
    }
    renderer.Shutdown();
    scene.Shutdown();
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL " << e.what() << std::endl;
    return 1;
}
