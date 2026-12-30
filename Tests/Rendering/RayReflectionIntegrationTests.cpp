#include "Applications/ApplicationPaths.hpp"
#include "Projects/Bikers/BikersProject.hpp"
#include "Runtime/Core/Application.hpp"
#include "Runtime/AudioSystem/AudioSystem.hpp"
#include "Runtime/Project/ProjectDescriptor.hpp"
#include "Runtime/Project/SceneDocument.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Renderer/RenderUtilities/DdgiMaterial.hpp"
#include "Runtime/Renderer/RenderUtilities/DdgiLocalSchedule.hpp"
#include "Runtime/Renderer/RenderUtilities/DdgiSkinning.hpp"
#include "Runtime/Renderer/RenderUtilities/RayInstanceUpdates.hpp"
#include "Runtime/Scene/RenderBatch.hpp"
#include "Runtime/Scene/model_loader/stb_image_write.h"
#include "Runtime/UserState/UserState.hpp"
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
static void Check(VkResult code, const char* reason) {
    if (code != VK_SUCCESS) throw std::runtime_error(std::string(reason) + " (" + std::to_string(code) + ")");
}

// The hit shader reads metallic and roughness from separate high bytes.
// Sharing image texels between instances must preserve their scalar overrides.
static void CheckHitMaterials() {
    EngineTexture tex;
    tex.width = tex.height = 1;
    tex.pixels = {128,255,0,255};
    tex.space = ETextureSpace::srgb;
    std::vector<DdgiTexture> maps{DownsampleDdgiTexture(tex)};
    tex.pixels = {0,71,128,255};
    tex.space = ETextureSpace::unorm;
    maps.push_back(DownsampleDdgiTexture(tex));
    EngineModel model;
    auto& m = model.materials.emplace_back();
    m.fromGltf = true;
    m.roughnessFactor = .6f;
    m.baseColorTexture = m.emissiveTexture = 0;
    m.metalRoughTexture = 1;
    m.emissiveFactor = {0,1,0,0};
    m.imported.emissiveStrength = 3;
    RayQueryGeometry geometry{};
    geometry.texcoords = 128;
    RenderBatch a{}, b{};
    b.materialInstance = MakeMaterialInstance(m);
    b.materialInstance->roughnessFactor = .35f;
    b.materialInstance->properties.emissiveStrength = 2;
    const RenderBatch* parts[]{&a,&b};
    const auto table = BuildDdgiMaterials(parts, std::span{&geometry,1}, model, maps);
    Require(table.materials.size() == 2 && table.materials[0].firstTexel == 1 &&
        table.materials[1].firstTexel == 1 && table.texels.size() == 514 &&
        table.texels[2] == 0x8000ff37u && table.texels[3] == 0x4700ff37u,
        "Expected linear base/emission with packed metallic and roughness");
    Require(table.materials[0].roughness == .6f && table.materials[1].roughness == .35f &&
        table.materials[0].emission.g == 3 && table.materials[1].emission.g == 2,
        "Hit records lost material instance overrides");
    // Emitter proxies are only a proposal distribution for RTGI. DDGI
    // substitutes its disk estimator and must still suppress ordinary hits.
    a.isStatic = true;
    a.transform = glm::mat4(1.f);
    geometry.generation = 1;
    m.emissiveTexture = -1;
    auto& mesh = model.meshes.emplace_back();
    mesh.positions = {{0,0,0}, {.4f,0,0}, {0,.4f,0}};
    mesh.indices = {0,1,2};
    const auto batches = std::span{parts,1};
    const auto proxy = BuildDdgiMaterials(batches, std::span{&geometry,1}, model, maps, true);
    const auto guided = BuildDdgiMaterials(batches, std::span{&geometry,1}, model, maps, true, proxy.cache.get(), false, true);
    Require(proxy.emitterCount == 1 && proxy.materials.front().emission.g == 0 && guided.emitterCount == 1 &&
        guided.materials.front().emission.g == 3 && guided.reuseTexels, "RTGI and DDGI emitter estimators were mixed");
    m.alphaMasked = true;
    const auto holes = BuildDdgiMaterials(batches, std::span{&geometry,1}, model, maps, true, guided.cache.get(), true, true);
    Require(!holes.emitterCount && holes.materials.front().emission.g == 3, "Cutout lights lost ordinary hit emission");
}

struct Capture {
    glm::dvec3 center{}; // RGB8 mean over a patch on the mirror, well inside its reflected emitter.
    std::vector<uint8_t> rgb;
};

static double MeanDelta(const Capture& a, const Capture& b) {
    Require(a.rgb.size() == b.rgb.size() && !a.rgb.empty(), "Mismatched reflection images");
    double sum = 0;
    for (size_t i = 0; i < a.rgb.size(); ++i) sum += std::abs(int(a.rgb[i]) - int(b.rgb[i]));
    return sum / a.rgb.size();
}

namespace engine {
struct RayQueryTestAccess {
    static RendererStateView& State(RenderSystem& renderer) { return *renderer.mState; }
    static VmaAllocator Allocator(RenderSystem& renderer) { return renderer.mAllocator.allocator; }
    static VkPhysicalDevice PhysicalDevice(RenderSystem& renderer) { return renderer.mWindow.physicalDevice; }
    static SceneManager& Scene(RenderSystem& renderer) { return *renderer.mSceneManager; }
    static const EngineMesh& Mesh(RenderSystem& renderer, uint32_t index) { return renderer.mModel.meshes.at(index); }
    static auto Surfaces(RenderSystem& renderer) { return renderer.mRayQueryScene.SurfaceInputs(); }
    static auto Rigid(RenderSystem& renderer) { return renderer.mRayQueryScene.LightingInputs(); }
    static auto& MaskSource(RenderSystem& renderer, flecs::entity e) {
        const auto& material = renderer.mModel.materials.at(e.get<MaterialComponent>().materialIndex);
        return renderer.mRayAlphaMaps.at(material.alphaMaskTexture);
    }
    static void WriteHeaps(RenderSystem& renderer, std::ostream& stream, const char* lane, int round, int block) {
        const auto allocator = renderer.mAllocator.allocator;
        const VkPhysicalDeviceMemoryProperties* memory{};
        vmaGetMemoryProperties(allocator,&memory);
        VmaBudget heaps[VK_MAX_MEMORY_HEAPS]{};
        vmaGetHeapBudgets(allocator,heaps);
        for (std::uint32_t i=0;i<memory->memoryHeapCount;++i) {
            const auto& heap = memory->memoryHeaps[i];
            const auto& stats = heaps[i].statistics;
            stream << lane << ',' << round << ',' << block << ',' << i << ','
                << bool(heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) << ',' << heap.size << ','
                << stats.blockBytes << ',' << stats.allocationBytes << '\n';
        }
    }
    static glm::vec2 Jitter(RenderSystem& renderer) { return renderer.mTemporalAa.Jitter(); }
    static int FlightCount(RenderSystem& renderer) { return int(renderer.mPassGraphs.size()); }
    static const FrameGraph& SubmittedGraph(RenderSystem& renderer) {
        return renderer.mPassGraphs.at(renderer.mFrameIndex).value();
    }
    static const auto& CompletedTiming(RenderSystem& renderer) { return renderer.mCompletedPasses.value(); }
    static auto UploadPanel(RenderSystem& renderer, const std::string& id, EngineModel model) {
        return renderer.UploadModelAsset("@runtime/gi-panel-"+id,std::move(model));
    }
    static float HybridSteps(RenderSystem& renderer) { return renderer.mRayReflections.ScreenParameters()[1]; }
    // Buffer diagnostics bypass the HDR composite. Read the final viewport
    // in every mode and opt only this test's image into transfer source use.
    static void EnableCapture(RenderSystem& renderer) {
        renderer.WaitForGpuIdle();
        renderer.mFinalScene = create_offscreen_buffer(renderer.mWindow, renderer.mAllocator,
            renderer.mSceneOutputExtent, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, renderer.mWindow.swapchainFormat);
        const VkDescriptorImageInfo image{renderer.mDefaultSampler.handle, renderer.mFinalScene.view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr,
            renderer.m_sceneViewportTexId, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &image};
        vkUpdateDescriptorSets(renderer.mWindow.device, 1, &write, 0, nullptr);
    }

