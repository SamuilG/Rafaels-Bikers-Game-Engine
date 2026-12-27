#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/UserState/UserState.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include "Runtime/Scene/ClusterLod.hpp"
#include "Runtime/Scene/ClusterPageSource.hpp"
#include "Applications/ApplicationPaths.hpp"
#include "Runtime/UI/EditorLayout.hpp"
#include <imgui_internal.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace engine;
void Require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

// A flat, regularly tessellated patch can simplify without changing its
// silhouette. Every level has the same depth in the front-facing fixture.
static EngineMesh MakeLodPatch() {
    EngineMesh mesh;
    constexpr uint32_t n = 16;
    for (uint32_t y = 0; y <= n; ++y) for (uint32_t x = 0; x <= n; ++x) {
        const glm::vec2 uv = glm::vec2(x, y) / float(n);
        mesh.positions.emplace_back(2.f * uv - 1.f, 0.f);
        mesh.normals.emplace_back(0.f, 0.f, 1.f);
        mesh.texcoords.push_back(uv);
        if (x && y) {
            const auto a = (y - 1) * (n + 1) + x - 1;
            const auto b = a + n + 1;
            mesh.indices.insert(mesh.indices.end(), {a, a + 1, b, b, a + 1, b + 1});
        }
    }
    mesh.localAabbMin = glm::vec3(-1, -1, 0);
    mesh.localAabbMax = glm::vec3(1, 1, 0);
    return mesh;
}

// Count only draws with this fixture's index count. The same repeated mesh
// must either be instanced, or use the direct fallback on older devices.
struct ObserveRigidDraws {
    inline static PFN_vkCmdDrawIndexed direct;
    inline static PFN_vkCmdDrawIndexedIndirect indirect;
    inline static uint32_t apiCalls, commands, singles, expectedIndices;
    explicit ObserveRigidDraws(uint32_t indices) {
        direct = vkCmdDrawIndexed;
        indirect = vkCmdDrawIndexedIndirect;
        expectedIndices = indices;
        vkCmdDrawIndexed = [](VkCommandBuffer cmd, uint32_t n, uint32_t instances, uint32_t first,
                              int32_t vertex, uint32_t start) {
            if (n == expectedIndices) singles += instances;
            direct(cmd, n, instances, first, vertex, start);
        };
        vkCmdDrawIndexedIndirect = [](VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset,
                                      uint32_t n, uint32_t stride) {
            ++apiCalls;
            commands += n;
            indirect(cmd, buffer, offset, n, stride);
        };
    }
    ~ObserveRigidDraws() {
        vkCmdDrawIndexed = direct;
        vkCmdDrawIndexedIndirect = indirect;
    }
    void Reset() { apiCalls = commands = singles = 0; }
};

// Observe only the final graphics submit (waits for the acquired image).
// RenderSystem joins its producer before returning to this test.
struct ObserveFrameThread {
    inline static PFN_vkQueueSubmit2 submit;
    inline static std::thread::id submitter;
    ObserveFrameThread() {
        submitter = {};
        submit = vkQueueSubmit2;
        vkQueueSubmit2 = [](VkQueue queue, uint32_t n, const VkSubmitInfo2* info, VkFence fence) {
            if (n == 1 && info->waitSemaphoreInfoCount && info->signalSemaphoreInfoCount && fence)
                submitter = std::this_thread::get_id();
            return submit(queue, n, info, fence);
        };
    }
    ~ObserveFrameThread() { vkQueueSubmit2 = submit; }
};

