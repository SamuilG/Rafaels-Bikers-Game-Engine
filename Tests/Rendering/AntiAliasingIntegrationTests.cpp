#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/UserState/UserState.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include "Applications/ApplicationPaths.hpp"
#include "Runtime/UI/EditorLayout.hpp"
#include <imgui_internal.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace engine;
void Require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void RunEditorRegression() {
        bool running=true;
        UserState state;
        auto renderState=state.Renderer(); auto sceneState=state.Scene();
        SceneManager scene; scene.SetState(&sceneState); scene.Init();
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
            glfwPollEvents(); scene.Update(1.f/60); renderer.Update(1.f/60);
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
            const auto expectedWidth = reduced ? (color->desc.width + 1) / 2 : color->desc.width;
            const auto expectedHeight = reduced ? (color->desc.height + 1) / 2 : color->desc.height;
            Require(pass->viewportWidth == expectedWidth && pass->viewportHeight == expectedHeight,
                "Portal viewport did not match its aperture size");
        };
        checkPortalExtent(-16.0f, true);
        checkPortalExtent(3.55f, false);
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
        renderer.SetPortalPreviewPair(visiblePortal, {0,0,4}, {0,0,0}, nestedPortal, {0,0,-4}, {0,0,0});
        frame(); frame();
        const auto& portalGraph = renderer.GetFrameGraph();
        const auto portalPasses = portalViewCount(portalGraph);
        Require(portalPasses == 2, "A visible nested aperture should record exactly one additional view");
        Require(std::any_of(portalGraph.textures.begin(), portalGraph.textures.end(), [](const auto& texture) {
            return texture.name.find("scratch color") != std::string::npos && texture.firstUse != FrameGraph::Invalid;
        }), "Portal scratch RT lifetime was not captured");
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
        Require(std::count_if(portalGraph.passes.begin(), portalGraph.passes.end(), [](const auto& pass) {
            return pass.category == "Shadow" && pass.name.starts_with("Portal ") &&
                pass.viewportWidth == kShadowMapResolution / 2 && pass.viewportHeight == kShadowMapResolution / 2;
        }) == 3, "The nested portal must use three lower-resolution directional cascades");
        Require(std::count_if(portalGraph.passes.begin(), portalGraph.passes.end(), [](const auto& pass) {
            return pass.category == "Shadow" && pass.name.starts_with("Main ") &&
                pass.viewportWidth == kShadowMapResolution && pass.viewportHeight == kShadowMapResolution;
        }) == 3, "The main view must keep its full-resolution directional cascades");
        sharedSpot.destruct();
        portalSun.destruct();
        state.camera.RequestFree();
        Require(state.camera.SetFreeTransform(glm::translate(glm::mat4(1),glm::vec3(0,0,4))), "Cannot position Game camera");
        state.editor.focusGameViewport = true; frame(); frame();
        Require(renderer.GetFrameGraph().view.starts_with("Game viewport"), "Game route was not captured before inspection");
        auto* gameWindow = ImGui::FindWindowByName(editor_layout::kGameViewport);
        Require(gameWindow && gameWindow->DockId, "Game viewport has no dock node");
        ImGui::DockBuilderDockWindow("Frame Graph###FrameGraph", gameWindow->DockId);
        ImGui::SetWindowFocus("Frame Graph###FrameGraph"); frame(); frame();
        Require(!state.editor.isSceneViewportVisible && !state.editor.isGameViewportVisible,
            "Graph inspection did not hide the viewport peer tabs");
        Require(renderer.GetFrameGraph().view.starts_with("Game viewport"), "Graph inspection switched the capture to Scene camera");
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
        auto checkSsaoHalf = [&]() {
            const auto& graph = renderer.GetFrameGraph();
            const auto trace = passIndex("SSAO (half resolution)");
            const auto resolve = passIndex("SSAO depth-aware upsample");
            Require(trace < resolve, "SSAO must compute half-resolution occlusion before upsampling");
            const auto& outputs = graph.passes[trace].uses;
            const auto raw = std::find_if(outputs.begin(), outputs.end(), [&](const auto& use) {
                return use.access == FrameGraph::Access::Color &&
                    graph.textures[use.texture].name == "SSAO half-resolution occlusion";
            });
            Require(raw != outputs.end() && raw->output != FrameGraph::Invalid, "Missing SSAO trace target");
            const auto& uses = graph.passes[resolve].uses;
            Require(std::any_of(uses.begin(), uses.end(), [&](const auto& use) {
                return use.access == FrameGraph::Access::Sample && use.texture == raw->texture && use.input == raw->output;
            }), "SSAO upsample did not use this frame's half-resolution result");
            const auto output = std::find_if(uses.begin(), uses.end(), [&](const auto& use) {
                return use.access == FrameGraph::Access::Color && graph.textures[use.texture].name == "SSAO occlusion";
            });
            Require(output != uses.end() && output->output != FrameGraph::Invalid, "Missing resolved SSAO target");
            const auto& half = graph.textures[raw->texture].desc;
            const auto& full = graph.textures[output->texture].desc;
            Require(half.width == (full.width + 1) / 2 && half.height == (full.height + 1) / 2,
                "SSAO trace did not round up the half-resolution extent");
        };
        auto checkBloom = [&](bool enabled) {
            const auto& graph = renderer.GetFrameGraph();
            if (!enabled) {
                Require(std::none_of(graph.passes.begin(), graph.passes.end(), [](const auto& pass) {
                    return pass.name.starts_with("Bloom ");
                }), "Disabled Bloom recorded filter passes");
                return;
            }
            const auto prefilter = passIndex("Bloom prefilter");
            const auto upsample = passIndex("Bloom upsample 1");
            const auto composite = passIndex("Composite / tone mapping");
            Require(prefilter < passIndex("Bloom downsample 2") &&
                passIndex("Bloom downsample 2") < upsample && upsample < composite, "Bloom stages ran out of order");
            const auto& prefilterPass = graph.passes[prefilter];
            const auto source = std::find_if(prefilterPass.uses.begin(), prefilterPass.uses.end(), [&](const auto& use) {
                return use.access == FrameGraph::Access::Sample && graph.textures[use.texture].name == "Scene color";
            });
            Require(source != prefilterPass.uses.end(), "Bloom did not sample the scene HDR input");
            const auto& sourceSize = graph.textures[source->texture].desc;
            const auto& output = graph.passes[upsample].uses.back();
            const auto& target = graph.textures[output.texture].desc;
            Require(target.width == (sourceSize.width + 1) / 2 && target.height == (sourceSize.height + 1) / 2,
                "Bloom did not allocate a rounded-up half-resolution output from its HDR source");
            const auto& compositePass = graph.passes[composite];
            Require(std::any_of(compositePass.uses.begin(), compositePass.uses.end(), [&](const auto& use) {
                return use.texture == output.texture && use.access == FrameGraph::Access::Sample && use.input == output.output;
            }), "The composite did not read the reconstructed Bloom image");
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
        for (bool effects : {false, true}) {
            state.render.ssrEnabled=effects; state.render.ssaoEnabled=effects;
            state.render.bloomEnabled=effects; state.render.toneMapping.acesEnabled=effects;
            transparent.set<LocalTransform>({glm::translate(glm::mat4(1),glm::vec3(effects?.6f:-.6f,0,1))});
            frame(); frame(); checkHdr(effects);
            passIndex(effects?"SSR":"SSR clear (disabled)");
            if (effects) {
                checkSsaoHalf();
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
                editor_viewport::SelectSceneViewMode(state.editor, view_mode::SSAO);
                frame(); frame(); checkSsaoHalf();
                editor_viewport::SelectSceneViewMode(state.editor, view_mode::Default);
            }
        }
        state.render.ssaoHalfResolution = false;
        frame(); frame(); passIndex("SSAO");
        state.render.ssaoHalfResolution = true;
        frame(); frame(); checkSsaoHalf();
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
        const auto containsPass = [&](const char* name) {
            const auto& passes = renderer.GetFrameGraph().passes;
            return std::any_of(passes.begin(), passes.end(), [&](const auto& pass) { return pass.name == name; });
        };
        for (bool taa : {false, true}) {
            state.render.taaEnabled = taa;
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
            Require(motion < trace && trace < temporal && temporal < spatial && spatial < compose &&
                compose < passIndex("Forward transparency (HDR)") && compose < passIndex("Bloom prefilter"),
                "SSGI stages ran out of order");
            checkBloom(true);
            Require(std::any_of(graph.passes[temporal].uses.begin(), graph.passes[temporal].uses.end(), [&](const auto& use) {
                return use.access == FrameGraph::Access::Sample && graph.textures[use.texture].name.starts_with("SSGI history guide");
            }), "SSGI failed to sample previous geometry after warm-up");
            Require(std::isfinite(graph.passes[trace].gpu.milliseconds.value_or(-1.0)) &&
                graph.passes[trace].gpu.milliseconds.value_or(-1.0) >= 0.0, "Missing SSGI GPU timestamp");
        }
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
        checkSsaoHalf();
        const auto upsampleAo = passIndex("SSAO depth-aware upsample");
        Require(passIndex("SSR") < passIndex("Bloom prefilter") && upsampleAo < passIndex("Bloom prefilter"),
            "Forward Bloom ran before screen-space lighting");
        Require(upsampleAo < passIndex("Eye adaptation metering") && passIndex("Eye adaptation readback") < passIndex("Bloom prefilter"),
            "Forward eye adaptation ran outside HDR post-processing");
        state.render.eyeAdaptation = {};
        state.render.ssgi = {};
        std::cout << "PASS production SSGI with TAA on/off, shared motion, history, odd resize, debug and path gates\n";
        state.render.path = RenderPath::Forward; state.render.msaaSamples = 1; state.render.taaEnabled = false; frame(); frame();
        // Flush both rolling windows after previous camera/effect changes, then
        // prove that the actual renderer's context fingerprints allow a match.
        for(int i=0;i<130;++i) frame();
        state.render.path=RenderPath::Deferred;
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
            Require(state.capabilities.dlssActive, state.capabilities.dlssStatus);
            Require(!containsPass("TAA history resolve") && containsPass("Portal A forward MRT"),
                "DLSS did not replace main TAA or lost the Portal subview");
            const auto checkDlss = [&]() {
                checkSsaoHalf();
                const auto& graph = renderer.GetFrameGraph();
                const auto& pass = graph.passes[passIndex("DLSS Super Resolution")];
                Require(pass.gpu.milliseconds.has_value(), "Missing DLSS GPU timing");
                const auto& depth = graph.passes[passIndex("Reconstruct post-process depth")];
                Require(passIndex("Forward transparency (HDR)") < passIndex("DLSS Super Resolution") &&
                    passIndex("Reconstruct post-process depth") < passIndex("Composite / tone mapping"),
                    "Incorrect HDR upscaling or output depth pass order");
                checkBloom(true);
                Require(passIndex("DLSS Super Resolution") < passIndex("Bloom prefilter"), "DLSS and Bloom pass order changed");
                Require(passIndex("DLSS Super Resolution") < passIndex("Eye adaptation metering") &&
                    state.renderStats.eyeAdaptation.hasMeasurement, "Eye adaptation did not meter the DLSS view");
                const auto sceneHdr = std::find_if(pass.uses.begin(), pass.uses.end(), [&](const auto& use) {
                    return use.access == FrameGraph::Access::Sample && graph.textures[use.texture].name == "Scene color";
                });
                Require(sceneHdr != pass.uses.end() && sceneHdr->input != FrameGraph::Invalid, "DLSS did not read scene HDR");
                const auto& prefilter = graph.passes[passIndex("Bloom prefilter")];
                Require(std::any_of(prefilter.uses.begin(), prefilter.uses.end(), [&](const auto& use) {
                    return use.access == FrameGraph::Access::Sample && use.texture == sceneHdr->texture && use.input == sceneHdr->input;
                }), "Bloom did not read the same scene HDR version as DLSS");
                const auto dlssHdr = std::find_if(pass.uses.begin(), pass.uses.end(), [&](const auto& use) {
                    return use.access == FrameGraph::Access::StorageWrite && graph.textures[use.texture].name == "DLSS HDR output";
                });
                Require(dlssHdr != pass.uses.end() && dlssHdr->output != FrameGraph::Invalid, "DLSS did not write an HDR output");
                const auto readsDlssHdr = [&](const char* name) {
                    const auto& consumer = graph.passes[passIndex(name)];
                    return std::any_of(consumer.uses.begin(), consumer.uses.end(), [&](const auto& use) {
                        return use.access == FrameGraph::Access::Sample && use.texture == dlssHdr->texture &&
                            use.input == dlssHdr->output;
                    });
                };
                Require(!readsDlssHdr("Bloom prefilter"), "Bloom used temporally reconstructed HDR");
                Require(readsDlssHdr("Eye adaptation metering") && readsDlssHdr("Composite / tone mapping"),
                    "Eye adaptation or the base color composite lost the DLSS HDR output");
                checkVolumetric(true);
                Require(passIndex("Copy volumetric lighting to scene") < passIndex("DLSS Super Resolution"),
                    "Volumetric lighting ran after HDR upscaling");
                Require(depth.uses.size() == 2, "Depth reconstruction lost its input or output");
                const auto input = graph.textures[depth.uses[0].texture].desc;
                const auto output = graph.textures[depth.uses[1].texture].desc;
                Require(input.width < output.width && input.height < output.height &&
                    output.width == graph.profileContext.width && output.height == graph.profileContext.height,
                    "DLSS render / output extents are incorrect");
                const auto motion = std::find_if(pass.uses.begin(), pass.uses.end(), [&](const auto& use) {
                    const auto& texture = graph.textures[use.texture];
                    return texture.name == "DLSS motion vectors (pixels)" && texture.desc.format == "RG16F" &&
                        texture.desc.width == input.width && texture.desc.height == input.height;
                });
                Require(motion != pass.uses.end() && passIndex("Prepare DLSS motion vectors") < passIndex("DLSS Super Resolution"),
                    "DLSS did not read dense, input-resolution motion");
                for (const char* name : {"Portal shard refraction", "Particles / debug overlays", "Camera effects / viewport output"}) {
                    const auto& overlay = graph.passes[passIndex(name)];
                    Require(std::any_of(overlay.uses.begin(), overlay.uses.end(), [&](const auto& use) {
                        return use.texture == depth.uses[1].texture;
                    }), "An output-resolution effect did not use reconstructed depth");
                }
                std::cout << "PASS DLSS " << input.width << 'x' << input.height << " to " << output.width << 'x'
                    << output.height << ", GPU " << *pass.gpu.milliseconds << " ms\n";
            };
            checkDlss();
            glfwSetWindowSize(renderer.GetGLFWWindow(), 1024, 680);
            for (int i = 0; i < 8; ++i) frame();
            Require(state.capabilities.dlssActive, state.capabilities.dlssStatus);
            checkDlss();
            state.render.eyeAdaptation = {};
            state.render.volumetricLighting = {};
            volumeSun.destruct();
            state.render.path = RenderPath::Forward;
            for (int i = 0; i < 4; ++i) frame();
            Require(!state.capabilities.dlssActive && !containsPass("DLSS Super Resolution"), "Forward path recorded DLSS");
            state.render.path = RenderPath::Deferred;
            state.render.superResolution = SuperResolution::Off;
            for (int i = 0; i < 4; ++i) frame();
            Require(!state.capabilities.dlssActive && containsPass("TAA history resolve"), "Turning DLSS off did not restore TAA");
        } else {
            std::cout << "PASS native path with DLSS unavailable (" << state.capabilities.dlssStatus << ")\n";
        }
        Require(presented>=30,"Too few frames reached actual Vulkan presentation");
        renderer.Shutdown(); scene.Shutdown();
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
        for (const char* file : {"default.vert.spv", "composite.frag.spv", "taa_motion.vert.spv",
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
