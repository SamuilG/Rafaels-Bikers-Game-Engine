#include "Applications/ApplicationPaths.hpp"
#include "Runtime/Project/ProjectDescriptor.hpp"
#include "Runtime/Project/SceneDocument.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Rhi/commands.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include "Runtime/Scene/model_loader/stb_image_write.h"
#include "Runtime/UserState/UserState.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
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

// Independent reader for the reference writer's uncompressed, float RGB scanlines.
static std::vector<float> ReadReference(const fs::path& path, VkExtent2D size, int samples,
    bool sceneMatch = false, int expectedView = 0) {
    std::ifstream in(path, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    const auto word = [&] {
        int32_t value;
        in.read(reinterpret_cast<char*>(&value), sizeof(value));
        return value;
    };
    const auto token = [&] {
        std::string value;
        std::getline(in, value, '\0');
        return value;
    };
    Require(word() == 20000630 && word() == 2, "Invalid EXR signature or flags");
    bool rgb = false, raw = false, window = false;
    int spp = -1, bounces = -1, view = -1, mode = 0;
    for (;;) {
        const auto key = token();
        if (key.empty()) break;
        const auto type = token();
        const auto bytes = word();
        Require(bytes >= 0, "Invalid EXR attribute length");
        const auto end = in.tellg() + std::streamoff(bytes);
        if (key == "channels" && type == "chlist") {
            for (const char* channel : {"B", "G", "R"}) {
                Require(token() == channel && word() == 2, "Expected float EXR channel");
                in.ignore(4); // pLinear and reserved bytes
                Require(word() == 1 && word() == 1, "Expected full-resolution EXR channels");
            }
            rgb = in.get() == 0;
        } else if (key == "compression" && type == "compression") {
            raw = in.get() == 0;
        } else if (key == "dataWindow" && type == "box2i") {
            window = word() == 0 && word() == 0 && word() == int(size.width)-1 && word() == int(size.height)-1;
        } else if (key == "steerSamples" && type == "int") spp = word();
        else if (key == "steerMaxBounces" && type == "int") bounces = word();
        else if (key == "steerDebugView" && type == "int") view = word();
        else if (key == "steerPathTracingMode" && type == "int") mode = word();
        else in.seekg(end);
        Require(in.tellg() == end, "EXR attribute size mismatch: " + key);
    }
    Require(rgb && raw && window && spp == samples && bounces == 4 && view == expectedView && mode == int(sceneMatch),
        "Unexpected EXR format or path tracing metadata");
    std::vector<uint64_t> offsets(size.height);
    in.read(reinterpret_cast<char*>(offsets.data()), offsets.size()*sizeof(uint64_t));
    const size_t stride = size_t(size.width)*3;
    std::vector<float> data(stride*size.height);
    for (uint32_t y = 0; y < size.height; ++y) {
        in.seekg(std::streamoff(offsets[y]), std::ios::beg);
        Require(word() == int(y) && word() == int(stride*sizeof(float)), "Bad EXR scanline");
        in.read(reinterpret_cast<char*>(data.data()+stride*y), stride*sizeof(float));
    }
    float peak = 0.f;
    for (float c : data) {
        if (!std::isfinite(c) || c < 0.f) throw std::runtime_error("Invalid radiance in EXR");
        peak = std::max(peak, c);
    }
    if (expectedView == 0) Require(peak > 1.f, "Expected HDR radiance above 1 in Sponza");
    std::cout << "Verified " << path << " peak=" << peak << std::endl;
    return data;
}

static float ReferenceError(const std::vector<float>& a, const std::vector<float>& b) {
    Require(a.size() == b.size(), "Reference dimensions changed");
    float worst = 0.f;
    for (size_t i = 0; i < a.size(); ++i)
        worst = std::max(worst, std::abs(a[i]-b[i]) / std::max({1.f, a[i], b[i]}));
    return worst;
}

static void ReferenceTests(RenderSystem& renderer, UserState& user, glm::mat4& camera,
    const fs::path& output, VkExtent2D size, int target, const auto& tick) {
    auto dir = output/"reference";
    for (int n = 1; !fs::create_directory(dir); ++n) dir = output/("reference-"+std::to_string(n));
    std::cout << "Testing Sponza PT references in " << dir << std::endl;
    auto& r = user.render;
    auto& p = r.pathTracing;
    const auto& pt = user.capabilities.pathTracing;
    const auto advance = [&](uint32_t expected) {
        tick();
        Require(pt.active && pt.samples == expected, "Expected " + std::to_string(expected)
            + " PT samples, got " + std::to_string(pt.samples) + " " + pt.message + " " + pt.exportMessage);
    };
    const auto queue = [&](const fs::path& path) {
        Require(renderer.RequestPathTracingReference(path), "Failed to queue " + path.string());
    };
    const auto check = [&](const fs::path& path, bool done) {
        Require(pt.exportPending == !done && fs::exists(path) == done && !pt.exportMessage.empty(),
            "Unexpected export state for " + path.string() + " " + pt.exportMessage);
    };
    const auto one = dir/"pt4-8-batch1.exr", four = dir/"pt4-8-batch4.exr";
    const auto rejected = dir/"rejected.exr", cancelled = dir/"cancelled.exr";
    Require(!renderer.RequestPathTracingReference(rejected), "Deferred accepted a PT export");
    r.path = RenderPath::PathTracing;
    p.maxBounces = 4;
    p.debugView = 0;
    p.samplesPerFrame = 1;
    p.targetSamples = 8;
    ++p.resetSequence;
    advance(1);
    queue(one);
    Require(!renderer.RequestPathTracingReference(rejected), "Accepted a second pending export");
    advance(2);
    check(one, false);
    const auto original = camera;
    camera[3].x += .25f;
    advance(1);
    check(one, false);
    camera = original;
    for (uint32_t i = 1; i <= 8; ++i) {
        advance(i);
        check(one, i == 8);
    }
    Require(!renderer.RequestPathTracingReference(one), "Accepted an existing destination");

    // Export a converged image on the next display-only frame.
    p.samplesPerFrame = 4;
    ++p.resetSequence;
    advance(4);
    advance(8);
    queue(four);
    Require(!fs::exists(four), "Converged export ran outside frame submission");
    advance(8);
    check(four, true);
    {
        const auto a = ReadReference(one, size, 8), b = ReadReference(four, size, 8);
        const float worst = ReferenceError(a, b);
        std::cout << "8 SPP batch 1 vs 4 max scaled error=" << worst << std::endl;
        Require(worst <= 1.e-4f, "EXR radiance changed with sample batching");
    }

    p.targetSamples = 16;
    advance(12);
    p.targetSamples = 8;
    advance(12); // A lower target must not discard valid samples or underflow the budget.
    p.targetSamples = 16;
    p.samplesPerFrame = 1;
    advance(13);
    queue(cancelled);
    renderer.CancelPathTracingReference();
    Require(!pt.exportPending && !fs::exists(cancelled), "Manual cancellation failed");
    queue(cancelled);
    advance(14);
    check(cancelled, false);
    r.path = RenderPath::Deferred;
    tick();
    Require(!pt.active && !pt.exportPending && !fs::exists(cancelled), "Deferred did not cancel PT export");

    // A regular file cannot be a parent directory. Either immediate rejection or
    // failure on save must leave the path tracer running and ready for a retry.
    r.path = RenderPath::PathTracing;
    p.samplesPerFrame = 4;
    p.targetSamples = 8;
    advance(4);
    const bool queued = renderer.RequestPathTracingReference(one/"blocked.exr");
    if (queued) advance(8);
    Require(!pt.exportPending && !pt.exportMessage.empty(), "Missing write failure status");
    advance(8);

    // Simulate another writer claiming the filename between request and save.
    const auto claimed = dir/"claimed.exr";
    queue(claimed);
    {
        std::ofstream marker(claimed, std::ios::binary | std::ios::noreplace);
        marker << "reserved";
        marker.close();
        Require(marker.good(), "Failed to create race-test marker");
    }
    advance(8);
    {
        std::ifstream marker(claimed, std::ios::binary);
        std::string contents;
        marker >> contents;
        Require(!pt.exportPending && !pt.exportMessage.empty() && contents == "reserved"
            && fs::file_size(claimed) == 8, "Pending export overwrote an existing file");
    }
    fs::remove(claimed);

    p.targetSamples = target;
    ++p.resetSequence;
    const auto stem = "pt4-" + std::to_string(target);
    const auto final = dir/(stem+".exr");
    queue(final);
    for (int i = 0; i < target; i += 4) {
        advance(std::min(i + 4, target));
        check(final, i + 4 >= target);
    }
    RayQueryTestAccess::Save(renderer, dir/(stem+".png"), size);
    ReadReference(final, size, target);
    Require(!fs::exists(rejected) && !fs::exists(cancelled), "Rejected or cancelled export was written");
    std::cout << "PASS Sponza Main PT reference export " << pt.exportMessage << std::endl;
}

static constexpr auto volumeIntegration = "Volumetric lighting integration";
static constexpr auto volumeComposite = "Volumetric lighting composite";

static void CheckScenePasses(const FrameGraph& graph, bool tracing, bool volume) {
    int integrations = 0, composites = 0;
    for (const auto& pass : graph.passes) {
        integrations += pass.name == volumeIntegration;
        composites += pass.name == volumeComposite;
        if (tracing && (pass.category == "RTGI" || pass.category == "DDGI" ||
            pass.category == "Reflections" || pass.category == "Screen-space reflections" || pass.name == "SSR"))
            throw std::runtime_error("Realtime lighting pass applied on top of PT: " + pass.name);
    }
    Require(integrations == int(volume) && composites == int(volume),
        volume ? "Expected one volumetric integration and composite" : "Unexpected volumetric lighting");
}

// Start from a converged Scene Match frame. Keep all EXR readbacks and resets
// outside the benchmark so that they cannot contaminate the GPU timings.
static void CheckSceneMatchChanges(RenderSystem& renderer, UserState& user, const fs::path& output,
    VkExtent2D size, const auto& advance) {
    auto& p = user.render.pathTracing;
    auto& gi = user.render.giLighting;
    const auto& pt = user.capabilities.pathTracing;
    p.targetSamples = 8;
    for (int view : {1,2,3,4,0}) {
        p.debugView = view;
        advance(1);
        advance(2);
    }
    const auto original = gi;
    gi.intensity *= .5f;
    advance(1);
    advance(2);
    gi.skyIntensity *= .5f;
    advance(1);
    advance(2);

    auto dir = output/"gain-check";
    for (int n = 1; !fs::create_directory(dir); ++n) dir = output/("gain-check-"+std::to_string(n));
    const auto reference = [&](const fs::path& file) {
        advance(1);
        Require(renderer.RequestPathTracingReference(file), "Could not queue Reference gain check");
        for (int i = 2; i <= 8; ++i) advance(i);
        Require(!pt.exportPending && fs::exists(file), "Reference gain check failed: " + pt.exportMessage);
        auto pixels = ReadReference(file, size, 8, p.mode == PathTracingMode::SceneMatch, p.debugView);
        fs::remove(file);
        return pixels;
    };
    // The volume composite must not appear in the scene-linear export.
    // All four views use the same sequence, including their MIS decisions.
    ++p.resetSequence;
    const auto beauty = reference(dir/"match.exr");
    std::vector<float> sum(beauty.size());
    for (int view : {1,2,3,4}) {
        p.debugView = view;
        const auto pixels = reference(dir/"component.exr");
        for (size_t i = 0; i < sum.size(); ++i) sum[i] += pixels[i];
    }
    const auto addError = ReferenceError(beauty, sum);
    std::cout << "Scene Match component max scaled error=" << addError << std::endl;
    Require(addError < 1.e-4f, "Scene Match linear components do not reproduce the final image");
    p.debugView = 0;
    gi = original;
    const auto full = reference(dir/"match-full.exr");
    double increase = 0.;
    for (size_t i = 0; i < full.size(); ++i) increase += double(full[i]) - beauty[i];
    Require(increase > 0., "Scene Match did not respond to higher scene gains");
    gi.intensity *= .5f;
    gi.skyIntensity *= .5f;
    p.mode = PathTracingMode::Reference;
    const auto reduced = reference(dir/"reduced.exr");
    gi = original;
    p.targetSamples = 16;
    advance(9); // A GI gain edit must not invalidate Reference.
    p.targetSamples = 8;
    ++p.resetSequence;
    const auto error = ReferenceError(reduced, reference(dir/"original.exr"));
    std::cout << "Reference GI gain max scaled error=" << error << std::endl;
    Require(error <= 1.e-4f, "Reference radiance changed with scene GI gains");

    const auto cancelled = dir/"cancelled.exr";
    p.targetSamples = 16;
    advance(9);
    Require(renderer.RequestPathTracingReference(cancelled), "Could not queue mode switch check");
    advance(10);
    Require(pt.exportPending, "Reference not pending before mode switch");
    p.mode = PathTracingMode::SceneMatch;
    advance(1);
    Require(!pt.exportPending, "Mode switch did not cancel pending reference export");
    for (int i = 2; i <= 16; ++i) advance(i);
    Require(!fs::exists(cancelled), "Export survived a PT mode switch");
    fs::remove(dir);
}

static void Benchmark(RenderSystem& renderer, SceneManager& scene, UserState& user, bool& running,
    const fs::path& output, int target, VkExtent2D size) {
    auto& r = user.render;
    const auto& caps = user.capabilities;
    const auto& pt = caps.pathTracing;
    const auto& rt = caps.rtgi;
    r.vsyncEnabled = r.eyeAdaptation.enabled = r.environment.atmosphere.animateTime = false;
    r.bloomExposure = 4.5f;
    const auto* match = std::getenv("STEER_PT_SCENE_MATCH_TEST");
    const bool sceneMatch = match && std::string(match) == "1";
    if (!sceneMatch) {
        r.path = RenderPath::Deferred;
        r.pathTracing.mode = PathTracingMode::Reference;
        r.superResolution = SuperResolution::Dlaa;
        r.taaEnabled = false;
        r.rtgi.samples = 4;
        r.rtgi.halfResolution = r.rtgi.enabled = r.giEnabled = true;
        r.rtgi.technique = RtgiTechnique::RestirGi;
        r.rtgi.ddgiCache = r.rtgi.hybridBounce = false;
        r.rtgi.secondBounceBudget = 25;
    }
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
    if (const char* ref = std::getenv("STEER_PT_REFERENCE_TEST"); ref && std::string(ref) == "1") {
        Require(caps.rayQueryEnabled, "Ray queries required for PT reference tests");
        RayQueryTestAccess::EnableCapture(renderer);
        ReferenceTests(renderer, user, camera, output, size, target, tick);
        return;
    }
    Require(caps.rayQueryEnabled && caps.gpuTimestampsSupported, "Ray queries and GPU timestamps are required");
    RayQueryTestAccess::EnableCapture(renderer);
    std::ofstream csv(output/"passes.csv"), images(output/"captures.csv");
    csv << "name,frame,spp,frame_ms,pt_ms,rtgi_ms,ddgi_ms,gi_ms" << (sceneMatch ? ",volume_ms\n" : "\n");
    images << "name,spp,image,width,height\n";
    const auto save = [&](const std::string& name, int spp, const std::string& image) {
        RayQueryTestAccess::Save(renderer, output/image, size);
        images << name << ',' << spp << ',' << image << ',' << size.width << ',' << size.height << std::endl;
        std::cout << "Saved " << image << std::endl;
    };
    const auto checkSamples = [&](int expected) {
        Require(pt.active && !rt.active && !rt.cache.active && !caps.dlssActive && pt.samples == uint32_t(expected),
            "Expected PT samples " + std::to_string(expected) + ", got " + std::to_string(pt.samples) + " " + pt.message);
        if (sceneMatch) {
            Require(!caps.reflections.active, "Realtime reflections active during PT");
            CheckScenePasses(RayQueryTestAccess::Submitted(renderer), true,
                r.pathTracing.mode == PathTracingMode::SceneMatch && r.pathTracing.debugView == 0);
        }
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
                double path = 0, gi = 0, dd = 0, volume = 0;
                for (const auto& pass : graph.passes) {
                    const auto ms = pass.gpu.milliseconds.value_or(0);
                    if (pass.category == "Path tracing") path += ms;
                    if (pass.category == "RTGI") gi += ms;
                    if (pass.category == "DDGI") dd += ms;
                    if (pass.name == volumeIntegration || pass.name == volumeComposite) volume += ms;
                }
                Require(tracing ? path > 0 && gi+dd == 0 : path == 0 && gi > 0, "Unexpected lighting passes");
                csv << name << ',' << graph.frame << ',' << (tracing ? start+i-lag+1 : 4) << ','
                    << *graph.gpu.milliseconds << ',' << path << ',' << gi << ',' << dd << ',' << gi+dd;
                if (sceneMatch) {
                    Require((volume > 0) == (name != "reference"), "Unexpected volumetric timing for " + name);
                    csv << ',' << volume;
                }
                csv << '\n';
            }
            const auto& now = RayQueryTestAccess::Submitted(renderer);
            graph.frame = now.frame;
            graph.passes = now.passes;
            graph.profileContext = now.profileContext;
        }
        csv.flush();
    };
    if (sceneMatch) {
        // Exercise Main's authored realtime path without replacing it with the ReSTIR preset.
        Require(r.path == RenderPath::Deferred && r.rtgi.technique == RtgiTechnique::VarianceGuided &&
            r.rtgi.halfResolution && r.rtgi.samples == 4 && r.superResolution == SuperResolution::Dlaa &&
            r.volumetricLighting.enabled, "Unexpected saved Sponza Main render settings");
        renderer.ResetTemporalHistory();
        for (int i = 0; i < 192; ++i) tick();
        Require(!pt.active && rt.active && caps.dlssActive && !rt.cache.active &&
            rt.width == (size.width+1)/2 && rt.height == (size.height+1)/2 &&
            rt.rayBudget == uint64_t(rt.width)*rt.height*4, "Expected saved half-resolution 4 SPP RTGI and DLAA");
        std::cout << "saved VarianceGuided DLAA trace=" << rt.width << 'x' << rt.height
            << " GI=" << r.giLighting.intensity << " sky=" << r.giLighting.skyIntensity
            << " exposure=" << r.bloomExposure << std::endl;
        time("saved", false);
        tick();
        CheckScenePasses(RayQueryTestAccess::Submitted(renderer), false, true);
        save("saved", 4, "saved.png");

        r.path = RenderPath::PathTracing;
        auto& p = r.pathTracing;
        p.samplesPerFrame = 1;
        p.maxBounces = 4;
        p.debugView = 0;
        const auto advance = [&](int expected) { tick(); checkSamples(expected); };
        for (auto mode : {PathTracingMode::Reference, PathTracingMode::SceneMatch}) {
            const std::string name = mode == PathTracingMode::Reference ? "reference" : "match";
            p.mode = mode;
            p.targetSamples = 256;
            ++p.resetSequence;
            for (int i = 1; i <= 32; ++i) advance(i);
            time(name, true);
            p.targetSamples = target;
            ++p.resetSequence;
            for (int i = 1; i <= target; ++i) {
                advance(i);
                if (i == 1 || i == 64 || i == 256 || i == 1024 || i == target)
                    save(name, i, name+"-"+std::to_string(i)+".png");
            }
            advance(target);
        }
        CheckSceneMatchChanges(renderer, user, output, size, advance);
        Require(csv.good() && images.good(), "Scene Match CSV write failed");
        std::cout << "PASS Sponza Main PT Scene Match" << std::endl;
        return;
    }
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