void RunEditorRegression() {
        bool running=true;
        UserState state;
        auto renderState=state.Renderer(); auto sceneState=state.Scene();
        PhysicsSystem physics;
        physics.Init();
        SceneManager scene(&physics); scene.SetState(&sceneState); scene.Init();
        RenderSystem renderer(running,&scene);
        renderer.SetState(&renderState); renderer.ConfigureHost(true,true,false);
        renderer.Init();
        const auto startupPresentMode = state.capabilities.activePresentMode;
        Require(!state.render.vsyncEnabled, "VSync must default to off");
        Require(state.render.iblEnabled && state.render.environment.intensity == 1.0f &&
            state.render.environment.diffuseIntensity == 0.42f && state.render.environment.specularIntensity == 0.12f,
            "Editor startup did not use the default IBL settings");
        Require(state.render.toneMapping.acesEnabled && state.render.bloomExposure == 4.5f,
            "Editor startup did not use the default tone mapping settings");
        Require(!state.render.ssgi.enabled && state.render.ssgi.method == ScreenSpaceGiMethod::VisibilitySlices,
            "Editor startup must keep screen-space GI opt-in and default to visibility slices");
        // This is a real editor frame loop, with a hidden GLFW window.
        ImGui::GetIO().IniFilename="Intermediate/Diagnostics/anti-aliasing/integration-layout.ini";
        state.editor.showRenderSettings=true; state.editor.editorViewportSkybox=true;
        state.editor.showFrameGraph=true;
        state.editor.sceneCamera.RequestFree();
        Require(state.editor.sceneCamera.SetFreeTransform(glm::translate(glm::mat4(1),glm::vec3(0,0,4))),"Cannot position scene camera");
        const auto mesh=generate_uv_sphere(1.f,16,24);
        const uint32_t index=renderer.add_runtime_mesh(mesh);
        auto object=scene.get_world().entity("Anti-aliasing moving sphere")
            .set<LocalTransform>({glm::mat4(1)})
            .set<WorldTransform>({glm::mat4(1)})
            .set<MeshComponent>({index})
            .set<MaterialComponent>({renderer.get_runtime_mat_index()})
            .set<EntityStatus>({true,false});
        EngineMaterial glass; glass.alphaBlend = true; glass.baseColorFactor = {.2f,.6f,1.f,.35f};
        const auto glassMesh = renderer.add_runtime_mesh(mesh, glass);
        auto transparent = scene.get_world().entity("HDR transparent moving sphere")
            .set<LocalTransform>({glm::translate(glm::mat4(1),glm::vec3(.6f,0,1)) * glm::scale(glm::mat4(1),glm::vec3(.5f))})
            .set<WorldTransform>({glm::mat4(1)})
            .set<MeshComponent>({glassMesh})
            .set<MaterialComponent>({renderer.get_runtime_mat_index()})
            .set<EntityStatus>({true,false});
        uint32_t presented=0;
        auto frame=[&]() {
            glfwPollEvents();
            renderer.BeginGameFrame();
            scene.Update(1.f/60);
            renderer.Update(1.f/60);
            if(renderer.HasPresentedFrame()) ++presented;
            Require(running,"Renderer stopped during anti-aliasing changes");
            const auto& graph = renderer.GetFrameGraph();
            Require(!graph.passes.empty() && graph.passes.back().name == "Present", "Frame graph did not capture the presented path");
            if (!graph.warnings.empty()) for (const auto& warning : graph.warnings) std::cerr << warning << '\n';
            Require(graph.warnings.empty(), "Frame graph found an unwritten render target");
            for (const auto& dep : graph.dependencies) Require(dep.before < dep.after, "Frame graph contains a cycle");
        };
        auto hasDeferred = [&]() { return std::any_of(renderer.GetFrameGraph().passes.begin(), renderer.GetFrameGraph().passes.end(),
            [](const auto& pass) { return pass.name == "Deferred lighting (PBR / shadows / IBL)"; }); };
        frame();
        Require(hasDeferred(), "The default editor frame did not record Deferred lighting");
        Require(presented == 1, "The default editor frame did not present");
        Require(state.capabilities.activePresentMode == startupPresentMode, "The first frame changed the startup presentation mode");
        std::cout << "PASS editor startup defaults: Deferred, IBL, ACES exposure, VSync off (present mode "
            << startupPresentMode << ")\n";

        // Exercise updates, pool growth and reset while earlier submissions
        // are still in flight. The second instance stays in the BLEND pass.
        const auto original = object.get<MaterialComponent>();
        const auto originalGlass = transparent.get<MaterialComponent>();
        auto paint = MakeMaterialInstance(*renderer.GetSourceMaterial(original.materialIndex));
        auto tint = MakeMaterialInstance(glass);
        paint.metallicFactor = 0.0f;
        tint.properties.ior = 1.33f;
        for (int i = 0; i < 12; ++i) {
            paint.properties.specularFactor = (i % 4) / 3.0f;
            object.set<MaterialComponent>({original.materialIndex, paint});
            if (i == 5) transparent.set<MaterialComponent>({originalGlass.materialIndex, tint});
            frame();
        }
        Require(hasDeferred() && renderer.GetSourceMaterial(original.materialIndex)->metallicFactor == 1.0f,
            "Instance editing changed the source draw or rendering path");
        transparent.set<MaterialComponent>(originalGlass);
        object.set<MaterialComponent>(original);
        frame();
        Require(!object.get<MaterialComponent>().instance && !transparent.get<MaterialComponent>().instance,
            "Restoring source materials retained an instance");
        std::cout << "PASS opaque and transparent instance updates and restore across in-flight frames\n";

        // A refractive override on an otherwise opaque mesh must move only
        // that entity to transparency and never sample its writable color.
        const auto readsGlass = [&](const char* passName, const char* textureName) {
            const auto& graph = renderer.GetFrameGraph();
            return std::any_of(graph.passes.begin(), graph.passes.end(), [&](const auto& pass) {
                return pass.name == passName && std::any_of(pass.uses.begin(), pass.uses.end(), [&](const auto& use) {
                    return use.access == FrameGraph::Access::Sample && graph.textures[use.texture].name == textureName;
                });
            });
        };
        const auto glassCopies = [&](const char* name) {
            const auto& graph = renderer.GetFrameGraph();
            return std::count_if(graph.passes.begin(), graph.passes.end(), [&](const auto& pass) { return pass.name == name; });
        };
        Require(!readsGlass("Forward transparency (HDR)", "HDR screen-space composition") &&
            !glassCopies("Copy glass background"), "Ordinary transparency enabled the refraction snapshot");
        auto clearGlass = MakeMaterialInstance(*renderer.GetSourceMaterial(original.materialIndex));
        clearGlass.metallicFactor = 0.0f;
        clearGlass.properties.transmissionFactor = 1.0f;
        clearGlass.properties.thickness = 0.12f;
        // With an unchanged pass list the editor exposes the last completed
        // GPU timing snapshot. Adding/removing a sampled image alone does not
        // change the profile layout. Allow in-flight frames to retire.
        const auto waitForDeferredGlass = [&](bool expected) {
            for (int i = 0; i < 8; ++i) {
                frame();
                Require(hasDeferred() && !glassCopies("Copy glass background"),
                    "Deferred glass must reuse the composed opaque HDR image");
                if (readsGlass("Forward transparency (HDR)", "HDR screen-space composition") == expected) return;
            }
            throw std::runtime_error(expected ? "Deferred glass background missing" : "Stale glass background after restore");
        };
        object.set<MaterialComponent>({original.materialIndex, clearGlass});
        waitForDeferredGlass(true);
        object.set<MaterialComponent>(original);
        waitForDeferredGlass(false);

        {
            std::vector<flecs::entity> repeated;
            for (int i = 0; i < 48; ++i) {
                const auto model = glm::scale(glm::translate(glm::mat4(1),
                    glm::vec3(float(i % 8 - 4) * .2f, float(i / 8 - 3) * .2f, -1)), glm::vec3(.06f));
                repeated.push_back(scene.get_world().entity().set<LocalTransform>({model})
                    .set<WorldTransform>({model}).set<MeshComponent>({index})
                    .set<MaterialComponent>(original).set<EntityStatus>({true, false}));
            }
            ObserveRigidDraws observe(static_cast<uint32_t>(mesh.indices.size()));
            for (const auto path : {RenderPath::Deferred, RenderPath::Forward}) {
                state.render.path = path;
                state.render.msaaSamples = path == RenderPath::Forward ? SelectMsaaSamples(4, state.capabilities.msaaSampleCounts) : 1;
                frame();
                for (int i = 0; i < 4; ++i) {
                    repeated.front().set<LocalTransform>({glm::translate(glm::mat4(1), glm::vec3(i * .05f, 0, 0))});
                    observe.Reset();
                    frame();
                    Require(observe.apiCalls == state.renderStats.indirectCalls &&
                        observe.commands == state.renderStats.indirectCommands, "Diagnostics disagree with Vulkan");
                    if (observe.apiCalls)
                        Require(observe.commands == 1 && observe.singles < repeated.size() &&
                            state.renderStats.indirectInstances == repeated.size() + 1,
                            "Repeated opaque geometry must use one indirect instance command");
                    else
                        Require(observe.singles >= repeated.size(), "The direct fallback lost rigid draws");
                }
                const auto instancedCalls = observe.apiCalls;
                state.render.gpuInstancingEnabled = false;
                observe.Reset();
                frame();
                Require(!observe.apiCalls && !state.renderStats.indirectInstances && observe.singles >= repeated.size(),
                    "Disabling batching must restore direct draws and clear the statistics");
                state.render.gpuInstancingEnabled = true;
                observe.Reset();
                frame();
                Require(observe.apiCalls == instancedCalls, "Could not resume indirect drawing after a live toggle");
            }
            std::cout << "PASS repeated rigid draws, Forward MSAA and Deferred, indirect calls " << observe.apiCalls << '\n';
            for (auto entity : repeated) entity.destruct();
        }

        {
            // A real deferred depth pass, compute cull, indirect-count draws
            // and motion replay. No physics meshes are needed in this fixture.
            const auto saved = state.render;
            state.render.path = RenderPath::Deferred;
            state.render.frustumCullingEnabled = state.render.gpuDrivenEnabled = state.render.taaEnabled = true;
            state.render.clusterLodEnabled = false;
            state.render.clusterLodPixelError = 4.f;
            state.render.clusterStreamingEnabled = false;
            state.render.clusterStreamBudgetMiB = 1;
            const auto patch = MakeLodPatch();
            const auto lod = BuildClusterLod(patch, patch.indices);
            Require(!lod.groups.empty() && !lod.indices.empty(), "Static GPU fixture has no simplifiable geometry");
            const auto fullTriangles = patch.indices.size() / 3;
            // Set the first parent error to one pixel at the visible patch's
            // depth (camera z=4, patch z=2), independent of the window size.
            const auto& view = renderer.GetFrameGraph().profileContext;
            const auto projection = editor_viewport::CanvasProjection(state.editor.sceneCamera.State(), {view.width, view.height});
            const float focalPixels = 0.5f * float(view.height) * std::abs(projection[1][1]);
            const float frontScale = 2.f / (lod.groups.front().error * focalPixels);
            // Instances share index data. Supply enough distinct mesh slots
            // in one model upload to exceed the 1 MiB pool by at least 25%.
            constexpr uint32_t budgetBytes = 1u << 20;
            const auto meshCount = uint32_t(5 * budgetBytes / 4 / (lod.indices.size() * sizeof(uint32_t))) + 1;
            Require(meshCount <= 2050, "Not enough distinct meshes to exercise streaming");
            EngineModel model;
            model.meshes.assign(meshCount, patch);
            model.materials.emplace_back();
            // The decoded model is procedural. Use the fixture source as its cache key.
            const auto asset = renderer.AcquireModelAsset(__FILE__, &model);
            scene.load_static_model(asset->model, asset->firstMesh, asset->firstMaterial, RenderLayer::Default);
            std::vector<flecs::entity> parts;
            for (int i = 0; i < 2050; ++i) {
                // Behind the opaque sphere, in front of it, or outside the camera.
                const glm::vec3 p = i == 0 ? glm::vec3(0,0,-2) :
                    i == 1 ? glm::vec3(0,0,2) : glm::vec3(1000,0,-1);
                const auto matrix = glm::scale(glm::translate(glm::mat4(1), p), glm::vec3(i == 1 ? frontScale : 0.025f));
                // Keep the occluded and visible instances on different pages.
                const auto meshSlot = asset->firstMesh + (i == 1 ? meshCount - 1 : uint32_t(i) % meshCount);
                parts.push_back(scene.get_world().entity().add<StaticObject>().set<LocalTransform>({matrix})
                    .set<WorldTransform>({matrix}).set<MeshComponent>({meshSlot})
                    .set<MaterialComponent>({asset->firstMaterial}).set<EntityStatus>({true, false}));
            }
            {
                ObserveFrameThread observed;
                for (int i = 0; i < 10; ++i) frame();
                const char* disable = std::getenv("STEER_DISABLE_RENDER_THREAD");
                const bool threaded = std::thread::hardware_concurrency() >= 4 && !(disable && *disable == '1');
                Require(observed.submitter != std::thread::id{} &&
                    (observed.submitter != std::this_thread::get_id()) == threaded, "Unexpected frame submission thread");
                Require(scene.RigidRowsInspected() < parts.size(), "Revisited all unchanged static meshes");
                std::cout << "PASS large scene submission on " << (threaded ? "render" : "platform") << " thread\n";
            }
            const auto& stats = state.renderStats;
            if (stats.gpuTasks) {
                const auto groups = parts.size() * lod.groups.size();
                const auto checkVisibility = [&] {
                    Require(stats.gpuTasks == parts.size() && stats.gpuLodGroups == groups &&
                        stats.gpuCulled == 2048 && stats.gpuOccluded == 1 && stats.gpuDraws == 1,
                        "GPU LOD selection changed camera or Hi-Z visibility");
                };
                const auto checkFullDetail = [&] {
                    checkVisibility();
                    Require(stats.gpuTriangles == fullTriangles && !stats.gpuLodDraws && !stats.gpuLodTriangles,
                        "GPU LOD failed to restore the original index range");
                };
                checkFullDetail();
                state.render.clusterLodEnabled = true;
                state.render.clusterLodPixelError = 0.25f;
                for (int i = 0; i < 8; ++i) frame();
                checkFullDetail();
                state.render.clusterLodPixelError = 4.f;
                for (int i = 0; i < 8; ++i) frame();
                checkVisibility();
                const auto coarseTriangles = stats.gpuTriangles;
                Require(stats.gpuLodDraws == 1 && stats.gpuLodTriangles == coarseTriangles &&
                    coarseTriangles > 0 && coarseTriangles < fullTriangles,
                    "Relaxing the GPU pixel error did not select one reduced mesh");
                const auto& passes = renderer.GetFrameGraph().passes;
                Require(std::any_of(passes.begin(), passes.end(), [](const auto& p) { return p.name == "TAA motion vectors"; }) &&
                    std::any_of(passes.begin(), passes.end(), [](const auto& p) { return p.name == "TAA history resolve"; }),
                    "GPU LOD lost the TAA motion or resolve pass");
                const auto& pages = stats.clusterStream;
                const auto pinnedBytes = pages.indexBytes;
                Require(!pages.virtualPages && pinnedBytes > budgetBytes, "Missing fully resident LOD baseline");
                const auto checkCoarse = [&] {
                    checkVisibility();
                    Require(stats.gpuLodDraws == 1 && stats.gpuLodTriangles == coarseTriangles &&
                        stats.gpuTriangles == coarseTriangles, "Streamed geometry differs from the fully resident cut");
                };
                const auto warmStream = [&] {
                    state.render.clusterStreamingEnabled = true;
                    bool cold = false, requested = false;
                    uint32_t uploads = 0, stable = 0;
                    // GPU counters arrive when the frame slot is reused. Pool
                    // changes reflect the previous frame and IO is asynchronous.
                    for (int i = 0; i < 48; ++i) {
                        frame();
                        Require(pages.capacityPages == budgetBytes / ClusterPageSource::PageBytes &&
                            pages.virtualPages > pages.capacityPages && pages.residentPages <= 1 &&
                            pages.indexBytes >= budgetBytes && pages.indexBytes < pinnedBytes,
                            "GPU page pool exceeded its budget or admitted invisible geometry");
                        Require(!pages.failedPages && !pages.evictions && pages.requestedPages <= 1 &&
                            pages.missingPages <= pages.requestedPages &&
                            pages.uploadBytes == pages.uploads * ClusterPageSource::PageBytes,
                            "Unexpected page demand, IO failure or upload size");
                        uploads += pages.uploads;
                        requested |= pages.missingPages == 1;
                        if (!cold && !stats.gpuDraws && !stats.gpuCulled) continue;
                        if (pages.pageMisses) {
                            Require(pages.pageMisses == 1, "Invisible geometry generated a GPU page miss");
                            checkFullDetail();
                            cold = true;
                            stable = 0;
                        } else {
                            checkCoarse();
                            const bool settled = pages.residentPages == 1 && pages.requestedPages == 1 &&
                                !pages.missingPages && !pages.uploads;
                            stable = settled ? stable + 1 : 0;
                        }
                        if (i >= 13 && stable >= 4) break;
                    }
                    Require(cold && requested && uploads == 1 && stable >= 4,
                        "GPU streaming must fall back, upload once and converge to the preferred cut");
                };
                warmStream();
                state.render.clusterStreamingEnabled = false;
                for (int i = 0; i < 8; ++i) frame();
                checkCoarse();
                Require(!pages.virtualPages && !pages.capacityPages && !pages.residentPages &&
                    !pages.pageMisses && !pages.uploads && pages.indexBytes == pinnedBytes,
                    "Disabling streaming did not restore the resident partition");
                warmStream();
                std::cout << "PASS GPU cluster streaming, two cold starts, " << pages.residentPages << '/'
                    << pages.capacityPages << " resident, " << pages.virtualPages << " virtual pages, "
                    << (pages.diskBacked ? "disk" : "memory") << ", index bytes " << pinnedBytes << " -> "
                    << pages.indexBytes << '\n';
                state.render.clusterLodEnabled = false;
                for (int i = 0; i < 8; ++i) frame();
                checkFullDetail();
                state.render.clusterLodEnabled = true;
                // Force a Flecs row swap and a different candidate count.
                // The original GPU slots must survive and keep their IDs.
                parts[2].destruct();
                parts.erase(parts.begin() + 2);
                for (int i = 0; i < 10; ++i) frame();
                Require(stats.gpuTasks == parts.size() + 1 && stats.gpuLodGroups == groups && stats.gpuCulled == 2047 &&
                    stats.gpuDraws == 1 && stats.gpuOccluded == 1 && stats.gpuLodDraws == 1 &&
                    stats.gpuTriangles == coarseTriangles && stats.gpuLodTriangles == coarseTriangles,
                    "Removing one part rebuilt the GPU scene or mismatched source slots");
                parts[1].set<LocalTransform>({glm::translate(glm::mat4(1), glm::vec3(999,0,0))});
                for (int i = 0; i < 10; ++i) frame();
                Require(stats.gpuTasks == parts.size() + 1 && stats.gpuDraws == 0 && stats.gpuOccluded == 1 &&
                    !stats.gpuLodDraws && !stats.gpuLodTriangles,
                    "A moved static part remained in the resident indirect stream");
                state.render.gpuDrivenEnabled = false;
                frame();
                Require(!stats.gpuTasks && !stats.gpuDraws && !stats.gpuLodGroups && !stats.gpuLodDraws && !stats.gpuLodTriangles,
                    "Disabling GPU culling must restore CPU visibility");
                state.render.gpuDrivenEnabled = true;
                for (int i = 0; i < 8; ++i) frame();
                Require(stats.gpuTasks && stats.gpuLodGroups && !stats.gpuDraws && !stats.gpuLodDraws && !stats.gpuLodTriangles,
                    "GPU culling failed to resume after a live toggle");
                std::cout << "PASS static GPU frustum / Hi-Z, motion replay, sparse edits and live toggle, LOD triangles "
                    << fullTriangles << " -> " << coarseTriangles << '\n';

                // Make one instance of every mesh visible. The first and second
                // LOD cuts fit individually, but their union exceeds this pool.
                // Alternate cuts to overwrite slots while earlier frames still
                // have indirect draws in flight on the same graphics queue.
                state.render.clusterStreamingEnabled = false;
                const auto front = glm::scale(glm::translate(glm::mat4(1), glm::vec3(0,0,2)), glm::vec3(frontScale));
                for (uint32_t i = 0; i < meshCount; ++i) {
                    parts[3 + i].set<LocalTransform>({front}).set<WorldTransform>({front})
                        .set<MeshComponent>({asset->firstMesh + i});
                }
                for (int i = 0; i < 8; ++i) frame();
                Require(stats.gpuDraws == meshCount, "Eviction fixture has incorrect coverage");
                state.render.clusterStreamingEnabled = true;
                uint32_t evicted = 0;
                for (float threshold : {1.5f, 4.f, 1.5f}) {
                    state.render.clusterLodPixelError = threshold;
                    const uint32_t expected = threshold == 4.f ? coarseTriangles : lod.groups[0].indexCount / 3;
                    int stable = 0;
                    for (int i = 0; i < 48 && stable < 5; ++i) {
                        frame();
                        evicted += pages.evictions;
                        if (!stats.gpuCulled && !stats.gpuDraws) continue;
                        Require(stats.gpuDraws == meshCount && !pages.failedPages &&
                            pages.residentPages <= pages.capacityPages, "Page reuse lost visible geometry");
                        stable = !pages.pageMisses && !pages.uploads && stats.gpuLodDraws == meshCount &&
                            stats.gpuTriangles == meshCount * expected ? stable + 1 : 0;
                    }
                    Require(stable == 5, "Index pool did not converge after an LOD cut");
                }
                Require(evicted > 0, "No slot was reused during the eviction test");
                std::cout << "PASS GPU page replacement, evictions=" << evicted << '\n';
            } else {
                std::cout << "SKIP optional indirect-count culling unavailable on this device\n";
            }
            for (auto e : parts) e.destruct();
            state.render = saved;
            frame();
            Require(!stats.gpuTasks && !stats.gpuLodGroups && !stats.clusterStream.virtualPages,
                "Retired static objects leaked into the next frame");
        }

        state.render.path = RenderPath::Forward;
        glfwSetWindowSize(renderer.GetGLFWWindow(),640,480); glfwPollEvents();
        for(uint32_t samples:{1u,2u,4u,8u,1u}) {
            if(!(state.capabilities.msaaSampleCounts&samples)) continue;
            state.render.msaaSamples=samples;
            for(bool taa:{false,true}) {
                state.render.taaEnabled=taa;
                for(int i=0;i<4;++i) {
                    object.set<LocalTransform>({glm::translate(glm::mat4(1),glm::vec3(i*.03f,0,0))});
                    frame();
                }
                Require(state.capabilities.activeMsaaSamples==samples,"Requested MSAA was not applied");
                const auto& graph = renderer.GetFrameGraph();
                const bool capturedTaa = std::any_of(graph.passes.begin(), graph.passes.end(), [](const auto& pass) { return pass.name == "TAA history resolve"; });
                Require(capturedTaa == taa, "Frame graph TAA path does not match actual settings");
                const bool capturedMsaa = std::any_of(graph.textures.begin(), graph.textures.end(), [](const auto& texture) { return texture.desc.samples > 1 && texture.firstUse != FrameGraph::Invalid; });
                Require(capturedMsaa == (samples > 1), "Frame graph MSAA resources do not match actual settings");
                std::cout<<"PASS editor "<<samples<<"x MSAA, TAA "<<taa<<'\n';
            }
        }
        state.render.msaaSamples=SelectMsaaSamples(4,state.capabilities.msaaSampleCounts);
        state.render.taaEnabled=true;
        // Exercise both geometry and buffer diagnostics with multisampled PBR
        // resources still alive, then return to normal temporal rendering.
        for(int mode:{view_mode::Depth,view_mode::Normals,view_mode::SSAO,view_mode::SSR,view_mode::Default}) {
            editor_viewport::SelectSceneViewMode(state.editor,mode); frame(); frame();
        }
        const auto checkPortalExtent = [&](float portalZ, bool reduced) {
            renderer.SetPortalPreview(glm::translate(glm::mat4(1), glm::vec3(0, 0, portalZ)), {0, 0, 4}, {0, 0, 0});
            frame(); frame();
            const auto& graph = renderer.GetFrameGraph();
            const auto pass = std::find_if(graph.passes.begin(), graph.passes.end(), [](const auto& item) {
                return item.name == "Portal A forward MRT";
            });
            const auto color = std::find_if(graph.textures.begin(), graph.textures.end(), [](const auto& texture) {
                return texture.name == "Portal A color";
            });
            Require(pass != graph.passes.end() && color != graph.textures.end(), "Visible portal did not render");
            const auto expectedWidth = reduced ? (graph.profileContext.width + 1) / 2 : graph.profileContext.width;
            const auto expectedHeight = reduced ? (graph.profileContext.height + 1) / 2 : graph.profileContext.height;
            Require(pass->viewportWidth == expectedWidth && pass->viewportHeight == expectedHeight &&
                color->desc.width == expectedWidth && color->desc.height == expectedHeight,
                "Portal viewport and color allocation must both match the aperture size");
            Require(glassCopies("Copy glass background") == 1 && glassCopies("Portal A / Copy glass background") == 1,
                "Forward glass must capture each visible view's resolved color exactly once");
            Require(readsGlass("Forward transparency (HDR)", "HDR screen-space composition") &&
                readsGlass("Portal A / Forward transparency (HDR)",
                    reduced ? "Glass background (half portal)" : "HDR screen-space composition"),
                "Refractive main or portal view sampled the wrong resolution");
            return color->image;
        };
        object.set<MaterialComponent>({original.materialIndex, clearGlass});
        const auto reducedPortalColor = checkPortalExtent(-16.0f, true);
        Require(checkPortalExtent(3.55f, false) != reducedPortalColor &&
            checkPortalExtent(-16.0f, true) == reducedPortalColor,
            "Portal resolution switches must reuse the previous matching target allocation");
        object.set<MaterialComponent>(original);
        frame();
        Require(!glassCopies("Copy glass background") && !glassCopies("Portal A / Copy glass background"),
            "Removing glass left unnecessary background transfers");
        std::cout << "PASS glass snapshot isolation, Deferred reuse, Forward MSAA and full/half portal targets\n";
        const auto nestedPortal = glm::translate(glm::mat4(1), glm::vec3(0, 0, 1)) *
            glm::rotate(glm::mat4(1), glm::pi<float>(), glm::vec3(0, 1, 0));
        const auto visiblePortal = glm::translate(glm::mat4(1), glm::vec3(0, 0, -1));
        const auto portalViewCount = [](const auto& graph) {
            return std::count_if(graph.passes.begin(), graph.passes.end(), [](const auto& pass) {
                return pass.name == "Portal A forward MRT" || pass.name == "Portal B forward MRT";
            });
        };
        renderer.SetPortalPreviewPair(visiblePortal * glm::scale(glm::mat4(1), glm::vec3(0.08f, 0.08f, 1.0f)),
            {0,0,4}, {0,0,0}, nestedPortal, {0,0,-4}, {0,0,0});
        frame(); frame();
        Require(portalViewCount(renderer.GetFrameGraph()) == 1,
            "A tiny linked aperture must show its first view without recording a recursive view");

        auto sharedSpot = scene.create_light_entity("Portal shared shadow test spot", LightType::Spot,
            {1.0f, 1.0f, 1.0f}, 3.0f, glm::translate(glm::mat4(1), glm::vec3(0, 0, 3)),
            10.0f, {0, 0, -1});
        auto portalSun = scene.create_light_entity("Portal shadow resolution test sun", LightType::Directional,
            {1.0f, 1.0f, 1.0f}, 2.0f, glm::mat4(1), 40.0f, {-0.4f, -1.0f, -0.2f});
        const auto farCasterTransform = glm::translate(glm::mat4(1), glm::vec3(0, 0, -120));
        auto farCaster = scene.get_world().entity("Portal far shadow cache caster")
            .set<LocalTransform>({farCasterTransform})
            .set<WorldTransform>({farCasterTransform})
            .set<MeshComponent>({index})
            .set<MaterialComponent>(object.get<MaterialComponent>())
            .set<EntityStatus>({true,false});
        const auto farPortal = glm::translate(glm::mat4(1), glm::vec3(0, 0, -16));
        renderer.SetPortalPreview(farPortal, {0,0,4}, {0,0,0});
        const auto expectFarShadowRefresh = [&](const char* message) {
            bool rendered = false;
            bool stored = false;
            for (int i = 0; i < 10; ++i) {
                frame();
                const auto& graph = renderer.GetFrameGraph();
                const auto hasPass = [&](const char* name) {
                    return std::any_of(graph.passes.begin(), graph.passes.end(), [&](const auto& pass) {
                        return pass.name == name;
                    });
                };
                for (const auto& pass : graph.passes) {
                    if (pass.name != "Portal A shadow layer 2") continue;
                    Require(pass.viewportWidth == kShadowMapResolution / 4 &&
                        pass.viewportHeight == kShadowMapResolution / 4,
                        "A small root portal must use the lowest directional shadow tier");
                    rendered = true;
                }
                if (rendered && hasPass("Portal A store far shadow")) stored = true;
                if (stored && hasPass("Portal A restore far shadow") && !hasPass("Portal A shadow layer 2")) return;
            }
            Require(false, message);
        };
        expectFarShadowRefresh("A stationary root portal did not store then restore its far cascade");
        for (const auto size : {1024u, 2048u, 4096u}) {
            const auto previousSettings = renderer.GetFrameGraph().profileContext.settings;
            state.render.shadowMapResolution = size;
            expectFarShadowRefresh("Changing shadow resolution did not invalidate the portal cache");
            const auto& graph = renderer.GetFrameGraph();
            Require(graph.profileContext.settings != previousSettings, "Profiling mixed different shadow resolutions");
            Require(std::count_if(graph.textures.begin(), graph.textures.end(), [&](const auto& target) {
                return target.name.starts_with("Shadow layer ") && target.desc.width == size && target.desc.height == size;
            }) == 4, "The four shadow layers must match the active setting");
            Require(std::count_if(graph.passes.begin(), graph.passes.end(), [&](const auto& pass) {
                return (pass.name.starts_with("Main shadow layer ") || pass.name == "Shared spotlight shadow") &&
                    pass.viewportWidth == size && pass.viewportHeight == size;
            }) == 4, "The main cascades and spotlight must fill the selected layers");
            Require(std::any_of(graph.textures.begin(), graph.textures.end(), [&](const auto& target) {
                return target.name == "Portal A far shadow cache" && target.desc.width == std::min(size, 2048u) &&
                    target.desc.height == target.desc.width;
            }), "Far shadow cache has an incorrect extent after changing shadow resolution");
        }
        std::cout << "PASS 4096 -> 1024 -> 2048 -> 4096 shadow layers, spotlight and portal cache refresh\n";
        renderer.SetPortalPreview(farPortal, {2,0,4}, {0,0,0});
        expectFarShadowRefresh("Changing the portal camera did not refresh its far cascade");
        auto changedSun = portalSun.get<LightComponent>();
        changedSun.direction = {0.2f, -1.0f, -0.6f};
        portalSun.set<LightComponent>(changedSun);
        expectFarShadowRefresh("Changing the directional light did not refresh the portal's far cascade");
        farCaster.set<LocalTransform>({glm::translate(farCasterTransform, glm::vec3(1, 0, 0))});
        expectFarShadowRefresh("Moving a caster inside the far cascade did not refresh the portal shadow");
        farCaster.destruct();
        std::cout << "PASS reduced root portal shadow tier, far cascade reuse and camera/light/caster invalidation\n";
        renderer.SetPortalPreviewPair(visiblePortal, {0,0,4}, {0,0,0}, nestedPortal, {0,0,-4}, {0,0,0});
        frame(); frame();
        const auto& portalGraph = renderer.GetFrameGraph();
        const auto portalPasses = portalViewCount(portalGraph);
        Require(portalPasses == 2, "A visible nested aperture should record exactly one additional view");
        const auto scratchColor = std::find_if(portalGraph.textures.begin(), portalGraph.textures.end(), [](const auto& texture) {
            return texture.name.find("scratch color") != std::string::npos && texture.firstUse != FrameGraph::Invalid;
        });
        Require(scratchColor != portalGraph.textures.end() &&
            scratchColor->desc.width == (portalGraph.profileContext.width + 1) / 2 &&
            scratchColor->desc.height == (portalGraph.profileContext.height + 1) / 2,
            "Recursive portal scratch color must be allocated at its active extent");
        Require(std::count_if(portalGraph.passes.begin(), portalGraph.passes.end(), [](const auto& pass) {
            return pass.name == "Shared spotlight shadow";
        }) == 1, "The recursive and main views must share a single spotlight shadow write");
        const auto spotlight = std::find_if(portalGraph.textures.begin(), portalGraph.textures.end(), [](const auto& texture) {
            return texture.name == "Shadow layer 3";
        });
        Require(spotlight != portalGraph.textures.end(), "Spotlight shadow layer is missing");
        const auto spotlightId = static_cast<FrameGraph::Id>(spotlight - portalGraph.textures.begin());
        const auto samplesSpotlight = [&](const auto& pass) {
            return std::any_of(pass.uses.begin(), pass.uses.end(), [&](const auto& use) {
                return use.texture == spotlightId && use.access == FrameGraph::Access::Sample;
            });
        };
        Require(std::count_if(portalGraph.passes.begin(), portalGraph.passes.end(), [&](const auto& pass) {
            return (pass.name == "Portal A forward MRT" || pass.name == "Portal B forward MRT") && samplesSpotlight(pass);
        }) == portalPasses, "A portal view did not sample the shared spotlight shadow");
        // The view rendered first is the recursive scratch view. Its endpoint can
        // be the same as the root, so identify it by the capture order.
        const auto firstPortalView = std::find_if(portalGraph.passes.begin(), portalGraph.passes.end(), [](const auto& pass) {
            return pass.name == "Portal A forward MRT" || pass.name == "Portal B forward MRT";
        });
        Require(std::count_if(portalGraph.passes.begin(), firstPortalView, [](const auto& pass) {
            return pass.category == "Shadow" && pass.name.starts_with("Portal ") &&
                pass.viewportWidth <= kShadowMapResolution / 2 && pass.viewportHeight <= kShadowMapResolution / 2;
        }) == 3, "The nested portal must use three lower-resolution directional cascades");
        Require(std::any_of(firstPortalView, portalGraph.passes.end(), [](const auto& pass) {
            return pass.name.starts_with("Portal ") &&
                (pass.name.ends_with(" shadow layer 2") || pass.name.ends_with(" restore far shadow"));
        }), "The primary portal must render or restore its far cascade");
        Require(std::count_if(portalGraph.passes.begin(), portalGraph.passes.end(), [](const auto& pass) {
            return pass.category == "Shadow" && pass.name.starts_with("Main ") &&
                pass.viewportWidth == kShadowMapResolution && pass.viewportHeight == kShadowMapResolution;
        }) == 3, "The main view must keep its full-resolution directional cascades");
        state.render.shadowMapResolution = 1024;
        frame(); frame();
        const auto& reduced = renderer.GetFrameGraph();
        Require(portalViewCount(reduced) == 2 && std::all_of(reduced.passes.begin(), reduced.passes.end(), [](const auto& pass) {
            return pass.category != "Shadow" || (pass.viewportWidth == 1024 && pass.viewportHeight == 1024);
        }), "Recursive portal shadows must respect a reduced physical layer size");
        state.render.shadowMapResolution = kDefaultShadowMapResolution;
        renderer.DisablePortalPreview();
        const auto mainShadowWrites = [&]() {
            frame();
            const auto& graph = renderer.GetFrameGraph();
            return std::count_if(graph.passes.begin(), graph.passes.end(), [](const auto& pass) {
                return pass.name.starts_with("Main shadow layer ");
            });
        };
        Require(mainShadowWrites() == 3, "Replacing the shadow image must regenerate all main layers");
        Require(mainShadowWrites() == 0, "TAA jitter invalidated stationary directional shadows");
        const auto& cachedGraph = renderer.GetFrameGraph();
        Require(std::count_if(cachedGraph.textures.begin(), cachedGraph.textures.end(), [](const auto& texture) {
            return texture.name.starts_with("Shadow layer ") && texture.desc.importedContents;
        }) == 3, "Cached cascades must be imported independently of the spotlight");
        const auto originalPose = object.get<LocalTransform>();
        object.set<LocalTransform>({glm::translate(glm::mat4(1), glm::vec3(0.5f, 0, 0))});
        const auto changedLayers = mainShadowWrites();
        Require(changedLayers > 0 && changedLayers < 3 && mainShadowWrites() == 0,
            "Moving a nearby caster should only refresh the affected cascades");
        object.set<LocalTransform>(originalPose);
        Require(mainShadowWrites() > 0, "Restoring a rigid caster must refresh its shadow");
        const auto originalStatus = object.get<EntityStatus>();
        object.set<EntityStatus>({false, false});
        Require(mainShadowWrites() > 0 && mainShadowWrites() == 0, "Hiding the last caster left a stale shadow");
        object.set<EntityStatus>(originalStatus);
        Require(mainShadowWrites() > 0, "A restored caster was missing from the cache");
        Require(state.editor.sceneCamera.SetFreeTransform(glm::translate(glm::mat4(1), glm::vec3(2,0,4))),
            "Cannot move shadow test camera");
        Require(mainShadowWrites() == 3 && mainShadowWrites() == 0, "Camera change did not refresh the shadow cache");
        changedSun.direction = {0.8f, -1.0f, 0.2f};
        portalSun.set<LightComponent>(changedSun);
        Require(mainShadowWrites() == 3 && mainShadowWrites() == 0, "Sun change did not refresh the shadow cache");
        changedSun.castsShadows = false;
        portalSun.set<LightComponent>(changedSun);
        Require(mainShadowWrites() == 0, "Disabled shadows must have no main depth passes");
        changedSun.castsShadows = true;
        portalSun.set<LightComponent>(changedSun);
        Require(mainShadowWrites() == 3, "Restoring shadows reused discarded layer contents");
        Require(state.editor.sceneCamera.SetFreeTransform(glm::translate(glm::mat4(1), glm::vec3(0,0,4))),
            "Cannot restore shadow test camera");
        frame(); frame();
        renderer.SetPortalPreviewPair(visiblePortal, {0,0,4}, {0,0,0}, nestedPortal, {0,0,-4}, {0,0,0});
        Require(mainShadowWrites() == 3, "A portal overwrote the cached main layers without regenerating them");
        std::cout << "PASS main shadow reuse, TAA, image, caster, camera, light and portal invalidation\n";
        sharedSpot.destruct();
        portalSun.destruct();
        state.camera.RequestFree();
        Require(state.camera.SetFreeTransform(glm::translate(glm::mat4(1),glm::vec3(0,0,4))), "Cannot position Game camera");
        state.editor.focusGameViewport = true;
        for (int i = 0; i < 8; ++i) frame();
        Require(renderer.GetFrameGraph().view.starts_with("Game viewport"), "Game route was not captured before inspection");
        const auto gameWidth = renderer.GetFrameGraph().profileContext.width;
        const auto gameHeight = renderer.GetFrameGraph().profileContext.height;
        auto* gameWindow = ImGui::FindWindowByName(editor_layout::kGameViewport);
        Require(gameWindow && gameWindow->DockId, "Game viewport has no dock node");
        ImGui::DockBuilderDockWindow("Frame Graph###FrameGraph", gameWindow->DockId);
        ImGui::SetWindowFocus("Frame Graph###FrameGraph"); frame(); frame();
        Require(!state.editor.isSceneViewportVisible && !state.editor.isGameViewportVisible,
            "Graph inspection did not hide the viewport peer tabs");
        Require(renderer.GetFrameGraph().view.starts_with("Game viewport"), "Graph inspection switched the capture to Scene camera");
        Require(renderer.GetFrameGraph().profileContext.width == gameWidth &&
            renderer.GetFrameGraph().profileContext.height == gameHeight,
            "Graph inspection discarded the hidden viewport's last valid size");
        Require(std::any_of(renderer.GetFrameGraph().passes.begin(), renderer.GetFrameGraph().passes.end(), [](const auto& pass) {
            return pass.name == "Portal A forward MRT" || pass.name == "Portal B forward MRT";
        }), "Game Portal passes disappeared while inspecting their graph");
        state.editor.focusSceneViewport = true; frame(); frame();
        Require(state.editor.sceneCamera.SetFreeTransform(glm::translate(glm::mat4(1),glm::vec3(1000,0,4))), "Cannot move Scene camera off portals");
        frame(); frame();
        const auto& culledGraph = renderer.GetFrameGraph();
        Require(culledGraph.branches.size() == 2 && culledGraph.branches[0].state == FrameGraph::BranchState::Culled &&
            culledGraph.branches[1].state == FrameGraph::BranchState::Culled, "Culled Portal branches have no explanation");
        editor_viewport::SelectSceneViewMode(state.editor, view_mode::Normals); frame(); frame();
        Require(renderer.GetFrameGraph().branches[0].state == FrameGraph::BranchState::DiagnosticView,
            "Diagnostic Portal suppression has no explanation");
        editor_viewport::SelectSceneViewMode(state.editor, view_mode::Default);
        Require(state.editor.sceneCamera.SetFreeTransform(glm::translate(glm::mat4(1),glm::vec3(0,0,4))), "Cannot restore Scene camera");
        renderer.DisablePortalPreview();
        frame(); frame();
        Require(renderer.GetFrameGraph().branches[0].state == FrameGraph::BranchState::NotConfigured,
            "Inactive Portal branches have no explanation");
        glfwSetWindowSize(renderer.GetGLFWWindow(),800,600); glfwPollEvents(); frame(); frame(); frame();
        Require(state.editor.sceneCamera.SetFreeTransform(glm::translate(glm::mat4(1),glm::vec3(0,0,20))),"Cannot cut scene camera"); frame(); frame();
        state.render.msaaSamples=1; state.render.taaEnabled=false; frame(); frame();
        const auto forwardPreference = SelectMsaaSamples(4, state.capabilities.msaaSampleCounts);
        state.render.msaaSamples = forwardPreference;
        Require(state.editor.sceneCamera.SetFreeTransform(glm::translate(glm::mat4(1),glm::vec3(0,0,4))), "Cannot restore camera for Deferred");
        for (int iteration = 0; iteration < 3; ++iteration) {
            state.render.path = RenderPath::Deferred; frame(); frame(); frame();
            Require(hasDeferred(), "Deferred path did not record its lighting pass");
            Require(state.capabilities.activeMsaaSamples == 1 && state.render.msaaSamples == forwardPreference,
                "Deferred changed the retained Forward MSAA preference");
            Require(std::count_if(renderer.GetFrameGraph().textures.begin(), renderer.GetFrameGraph().textures.end(),
                [](const auto& target) { return target.name.starts_with("G-buffer") && target.firstUse != FrameGraph::Invalid; }) == 3,
                "Deferred material G-buffer targets were not consumed");
            const auto& graph = renderer.GetFrameGraph();
            const auto geometry = std::find_if(graph.passes.begin(), graph.passes.end(),
                [](const auto& pass) { return pass.name == "G-buffer (opaque / skinned)"; });
            const auto lighting = std::find_if(graph.passes.begin(), graph.passes.end(),
                [](const auto& pass) { return pass.name == "Deferred lighting (PBR / shadows / IBL)"; });
            Require(geometry != graph.passes.end() && geometry->uses.size() == 5, "G-buffer pass lost an attachment");
            for (const auto& output : geometry->uses)
                Require(output.output != FrameGraph::Invalid && std::any_of(lighting->uses.begin(), lighting->uses.end(),
                    [&](const auto& input) { return input.texture == output.texture && input.access == FrameGraph::Access::Sample && input.input == output.output; }),
                    "Lighting did not consume the geometry pass's attachment contents");
            state.render.path = RenderPath::Forward; frame(); frame();
            Require(!hasDeferred() && state.capabilities.activeMsaaSamples == forwardPreference, "Forward path / MSAA was not restored");
        }
        state.render.path = RenderPath::Deferred;
        state.render.taaEnabled = true; frame(); frame();
        auto passIndex = [&](const char* name) {
            const auto& passes = renderer.GetFrameGraph().passes;
            const auto found = std::find_if(passes.begin(),passes.end(),[&](const auto& pass){ return pass.name == name; });
            Require(found != passes.end(), name);
            return size_t(found-passes.begin());
        };
        const auto graphTexture = [&](const char* name) {
            const auto& textures = renderer.GetFrameGraph().textures;
            const auto texture = std::find_if(textures.begin(), textures.end(), [&](const auto& item) { return item.name == name; });
            Require(texture != textures.end(), name);
            return *texture;
        };
        const auto checkDockedExtent = [&]() {
            const auto viewport = graphTexture("Viewport output");
            const auto swapchain = graphTexture("Swapchain");
            const auto depth = graphTexture("Scene depth");
            const auto history = graphTexture("TAA history A");
            int framebufferWidth, framebufferHeight;
            glfwGetFramebufferSize(renderer.GetGLFWWindow(), &framebufferWidth, &framebufferHeight);
            Require(swapchain.desc.width == framebufferWidth && swapchain.desc.height == framebufferHeight,
                "Editor swapchain must retain the full framebuffer extent");
            Require(viewport.desc.width < swapchain.desc.width && viewport.desc.height < swapchain.desc.height,
                "Docked viewport targets must be smaller than the swapchain");
            const auto& profile = renderer.GetFrameGraph().profileContext;
            Require(viewport.desc.width == profile.width && viewport.desc.height == profile.height &&
                depth.desc.width == viewport.desc.width && depth.desc.height == viewport.desc.height &&
                history.desc.width == viewport.desc.width && history.desc.height == viewport.desc.height,
                "Docked output, depth, TAA history and profile must use the same native extent");
            return viewport;
        };
        const auto samplesGiHistory = [&]() {
            const auto& graph = renderer.GetFrameGraph();
            const auto& gi = graph.passes[passIndex("SSGI temporal resolve")];
            return std::any_of(gi.uses.begin(), gi.uses.end(), [&](const auto& use) {
                return use.access == FrameGraph::Access::Sample && graph.textures[use.texture].name.starts_with("SSGI history guide");
            });
        };
        const auto previousGi = state.render.ssgi;
        state.render.ssgi.enabled = true;
        const glm::vec3 pickCenter(-0.46f, 0.29f, 1.25f);
        constexpr float pickRadius = 0.08f;
        const auto pickBody = physics.create_sphere_body(pickCenter, pickRadius);
        const auto pickTransform = glm::translate(glm::mat4(1), pickCenter) * glm::scale(glm::mat4(1), glm::vec3(pickRadius));
        auto pickEntity = scene.create_dynamic_entity("Dock resize pick target", index, object.get<MaterialComponent>().materialIndex,
            pickTransform, pickBody.GetIndexAndSequenceNumber());
        EditorSceneAdapter picker(&scene);
        const auto checkDockedPick = [&]() {
            const auto& camera = state.editor.sceneCamera.State();
            const auto logical = EngineUi::GetSceneViewportSize();
            const auto pixels = editor_viewport::CanvasPixelSize(logical, ImGui::GetIO().DisplayFramebufferScale);
            const auto projection = editor_viewport::CanvasProjection(camera, pixels);
            const glm::vec4 clip = projection * glm::inverse(camera.camera2world) * glm::vec4(pickCenter, 1.0f);
            const glm::vec2 ndc = glm::vec2(clip) / clip.w;
            const glm::vec2 click((ndc.x + 1.0f) * 0.5f * logical.x, (1.0f - ndc.y) * 0.5f * logical.y);
            Require(picker.Pick(click.x, click.y, logical.x, logical.y, camera.camera2world, projection).id() == pickEntity.id(),
                "Docked projection and picking disagreed at the resized viewport's off-center object");
        };
        for (int i = 0; i < 8; ++i) frame();
        const auto dockedBefore = checkDockedExtent();
        checkDockedPick();
        Require(samplesGiHistory(), "Steady docked view did not warm up SSGI history");
        auto* sceneWindow = ImGui::FindWindowByName(editor_layout::kSceneViewport);
        Require(sceneWindow && sceneWindow->DockNode, "The Scene viewport did not dock");
        auto* center = sceneWindow->DockNode;
        while (center->ParentNode && center->ParentNode->SplitAxis != ImGuiAxis_X) center = center->ParentNode;
        Require(center->ParentNode, "The editor docking layout has no vertical divider");
        auto* split = center->ParentNode;
        auto* sibling = split->ChildNodes[split->ChildNodes[0] == center ? 1 : 0];
        const float originalDivider = sibling->SizeRef.x;
        const auto initializedMainHistory = [&]() {
            const auto& passes = renderer.GetFrameGraph().passes;
            return std::any_of(passes.begin(), passes.end(), [](const auto& pass) { return pass.name == "Initialize TAA history A"; });
        };
        sibling->SizeRef.x = originalDivider + 101.0f;
        frame();
        Require(checkDockedExtent().image == dockedBefore.image, "One divider sample caused a scene reallocation");
        bool sawResizeHistoryReset = false;
        for (int i = 0; i < 10; ++i) {
            frame();
            if (initializedMainHistory()) {
                Require(!samplesGiHistory(), "SSGI reused history from the old dock extent");
                sawResizeHistoryReset = true;
            }
        }
        const auto dockedAfter = checkDockedExtent();
        checkDockedPick();
        Require(dockedAfter.desc.width < dockedBefore.desc.width && sawResizeHistoryReset,
            "A settled divider resize must resize native scene targets and initialize TAA at the new extent");
        // Widen a gutter by one logical pixel in the direction that stays in the active bucket.
        const auto pane = EngineUi::GetSceneViewportSize();
        int logicalWidth, pixelWidth;
        glfwGetWindowSize(renderer.GetGLFWWindow(), &logicalWidth, nullptr);
        glfwGetFramebufferSize(renderer.GetGLFWWindow(), &pixelWidth, nullptr);
        const float paneWidthPixels = pane.x * float(pixelWidth) / float(logicalWidth);
        sibling->SizeRef.x += dockedAfter.desc.width - paneWidthPixels >= 2.0f ? -1.0f : 1.0f;
        for (int i = 0; i < 8; ++i) {
            frame();
            Require(checkDockedExtent().image == dockedAfter.image && !initializedMainHistory() && samplesGiHistory(),
                "A divider movement within the active bucket must retain output and temporal history");
        }
        sibling->SizeRef.x = originalDivider;
        for (int i = 0; i < 8; ++i) frame();
        Require(checkDockedExtent().desc.width == dockedBefore.desc.width, "Returning the divider did not restore its native extent");
        pickEntity.destruct();
        physics.get_body_interface().RemoveBody(pickBody);
        physics.get_body_interface().DestroyBody(pickBody);
        state.render.ssgi = previousGi;
        frame(); frame();
        std::cout << "PASS docked Scene " << dockedBefore.desc.width << 'x' << dockedBefore.desc.height
            << " to " << dockedAfter.desc.width << 'x' << dockedAfter.desc.height
            << ", full-size UI swapchain and tiered TAA reallocation\n";
        auto checkHalfAo = [&](bool gtao = false) {
            const auto& graph = renderer.GetFrameGraph();
            const auto trace = passIndex(gtao ? "GTAO (half resolution)" : "SSAO (half resolution)");
            const auto resolve = passIndex(gtao ? "GTAO depth-aware upsample" : "SSAO depth-aware upsample");
            Require(trace < resolve, "AO must compute half-resolution occlusion before upsampling");
            const auto& outputs = graph.passes[trace].uses;
            const auto raw = std::find_if(outputs.begin(), outputs.end(), [&](const auto& use) {
                return use.access == FrameGraph::Access::Color &&
                    graph.textures[use.texture].name == "SSAO half-resolution occlusion";
            });
            Require(raw != outputs.end() && raw->output != FrameGraph::Invalid, "Missing AO trace target");
            const auto& uses = graph.passes[resolve].uses;
            Require(std::any_of(uses.begin(), uses.end(), [&](const auto& use) {
                return use.access == FrameGraph::Access::Sample && use.texture == raw->texture && use.input == raw->output;
            }), "AO upsample did not use this frame's half-resolution result");
            const auto output = std::find_if(uses.begin(), uses.end(), [&](const auto& use) {
                return use.access == FrameGraph::Access::Color && graph.textures[use.texture].name == "SSAO occlusion";
            });
            Require(output != uses.end() && output->output != FrameGraph::Invalid, "Missing resolved AO target");
            const auto& half = graph.textures[raw->texture].desc;
            const auto& full = graph.textures[output->texture].desc;
            Require(half.width == (full.width + 1) / 2 && half.height == (full.height + 1) / 2,
                "AO trace did not round up the half-resolution extent");
        };
        struct BloomHistory {
            uint64_t readImage = 0;
            uint64_t writeImage = 0;
        };
        auto checkBloom = [&](bool enabled, bool temporal = false) {
            const auto& graph = renderer.GetFrameGraph();
            const auto resolve = std::find_if(graph.passes.begin(), graph.passes.end(), [](const auto& pass) {
                return pass.name == "Bloom temporal resolve";
            });
            Require((resolve != graph.passes.end()) == temporal, "Bloom temporal pass did not match the active anti-aliasing path");
            if (!enabled) {
                Require(std::none_of(graph.passes.begin(), graph.passes.end(), [](const auto& pass) {
                    return pass.name.starts_with("Bloom ");
                }), "Disabled Bloom recorded filter passes");
                return BloomHistory{};
            }
            const auto prefilter = passIndex("Bloom prefilter");
            const auto downsample = passIndex("Bloom downsample 2");
            const auto upsample = passIndex("Bloom upsample 1");
            const auto composite = passIndex("Composite / tone mapping");
            Require(prefilter < downsample && downsample < upsample && upsample < composite, "Bloom stages ran out of order");
            const auto& prefilterPass = graph.passes[prefilter];
            const auto source = std::find_if(prefilterPass.uses.begin(), prefilterPass.uses.end(), [&](const auto& use) {
                return use.access == FrameGraph::Access::Sample && graph.textures[use.texture].name == "Scene color";
            });
            Require(source != prefilterPass.uses.end(), "Bloom did not sample the scene HDR input");
            const auto& sourceSize = graph.textures[source->texture].desc;
            const auto reads = [](const auto& pass, const auto& output) {
                return std::any_of(pass.uses.begin(), pass.uses.end(), [&](const auto& use) {
                    return use.texture == output.texture && use.access == FrameGraph::Access::Sample &&
                        use.input == output.output && use.input != FrameGraph::Invalid;
                });
            };
            const auto raw = std::find_if(prefilterPass.uses.begin(), prefilterPass.uses.end(), [](const auto& use) {
                return use.access == FrameGraph::Access::Color;
            });
            Require(raw != prefilterPass.uses.end(), "Bloom prefilter lost its color target");
            const auto& rawSize = graph.textures[raw->texture].desc;
            Require(rawSize.width == (sourceSize.width + 1) / 2 && rawSize.height == (sourceSize.height + 1) / 2,
                "Bloom prefilter did not allocate a rounded-up half-resolution output");

            BloomHistory history;
            const FrameGraph::Use* firstLevel = &*raw;
            if (temporal) {
                const auto resolveIndex = size_t(resolve - graph.passes.begin());
                Require(prefilter < resolveIndex && resolveIndex < downsample && reads(*resolve, *raw),
                    "Bloom must resolve the current prefilter output before reconstructing the pyramid");
                const auto motionName = state.render.superResolution == SuperResolution::Dlaa
                    ? "DLAA motion vectors (pixels)" : "DLSS motion vectors (pixels)";
                for (const char* name : {"Scene depth", motionName}) {
                    const auto sample = std::find_if(resolve->uses.begin(), resolve->uses.end(), [&](const auto& use) {
                        const auto& texture = graph.textures[use.texture];
                        return use.access == FrameGraph::Access::Sample && use.input != FrameGraph::Invalid &&
                            texture.name == name && texture.desc.width == sourceSize.width && texture.desc.height == sourceSize.height;
                    });
                    Require(sample != resolve->uses.end(), "Bloom lost input-resolution depth or pixel-space motion");
                }
                const auto filtered = std::find_if(resolve->uses.begin(), resolve->uses.end(), [](const auto& use) {
                    return use.access == FrameGraph::Access::Color;
                });
                Require(filtered != resolve->uses.end() && filtered->texture != raw->texture,
                    "Bloom did not write a separate history target");
                const auto& filteredTexture = graph.textures[filtered->texture];
                Require(filteredTexture.desc.width == rawSize.width && filteredTexture.desc.height == rawSize.height,
                    "Bloom history was not half the scene resolution");
                history.writeImage = filteredTexture.image;
                firstLevel = &*filtered;
                for (const auto& use : resolve->uses) {
                    if (use.access != FrameGraph::Access::Sample || use.input == FrameGraph::Invalid) continue;
                    const auto& prior = graph.textures[use.texture];
                    const auto& version = graph.versions[use.input];
                    if (version.producer != FrameGraph::Invalid || !prior.desc.importedContents ||
                        prior.desc.width != rawSize.width || prior.desc.height != rawSize.height) continue;
                    Require(history.readImage == 0 && prior.image != history.writeImage,
                        "Bloom read multiple histories or sampled the history it was writing");
                    history.readImage = prior.image;
                }
            }
            Require(reads(graph.passes[downsample], *firstLevel) && reads(graph.passes[upsample], *firstLevel),
                "Bloom pyramid did not reconstruct from the frame's level zero");
            const auto& output = graph.passes[upsample].uses.back();
            const auto& target = graph.textures[output.texture].desc;
            Require(target.width == rawSize.width && target.height == rawSize.height,
                "Bloom did not allocate a rounded-up half-resolution output from its HDR source");
            Require(reads(graph.passes[composite], output), "The composite did not read the reconstructed Bloom image");
            return history;
        };
        auto checkHdr = [&](bool bloom = true) {
            const std::vector<const char*> order{"G-buffer (opaque / skinned)","Deferred lighting (PBR / shadows / IBL)",
                "Deferred HDR effects (SSR / SSAO)","Forward transparency (HDR)","TAA history resolve","TAA write HDR color",
                "Composite / tone mapping","Particles / debug overlays","Camera effects / viewport output"};
            size_t previous=0;
            for(size_t i=0;i<order.size();++i){const auto next=passIndex(order[i]);Require(i==0||next>previous,"Deferred HDR composition order is incorrect");previous=next;}
            checkBloom(bloom);
            if (bloom) Require(passIndex("TAA write HDR color") < passIndex("Bloom prefilter"), "Bloom did not use resolved HDR");
            const auto& graph=renderer.GetFrameGraph();
            const auto& alpha=graph.passes[passIndex("Forward transparency (HDR)")];
            Require(std::count_if(alpha.uses.begin(),alpha.uses.end(),[](const auto& use){return use.access==FrameGraph::Access::DepthRead;})==1,
                "Transparency must read opaque depth without overwriting it");
            for(const auto& use:alpha.uses) Require(graph.textures[use.texture].name!="Normals + roughness", "Transparency overwrote opaque normals");
            const auto& taa=graph.passes[passIndex("TAA history resolve")];
            Require(std::any_of(taa.uses.begin(),taa.uses.end(),[&](const auto& use){return graph.textures[use.texture].name=="Temporal reactive mask"&&use.access==FrameGraph::Access::Sample;}),
                "HDR TAA did not sample transparent/portal reactivity");
        };
        checkHdr();
        auto checkManualExposure = [&]() {
            const auto& passes = renderer.GetFrameGraph().passes;
            Require(std::none_of(passes.begin(), passes.end(), [](const auto& pass) {
                return pass.name.starts_with("Eye adaptation ");
            }), "Manual or diagnostic exposure recorded metering commands");
            const auto& exposure = state.renderStats.eyeAdaptation;
            Require(!exposure.hasMeasurement && exposure.exposure == state.render.bloomExposure,
                "Manual exposure did not bypass the eye adaptation history");
        };
        checkManualExposure();
        state.render.eyeAdaptation.enabled = true;
        state.render.eyeAdaptation.minEv = state.render.eyeAdaptation.maxEv = 1.0f;
        frame();
        Require(!state.renderStats.eyeAdaptation.hasMeasurement, "Auto exposure consumed a stale frame-slot sample");
        for (int i = 0; i < 6; ++i) frame();
        const auto& eye = state.renderStats.eyeAdaptation;
        Require(eye.hasMeasurement && std::isfinite(eye.sceneLuminance) && eye.sceneLuminance > 0.0f &&
            std::abs(eye.exposure - state.render.bloomExposure * 2.0f) < 0.001f, "Eye adaptation did not use completed HDR metering and its EV bounds");
        Require(passIndex("TAA write HDR color") < passIndex("Eye adaptation metering") &&
            passIndex("Eye adaptation metering") < passIndex("Eye adaptation readback") &&
            passIndex("Eye adaptation readback") < passIndex("Bloom prefilter"), "Eye adaptation did not sample unexposed, resolved HDR");
        state.render.eyeAdaptation = {};
        frame(); frame(); checkManualExposure();
        std::cout << "PASS eye adaptation async readback, EV range, HDR order and manual bypass\n";
        const auto makeVolumetricSun = [&]() {
            return scene.create_light_entity("MainSun", LightType::Directional, {1.0f, 0.85f, 0.7f}, 2.0f,
                glm::mat4(1), 0.0f, {0.3f, -1.0f, -0.4f});
        };
        const auto checkVolumetric = [&](bool enabled, int directionalLayers = 3, bool spotShadow = false) {
            const auto& graph = renderer.GetFrameGraph();
            const auto integrations = std::count_if(graph.passes.begin(), graph.passes.end(), [](const auto& pass) {
                return pass.name == "Volumetric lighting integration";
            });
            Require(integrations == (enabled ? 1 : 0), "Volumetric lighting must record once for an enabled main view");
            if (!enabled) return;
            const auto integrate = passIndex("Volumetric lighting integration");
            Require(passIndex("Copy HDR effects to scene") < integrate &&
                integrate < passIndex("Volumetric lighting composite") &&
                passIndex("Volumetric lighting composite") < passIndex("Copy volumetric lighting to scene") &&
                passIndex("Copy volumetric lighting to scene") < passIndex("Forward transparency (HDR)"),
                "Volumetric lighting did not compose before HDR transparency");
            const auto& pass = graph.passes[integrate];
            const auto dimensions = [&](const char* name) -> const FrameGraph::TextureDesc& {
                const auto resource = std::find_if(pass.uses.begin(), pass.uses.end(), [&](const auto& use) {
                    return graph.textures[use.texture].name == name;
                });
                Require(resource != pass.uses.end(), name);
                return graph.textures[resource->texture].desc;
            };
            const auto& native = dimensions("Scene depth");
            const auto& half = dimensions("Volumetric scattering and ray depth");
            Require(half.width == (native.width + 1) / 2 && half.height == (native.height + 1) / 2,
                "Volumetric lighting did not use the rounded-up native half extent");
            const auto samplesShadow = [&](const std::string& name) {
                return std::any_of(pass.uses.begin(), pass.uses.end(), [&](const auto& use) {
                    return graph.textures[use.texture].name == name && use.access == FrameGraph::Access::Sample;
                });
            };
            for (int layer = 0; layer < 3; ++layer)
                Require(samplesShadow("Shadow layer " + std::to_string(layer)) == (layer < directionalLayers),
                    "Volumetric integration selected the wrong directional shadow layers");
            Require(samplesShadow("Shadow layer 3") == spotShadow, "Volumetric integration selected the wrong spotlight shadow layer");
        };
        checkVolumetric(false);
        state.render.volumetricLighting.enabled = true;
        frame(); frame(); checkVolumetric(false);
        auto volumeSpot = scene.create_light_entity("Volumetric test spot", LightType::Spot, {0.7f, 0.85f, 1.0f}, 4.0f,
            glm::translate(glm::mat4(1), glm::vec3(0, 0, 3)), 8.0f, {0, 0, -1});
        frame(); frame(); checkVolumetric(true, 0, true);
        auto spotSettings = volumeSpot.get<LightComponent>();
        spotSettings.castsShadows = false;
        volumeSpot.set<LightComponent>(spotSettings);
        // Wait for the completed Frame Graph snapshots to reflect the new texture uses.
        for (int i = 0; i < 8; ++i) frame();
        checkVolumetric(true, 0);
        auto volumeSun = makeVolumetricSun();
        spotSettings.castsShadows = true;
        volumeSpot.set<LightComponent>(spotSettings);
        frame(); frame(); checkVolumetric(true, 3, true);
        volumeSpot.destruct();
        frame(); frame(); checkVolumetric(true);
        Require(passIndex("Copy volumetric lighting to scene") < passIndex("TAA history resolve"),
            "Volumetric lighting ran after HDR TAA");
        Require(state.editor.sceneCamera.SetFreeTransform(glm::translate(glm::mat4(1), glm::vec3(0, 0, 4))),
            "Cannot position the volume test camera");
        const auto volumeExit = glm::translate(glm::mat4(1), glm::vec3(60, 0, 0)) *
            glm::rotate(glm::mat4(1), glm::pi<float>(), glm::vec3(0, 1, 0));
        const auto setVolumePortal = [&](float z) {
            renderer.SetPortalPreviewPair(glm::translate(glm::mat4(1), glm::vec3(0, 0, z)),
                {0,0,4}, {0,0,0}, volumeExit, {60,0,-4}, {60,0,0});
            frame(); frame();
        };
        const auto countPortalVolumes = [&] {
            const auto& graph = renderer.GetFrameGraph();
            return std::count_if(graph.passes.begin(), graph.passes.end(), [](const auto& pass) {
                return pass.name.starts_with("Portal ") && pass.name.ends_with("Volumetric lighting integration");
            });
        };
        setVolumePortal(-16.0f);
        passIndex("Portal A forward MRT");
        Require(countPortalVolumes() == 0, "A small distant aperture spends no portal volume budget");
        setVolumePortal(3.55f);
        Require(countPortalVolumes() == 1, "Only the visible primary portal gets low-resolution volume");
        const auto portalIntegration = passIndex("Portal A / Volumetric lighting integration");
        Require(passIndex("Portal A forward MRT") < portalIntegration &&
            portalIntegration < passIndex("Portal A / Volumetric lighting blend") &&
            passIndex("Portal A / Volumetric lighting blend") < passIndex("Portal A / TAA history resolve") &&
            passIndex("Portal A / TAA history resolve") < passIndex("Bloom prefilter"),
            "Portal volume must compose in HDR before history and shared Bloom");
        const auto& portalVolumeGraph = renderer.GetFrameGraph();
        const auto& portalVolume = portalVolumeGraph.passes[portalIntegration];
        const auto& portalRaster = portalVolumeGraph.passes[passIndex("Portal A forward MRT")];
        Require(portalVolume.viewportWidth == (portalRaster.viewportWidth + 3) / 4 &&
            portalVolume.viewportHeight == (portalRaster.viewportHeight + 3) / 4,
            "Portal scattering must use the rounded-up quarter extent");
        renderer.DisablePortalPreview();
        frame(); frame();
        Require(countPortalVolumes() == 0, "Closed portals must stop integrating volume");
        glfwSetWindowSize(renderer.GetGLFWWindow(),847,575); glfwPollEvents(); frame(); frame(); frame();
        checkVolumetric(true);
        state.render.ssgi.enabled = true;
        frame(); frame(); checkVolumetric(true);
        state.render.ssgi.indirectOnly = true;
        frame(); frame(); checkVolumetric(false);
        state.render.ssgi = {};
        editor_viewport::SelectSceneViewMode(state.editor, view_mode::Normals); frame(); frame(); checkVolumetric(false);
        editor_viewport::SelectSceneViewMode(state.editor, view_mode::Default);
        state.render.path = RenderPath::Forward; frame(); frame(); checkVolumetric(false);
        state.render.path = RenderPath::Deferred;
        state.render.volumetricLighting = {};
        volumeSun.destruct();
        frame(); frame(); checkVolumetric(false);
        std::cout << "PASS main-view volumetric lighting, spotlight-only and mixed shadow layers, HDR/TAA order, odd resize and view gates\n";
        const auto checkSsrHierarchy = [&]() {
            const auto& graph = renderer.GetFrameGraph();
            const auto trace = passIndex("SSR");
            const auto depth = graphTexture("Scene depth");
            constexpr auto count = SsrDepthHierarchy::kLevelCount;
            const uint32_t coarsest = SsrDepthHierarchy::kBaseTileSize << (count - 1);
            for (uint32_t level = 0; level < count; ++level) {
                const auto tile = std::to_string(SsrDepthHierarchy::kBaseTileSize << level) + " px";
                const auto reduce = passIndex(("SSR depth hierarchy / " + tile).c_str());
                const auto rangeName = "SSR depth range " + tile;
                const auto& pass = graph.passes[reduce];
                const auto range = graphTexture(rangeName.c_str());
                const auto binsPerCoarsest = 1u << (count - 1 - level);
                const auto bins = [&](uint32_t extent) { return (extent + coarsest - 1) / coarsest * binsPerCoarsest; };
                Require(reduce < trace && range.desc.width == bins(depth.desc.width) && range.desc.height == bins(depth.desc.height) &&
                    range.desc.width == pass.viewportWidth && range.desc.height == pass.viewportHeight,
                    "SSR range levels must cover the native viewport with aligned tiles");
                Require(std::any_of(graph.passes[trace].uses.begin(), graph.passes[trace].uses.end(), [&](const auto& use) {
                    return use.access == FrameGraph::Access::Sample && graph.textures[use.texture].name == rangeName;
                }), "SSR trace did not consume a recorded hierarchy level");
            }
        };
        for (bool effects : {false, true}) {
            state.render.ssrEnabled=effects; state.render.ssaoEnabled=effects;
            state.render.bloomEnabled=effects; state.render.toneMapping.acesEnabled=effects;
            transparent.set<LocalTransform>({glm::translate(glm::mat4(1),glm::vec3(effects?.6f:-.6f,0,1))});
            frame(); frame(); checkHdr(effects);
            passIndex(effects?"SSR":"SSR clear (disabled)");
            if (effects) {
                checkSsrHierarchy();
                checkHalfAo();
                const auto& graph = renderer.GetFrameGraph();
                const auto& pass = graph.passes[passIndex("SSR")];
                const auto materialReads = std::count_if(pass.uses.begin(), pass.uses.end(), [&](const auto& use) {
                    return use.access == FrameGraph::Access::Sample && graph.textures[use.texture].name.starts_with("G-buffer");
                });
                Require(materialReads == 3, "Deferred SSR did not read the receiver's material buffers");
            } else {
                passIndex("SSAO clear (disabled)");
                const auto& passes = renderer.GetFrameGraph().passes;
                Require(std::none_of(passes.begin(), passes.end(), [](const auto& pass) {
                    return pass.name == "SSAO (half resolution)" || pass.name == "SSAO depth-aware upsample";
                }), "Disabled SSAO still recorded the half-resolution path");
                Require(std::none_of(passes.begin(), passes.end(), [](const auto& pass) {
                    return pass.name.starts_with("SSR depth hierarchy");
                }), "Disabled SSR still built depth ranges");
                editor_viewport::SelectSceneViewMode(state.editor, view_mode::SSR);
                frame(); frame(); checkSsrHierarchy();
                editor_viewport::SelectSceneViewMode(state.editor, view_mode::SSAO);
                frame(); frame(); checkHalfAo();
                editor_viewport::SelectSceneViewMode(state.editor, view_mode::Default);
            }
        }
        state.render.ssaoHalfResolution = false;
        frame(); frame(); passIndex("SSAO");
        state.render.ambientOcclusionMode = AmbientOcclusionMode::Gtao;
        frame(); frame(); passIndex("GTAO");
        state.render.ssaoHalfResolution = true;
        frame(); frame(); checkHalfAo(true);
        const auto gtaoProfile = renderer.GetFrameGraph().profileContext.settings;
        state.render.gtao.radius = 2.5f;
        frame(); frame(); checkHalfAo(true);
        Require(renderer.GetFrameGraph().profileContext.settings != gtaoProfile,
            "Changing GTAO radius must separate frame profiles while GTAO is active");
        state.render.gtao = {};
        state.render.ssaoEnabled = false;
        frame(); frame(); passIndex("SSAO clear (disabled)");
        editor_viewport::SelectSceneViewMode(state.editor, view_mode::SSAO);
        frame(); frame(); checkHalfAo(true);
        editor_viewport::SelectSceneViewMode(state.editor, view_mode::Default);
        state.render.ssaoEnabled = true;
        state.render.ambientOcclusionMode = AmbientOcclusionMode::Ssao;
        frame(); frame(); checkHalfAo();
        const auto ssaoProfile = renderer.GetFrameGraph().profileContext.settings;
        state.render.ssao.strength = 0.5f;
        frame(); frame(); checkHalfAo();
        Require(renderer.GetFrameGraph().profileContext.settings != ssaoProfile,
            "Changing SSAO strength must separate frame profiles while SSAO is active");
        state.render.ssao = {};
        std::cout << "PASS live SSAO / GTAO settings and switching, full and half targets, lighting toggle and raw AO view\n";
        const float bloomStrength = state.render.bloomStrength;
        state.render.bloomStrength = 0.0f;
        frame(); frame(); checkHdr(false);
        state.render.bloomStrength = bloomStrength;
        glfwSetWindowSize(renderer.GetGLFWWindow(),864,576); glfwPollEvents(); frame(); frame(); frame();
        Require(hasDeferred(), "Resize lost Deferred resources");
        renderer.SetPortalPreviewPair(glm::translate(glm::mat4(1),glm::vec3(-1,0,-1)), {0,0,4}, {0,0,0},
            glm::translate(glm::mat4(1),glm::vec3(1,0,-1)),
            {0,0,-4}, {0,0,0});
        frame(); frame();
        Require(hasDeferred() && std::any_of(renderer.GetFrameGraph().passes.begin(), renderer.GetFrameGraph().passes.end(),
            [](const auto& pass) { return pass.name == "Portal A forward MRT"; }), "Deferred main view lost Forward Portal views");
        checkHdr();
        Require(passIndex("Portal A / TAA write HDR color")<passIndex("G-buffer (opaque / skinned)") &&
            passIndex("Portal B / TAA write HDR color")<passIndex("G-buffer (opaque / skinned)"), "Main view sampled unresolved Portal history");
        Require(std::count_if(renderer.GetFrameGraph().textures.begin(),renderer.GetFrameGraph().textures.end(),[](const auto& target){
            return target.firstUse!=FrameGraph::Invalid && (target.name.starts_with("Portal A / TAA history")||target.name.starts_with("Portal B / TAA history"));})==4,
            "Linked portals did not retain four independent history images");
        glfwSetWindowSize(renderer.GetGLFWWindow(),900,600); glfwPollEvents(); frame(); frame(); frame(); checkHdr();
        passIndex("Portal A / TAA history resolve"); passIndex("Portal B / TAA history resolve");
        renderer.SetPortalPreviewPair(glm::translate(glm::mat4(1),glm::vec3(0,0,-1)), {0,0,4}, {0,0,0},
            glm::translate(glm::mat4(1),glm::vec3(0,0,1)) * glm::rotate(glm::mat4(1),glm::radians(180.f),glm::vec3(0,1,0)),
            {0,0,-4}, {0,0,0});
        frame(); frame(); checkHdr();
        Require(std::any_of(renderer.GetFrameGraph().textures.begin(),renderer.GetFrameGraph().textures.end(),[](const auto& texture){
            return texture.name.find("scratch color")!=std::string::npos&&texture.firstUse!=FrameGraph::Invalid;}), "Deferred Portal recursion lost scratch targets");
        for(const char* portal:{"Portal A","Portal B"}) {
            const auto& graph = renderer.GetFrameGraph();
            const std::string name = portal;
            const bool rendered = std::any_of(graph.textures.begin(), graph.textures.end(), [&](const auto& texture) {
                return texture.name == name + " color" && texture.firstUse != FrameGraph::Invalid;
            });
            const bool resolved = std::any_of(graph.passes.begin(), graph.passes.end(), [&](const auto& pass) {
                return pass.name == name + " / TAA history resolve";
            });
            Require(rendered == resolved, "Only a rendered primary Portal view advances temporal history");
        }
        std::cout<<"PASS Deferred HDR order, transparent depth/normal preservation, reactive TAA, effect toggles and independent Portal histories after resize\n";
        renderer.DisablePortalPreview();
        frame(); frame();
        Require(std::none_of(renderer.GetFrameGraph().passes.begin(),renderer.GetFrameGraph().passes.end(),[](const auto& pass){
            return pass.name=="Portal A / TAA history resolve"||pass.name=="Portal B / TAA history resolve";}),"Disabled Portal retained an active history resolve");
        editor_viewport::SelectSceneViewMode(state.editor, view_mode::Normals); frame(); frame();
        Require(!hasDeferred(), "Diagnostic views must retain their existing rendering path");
        checkBloom(false);
        editor_viewport::SelectSceneViewMode(state.editor, view_mode::Default); frame(); frame();
        Require(hasDeferred(), "Returning from diagnostics lost Deferred path");
        state.render.ssgi.enabled = true;
        state.render.ssgi.method = ScreenSpaceGiMethod::VisibilitySlices;
        state.render.ssgi.sliceSteps = 8;
        const auto traceSamplesHistory = [&]() {
            const auto& graph = renderer.GetFrameGraph();
            const auto& trace = graph.passes[passIndex("SSGI ray trace")];
            return std::any_of(trace.uses.begin(), trace.uses.end(), [&](const auto& use) {
                return use.access == FrameGraph::Access::Sample && graph.textures[use.texture].name.starts_with("SSGI history guide");
            });
        };
        const auto containsPass = [&](const char* name) {
            const auto& passes = renderer.GetFrameGraph().passes;
            return std::any_of(passes.begin(), passes.end(), [&](const auto& pass) { return pass.name == name; });
        };
        for (bool taa : {false, true}) {
            state.render.taaEnabled = taa;
            renderer.ResetTemporalHistory();
            frame();
            Require(!traceSamplesHistory(), "SSGI adaptive trace sampled history immediately after a reset");
            for (int i = 0; i < 8; ++i) {
                object.set<LocalTransform>({glm::translate(glm::mat4(1), glm::vec3(i * .02f, 0, 0))});
                frame();
            }
            const auto& graph = renderer.GetFrameGraph();
            Require(std::count_if(graph.passes.begin(), graph.passes.end(), [](const auto& pass) {
                return pass.name == "TAA motion vectors";
            }) == 1, "SSGI and TAA did not share one main motion pass");
            Require(containsPass("TAA history resolve") == taa, "SSGI forced TAA when disabled");
            const auto motion = passIndex("TAA motion vectors");
            const auto trace = passIndex("SSGI ray trace");
            const auto temporal = passIndex("SSGI temporal resolve");
            const auto spatial = passIndex("SSGI spatial filter");
            const auto compose = passIndex("SSGI upsample / HDR composition");
            Require(std::any_of(graph.passes[compose].uses.begin(), graph.passes[compose].uses.end(), [&](const auto& use) {
                return use.access == FrameGraph::Access::Sample && graph.textures[use.texture].name.starts_with("G-buffer material");
            }), "SSGI composition did not sample the receiver's dielectric parameters");
            Require(motion < trace && trace < temporal && temporal < spatial && spatial < compose &&
                compose < passIndex("Forward transparency (HDR)") && compose < passIndex("Bloom prefilter"),
                "SSGI stages ran out of order");
            checkBloom(true);
            Require(std::any_of(graph.passes[temporal].uses.begin(), graph.passes[temporal].uses.end(), [&](const auto& use) {
                return use.access == FrameGraph::Access::Sample && graph.textures[use.texture].name.starts_with("SSGI history guide");
            }), "SSGI failed to sample previous geometry after warm-up");
            Require(traceSamplesHistory(), "Visibility slices did not use previous geometry to adapt their steps");
            Require(std::isfinite(graph.passes[trace].gpu.milliseconds.value_or(-1.0)) &&
                graph.passes[trace].gpu.milliseconds.value_or(-1.0) >= 0.0, "Missing SSGI GPU timestamp");
        }
        state.render.ssgi.method = ScreenSpaceGiMethod::RayMarch;
        for (int rays : {4, 8, 16}) {
            state.render.ssgi.rayCount = rays;
            frame();
            Require(!traceSamplesHistory() && !samplesGiHistory(), "Ray budget change kept stale GI history");
            for (int i = 0; i < 8; ++i) frame();
            Require(samplesGiHistory() && traceSamplesHistory() == (rays >= 8),
                "Ray march history usage did not match the adaptive sampling budget");
        }
        state.render.ssgi.rayCount = ScreenSpaceGiSettings::kMinRayCount;
        const auto checkCascades = [&]() {
            const auto& graph = renderer.GetFrameGraph();
            const auto& passes = graph.passes;
            Require(!containsPass("SSGI ray trace") && containsPass("SSR") == state.render.ssrEnabled,
                "Radiance cascades ran a second GI trace or changed the SSR switch");
            Require(std::count_if(passes.begin(), passes.end(), [](const auto& pass) {
                return pass.name.starts_with("SSR depth hierarchy / ");
            }) == SsrDepthHierarchy::kLevelCount, "RC and SSR must share exactly one depth hierarchy");
            Require(std::any_of(graph.dependencies.begin(), graph.dependencies.end(), [&](const auto& dep) {
                return dep.hazard == FrameGraph::Hazard::ReadAfterWrite &&
                    passes[dep.before].name.starts_with("SSR depth hierarchy / ") &&
                    passes[dep.after].name.starts_with("RC trace / merge C");
            }), "RC did not consume the current depth hierarchy");
            const int count = state.render.ssgi.rc.cascadeCount;
            Require(std::count_if(passes.begin(), passes.end(), [](const auto& pass) {
                return pass.name.starts_with("RC trace / merge C");
            }) == count, "Wrong number of active radiance cascades");
            const auto consumes = [&](size_t reader, size_t writer) {
                return std::any_of(graph.dependencies.begin(), graph.dependencies.end(), [&](const auto& dep) {
                    return dep.before == writer && dep.after == reader && dep.hazard == FrameGraph::Hazard::ReadAfterWrite;
                });
            };
            size_t reader = passIndex("RC irradiance resolve");
            Require(consumes(passIndex("SSGI temporal resolve"), reader) &&
                consumes(passIndex("SSGI spatial filter"), passIndex("SSGI temporal resolve")) &&
                consumes(passIndex("SSGI upsample / HDR composition"), passIndex("SSGI spatial filter")),
                "RC did not feed the shared temporal, spatial and HDR stages");
            const auto depth = graphTexture("Scene depth");
            const auto raw = graphTexture("SSGI radiance / confidence");
            Require(raw.desc.width == (depth.desc.width + 1) / 2 && raw.desc.height == (depth.desc.height + 1) / 2 &&
                passes[reader].viewportWidth == raw.desc.width && passes[reader].viewportHeight == raw.desc.height,
                "RC irradiance did not match the rounded-up half-resolution target");
            for (int level = 0; level < count; ++level) {
                const auto writer = passIndex(("RC trace / merge C" + std::to_string(level)).c_str());
                Require(consumes(reader, writer), "RC merge chain lost a farther interval");
                reader = writer;
            }
        };
        state.render.ssgi.method = ScreenSpaceGiMethod::RadianceCascades;
        frame(); checkCascades();
        Require(!samplesGiHistory(), "RC inherited ray march history");
        for (int i = 0; i < 8; ++i) frame();
        Require(samplesGiHistory(), "RC never accumulated history");
        const auto rcProfile = renderer.GetFrameGraph().profileContext.settings;
        auto& rc = state.render.ssgi.rc;
        rc.steps = 12;
        frame();
        Require(renderer.GetFrameGraph().profileContext.settings != rcProfile && !samplesGiHistory(),
            "Changing RC samples must invalidate profiling and temporal history");
        state.render.ssrEnabled = false;
        rc.cascadeCount = 1;
        frame(); checkCascades();
        rc.cascadeCount = 5;
        rc.probeSpacing = 8;
        rc.baseDirections = 16;
        frame(); checkCascades();
        glfwSetWindowSize(renderer.GetGLFWWindow(), 887, 611);
        for (int i = 0; i < 8; ++i) frame();
        checkCascades();
        rc.debugCascade = rc.cascadeCount - 1;
        for (int view = 1; view <= 4; ++view) {
            rc.debugView = view;
            frame(); passIndex("RC irradiance resolve");
        }
        rc = {};
        state.render.ssgi.method = ScreenSpaceGiMethod::VisibilitySlices;
        frame();
        Require(containsPass("SSGI ray trace") && !containsPass("RC irradiance resolve") &&
            !containsPass("SSR depth hierarchy / 4 px") && !samplesGiHistory() && !traceSamplesHistory(),
            "Switching back to SSGI retained RC passes or history");
        state.render.ssrEnabled = true;
        std::cout << "PASS RC hot switching, shared hierarchy with SSR on/off, merge chain, history, resize and diagnostics\n";
        state.render.ssgi.indirectOnly = true;
        state.render.eyeAdaptation.enabled = true;
        glfwSetWindowSize(renderer.GetGLFWWindow(), 913, 627);
        for (int i = 0; i < 8; ++i) frame();
        const auto& resizedGi = renderer.GetFrameGraph();
        const auto raw = std::find_if(resizedGi.textures.begin(), resizedGi.textures.end(), [](const auto& tex) {
            return tex.name == "SSGI radiance / confidence";
        });
        Require(raw != resizedGi.textures.end() && raw->desc.width == (resizedGi.profileContext.width + 1) / 2 &&
            raw->desc.height == (resizedGi.profileContext.height + 1) / 2, "SSGI resize did not round up half-resolution extent");
        Require(!containsPass("Forward transparency (HDR)"), "SSGI debug view rendered main-view transparency");
        checkBloom(false);
        checkManualExposure();
        state.render.ssgi.indirectOnly = false;
        frame(); frame(); checkBloom(true);
        editor_viewport::SelectSceneViewMode(state.editor, view_mode::Normals); frame(); frame();
        Require(!containsPass("SSGI ray trace"), "Diagnostic view recorded SSGI");
        checkManualExposure();
        editor_viewport::SelectSceneViewMode(state.editor, view_mode::Default);
        state.render.path = RenderPath::Forward; frame(); frame();
        Require(!containsPass("SSGI ray trace"), "Forward path recorded SSGI");
        checkBloom(true);
        checkHalfAo();
        checkSsrHierarchy();
        const auto upsampleAo = passIndex("SSAO depth-aware upsample");
        Require(passIndex("SSR") < passIndex("Bloom prefilter") && upsampleAo < passIndex("Bloom prefilter"),
            "Forward Bloom ran before screen-space lighting");
        Require(upsampleAo < passIndex("Eye adaptation metering") && passIndex("Eye adaptation readback") < passIndex("Bloom prefilter"),
            "Forward eye adaptation ran outside HDR post-processing");
        state.render.ambientOcclusionMode = AmbientOcclusionMode::Gtao;
        frame(); frame(); checkHalfAo(true);
        Require(passIndex("GTAO depth-aware upsample") < passIndex("Bloom prefilter"),
            "Forward GTAO must run before HDR post-processing");
        state.render.ambientOcclusionMode = AmbientOcclusionMode::Ssao;
        state.render.eyeAdaptation = {};
        state.render.ssgi = {};
        std::cout << "PASS production SSGI with TAA on/off, shared motion, history, odd resize, debug and path gates\n";
        state.render.path = RenderPath::Forward; state.render.msaaSamples = 1; state.render.taaEnabled = false; frame(); frame();
        // Flush both rolling windows after previous camera/effect changes, then
        // prove that the actual renderer's context fingerprints allow a match.
        for(int i=0;i<130;++i) frame();
        const auto forwardSettings = renderer.GetFrameGraph().profileContext.settings;
        state.render.path=RenderPath::Deferred;
        frame(); frame();
        if (state.capabilities.reflections.active)
            Require(renderer.GetFrameGraph().profileContext.settings != forwardSettings,
                "Hybrid RT must not be profiled as Forward's SSR fallback");
        // Match the actual reflection workload on the two render paths.
        state.render.reflections.mode = ReflectionMode::Ssr;
        for(int i=0;i<130;++i) frame();
        const auto& profiles=renderer.GetFrameGraph().comparison;
        if(!ComparableProfiles(profiles[0],profiles[1]))
            std::cerr<<"Profile contexts "<<profiles[0].context.settings<<'/'<<profiles[1].context.settings
                <<" scene "<<profiles[0].context.sceneCamera<<'/'<<profiles[1].context.sceneCamera
                <<" stable "<<profiles[0].stableScene<<'/'<<profiles[1].stableScene<<'\n';
        Require(ComparableProfiles(profiles[0],profiles[1]),"Static Forward/Deferred renderer captures were not comparable");
        state.render.path=RenderPath::Forward;frame();frame();
        std::cout<<"PASS real Forward / Deferred matching scene-camera-settings rolling comparison\n";
        for(int i=0;i<8;++i) frame();
        const auto& timed=renderer.GetFrameGraph();
        Require(timed.timingState==FrameGraph::TimingState::Ready && timed.gpu.milliseconds && timed.gpu.samples>0,"Completed Pass GPU timestamps were not published");
        double passSum=0;
        for(const auto& pass:timed.passes) {
            if(pass.category=="Present") Require(!pass.gpu.milliseconds,"Host presentation was reported as GPU execution");
            else {Require(pass.gpu.milliseconds&&std::isfinite(*pass.gpu.milliseconds)&&*pass.gpu.milliseconds>=0,"A recorded Pass lost its timestamp");passSum+=*pass.gpu.milliseconds;}
        }
        Require(passSum<=*timed.gpu.milliseconds+.001,"Pass timestamps overlapped or were attached to another frame");
        const auto frozenGpu=timed.gpu.milliseconds;
        std::cout<<"PASS exact-frame Pass GPU timing, finite checkpoints, non-GPU Present and completed snapshot publication\n";
        std::cout << "PASS Deferred / Forward hot switching, preserved MSAA, G-buffer resources, resize, TAA, Portal and diagnostics\n";
        const auto frozenFrame = renderer.GetFrameGraph().frame;
        state.editor.freezeFrameGraph=true; frame(); frame();
        Require(renderer.GetFrameGraph().frame == frozenFrame, "Frozen frame graph changed");
        glfwSetWindowSize(renderer.GetGLFWWindow(),960,640); glfwPollEvents(); frame(); frame();
        Require(renderer.GetFrameGraph().frame == frozenFrame, "Resize invalidated the frozen graph snapshot");
        Require(renderer.GetFrameGraph().gpu.milliseconds==frozenGpu,"Freeze changed the captured GPU timings");
        state.editor.freezeFrameGraph=false; frame(); frame();
        Require(renderer.GetFrameGraph().frame > frozenFrame, "Frame graph did not resume capture");
        Require(state.render.superResolution == SuperResolution::Off, "Super resolution must default to Off");
        state.render.superResolution = SuperResolution::DlssQuality;
        state.render.path = RenderPath::Deferred;
        state.render.taaEnabled = true;
        for (int i = 0; i < 4; ++i) frame();
        Require(!state.capabilities.dlssActive && containsPass("TAA history resolve"),
            "DLSS must leave Scene Viewport on its native path");
        if (state.capabilities.dlssAvailable) {
            state.render.eyeAdaptation.enabled = true;
            state.render.volumetricLighting.enabled = true;
            volumeSun = makeVolumetricSun();
            state.camera.RequestFree();
            Require(state.camera.SetFreeTransform(glm::translate(glm::mat4(1), glm::vec3(0, 0, 4))), "Cannot position Game camera");
            state.editor.focusGameViewport = true;
            state.editor.focusSceneViewport = false;
            renderer.SetPortalPreviewPair(glm::translate(glm::mat4(1), glm::vec3(-1, 0, -1)), {0,0,4}, {0,0,0},
                glm::translate(glm::mat4(1), glm::vec3(1, 0, -1)), {0,0,-4}, {0,0,0});
            PortalShardEmitter emitter;
            emitter.followRider = false;
            emitter.worldLockedFraction = 0.0f;
            scene.get_world().entity("DLSS Portal refraction and wave")
                .set<LocalTransform>({glm::mat4(1)})
                .set<WorldTransform>({glm::mat4(1)})
                .set<EntityStatus>({true, false})
                .set<PortalShardEmitter>(emitter);
            state.vehiclePresentation.BeginPortalOpening();
            state.vehiclePresentation.SetPortalOpeningProgress(1.0f);
            state.vehiclePresentation.OnPortalTraversal(glm::vec3(0));
            FrameExecution effectsFrame;
            effectsFrame.runSimulationSystems = true;
            auto player = state.player.State();
            player.isAlive = true;
            state.vehiclePresentation.Update(0.9f, player, state.level, effectsFrame, 0, 0);
            state.vehiclePresentation.Update(0.25f, player, state.level, effectsFrame, 0, 0);
            renderer.AddParticleGroup(32);
            for (int i = 0; i < 8; ++i) frame();
            const auto checkNgx = [&](bool nativeAa = false) {
                Require(state.capabilities.dlssActive, state.capabilities.dlssStatus);
                Require(!containsPass("TAA history resolve") && containsPass("Portal A forward MRT"),
                    "NGX did not replace main TAA or lost the Portal subview");
                Require(!containsPass("Spatial fallback / failed DLAA frame") &&
                    !containsPass("Spatial fallback / failed DLSS frame"), "NGX evaluation used a spatial fallback");
                Require(!containsPass(nativeAa ? "DLSS Super Resolution" : "DLAA"), "Recorded an unexpected NGX mode");
                checkHalfAo();
                const auto& graph = renderer.GetFrameGraph();
                const auto resolve = passIndex(nativeAa ? "DLAA" : "DLSS Super Resolution");
                const auto& pass = graph.passes[resolve];
                Require(pass.gpu.milliseconds.has_value(), "Missing NGX GPU timing");
                const auto& depth = graph.passes[passIndex("Reconstruct post-process depth")];
                Require(passIndex("Forward transparency (HDR)") < resolve &&
                    passIndex("Reconstruct post-process depth") < passIndex("Composite / tone mapping"),
                    "Incorrect HDR resolve or output depth pass order");
                checkBloom(true, true);
                Require(resolve < passIndex("Bloom prefilter"), "NGX and Bloom pass order changed");
                Require(resolve < passIndex("Eye adaptation metering") &&
                    state.renderStats.eyeAdaptation.hasMeasurement, "Eye adaptation did not meter the NGX view");
                const auto sceneHdr = std::find_if(pass.uses.begin(), pass.uses.end(), [&](const auto& use) {
                    return use.access == FrameGraph::Access::Sample && graph.textures[use.texture].name == "Scene color";
                });
                Require(sceneHdr != pass.uses.end() && sceneHdr->input != FrameGraph::Invalid, "NGX did not read scene HDR");
                const auto& prefilter = graph.passes[passIndex("Bloom prefilter")];
                Require(std::any_of(prefilter.uses.begin(), prefilter.uses.end(), [&](const auto& use) {
                    return use.access == FrameGraph::Access::Sample && use.texture == sceneHdr->texture && use.input == sceneHdr->input;
                }), "Bloom did not read the same scene HDR version as NGX");
                const auto resolvedHdr = std::find_if(pass.uses.begin(), pass.uses.end(), [&](const auto& use) {
                    return use.access == FrameGraph::Access::StorageWrite &&
                        graph.textures[use.texture].name == (nativeAa ? "DLAA HDR output" : "DLSS HDR output");
                });
                Require(resolvedHdr != pass.uses.end() && resolvedHdr->output != FrameGraph::Invalid, "NGX did not write an HDR output");
                const auto readsResolvedHdr = [&](const char* name) {
                    const auto& consumer = graph.passes[passIndex(name)];
                    return std::any_of(consumer.uses.begin(), consumer.uses.end(), [&](const auto& use) {
                        return use.access == FrameGraph::Access::Sample && use.texture == resolvedHdr->texture &&
                            use.input == resolvedHdr->output;
                    });
                };
                Require(!readsResolvedHdr("Bloom prefilter"), "Bloom used temporally reconstructed HDR");
                Require(readsResolvedHdr("Eye adaptation metering") && readsResolvedHdr("Composite / tone mapping"),
                    "Eye adaptation or the base color composite lost the NGX HDR output");
                checkVolumetric(true);
                Require(passIndex("Copy volumetric lighting to scene") < resolve, "Volumetric lighting ran after HDR resolve");
                Require(depth.uses.size() == 2, "Depth reconstruction lost its input or output");
                const auto& input = graph.textures[depth.uses[0].texture].desc;
                const auto& output = graph.textures[depth.uses[1].texture].desc;
                const auto& colorInput = graph.textures[sceneHdr->texture].desc;
                const auto& colorOutput = graph.textures[resolvedHdr->texture].desc;
                Require(output.width == graph.profileContext.width && output.height == graph.profileContext.height &&
                    colorOutput.width == output.width && colorOutput.height == output.height &&
                    colorInput.width == input.width && colorInput.height == input.height, "NGX color and depth extents disagree");
                if (nativeAa)
                    Require(input.width == output.width && input.height == output.height, "DLAA did not render at native resolution");
                else
                    Require(input.width < output.width && input.height < output.height, "DLSS Quality did not upscale");
                const auto motion = std::find_if(pass.uses.begin(), pass.uses.end(), [&](const auto& use) {
                    const auto& texture = graph.textures[use.texture];
                    return texture.name == (nativeAa ? "DLAA motion vectors (pixels)" : "DLSS motion vectors (pixels)") &&
                        texture.desc.format == "RG16F" &&
                        texture.desc.width == input.width && texture.desc.height == input.height;
                });
                Require(motion != pass.uses.end() &&
                    passIndex(nativeAa ? "Prepare DLAA motion vectors" : "Prepare DLSS motion vectors") < resolve,
                    "NGX did not read dense, input-resolution motion");
                for (const char* name : {"Portal shard refraction", "Particles / debug overlays", "Camera effects / viewport output"}) {
                    const auto& overlay = graph.passes[passIndex(name)];
                    Require(std::any_of(overlay.uses.begin(), overlay.uses.end(), [&](const auto& use) {
                        return use.texture == depth.uses[1].texture;
                    }), "An output-resolution effect did not use reconstructed depth");
                }
                std::cout << "PASS " << (nativeAa ? "DLAA " : "DLSS ") << input.width << 'x' << input.height
                    << " to " << output.width << 'x'
                    << output.height << ", GPU " << *pass.gpu.milliseconds << " ms\n";
                return VkExtent2D{output.width, output.height};
            };
            const auto checkBloomHistory = [&](const char* ngxPass) {
                const auto before = checkBloom(true, true);
                Require(before.readImage != 0, "Bloom did not reuse history after warmup");
                frame();
                const auto next = checkBloom(true, true);
                Require(next.readImage == before.writeImage && next.writeImage == before.readImage,
                    "Bloom history did not ping-pong across consecutive frames");
                state.render.bloomEnabled = false;
                // Drain delayed GPU snapshots before checking the first frame after re-enabling.
                for (int i = 0; i < 8; ++i) frame();
                checkBloom(false);
                Require(state.capabilities.dlssActive && containsPass(ngxPass), "Disabling Bloom interrupted NGX");
                state.render.bloomEnabled = true;
                frame();
                Require(checkBloom(true, true).readImage == 0, "Re-enabling Bloom reused stale history");
                for (int i = 0; i < 8; ++i) frame();
                Require(checkBloom(true, true).readImage != 0, "Bloom did not rebuild history after re-enabling");
                std::cout << "PASS " << ngxPass << " half-resolution Bloom history, ping-pong and live Bloom toggle\n";
            };
            checkNgx();
            // BackToLeeds relies on NGX alone for jitter and motion.
            state.render.taaEnabled = false;
            glfwSetWindowSize(renderer.GetGLFWWindow(), 1024, 680);
            for (int i = 0; i < 8; ++i) frame();
            const auto qualityExtent = checkNgx();
            checkBloomHistory("DLSS Super Resolution");
            state.render.superResolution = SuperResolution::Dlaa;
            for (int i = 0; i < 8; ++i) frame();
            const auto dlaaExtent = checkNgx(true);
            Require(dlaaExtent.width == qualityExtent.width && dlaaExtent.height == qualityExtent.height,
                "Switching to DLAA changed the viewport extent");
            checkBloomHistory("DLAA");
            state.render.taaEnabled = true;
            state.render.superResolution = SuperResolution::DlssQuality;
            for (int i = 0; i < 8; ++i) frame();
            const auto restoredQualityExtent = checkNgx();
            Require(restoredQualityExtent.width == qualityExtent.width && restoredQualityExtent.height == qualityExtent.height,
                "Restoring DLSS Quality changed the viewport extent");
            state.render.eyeAdaptation = {};
            state.render.volumetricLighting = {};
            volumeSun.destruct();
            state.render.path = RenderPath::Forward;
            for (int i = 0; i < 4; ++i) frame();
            Require(!state.capabilities.dlssActive && !containsPass("DLSS Super Resolution"), "Forward path recorded DLSS");
            checkBloom(true);
            state.render.path = RenderPath::Deferred;
            state.render.superResolution = SuperResolution::Off;
            for (int i = 0; i < 4; ++i) frame();
            Require(!state.capabilities.dlssActive && containsPass("TAA history resolve"), "Turning DLSS off did not restore TAA");
            checkBloom(true);
        } else {
            std::cout << "PASS native path with DLSS unavailable (" << state.capabilities.dlssStatus << ")\n";
        }
        renderer.SetFrameGraphProfiling(true);
        state.render.superResolution = SuperResolution::Off;
        state.editor.focusGameViewport = false;
        state.editor.focusSceneViewport = true;
        for (int i = 0; i < 8; ++i) frame();
        const auto beforeFullWindow = checkDockedExtent();
        state.editor.showEngineUi = false;
        for (int i = 0; i < 8; ++i) frame();
        const auto nativeOutput = graphTexture("Viewport output");
        const auto nativeSwapchain = graphTexture("Swapchain");
        Require(nativeOutput.desc.width == nativeSwapchain.desc.width && nativeOutput.desc.height == nativeSwapchain.desc.height,
            "Chrome-free native view must render at full framebuffer extent");
        state.editor.showEngineUi = true;
        state.editor.focusSceneViewport = true;
        for (int i = 0; i < 8; ++i) frame();
        const auto afterFullWindow = checkDockedExtent();
        Require(afterFullWindow.desc.width == beforeFullWindow.desc.width && afterFullWindow.desc.height == beforeFullWindow.desc.height,
            "Restoring editor chrome did not restore the docked scene extent");
        std::cout << "PASS full-window native output with editor chrome hidden and restored docked output\n";
        Require(presented>=30,"Too few frames reached actual Vulkan presentation");
        renderer.Shutdown(); scene.Shutdown(); physics.Shutdown();
        std::cout<<"PASS diagnostics, portal, resize, camera cut and AA disable; presented="<<presented<<'\n';
}

