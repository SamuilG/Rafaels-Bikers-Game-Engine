#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include "Runtime/UserState/UserState.hpp"
#include "Applications/ApplicationPaths.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <numeric>

using namespace engine;
namespace {
void Require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
std::string Csv(const std::string& value) {
    std::string result = "\"";
    for (char c : value) { result += c; if (c == '"') result += c; }
    return result + '"';
}
struct Distribution {
    std::vector<double> values;
    double Mean() const { return std::accumulate(values.begin(),values.end(),0.0)/double(values.size()); }
    double P95() const { auto sorted=values;std::sort(sorted.begin(),sorted.end());return sorted[size_t(std::ceil(sorted.size()*.95))-1]; }
};
}
int main(int argc,char** argv) try {
    const auto paths=engine::apps::CommandLinePaths(argc,argv);
    engine::apps::UseRepositoryAssets(paths.front());
    Require(argc==2||argc==3,"Specify benchmark output directory and optional --probe-size or --ssgi");
    const std::string_view mode = argc == 3 ? argv[2] : "";
    Require(mode.empty() || mode == "--probe-size" || mode == "--ssgi", "Unknown benchmark mode");
    const bool compareSsgi = mode == "--ssgi";
    const std::filesystem::path output=argv[1];std::filesystem::create_directories(output);
    std::ofstream frames(output/"frames.csv"),passes(output/"passes.csv"),summary(output/"summary.csv");
    frames<<"scenario,width,height,lights,path,msaa,block,frame,gpu_ms,active_rt_mib,passes\n";
    passes<<"scenario,width,height,lights,path,msaa,block,pass_id,pass,category,mean_ms,p95_ms,samples\n";
    summary<<"scenario,width,height,lights,path,msaa,block,mean_ms,p95_ms,samples,active_rt_mib,device\n";
    frames<<std::fixed<<std::setprecision(6);passes<<std::fixed<<std::setprecision(6);summary<<std::fixed<<std::setprecision(6);
    bool running=true;UserState state;auto renderState=state.Renderer();auto sceneState=state.Scene();
    SceneManager scene;scene.SetState(&sceneState);scene.Init();
    RenderSystem renderer(running,&scene);renderer.SetState(&renderState);renderer.ConfigureHost(true,true,false);renderer.Init();
    glfwSetWindowAttrib(renderer.GetGLFWWindow(),GLFW_DECORATED,GLFW_FALSE);
    ImGui::GetIO().IniFilename=nullptr;
    state.render.vsyncEnabled=false;state.render.taaEnabled=true;state.render.particlesEnabled=false;
    state.render.frustumCullingEnabled=false;
    state.editor.showFrameGraph=false;state.editor.showRenderSettings=false;
    state.editor.editorViewportGrid=false;state.editor.editorViewportSkybox=true;state.editor.editorViewportBackdrop=false;
    state.editor.sceneCamera.RequestFree();
    if(mode == "--probe-size") {
        renderer.SetFrameGraphProfiling(true);
        for(auto extent:{VkExtent2D{1280,720},VkExtent2D{1920,1080}}) {
            glfwSetWindowSize(renderer.GetGLFWWindow(),int(extent.width),int(extent.height));
            for(int i=0;i<8;++i){glfwPollEvents();scene.Update(0);renderer.Update(0);}
            int width=0,height=0;glfwGetFramebufferSize(renderer.GetGLFWWindow(),&width,&height);
            const auto& profile=renderer.GetFrameGraph().profileContext;
            std::cout<<"Requested "<<extent.width<<'x'<<extent.height<<" framebuffer "<<width<<'x'<<height<<" graph "<<profile.width<<'x'<<profile.height<<'\n';
        }
        renderer.Shutdown();scene.Shutdown();return 0;
    }
    const glm::vec3 cameraPosition{-145,10,-72},cameraTarget{-152,3,-84};
    const auto cameraWorld=glm::inverse(glm::lookAt(cameraPosition,cameraTarget,glm::vec3(0,1,0)));
    Require(state.editor.sceneCamera.SetFreeTransform(cameraWorld),"Cannot fix the benchmark camera");
    // Same Level asset and 2x transform as Bikers level::Init, without gameplay,
    // physics, rider animation or authored project files being changed.
    scene.LoadModel(&renderer,"Assets/Models/Level.glb",ModelPhysicsType::Static,0,glm::scale(glm::mat4(1),glm::vec3(2)));
    std::vector<flecs::entity> lights;
    for(int i=0;i<16;++i) {
        LightComponent light;
        light.type=i==0?LightType::Directional:i==1?LightType::Spot:LightType::Point;
        light.primaryDirectional=i==0;light.castsShadows=i<2;
        light.color={1,.9f,.8f};light.intensity=i==0?1.f:4.f;light.range=30;
        light.direction=i==0?glm::vec3(-.4f,-1,-.2f):glm::normalize(cameraTarget-cameraPosition);
        const auto position=i==1?cameraPosition:cameraTarget+glm::vec3(float(i%4-2)*5,3,float(i/4-2)*5);
        lights.push_back(scene.get_world().entity(("Benchmark light "+std::to_string(i)).c_str())
            .set<LocalTransform>({glm::translate(glm::mat4(1),position)})
            .set<WorldTransform>({glm::translate(glm::mat4(1),position)})
            .set<LightComponent>(light).set<EntityStatus>({i<2,false}));
    }
    renderer.SetFrameGraphProfiling(true);
    auto tick=[&](){glfwPollEvents();scene.Update(0);renderer.Update(0);Require(running,"Benchmark renderer stopped");};
    for(const auto extent: {VkExtent2D{1280,720},VkExtent2D{1920,1080}}) {
        glfwSetWindowSize(renderer.GetGLFWWindow(),int(extent.width),int(extent.height));glfwPollEvents();
        for(int scenario=0;scenario<(compareSsgi ? 1 : 3);++scenario) {
            const int lightCount=scenario==1?16:2;
            for(int i=0;i<16;++i)lights[i].set<EntityStatus>({i<lightCount,false});
            renderer.DisablePortalPreview();
            if(scenario==2) {
                const auto first=cameraWorld*glm::translate(glm::mat4(1),glm::vec3(0,0,-6))*glm::scale(glm::mat4(1),glm::vec3(2,2,1));
                const auto second=cameraWorld*glm::translate(glm::mat4(1),glm::vec3(0,0,-2))*glm::rotate(glm::mat4(1),glm::radians(180.f),glm::vec3(0,1,0))*glm::scale(glm::mat4(1),glm::vec3(2,2,1));
                renderer.SetPortalPreviewPair(first,cameraPosition,cameraTarget,second,cameraPosition,cameraTarget);
            }
            const std::string name=scenario==0?"Bikers Level / 2 lights":scenario==1?"Bikers Level / 16 lights":"Bikers Level / recursive Portal";
            // ABBA order reduces first-path/cache/clock bias. Both paths use
            // 1x+TAA; an extra Forward 4x+TAA block is a quality/cost reference.
            const std::array<RenderPath,5> paths{RenderPath::Forward,RenderPath::Deferred,RenderPath::Deferred,RenderPath::Forward,RenderPath::Forward};
            for(size_t block=0;block<(compareSsgi ? 4 : paths.size());++block) {
                state.render.path = compareSsgi ? RenderPath::Deferred : paths[block];
                state.render.ssgi.enabled = compareSsgi && (block == 1 || block == 2);
                state.render.msaaSamples = block == 4 ? 4 : 1;
                const std::string path = compareSsgi ? (state.render.ssgi.enabled ? "SSGI on" : "SSGI off") :
                    paths[block] == RenderPath::Deferred ? "Deferred" : "Forward";
                for(int i=0;i<60;++i)tick();
                const auto& warm=renderer.GetFrameGraph();
                Require(warm.profileContext.width==extent.width&&warm.profileContext.height==extent.height,"Benchmark target extent changed");
                Require(warm.profileContext.lights==uint32_t(lightCount),"Unexpected benchmark light count");
                if (compareSsgi) Require(std::any_of(warm.passes.begin(), warm.passes.end(), [](const auto& pass) {
                    return pass.name == "SSGI ray trace";
                }) == state.render.ssgi.enabled, "SSGI timing path did not match the requested setting");
                if(scenario==2)Require(std::count_if(warm.passes.begin(),warm.passes.end(),[](const auto& pass){return pass.name=="Portal A forward MRT"||pass.name=="Portal B forward MRT";})>1,"Benchmark Portal views were not scheduled");
                Distribution total;std::vector<Distribution> timings;std::vector<std::string> names,categories;
                uint64_t last=warm.frame;double bytes=0;std::string device;
                for(int attempt=0;total.values.size()<120&&attempt<180;++attempt) {
                    tick();const auto& graph=renderer.GetFrameGraph();
                    if(graph.frame==last||graph.timingState!=FrameGraph::TimingState::Ready)continue;
                    last=graph.frame;Require(graph.gpu.milliseconds.has_value(),"Missing benchmark GPU interval");
                    if(timings.empty())for(const auto& pass:graph.passes){timings.emplace_back();names.push_back(pass.name);categories.push_back(pass.category);}
                    Require(timings.size()==graph.passes.size(),"Pass topology changed during a frozen benchmark");
                    double sum=0;for(size_t p=0;p<timings.size();++p)if(graph.passes[p].gpu.milliseconds){const double value=*graph.passes[p].gpu.milliseconds;Require(std::isfinite(value)&&value>=0,"Invalid Pass GPU duration");timings[p].values.push_back(value);sum+=value;}
                    Require(sum<=*graph.gpu.milliseconds+.001,"Pass intervals overlap or belong to different frames");
                    total.values.push_back(*graph.gpu.milliseconds);bytes=double(graph.EstimatedBytes())/1048576.;device=graph.profileContext.device;
                    frames<<Csv(name)<<','<<extent.width<<','<<extent.height<<','<<lightCount<<','<<path<<','<<graph.profileContext.samples<<','<<block<<','<<graph.frame<<','<<*graph.gpu.milliseconds<<','<<bytes<<','<<graph.passes.size()<<'\n';
                }
                Require(total.values.size()==120,"Too few completed benchmark GPU samples");
                const uint32_t samples=renderer.GetFrameGraph().profileContext.samples;
                summary<<Csv(name)<<','<<extent.width<<','<<extent.height<<','<<lightCount<<','<<path<<','<<samples<<','<<block<<','<<total.Mean()<<','<<total.P95()<<','<<total.values.size()<<','<<bytes<<','<<Csv(device)<<'\n';
                for(size_t p=0;p<timings.size();++p)if(!timings[p].values.empty())
                    passes<<Csv(name)<<','<<extent.width<<','<<extent.height<<','<<lightCount<<','<<path<<','<<samples<<','<<block<<','<<p<<','<<Csv(names[p])<<','<<Csv(categories[p])<<','<<timings[p].Mean()<<','<<timings[p].P95()<<','<<timings[p].values.size()<<'\n';
                summary.flush();passes.flush();frames.flush();
                std::cout<<name<<" | "<<extent.width<<'x'<<extent.height<<" | "<<path<<' '<<samples<<"x + TAA | mean "<<total.Mean()<<" ms | p95 "<<total.P95()<<" ms\n"<<std::flush;
            }
        }
    }
    renderer.Shutdown();scene.Shutdown();
    std::cout << (compareSsgi ? "PASS SSGI GPU benchmark, 960 measured frames" : "PASS Forward / Deferred GPU benchmark, 3600 measured frames")
              << ", ABBA order and 60-frame warmups\n";
    return 0;
} catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';return 1;}