    static Capture Read(RenderSystem& renderer, const fs::path& path, VkExtent2D expected = {1280,720}) {
        const auto& window = renderer.mWindow;
        const auto& allocator = renderer.mAllocator;
        const auto size = renderer.mSceneOutputExtent;
        const auto image = renderer.mFinalScene.image;
        Require(size.width == expected.width && size.height == expected.height, "Unexpected reflection benchmark extent");
        std::vector<uint8_t> pixels(size_t(size.width) * size.height * 4);
        const size_t bytes = pixels.size();
        auto dst = lut::create_buffer(allocator, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
        auto pool = lut::create_command_pool(window);
        auto cmd = lut::alloc_command_buffer(window, pool.handle);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        Check(vkBeginCommandBuffer(cmd, &begin), "Begin readback");
        constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        constexpr auto src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        constexpr VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        lut::image_barrier(cmd, image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_MEMORY_READ_BIT, sampled,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, src, range);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {size.width, size.height, 1};
        vkCmdCopyImageToBuffer(cmd, image, src, dst.buffer, 1, &copy);
        lut::buffer_barrier(cmd, dst.buffer, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
        lut::image_barrier(cmd, image, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, src,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT, sampled, range);
        Check(vkEndCommandBuffer(cmd), "End readback");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        Check(vkQueueSubmit(window.graphicsQueue, 1, &submit, VK_NULL_HANDLE), "Submit readback");
        Check(vkQueueWaitIdle(window.graphicsQueue), "Finish readback");
        Check(vmaCopyAllocationToMemory(allocator.allocator, dst.allocation, 0, pixels.data(), bytes), "Map readback");

        Capture frame;
        frame.rgb.resize(3 * (bytes/4));
        const auto format = window.swapchainFormat;
        const bool bgra = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
        Require(bgra || format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM,
            "Unsupported viewport format");
        for (size_t i = 0; i < bytes/4; ++i) {
            frame.rgb[3*i] = pixels[4*i + (bgra ? 2 : 0)];
            frame.rgb[3*i+1] = pixels[4*i+1];
            frame.rgb[3*i+2] = pixels[4*i + (bgra ? 0 : 2)];
        }
        for (int y = -16; y < 16; ++y) for (int x = -16; x < 16; ++x) {
            const size_t i = 3 * ((size.height/2 + y) * size.width + size.width/2 + x);
            frame.center += glm::dvec3(frame.rgb[i], frame.rgb[i+1], frame.rgb[i+2]) / 1024.0;
        }
        if (path.empty()) return frame;
        std::ofstream file(path, std::ios::binary);
        const auto write = [](void* user, void* data, int length) {
            static_cast<std::ofstream*>(user)->write(static_cast<const char*>(data), length);
        };
        Require(stbi_write_png_to_func(write, &file, size.width, size.height, 3, frame.rgb.data(), 0) &&
            file.good(), "Save reflection image");
        return frame;
    }

    // Everything is attached only to the live test world. The plane faces
    // the camera and the light is entirely behind the eye, so the G-buffer
    // contains neither the source pixels nor any screen-space route to them.
    struct Targets { flecs::entity mirror, card; };

    static Targets AddTargets(RenderSystem& renderer, SceneManager& scene, const glm::mat4& camera,
                              const std::string& name, bool chart = false, bool mirrorOnly = false, bool skinnedCard = false) {
        EngineModel model;
        model.materials.resize(3);
        model.meshes.resize(3);
        for (uint32_t i = 0; i < 3; ++i) {
            auto& m = model.materials[i];
            m.fromGltf = true;
            m.metallicFactor = i == 2 ? 0.f : 1.f;
            m.roughnessFactor = i == 0 ? .12f : i == 1 ? .22f : 1.f;
            m.baseColorFactor = i == 2 ? glm::vec4(0, 0, 0, 1) : glm::vec4(.85f,.85f,.85f,1);
            model.meshes[i].materialIndex = i;
        }
        const auto quad = [&](uint32_t slot, float facing) {
            auto& mesh = model.meshes[slot];
            for (auto p : {glm::vec2(-1,-1), glm::vec2(1,-1), glm::vec2(1,1), glm::vec2(-1,1)}) {
                mesh.positions.emplace_back(p.x * facing, p.y, 0.f);
                mesh.normals.emplace_back(0.f, 0.f, facing);
                mesh.texcoords.push_back(p * .5f + .5f);
            }
            mesh.indices = {0,1,2,0,2,3};
            mesh.localAabbMin = {-1,-1,0};
            mesh.localAabbMax = {1,1,0};
        };
        quad(0, 1);
        quad(2, -1);
        if (skinnedCard) {
            auto& mesh = model.meshes[2];
            mesh.isSkinned = true;
            mesh.jointIndices.assign(4, glm::uvec4(0));
            mesh.jointWeights.assign(4, glm::vec4(1,0,0,0));
            model.materials[2].emissiveFactor = glm::vec4(1,.06,.01,1);
        }
        if (chart) {
            // One texel block per square is just below the Nyquist limit of
            // the old 16x16 proxy. The center also contains an alpha cutout.
            EngineTexture tex;
            tex.width = tex.height = 256;
            tex.space = ETextureSpace::srgb;
            for (int y = 0; y < 256; ++y) for (int x = 0; x < 256; ++x) {
                const bool bright = ((x / 8) ^ (y / 16)) & 1;
                const bool hole = std::abs(x-128) < 24 && std::abs(y-128) < 52;
                tex.pixels.insert(tex.pixels.end(), {uint8_t(bright ? 245 : 52), uint8_t(bright ? 150 : 65),
                    uint8_t(bright ? 38 : 236), uint8_t(hole ? 0 : 255)});
            }
            model.textures.push_back(std::move(tex));
            auto& m = model.materials[2];
            m.emissiveTexture = m.baseColorTexture = m.alphaMaskTexture = 0;
            m.emissiveFactor = glm::vec4(1);
        }
        auto& sphere = model.meshes[1];
        constexpr uint32_t rows = 24, cols = 48;
        for (uint32_t y = 0; y <= rows; ++y) for (uint32_t x = 0; x <= cols; ++x) {
            const float u = float(x) / cols, v = float(y) / rows;
            const float phi = 6.2831853f*u, theta = 3.14159265f*v;
            const glm::vec3 n(std::sin(theta)*std::cos(phi), std::cos(theta), std::sin(theta)*std::sin(phi));
            sphere.positions.push_back(n);
            sphere.normals.push_back(n);
            sphere.texcoords.emplace_back(u,v);
            if (y < rows && x < cols) {
                const uint32_t a = y*(cols+1)+x, b = a+cols+1;
                if (y) sphere.indices.insert(sphere.indices.end(), {a,a+1,b});
                if (y+1 < rows) sphere.indices.insert(sphere.indices.end(), {a+1,b+1,b});
            }
        }
        sphere.localAabbMin = glm::vec3(-1);
        sphere.localAabbMax = glm::vec3(1);

        const auto asset = renderer.UploadModelAsset("@runtime/reflection-" + name, std::move(model));
        scene.load_static_model(asset->model, asset->firstMesh, asset->firstMaterial, RenderLayer::Default);
        auto add = [&](uint32_t i, glm::vec3 pos, glm::vec3 scale) {
            const auto transform = glm::scale(glm::translate(camera, pos), scale);
            auto e = scene.create_dynamic_entity(nullptr, asset->firstMesh+i, asset->firstMaterial+i, transform);
            e.remove<DynamicObject>().add<StaticObject>().set<ModelAssetReference>({asset});
            return e;
        };
        const float h = 1.6f * std::tan(.5f * glm::radians(renderer.RenderCameraState().cameraFov));
        auto mirror = add(0, {-.32f*h,0,-1.6f}, {.82f*h,.54f*h,1});
        if (mirrorOnly) return {mirror, flecs::entity::null()};
        add(1, {1.02f*h,-.14f*h,-1.6f}, glm::vec3(.39f*h));
        auto light = add(2, {0,0,.35f}, {.82f*h,.36f*h,1});
        if (skinnedCard) light.set<SkinComponent>({-1, {glm::mat4(1.f)}, {}});
        const auto toEye = glm::inverse(camera) * light.get<WorldTransform>().matrix;
        for (auto p : asset->model.meshes[2].positions)
            Require((toEye*glm::vec4(p,1)).z > 0.f, "The test emitter is on screen");
        return {mirror, light};
    }
};
} // namespace engine

static bool HasPass(const FrameGraph& graph, const char* name) {
    return std::any_of(graph.passes.begin(), graph.passes.end(), [&](const auto& p) { return p.name == name; });
}

struct ReflectionTimings {
    double ssr{}, trace{}, filter{}, resolve{}, correction{}, builds{}, skinning{}, rigidBlas{}, skinBlas{}, tlas{};
    explicit ReflectionTimings(const FrameGraph& graph) {
        for (const auto& pass : graph.passes) {
            const auto t = pass.gpu.milliseconds.value_or(0);
            if (pass.name == "SSR" || pass.name.starts_with("SSR depth hierarchy")) ssr += t;
            if (pass.name == "RT reflections trace") trace += t;
            if (pass.name == "RT reflections filter" || pass.name == "RT reflections spatial") filter += t;
            if (pass.name == "RT reflections resolve") resolve += t;
            if (pass.name == "GI reflection correction") correction += t;
            if (pass.name.starts_with("Ray Query build")) builds += t;
            if (pass.name == "Ray Query skinning") skinning += t;
            if (pass.name == "Ray Query build BLAS") rigidBlas += t;
            if (pass.name == "Ray Query build skinned BLAS") skinBlas += t;
            if (pass.name == "Ray Query build TLAS") tlas += t;
        }
    }
    double Total() const { return ssr + trace + filter + resolve + correction; }
    void Write(std::ostream& out) const {
        out << ssr << ',' << trace << ',' << filter << ',' << resolve << ',' << correction << ',' << Total();
    }
};

static void Measure(const FrameGraph& graph, const fs::path& output, const std::string& label, auto& tick,
                    unsigned samples = 32) {
    std::ofstream csv(output/(label+"-timings.csv"));
    csv << "frame,ssr_ms,trace_ms,filter_ms,resolve_ms,gi_correction_ms,total_ms,as_ms,frame_ms\n";
    auto previous = graph.frame;
    std::vector<double> times;
    for (unsigned i = 0; i < samples * 2 + 8 && times.size() < samples; ++i) {
        tick();
        if (graph.frame == previous || graph.timingState != FrameGraph::TimingState::Ready) continue;
        previous = graph.frame;
        const ReflectionTimings t(graph);
        if (t.Total() <= 0) continue;
        times.push_back(t.Total());
        csv << previous << ',';
        t.Write(csv);
        csv << ',' << t.builds << ',' << graph.gpu.milliseconds.value_or(0) << '\n';
    }
    if (times.empty()) {
        std::cout << "GPU timestamps unavailable" << std::endl;
        return;
    }
    std::sort(times.begin(), times.end());
    std::cout << label << " n=" << times.size() << " median_ms="
        << (times[times.size()/2] + times[(times.size()-1)/2])*.5
        << " p95_ms=" << times[(times.size()*95-1)/100] << std::endl;
}

// Exercise the actual DDGI sky composite. The card reflects diffuse light only.
// With specular IBL, sun and emission all at zero, the pure metal has no
// other way to acquire a signal. Keep the hardware fallback test separate.
static void CheckIndirectMetal(SceneManager& scene, UserState& state, const glm::mat4& camera,
                               flecs::entity mirror, flecs::entity card, auto& capture, auto& tick) {
    auto& render = state.render;
    auto& rt = render.reflections;
    auto& gi = render.ddgi;
    rt = {.mode = ReflectionMode::Ssr, .technique = ReflectionTechnique::Legacy};
    render.environment.specularIntensity = 0.f;
    render.environment.diffuseIntensity = 4.f;
    render.bloomExposure = 4.5f;
    render.ssgi.enabled = false;
    // This fixture drives the DDGI grid and its two lighting gains directly.
    // Unified scene settings otherwise override even the zero-light control.
    render.giLighting.mode = GiLightingMode::Legacy;
    gi.enabled = true;
    gi.skyMode = DdgiSkyMode::Ddgi;
    gi.skyContribution = 1.f;
    gi.intensity = 0.f;
    // Keep both receiver positions well inside the grid even in the large atrium.
    gi.autoBounds = false;
    gi.center = {camera[3].x, camera[3].y, camera[3].z};
    gi.size = {12.f, 8.f, 12.f};
    scene.get_world().each([](LightComponent& light) { light.intensity = 0; });

    auto setSurface = [](flecs::entity e, glm::vec3 color, float metal) {
        auto& mat = e.get_mut<MaterialComponent>().instance.emplace();
        mat.baseColorFactor = glm::vec4(color, 1);
        mat.metallicFactor = metal;
        mat.roughnessFactor = 1.f - metal;
        mat.emissiveFactor = glm::vec3(0.f);
        e.modified<MaterialComponent>();
    };
    setSurface(mirror, glm::vec3(.85f), 1.f);
    setSurface(card, {.85f,.45f,.12f}, 0.f);

    auto pose = [&](flecs::entity e, glm::vec3 translation, float pitch, glm::vec3 scale) {
        auto rotation = glm::rotate(glm::translate(camera, translation), glm::radians(pitch), glm::vec3(1,0,0));
        auto matrix = glm::scale(rotation, scale);
        e.set<LocalTransform>({matrix}).set<WorldTransform>({matrix});
    };
    // Aim the center mirror ray 30 degrees below the plane of the screen
    // toward a horizontal card that is also directly visible to the camera.
    pose(mirror, {0,0,-1.6f}, 60, {.95f,.85f,1});
    pose(card, {0,-1.1f,-2.235f}, 90, {.9f,.72f,1});

    auto check = [&](const std::string& label, ReflectionMode mode, bool screen) {
        rt.mode = mode;
        gi.skyIntensity = 0;
        const auto dark = capture(label+"-dark");
        gi.skyIntensity = 1;
        const auto lit = capture(label, true);
        Require(state.capabilities.ddgi.active && state.capabilities.ddgi.valid > 0,
            "Indirect mirror has no valid DDGI probes");
        Require(glm::length(dark.center) < 5, "Indirect mirror has a non-sky light source");
        Require(glm::length(lit.center - dark.center) > 15, "Indirect light missing in pure metal reflection");
        if (mode == ReflectionMode::Hybrid) {
            rt.debug = ReflectionDebug::Source;
            const auto source = capture(label+"-source");
            rt.debug = ReflectionDebug::Off;
            Require(screen ? source.center.b > source.center.r + 90 : source.center.r > source.center.b + 90,
                "Hybrid mode did not use the expected reflection source");
        }
    };
    for (int i=0; i<40; ++i) tick();
    check("metal-ssr", ReflectionMode::Ssr, true);
    check("metal-hybrid", ReflectionMode::Hybrid, true);
    check("metal-rt", ReflectionMode::RayTraced, true);

    // Now only a world-space ray can see the diffuse target.
    pose(mirror, {0,0,-1.6f}, 0, {.95f,.75f,1});
    pose(card, {0,0,.35f}, 0, {.9f,.52f,1});
    for (int i=0; i<40; ++i) tick();
    rt.mode = ReflectionMode::Ssr;
    Require(glm::length(capture("metal-offscreen-ssr").center) < 5, "Offscreen card leaks into SSR");
    check("metal-offscreen-hybrid", ReflectionMode::Hybrid, false);
    check("metal-offscreen-rt", ReflectionMode::RayTraced, false);
    for (auto [technique, name] : {std::pair{ReflectionTechnique::Stable, "stable"},
            {ReflectionTechnique::Ggx, "ggx"}, {ReflectionTechnique::StabilizedGgx, "stabilized"}}) {
        rt.technique = technique;
        check(std::string(name)+"-metal-offscreen-hybrid", ReflectionMode::Hybrid, false);
        check(std::string(name)+"-metal-offscreen-rt", ReflectionMode::RayTraced, false);
    }
    rt.technique = ReflectionTechnique::Legacy;

    // A real dark hit must still occlude the sky. With a nonzero environment
    // the same mirror should revert to IBL only when the ray actually misses.
    setSurface(card, glm::vec3(0), 1.f);
    render.environment.specularIntensity = .5f;
    for (auto mode : {ReflectionMode::Hybrid, ReflectionMode::RayTraced}) {
        rt.mode = mode;
        const std::string label = mode == ReflectionMode::Hybrid ? "black-hybrid" : "black-rt";
        for (auto [technique, suffix] : {std::pair{ReflectionTechnique::Legacy, ""},
                {ReflectionTechnique::Stable, "-stable"}, {ReflectionTechnique::Ggx, "-ggx"},
                {ReflectionTechnique::StabilizedGgx, "-stabilized"}}) {
            rt.technique = technique;
            const auto black = capture(label+suffix);
            rt.maxDistance = 1.f;
            const auto miss = capture(label+suffix+"-miss");
            rt.maxDistance = 40.f;
            Require(glm::length(black.center) < 5 && glm::length(miss.center) > 25,
                "A dark ray hit was treated as a miss or the miss lost specular IBL");
        }
    }
    rt.technique = ReflectionTechnique::Legacy;
    render.environment.specularIntensity = 0.f;
    setSurface(card, {.85f,.45f,.12f}, 0.f);

    // Replace sky light with a broad red panel to the right of the camera.
    // It cannot be reflected directly into our patch. Only the diffuse
    // card receiving local probe light can turn the center red.
    render.environment.diffuseIntensity = 0;
    gi.skyMode = DdgiSkyMode::LegacyIbl;
    const auto side = glm::rotate(glm::translate(camera, glm::vec3(1.9f,.6f,-.9f)),
        glm::radians(90.f), glm::vec3(0,1,0));
    auto panel = scene.create_dynamic_entity(nullptr, card.get<MeshComponent>().meshIndex,
        card.get<MaterialComponent>().materialIndex, glm::scale(side, glm::vec3(1.5f,1.5f,1)));
    panel.remove<DynamicObject>().add<StaticObject>().set<ModelAssetReference>(card.get<ModelAssetReference>());
    auto& material = panel.get_mut<MaterialComponent>().instance.emplace();
    material.baseColorFactor = glm::vec4(0,0,0,1);
    material.metallicFactor = 0;
    material.emissiveFactor = glm::vec3(1,0,0);
    material.properties.emissiveStrength = 6;
    panel.modified<MaterialComponent>();
    gi.intensity = 1;
    auto bounce = [&](const std::string& label, ReflectionMode mode) {
        rt.mode = mode;
        const auto hit = capture(label);
        Require(hit.center.r > 25 && hit.center.r > hit.center.b + 20,
            "Local DDGI bounce did not reach the pure metal mirror");
    };
    for (int i=0; i<40; ++i) tick();
    bounce("bounce-offscreen-rt", ReflectionMode::RayTraced);
    rt.technique = ReflectionTechnique::Stable;
    bounce("stable-bounce-offscreen-rt", ReflectionMode::RayTraced);
    rt.technique = ReflectionTechnique::Ggx;
    bounce("ggx-bounce-offscreen-rt", ReflectionMode::RayTraced);
    rt.technique = ReflectionTechnique::Legacy;
    pose(mirror, {0,0,-1.6f}, 60, {.95f,.85f,1});
    pose(card, {0,-1.1f,-2.235f}, 90, {.9f,.72f,1});
    for (int i=0; i<40; ++i) tick();
    bounce("bounce-ssr", ReflectionMode::Ssr);
    bounce("bounce-hybrid", ReflectionMode::Hybrid);
    bounce("bounce-rt", ReflectionMode::RayTraced);
    gi.intensity = 0;
    Require(glm::length(capture("bounce-muted").center) < 5, "Direct emission leaked into the local bounce test");
    std::cout << "PASS pure metal DDGI reflections for visible and offscreen targets" << std::endl;
}

static void CheckScene(RenderSystem& renderer, SceneManager& scene, UserState& state, const std::string& id,
                       bool hardware, const fs::path& output) {
    auto& render = state.render;
    render.path = RenderPath::Deferred;
    render.particlesEnabled = render.vsyncEnabled = render.taaEnabled = false;
    render.superResolution = SuperResolution::Off;
    render.volumetricLighting.enabled = render.eyeAdaptation.enabled = render.bloomEnabled = false;
    render.bloomExposure = 1.f;
    render.environment.ignoreSceneOverride = render.iblEnabled = true;
    // These fixtures require a lit control and advance zero simulation time.
    // Color Room's animated sky can otherwise stay at midnight indefinitely.
    render.environment.atmosphere.enabled = false;
    render.environment.specularIntensity = .12f;
    // Only this test's reflections and explicitly enabled DDGI may request
    // the ray scene. Color Room also saves hybrid sun shadows.
    render.contactShadows.mode = DirectionalShadowMode::Cascades;
    render.ssaoEnabled = render.ssgi.enabled = render.ddgi.enabled = render.rtgi.enabled = false;
    render.ssrEnabled = true;
    render.reflections = {};
    auto& rt = render.reflections;
    Require(rt.mode == ReflectionMode::Hybrid && rt.technique == ReflectionTechnique::Ggx && rt.hybridSteps == 64,
        "Default reflection preset must be Hybrid GGX 64");
    state.editor.editorViewportGrid = state.editor.editorViewportBackdrop = false;
    state.editor.editorViewportSkybox = true;
    const glm::vec3 eye(-3.4663f, 5.7572f, -5.3805f);
    auto camera = glm::inverse(id == "main"
        ? glm::lookAt(glm::vec3(-25.17f,5,-2.57f), glm::vec3(9.83f,3,-3.07f), glm::vec3(0,1,0))
        : glm::lookAt(eye, eye + glm::vec3(.6053f,-.055f,-.794f), glm::vec3(0,1,0)));
    const auto& graph = renderer.GetFrameGraph();
    const auto& stats = state.capabilities.reflections;
    auto tick = [&] {
        glfwPollEvents();
        renderer.BeginGameFrame();
        scene.Update(0);
        state.camera.RequestFree();
        Require(state.camera.SetFreeTransform(camera), "Set camera");
        renderer.Update(0);
    };
    auto capture = [&](const std::string& name, bool timed = false) {
        for (int i=0; i<10; ++i) tick();
        const bool active = hardware && render.ssrEnabled && rt.mode != ReflectionMode::Ssr;
        if (active != stats.active) std::cerr << name << " " << stats.message << std::endl;
        Require(stats.active == active && HasPass(graph, "RT reflections trace") == active &&
            HasPass(graph, "RT reflections resolve") == active, "Unexpected RT reflection pass selection");
        Require(HasPass(graph, "RT reflections filter") == (active && rt.technique != ReflectionTechnique::Legacy),
            "Unexpected reflection history pass");
        Require(HasPass(graph, "SSR") == (render.ssrEnabled && (!active || rt.mode == ReflectionMode::Hybrid)),
            "Independent RT must skip SSR while hybrid and fallback modes keep it");
        Require(state.capabilities.rayQuery.active == (active || state.capabilities.ddgi.active) &&
            !HasPass(graph, "Ray Query trace"), "Reflections requested a separate diagnostic path");
        for (const auto& warning : graph.warnings) std::cerr << warning << std::endl;
        Require(graph.warnings.empty(), "Reflection frame graph warning");
        const bool withGi = state.capabilities.ddgi.active || HasPass(graph, "SSGI upsample / HDR composition");
        if (rt.debug == ReflectionDebug::Off) {
            Require(HasPass(graph, "GI reflection correction") == (withGi && render.ssrEnabled),
                "GI reflection correction did not obey the GI and reflection switches");
            if (withGi && HasPass(graph, "SSR")) {
                auto index = [&](const char* pass) {
                    return std::find_if(graph.passes.begin(), graph.passes.end(),
                        [&](const auto& p) { return p.name == pass; });
                };
                Require(index(state.capabilities.ddgi.active ? "DDGI composite" : "SSGI upsample / HDR composition") <
                    index("SSR") && index("SSR") < index("GI reflection correction"),
                    "Screen trace did not sample the current GI composite before reflection correction");
            }
        }
        const std::string label = id + "-" + name;
        if (timed && hardware) Measure(graph, output, label, tick);
        auto image = RayQueryTestAccess::Read(renderer, output/(label+".png"));
        std::cout << label << " center RGB8 " << image.center.r << " " << image.center.g << " " << image.center.b << std::endl;
        return image;
    };
    for (int i=0; i<6; ++i) tick();
    Require(state.capabilities.rayQueryEnabled == hardware, "Unexpected hardware support");
    RayQueryTestAccess::EnableCapture(renderer);
    std::cout << graph.profileContext.device << " 1280x720 " << id << std::endl;
    const auto defaultScene = capture("default-hybrid-ggx", true);
    if (hardware)
        Require(HasPass(graph, "RT reflections spatial") && RayQueryTestAccess::HybridSteps(renderer) == 64.f,
            "Default Hybrid did not select GGX filtering and a 64-step screen trace");
    else
        Require(!stats.filterBytes && !state.capabilities.rayQuery.bytes, "Default fallback allocated ray resources");
    rt = {.mode = ReflectionMode::Ssr, .technique = ReflectionTechnique::Legacy};
    const auto native = capture("ssr", true);
    if (!hardware) Require(MeanDelta(native, defaultScene) < .5, "Default Hybrid fallback differs from SSR");
    std::cout << "PASS " << id << " default Hybrid GGX 64 " << (hardware ? "active" : "SSR fallback") << std::endl;
    rt.mode = ReflectionMode::Hybrid;
    const auto hybridScene = capture("hybrid", true);
    rt.mode = ReflectionMode::RayTraced;
    const auto rayScene = capture("rt", true);
    if (!hardware) {
        Require(!state.capabilities.rayQuery.bytes && MeanDelta(native, rayScene) < .5 &&
            MeanDelta(native, hybridScene) < .5, "Unavailable ray queries did not fall back to SSR");
    }

    auto [mirror, light] = RayQueryTestAccess::AddTargets(renderer, scene, camera, id);
    auto emit = [&](glm::vec3 color) {
        auto& mat = light.get_mut<MaterialComponent>().instance.emplace();
        mat.baseColorFactor = glm::vec4(0,0,0,1);
        mat.metallicFactor = 0;
        mat.emissiveFactor = color;
        mat.properties.emissiveStrength = 4;
        light.modified<MaterialComponent>();
    };
    rt.mode = ReflectionMode::Ssr;
    emit({0,0,1});
    const auto blueSsr = capture("mirror-ssr-blue");
    emit({1,0,0});
    const auto ssr = capture("mirror-ssr", true);
    Require(MeanDelta(ssr, native) > 1, "Test mirror and sphere not visible in the raster pass");
    Require(MeanDelta(ssr, blueSsr) < .2, "Offscreen emitter directly visible in SSR control");
    rt.mode = ReflectionMode::Hybrid;
    rt.halfResolution = true;
    const auto hybrid = capture("mirror-hybrid-half", true);
    rt.mode = ReflectionMode::RayTraced;
    const auto half = capture("mirror-rt-half", true);
    if (!hardware) {
        rt.debug = ReflectionDebug::Source;
        Require(MeanDelta(ssr, capture("no-device-debug")) < .5, "Inactive diagnostic replaced SSR fallback");
        rt.technique = ReflectionTechnique::Ggx;
        rt.debug = ReflectionDebug::Rejection;
        Require(MeanDelta(ssr, capture("no-device-ggx")) < .5 && !stats.filterBytes,
            "GGX fallback allocated history or replaced SSR");
        rt.technique = ReflectionTechnique::StabilizedGgx;
        rt.debug = ReflectionDebug::Combined;
        Require(MeanDelta(ssr, capture("no-device-stabilized")) < .5 && !stats.filterBytes,
            "Stabilized fallback allocated history or replaced SSR");
        Require(MeanDelta(ssr, hybrid) < .5 && MeanDelta(ssr, half) < .5, "Fallback changed the mirror");
        std::cout << "PASS " << id << " SSR fallback" << std::endl;
        return;
    }
    rt.halfResolution = false;
    const auto full = capture("mirror-rt-full", true);
    const auto builds = state.capabilities.rayQuery.tlasBuilds;
    emit({0,0,1});
    const auto blue = capture("mirror-rt-blue");
    Require(builds == state.capabilities.rayQuery.tlasBuilds, "An emission edit rebuilt the TLAS");
    for (const auto* red : {&full, &half, &hybrid}) {
        Require(red->center.r > red->center.b + 40 && red->center.r > ssr.center.r + 15,
            "Missing reflected offscreen red light");
    }
    Require(blue.center.b > blue.center.r + 40 && blue.center.b > full.center.b + 40,
        "Stale reflected emission after the blue edit");
    Require(glm::length(half.center - full.center) < 12, "Half resolution changed mirror radiance");

    for (auto technique : {ReflectionTechnique::Stable, ReflectionTechnique::Ggx, ReflectionTechnique::StabilizedGgx}) {
        const std::string name = technique == ReflectionTechnique::Stable ? "stable" :
            technique == ReflectionTechnique::Ggx ? "ggx" : "stabilized";
        rt.technique = technique;
        rt.halfResolution = true;
        rt.mode = ReflectionMode::RayTraced;
        const auto glossy = capture(name + "-blue", true);
        Require(glossy.center.b > glossy.center.r + 40, "Filtered mirror lost an offscreen source");
        std::cout << name << " textures=" << stats.textureCount << " indexed=" << stats.textured
            << " filter_bytes=" << stats.filterBytes << std::endl;
        rt.debug = ReflectionDebug::Rejection;
        const auto history = capture(name + "-reuse");
        Require(history.center.g > history.center.r + 40, "Static mirror did not accumulate reflection history");
        rt.temporal = false;
        Require(capture(name + "-no-history").center.r > 100, "Disabled temporal filter reused history");
        Require(stats.filterBytes == 640 * 360 * 24, "Disabled temporal filter kept the extra history pair");
        rt.temporal = true;
        rt.debug = ReflectionDebug::Off;
        rt.mode = ReflectionMode::Hybrid;
        rt.halfResolution = false;
        rt.material = ReflectionMaterial::Proxy;
        Require(capture(name + "-full-proxy").center.b > 50 && !stats.textured, "Proxy path lost a reflected hit");
        Require(stats.filterBytes == 1280 * 720 * 40, "Unexpected full-resolution filter allocation");
        rt.material = ReflectionMaterial::Balanced;
        render.ddgi.enabled = true;
        Require(capture(name + "-ddgi").center.b > 50 && state.capabilities.ddgi.active, "Filtered DDGI reflection missing");
        render.ddgi.enabled = false;
    }
    rt = {.mode = ReflectionMode::Hybrid, .halfResolution = false, .technique = ReflectionTechnique::Legacy};
    rt.debug = ReflectionDebug::Source;
    auto source = capture("source");
    Require(source.center.r > source.center.b + 35, "Ray source not marked on mirror");
    rt.debug = ReflectionDebug::HitDistance;
    auto distance = capture("distance");
    Require(MeanDelta(source, distance) > .5 && glm::length(distance.center) > 1,
        "Hit distance view has no independent output");
    rt.debug = ReflectionDebug::Off;
    rt.mode = ReflectionMode::RayTraced;
    rt.maxDistance = 1.f; // The center emitter is 1.95 units from the mirror.
    const auto shortRay = capture("short-ray");
    rt.maxDistance = 40;
    rt.maxRoughness = .05f;
    const auto rough = capture("roughness-cutoff");
    rt.maxRoughness = .45f;
    rt.strength = 0;
    const auto zero = capture("zero-strength");
    rt.strength = 1;
    render.ssrEnabled = false;
    const auto off = capture("off");
    for (const auto* fallback : {&shortRay, &rough, &zero}) {
        Require(glm::length(fallback->center - off.center) < 4, "IBL fallback lost or multiplied the environment term");
    }
    render.ssrEnabled = true;
    render.ddgi.enabled = true;
    render.ddgi.skyMode = DdgiSkyMode::Ddgi;
    const auto together = capture("ddgi");
    Require(state.capabilities.ddgi.active && HasPass(graph, "DDGI composite") &&
        together.center.b > together.center.r + 35, "DDGI suppressed the reflection");
    render.ddgi.enabled = false;
    render.ssgi.enabled = true;
    render.ssgi.method = ScreenSpaceGiMethod::VisibilitySlices;
    render.ssgi.indirectOnly = false;
    const auto screenGi = capture("ssgi");
    Require(HasPass(graph, "SSGI ray trace") && screenGi.center.b > screenGi.center.r + 35,
        "SSGI suppressed the reflection");
    render.ssgi.enabled = false;
    rt.mode = ReflectionMode::Ssr;
    Require(MeanDelta(blueSsr, capture("ssr-restored")) < .5, "Switching back changed SSR");
    CheckIndirectMetal(scene, state, camera, mirror, light, capture, tick);
    if (id == "color-room") {
        // A long, isolated wall at Bikers world coordinates. The center rays
        // graze the wall and reflect into empty space. Source must be blue
        // (IBL), never orange (self-hit) or black (missing receiver).
        render.ddgi.enabled = false;
        rt.mode = ReflectionMode::RayTraced;
        rt.debug = ReflectionDebug::Source;
        const glm::vec3 wall(60, 100, 500);
        const auto plane = glm::scale(glm::translate(glm::mat4(1), wall), glm::vec3(100, 40, 1));
        mirror.set<LocalTransform>({plane}).set<WorldTransform>({plane});
        for (bool halfResolution : {false, true}) {
            rt.halfResolution = halfResolution;
            for (int i = 0; i < 4; ++i) {
                const auto position = wall + glm::vec3(32, 0, 2.f + i * .001f);
                camera = glm::inverse(glm::lookAt(position, position + glm::vec3(-1, 0, -.1f), glm::vec3(0,1,0)));
                const auto frame = capture(std::string(halfResolution ? "wall-half-" : "wall-full-") + std::to_string(i));
                // Blue minus red is 199 in UNORM and 192 in sRGB for a clean miss.
                Require(frame.center.b - frame.center.r > 180, "Grazing reflection ray hit its own wall");
            }
        }
        std::cout << "PASS large wall reflections under subpixel camera motion" << std::endl;

        // Project an offscreen lamp onto one odd/odd pixel so both trace
        // resolutions sample it. Compare a rough dielectric with a smooth
        // one and keep a wide lamp as a control for contiguous highlights.
        rt.debug = ReflectionDebug::Off;
        render.bloomExposure = 2.f;
        camera = glm::translate(glm::mat4(1), wall + glm::vec3(0,0,2));
        emit({1.f,.61f,.195f});
        auto& surface = *mirror.get_mut<MaterialComponent>().instance;
        surface.baseColorFactor = glm::vec4(0,0,0,1);
        surface.metallicFactor = 0.f;
        const float pixel = 6.f * std::tan(.5f * glm::radians(renderer.RenderCameraState().cameraFov)) / 360.f;
        auto lamp = [&](const std::string& label, float roughness, float radius) {
            surface.roughnessFactor = roughness;
            mirror.modified<MaterialComponent>();
            const auto center = wall + glm::vec3(-.5f * pixel, .5f * pixel, 4.f);
            const auto pose = glm::scale(glm::translate(glm::mat4(1), center), glm::vec3(radius*pixel,radius*pixel,1));
            light.set<LocalTransform>({pose}).set<WorldTransform>({pose});
            const auto frame = capture(label);
            return int(frame.rgb[3 * (359 * 1280 + 639)]);
        };
        for (bool half : {false, true}) {
            rt.halfResolution = half;
            rt.mode = half ? ReflectionMode::Hybrid : ReflectionMode::RayTraced;
            const std::string prefix = half ? "lamp-half-" : "lamp-full-";
            const int smooth = lamp(prefix+"smooth", .04f, .4f);
            const int isolated = lamp(prefix+"rough", .3f, .4f);
            const int wide = lamp(prefix+"wide", .3f, 6.f);
            std::cout << prefix << "red peaks " << smooth << " " << isolated << " " << wide << std::endl;
            Require(smooth > 80 && wide > 80, "Lost a mirror highlight or a resolved lamp");
            Require(isolated < smooth / 2 && isolated < wide / 2, "Isolated ray produced a bright flash on a rough surface");
        }
        std::cout << "PASS isolated and resolved lamp reflections" << std::endl;
    }
    std::cout << "PASS " << id << " SSR, hybrid, ray reflections, GI and controls" << std::endl;
}

// One comparison preset for every scene, including the live game replays.
static bool guidedRtgi = false, cacheRtgi = false, sweepRtgi = false, restirTest = false;
static bool restirGiTest = false;
#include "ReflectionQualityTests.inl"

int main(int argc, char** argv) try {
    const auto args = apps::CommandLinePaths(argc, argv);
    restirTest = args.back() == "restir";
    cacheRtgi = args.back() == "cache";
    sweepRtgi = args.back() == "sweep";
    restirGiTest = args.back() == "restir-gi";
    guidedRtgi = cacheRtgi || sweepRtgi || restirGiTest || args.back() == "guided" || args.at(2) == "rtgi-local-hits";
    const auto output = fs::absolute(args.at(1));
    const bool hardware = args.at(2) == "hardware";
    CheckHitMaterials();
    apps::UseRepositoryAssets(args.front());
    if (args.at(2) == "rtgi-cache-check") return CheckSponzaQuality(output, SponzaSuite::CacheResponse);
    if (args.at(2) == "restir-gi-check") return CheckSponzaQuality(output, SponzaSuite::RestirGi);
    if (args.at(2) == "rtgi-local-hits")
        return CheckSponzaQuality(output, SponzaSuite::LocalHits, true, args.back() == "baseline");
    if (args.at(2) == "rtgi-tiny-emitters")
        return CheckSponzaQuality(output, SponzaSuite::TinyEmitters, true, args.back() == "baseline");
    if (args.at(2) == "hybrid-chart") return CheckSponzaQuality(output, SponzaSuite::HybridChart);
    if (args.at(2) == "hybrid-sponza") return CheckSponzaQuality(output, SponzaSuite::HybridStability);
    if (args.at(2) == "hybrid-fallback") return CheckBikersQuality(output, LiveMode::HybridFallback);
    if (args.at(2) == "skinned-bikers") return CheckBikersQuality(output, LiveMode::Skinned);
    if (args.at(2) == "skinned-fallback") return CheckBikersQuality(output, LiveMode::Fallback);
    if (args.at(2) == "skinned-sponza") return CheckSponzaQuality(output, SponzaSuite::Skinned);
    if (args.at(2) == "contact-bikers") return CheckBikersQuality(output, LiveMode::Contacts);
    if (args.at(2) == "contact-fallback") return CheckBikersQuality(output, LiveMode::ContactFallback);
    if (args.at(2) == "ddgi-sponza") return CheckSponzaQuality(output, SponzaSuite::LocalDdgi);
    if (args.at(2) == "ddgi-level1") return CheckBikersQuality(output, LiveMode::DdgiOne);
    if (args.at(2) == "ddgi-level2") return CheckBikersQuality(output, LiveMode::DdgiTwo);
    if (args.at(2) == "ddgi-corners") return CheckBikersQuality(output, LiveMode::DdgiCorners);
    if (args.at(2) == "phase11-sponza") return CheckSponzaQuality(output, SponzaSuite::GiLighting);
    if (args.at(2) == "phase11-level1") return CheckBikersQuality(output, LiveMode::GiOne);
    if (args.at(2) == "phase11-level2") return CheckBikersQuality(output, LiveMode::GiTwo);
    if (args.at(2) == "phase11-fallback") return CheckBikersQuality(output, LiveMode::GiFallback);
    if (args.at(2) == "phase111-sponza") return CheckSponzaQuality(output, SponzaSuite::Rtgi);
    if (args.at(2) == "rtgi-stability") return CheckSponzaQuality(output, SponzaSuite::RtgiStability);
    if (args.at(2) == "rtgi-night") return CheckBikersQuality(output, LiveMode::RtgiNight);
    if (args.at(2) == "phase111-level1") return CheckBikersQuality(output, LiveMode::RtgiOne);
    if (args.at(2) == "phase111-level2") return CheckBikersQuality(output, LiveMode::RtgiTwo);
    if (args.at(2) == "phase111-fallback") return CheckBikersQuality(output, LiveMode::RtgiFallback);
    if (args.at(2) == "ddgi-rigid-level1") return CheckBikersQuality(output, LiveMode::DdgiOne, true);
    if (args.at(2) == "ddgi-rigid-level2") return CheckBikersQuality(output, LiveMode::DdgiTwo, true);
    if (args.at(2) == "ddgi-fallback") return CheckBikersQuality(output, LiveMode::DdgiFallback);
    const bool timings = args.size()<4 || args.at(3)!="quick";
    const int fixedHeight = args.size()<4 ? 0 : args.at(3)=="720p" ? 720 : args.at(3)=="1080p" ? 1080 : 0;
    const CharacterReplaySettings profile{fixedHeight, args.size()>4 && args.at(4)=="continuous"};
    const bool orbit = args.back() == "orbit";
    if (args.at(2) == "hybrid-level1") return CheckBikersQuality(output, LiveMode::HybridOne, false, false, true, profile, orbit);
    if (args.at(2) == "hybrid-court") return CheckBikersQuality(output, LiveMode::HybridCourt, false, false, true, profile, orbit);
    if (args.at(2) == "hybrid-level2") return CheckBikersQuality(output, LiveMode::HybridTwo, false, false, true, profile, orbit);
    if (args.at(2) == "rtgi-memory-level2") return CheckBikersQuality(output, LiveMode::RtgiMemory, false, false, true, profile);
    if (args.at(2) == "phase10-sponza") return CheckSponzaQuality(output,SponzaSuite::Characters,timings);
    if (args.at(2) == "phase10-level1") return CheckBikersQuality(output,LiveMode::DdgiOne,false,true,timings,profile);
    if (args.at(2) == "phase10-level2") return CheckBikersQuality(output,LiveMode::DdgiTwo,false,true,timings,profile);
    if (args.at(2) == "phase10-fallback") return CheckBikersQuality(output,LiveMode::DdgiFallback,false,true,timings);
    if (args.at(2) == "phase10-chart") return CheckSponzaQuality(output, SponzaSuite::CharacterChart);
    if (args.at(2) == "ddgi-chart") return CheckSponzaQuality(output, SponzaSuite::LocalChart);
    if (args.at(2) == "contact-chart") return CheckSponzaQuality(output, SponzaSuite::ContactChart);
    if (args.at(2) == "contact-sponza") return CheckSponzaQuality(output, SponzaSuite::Contacts);
    if (args.at(2) == "bikers") return CheckBikersQuality(output, LiveMode::GgxHybrid);
    if (args.at(2) == "bikers-fast") return CheckBikersQuality(output, LiveMode::GgxFast);
    if (args.at(2) == "bikers-rt") return CheckBikersQuality(output, LiveMode::GgxRt);
    if (args.at(2) == "bikers-legacy") return CheckBikersQuality(output, LiveMode::LegacyHybrid);
    if (args.at(2) == "sponza") return CheckSponzaQuality(output);
    if (args.at(2) == "chart") return CheckSponzaQuality(output, SponzaSuite::ReflectionChart);
    const auto project = ProjectDescriptor::Load("Projects/Sponza/Sponza.steerproj");
    Require(project.scenes.at(0).id == "main" && project.scenes.at(2).id == "color-room",
        "Expected Sponza levels 1 and 3");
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
    auto window = renderer.GetGLFWWindow();
    glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_FALSE);
    glfwSetWindowSize(window, 1280, 720);
    renderer.SetFrameGraphProfiling(true);
    for (const std::string id : {"main", "color-room"}) {
        if (id == "color-room") {
            renderer.ClearSceneTransientResources();
            scene.Shutdown();
            scene.Init();
            renderer.SetActiveScene(&scene, nullptr);
        }
        InstantiateSceneDocument(project.ReadScene(id), scene, renderer);
        CheckScene(renderer, scene, state, id, hardware, output);
        Require(running, "Renderer stopped");
    }
    renderer.Shutdown();
    scene.Shutdown();
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL " << error.what() << std::endl;
    return 1;
}