// Older saved projects contain their own shader copies. They must neither
// hide newly added engine shaders nor override shaders matching the new ABI.
class LegacyProjectResources {
public:
    std::filesystem::path engineRoot = std::filesystem::current_path();
    std::filesystem::path parent = engineRoot / "Intermediate/Diagnostics/anti-aliasing-integration";
    std::filesystem::path root = parent / ("legacy-project-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    LegacyProjectResources() {
        namespace fs = std::filesystem;
        fs::create_directories(root / "Assets/Shaders/spirv");
        auto copy = [&](const fs::path& relative) {
            fs::create_directories((root / relative).parent_path());
            fs::copy_file(engineRoot / relative, root / relative);
        };
        copy("Assets/Skybox/StandardCubeMap.png");
        copy("Assets/Fonts/simhei.ttf");
        for (const char* texture : cfg::ParticleTextures) copy(texture);
        const uint32_t staleShader = 0xdeadbeef;
        for (const char* file : {"Assets/Shaders/spirv/default.vert.spv",
            "Assets/Shaders/spirv/composite.frag.spv", "custom.spv"}) {
            std::ofstream output(root / file, std::ios::binary);
            output.write(reinterpret_cast<const char*>(&staleShader), sizeof(staleShader));
            Require(bool(output), "Cannot create legacy project shader fixture");
        }
    }
    ~LegacyProjectResources() {
        std::error_code ignored;
        std::filesystem::current_path(engineRoot, ignored);
        if (root.parent_path() == parent && root.filename().string().starts_with("legacy-project-"))
            std::filesystem::remove_all(root, ignored);
    }
};

int main(int argc, char** argv) {
    try {
        const auto arguments = engine::apps::CommandLinePaths(argc, argv);
        engine::apps::UseRepositoryAssets(arguments.front());
        RunEditorRegression();
        LegacyProjectResources project;
        // This is the same cwd change performed by Editor when opening a project.
        std::filesystem::current_path(project.root);
        Require(!std::filesystem::exists("Assets/Shaders/spirv/taa_motion.vert.spv"),
            "Legacy fixture unexpectedly contains TAA shaders");
        Require(!std::filesystem::exists(std::filesystem::path("Assets") / cfg::kPortalWaveMaskPath),
            "Legacy fixture unexpectedly contains the engine's portal wave mask");
        for (const char* file : {"default.vert.spv", "default_instanced.vert.spv", "shadowmap_instanced.vert.spv",
            "shadowmap_gpu.vert.spv",
            "composite.vert.spv", "composite.frag.spv", "taa_motion.vert.spv",
            "taa_motion_skinned.vert.spv", "taa_motion.frag.spv", "taa.frag.spv"}) {
            const auto relative = std::filesystem::path("Assets/Shaders/spirv") / file;
            const auto expected = labut2::load_file_u32((project.engineRoot / relative).string().c_str());
            Require(labut2::load_file_u32(relative.string().c_str()) == expected,
                "Project cwd selected a stale or missing engine shader");
        }
        Require(labut2::load_file_u32("custom.spv") == std::vector<uint32_t>{0xdeadbeef},
            "Explicit shader paths were remapped");
#ifdef _WIN32
        Require(labut2::load_file_u32("Assets/Shaders/spirv\\taa_motion.vert.spv") ==
            labut2::load_file_u32((project.engineRoot / "Assets/Shaders/spirv/taa_motion.vert.spv").string().c_str()),
            "Mixed Windows path separators bypassed the engine shader directory");
#endif
        RunEditorRegression();
        Require(std::filesystem::current_path() == project.root, "Shader loading changed the project asset mount");
        Require(std::filesystem::file_size("Assets/Shaders/spirv/composite.frag.spv") == sizeof(uint32_t),
            "Engine shader loading overwrote the project's shader copy");
        std::cout << "PASS editor reinitialization in an older project with stale shaders and no portal wave mask\n";
        return 0;
    } catch(const std::exception& e) { std::cerr<<"FAIL: "<<e.what()<<'\n'; return 1; }
}
