#include "BadmintonProject.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Animation/AnimationSystem.hpp"
#include "Runtime/AudioSystem/AudioSystem.hpp"
#include "Runtime/Input/InputSystem.hpp"
#include "Runtime/Project/SceneDocumentValidation.hpp"
#include "Runtime/Scene/GameCameraEntity.hpp"
#include "Runtime/Scene/GameScene.hpp"
#include "Runtime/Scene/LightSerialization.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include "Runtime/UserState/GameplayState.hpp"
#include "CourtCamera.hpp"
#include "Guard.hpp"
#include "OnlineMatch.hpp"
#include "OnlineMenu.hpp"
#include "RacketLevel.hpp"
#include "StrokePoseSolver.hpp"
#include <glm/gtx/quaternion.hpp>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>

namespace badminton {
namespace {

using namespace engine;

Profile measure(const SkeletonInstance& actor) {
    SkeletonInstance sample(actor.asset);
    const int socket = actor.asset->FindNode("RacketSocket");
    if (socket<0) throw std::runtime_error("Badminton: player is missing RacketSocket.");
    Profile result{};
    auto& anim = sample.animator;
    const auto& clips = actor.asset->clips;
    for (size_t i=0;i<motionNames.size();++i) {
        if (!anim.Play(clips,motionNames[i]))
            throw std::runtime_error(std::string("Badminton: missing motion ")+motionNames[i]);
        auto& clip = result[i];
        clip.duration = clips[anim.animIndex].duration;
        if (!isStroke(static_cast<Motion>(i))) continue;
        for (const auto& event:actor.animator.events)
            if (event.animIndex==anim.animIndex && event.name=="RacketContact") clip.hit = event.time;
        if (!(clip.hit>0 && clip.hit<clip.duration))
            throw std::runtime_error(std::string("Badminton: missing or invalid RacketContact on ")+motionNames[i]);
        const auto racketAt=[&](float time) {
            anim.currentTime=time;
            AnimationSystem::EvaluatePreview(sample,glm::mat4(1));
            return glm::vec3(sample.globals[socket]*glm::vec4(0,.462f,0,1));
        };
        clip.center=racketAt(clip.hit);
        if (isDirect(static_cast<Motion>(i)))
            for (int j=0;j<int(clip.sweep.size());++j)
                clip.sweep[j]=racketAt(clip.hit+(j-int(clip.sweep.size()/2))*tick);
    }
    return result;
}

struct Key { const char* action; int key; };
constexpr Key bindings[] = {
    {"Court.Focus",GLFW_KEY_Q}, {"Court.FirstPerson",GLFW_KEY_C},
    {"Court.Clear",GLFW_KEY_J}, {"Court.Drop",GLFW_KEY_K}, {"Court.Drive",GLFW_KEY_L},
    {"Court.Smash",GLFW_KEY_SPACE}, {"Court.Assist",GLFW_KEY_H}, {"Court.Restart",GLFW_KEY_ENTER},
    {"Court.Stance",GLFW_KEY_TAB}, {"Court.Trajectory",GLFW_KEY_F8}, {"Court.View",GLFW_KEY_V},
    {"Court.Level",GLFW_KEY_F2}, {"Racket.Parry",GLFW_KEY_F}, {"Racket.Cancel",GLFW_KEY_E},
    {"Racket.Lock",GLFW_KEY_LEFT_CONTROL}, {"Racket.Grip",GLFW_KEY_G}, {"Racket.Finish",GLFW_KEY_X},
    {"Racket.Pause",GLFW_KEY_P}, {"Racket.Up",GLFW_KEY_UP}, {"Racket.Left",GLFW_KEY_LEFT},
    {"Racket.Right",GLFW_KEY_RIGHT}, {"Racket.Music",GLFW_KEY_M}
};
constexpr Key sharedKeys[] = {
    {"MoveForward",GLFW_KEY_UP}, {"StrafeLeft",GLFW_KEY_LEFT}, {"StrafeRight",GLFW_KEY_RIGHT},
#ifndef STEER_PLAYER_ONLY
    {"PrintCameraPos",GLFW_KEY_P}, {"SSAOToggle",GLFW_KEY_P}
#endif
};
#ifndef STEER_PLAYER_ONLY
constexpr Key gmBindings[] = {
    {"Court.FocusSlower",GLFW_KEY_LEFT_BRACKET}, {"Court.FocusFaster",GLFW_KEY_RIGHT_BRACKET},
    {"Court.Mode",GLFW_KEY_F9}, {"Court.Repeat",GLFW_KEY_F7}, {"Court.ResetFeed",GLFW_KEY_BACKSPACE},
    {"Court.Zones",GLFW_KEY_F6}, {"Court.Speed",GLFW_KEY_F3}, {"Court.Step",GLFW_KEY_F5}
};
constexpr std::array feedKeys{"Court.Feed0","Court.Feed1","Court.Feed2","Court.Feed3","Court.Feed4",
                              "Court.Feed5","Court.Feed6","Court.Feed7","Court.Feed8","Court.Feed9"};
// Renderer shortcuts bypass gameplay focus. Yield these keys for the
// lifetime of the badminton runtime scene, then restore them on Stop.
constexpr Key renderKeys[] = {
    {"Default",GLFW_KEY_1}, {"DebugMipmap",GLFW_KEY_2}, {"DebugDepth",GLFW_KEY_3},
    {"DebugDerivatives",GLFW_KEY_4}, {"DebugMosaic",GLFW_KEY_5}, {"DebugOverdraw",GLFW_KEY_6},
    {"DebugOvershading",GLFW_KEY_7}
};
#endif

// A cut under the cork turns the skirt over the cork. Use shuttle time
// so GM speed changes and single stepping preserve the same orientation.
glm::vec3 featherAxis(const Match& m,glm::vec3 velocity,bool impact) {
    const auto flight=-glm::normalize(velocity);
    const auto& spin=m.spin;
    constexpr float settle=.56f;
    if (impact || m.lastShot!=Shot::SpinNet || spin.elapsed>=settle || glm::length(spin.outgoing)<.001f)
        return flight;
    const float t=spin.elapsed/settle;
    const auto axis=glm::normalize(glm::vec3(1.f,.24f*spin.side,.44f*spin.side));
    const auto outgoing=-glm::normalize(spin.outgoing);
    const auto incoming=glm::length(spin.incoming)>.001f ? -glm::normalize(spin.incoming) : outgoing;
    // Fix the turnover plane at launch even for a near-180-degree return.
    // Two turns decay as the skirt comes back in line with the flight.
    const auto turn=glm::slerp(glm::quat(1,0,0,0),glm::rotation(incoming,outgoing),
                               glm::smoothstep(0.f,.36f,t));
    const auto follow=glm::rotation(outgoing,flight);
    return glm::angleAxis(2.f*glm::two_pi<float>()*t*(2-t),axis)*(follow*(turn*incoming));
}

class MatchScene final : public GameScene {
public:
    explicit MatchScene(bool second=false):startOnSecond(second) {}
    MatchScene(bool second,LocalOpponent opponent):MatchScene(second) { menu.prepareLocal(std::move(opponent)); }
private:
    const bool startOnSecond;
    bool inClash=false;
    racket::Level clash;
    struct VenuePart { flecs::entity entity; bool authoredVisible; };
    struct Placement { glm::mat4 world; bool visible; };
    std::vector<VenuePart> depot,court,stands;
    std::map<std::string, std::map<uint32_t, Placement>> otherLayout;
    std::vector<std::pair<flecs::entity,LightComponent>> courtLamps;
    std::map<std::string,LightComponent> otherVenueLights;
    flecs::entity net;
    glm::mat4 netTransform{1.f};
    SceneManager* scene = nullptr;
    InputSystem* input = nullptr;
    RenderSystem* renderer = nullptr;
    GameplayState* game = nullptr;
    AudioSystem* audio = nullptr;
    flecs::entity roots[3];
    std::shared_ptr<SkeletonInstance> actors[2];
    StrokePoseSolver solver,opponentSolver;
    struct ImpactPose {
        bool visible=false;
        float held=0;
        unsigned swing=0, step=0;

        // Keep contact for one rendered sample even if multiple ticks arrived
        // at once. Sub-tick redraws must not rewind the simulation.
        void update(const Match& m) {
            if (!m.contact || !m.hud.swinging) visible=false;
            else if (swing!=m.contact->swing) {
                swing=m.contact->swing;
                step=m.simulationStep;
                held=std::max(0.f,m.players[0].elapsed-m.contact->elapsed);
                visible=true;
            } else if (m.simulationStep!=step) visible=false;
        }
    } impact[2];
    Profiles profiles;
    std::optional<Match> offline;
    std::unique_ptr<OnlineMatch> online;
    OnlineMenu menu;
    Match* match=nullptr;
#ifndef STEER_PLAYER_ONLY
    std::optional<Match> inactive;
#endif
    CourtInput pending{}; // keep edges until the next simulation tick
    GuardInput guardInput;
    bool firstUpdate = true;
    float accumulator = 0;
    float fadeScale = 1;
    CourtCamera camera;
    hud_detail::ReachMarkers reachMarkers;
    glsl::FocusVolumeParameters volume{};
    float focusFade=0, aimFade=0;
    int shoulderNode=-1, elbowNode=-1;
    int handNode=-1, socketNode=-1, headNode=-1, chestNode=-1;
    float cameraAdvance=0;
    bool cameraAfterPose=false;
    float viewAspect = 16.f/9.f;
    bool previousPad[GLFW_GAMEPAD_BUTTON_LAST+1]{};
    bool refreshPad=false;
    std::array<Motion,2> current{Motion::Ready,Motion::Ready};

    const Match& playerView(int i) const {
        return i && match->hud.online ? online->remote() : *match;
    }

    std::string_view visualClip(int i) const {
        const auto& h=playerView(i).hud;
        return guardClip(match->players[i].motion,!i || h.online ? h.readyGuard() : Guard::Neutral,h.highStance);
    }

    void syncActors() {
        guardInput.reset();
        reachMarkers={};
        solver.reset();
        opponentSolver.reset();
        for (int i=0;i<2;++i) {
            const auto& p=match->players[i];
            const auto& view=playerView(i);
            impact[i]={};
            impact[i].swing=view.contact ? view.contact->swing : 0;
            current[i]=p.motion;
            auto& actor=*actors[i];
            actor.animator.looping = !p.striking() && p.motion!=Motion::SwitchStance;
            if (!actor.animator.Play(actor.asset->clips,visualClip(i)))
                throw std::runtime_error("Badminton: missing clip "+std::string(visualClip(i)));
            actor.animator.currentTime = (!i || view.hud.online) && p.striking() ? view.strokePoseTime() : p.elapsed;
        }
    }

    void resetVolume() {
        focusFade=aimFade=0;
        volume={};
        renderer->SetFocusVolume(volume);
    }

    void presentVolume(float advance) {
        const auto& h=match->hud;
        if (menu.visible() || h.needsFocus || (!h.focused && !camera.inCloseUp())) {
            if (focusFade>0) resetVolume();
            return;
        }
        // Freeze with the replay clock. Fade the last geometry on exit,
        // without following an outgoing shuttle back across the net.
        focusFade=std::clamp(focusFade+(h.focused?advance/.18f:-advance/.12f),0.f,1.f);
        if (h.focused) {
            const auto zone=reachZone(h.readyGuard(),h.zoneOffset());
            const auto center=h.player+rotate(zone.center,h.playerTurn);
            const auto launch=precisionVelocity(h.focusAim);
            aimFade=std::clamp(aimFade+(h.precisionAiming?advance:-advance)/.06f,0.f,1.f);
            volume.centerAndStrength=glm::vec4(center,0);
            volume.radiiAndYaw=glm::vec4(zone.radii,h.playerTurn);
            volume.apexAndBlend=glm::vec4(h.shuttle,glm::smoothstep(0.f,1.f,aimFade));
            // Show the initial launch direction, not a gravity-corrected target.
            volume.coneVectorAndSrgb=glm::vec4(glm::normalize(launch)*glm::mix(2.0f,10.f,h.focusAim.power),0);
        } else aimFade=0;
        volume.centerAndStrength.w=.80f*glm::smoothstep(0.f,1.f,focusFade);
        renderer->SetFocusVolume(volume);
    }

    void presentClash(float advance) {
        input->SetGameplayUsesMiddleMouse(!menu.visible() && !clash.isPaused());
        const auto& m=clash.match();
        const bool still=advance==0 || (m.stop && m.eventAge>=std::lround(advance*racket::hz));
        for (int i=0;i<2;++i) {
            const auto& p=m.display(i);
            scene->set_local_transform(roots[i],glm::rotate(glm::translate(glm::mat4(1),p.pos),p.yaw,{0,1,0}));
            clash.poses[i].present(*actors[i],profiles[i],p,m.display(1-i),advance,still);
        }
        const auto cameraPose=clash.camera(advance,viewAspect);
        game->camera.SetCinematicTransform(cameraPose,clash.fov());
    }

    void presentCourtCamera(float advance,const FocusFrame* frame=nullptr) {
        const auto pose=camera.update(*match,advance,viewAspect,frame);
        game->camera.SetCinematicTransform(pose,camera.verticalFov());
    }

    void bindSingles() {
        actors[0]->poseModifier=[this](SkeletonInstance& rig,const glm::mat4&) {
            if (match) solver.modify(rig,*match,impact[0].visible);
        };
        actors[1]->poseModifier={};
        syncActors();
    }

    // F2 shares the live players and match state. The other venue imports
    // flat GLB parts, so apply the saved hierarchy once when it is loaded.
    void readOtherVenue() {
        std::ifstream file(startOnSecond ? "Scenes/Main.scene.json" : "Scenes/RacketClash.scene.json");
        if (!file) return; // Single-level packages can rely on GLB defaults.
        const auto doc=nlohmann::json::parse(file,nullptr,false);
        if (!doc.contains("entities")) return;
        ValidateSceneDocument(doc);
        std::map<std::string,const nlohmann::json*> entries;
        for (const auto& entry:doc["entities"]) {
            entries.emplace(entry.at("id").get<std::string>(),&entry);
            if (entry.contains("light"))
                otherVenueLights.emplace(entry.at("id").get<std::string>(),DeserializeLight(entry["light"]));
        }
        for (const auto& entry:doc["entities"]) {
            if (!entry.contains("model")) continue;
            const auto& ref=entry.at("model");
            const auto id=ref.at("instance").get<std::string>();
            if (id!="Depot02" && id!="RacketHall" && id!="Court") continue;
            Placement placement{glm::mat4(1.f),true};
            for (const auto* node=&entry; ; ) {
                placement.world=scene_document_detail::Matrix(node->at("transform"),"venue.transform")*placement.world;
                placement.visible &= node->at("status").at("visible").get<bool>();
                if (node->at("parent").is_null()) break;
                node=entries.at(node->at("parent").get<std::string>());
            }
            otherLayout[id].emplace(ref.at("part").get<uint32_t>(),placement);
        }
    }

    void showVenuePart(std::vector<VenuePart>& parts,const char* model,const char* path,bool visible) {
        if (visible && parts.empty()) {
            scene->LoadDocumentModel(renderer,path,ModelPhysicsType::Static,-1.f,glm::mat4(1.f));
            const auto id=scene->ModelImports().back().id;
            const auto layout=otherLayout.find(model);
            scene->get_world().each([&](flecs::entity e,const ModelPartSource& part) {
                if (part.instance!=id) return;
                bool authoredVisible=true;
                if (layout!=otherLayout.end()) {
                    const auto saved=layout->second.find(part.part);
                    authoredVisible=saved!=layout->second.end() && saved->second.visible;
                    if (saved!=layout->second.end()) scene->set_local_transform(e,saved->second.world);
                }
                parts.push_back({e,authoredVisible});
            });
        }
        for (auto [e,authoredVisible]:parts) e.set<EntityStatus>({visible && authoredVisible,false});
    }

    void showVenue(bool enabled) {
        // Depot02 includes its own floor. Legacy singles documents share Court.
        constexpr auto depotPath="Assets/Models/Depot02.glb";
        const bool useDepot=!enabled && (!depot.empty() || (startOnSecond && std::filesystem::is_regular_file(depotPath)));
        if (enabled && otherVenueLights.empty() && otherLayout.empty()) readOtherVenue();
        showVenuePart(depot,"Depot02",depotPath,useDepot);
        showVenuePart(court,"Court","Assets/Models/Court.glb",!useDepot);
        showVenuePart(stands,"RacketHall","Assets/Models/RacketHall.glb",enabled);
        // Both venues reuse the same light entities. Only read the other rig
        // once, and leave the loaded document's authored lights intact.
        if (enabled) {
            scene->get_world().each([&](flecs::entity e,const SceneEntityIdentity& id,LightComponent& lamp) {
                const auto& n=id.value;
                if (n!="key" && n!="fill" && n!="rim" && n!="top-Near" && n!="top-Far") return;
                const auto other=otherVenueLights.find(n);
                const bool found=other!=otherVenueLights.end();
                courtLamps.emplace_back(e,startOnSecond && found ? other->second : lamp);
                if (!startOnSecond && found) lamp=other->second;
                if (n=="key") {
                    lamp.intensity=3.25f;
                    lamp.color={1.f,.91f,.81f};
                    lamp.shadow.filterRadius=2.55f;
                } else if (n=="rim") {
                    lamp.color={.44f,.67f,1.f};
                    lamp.intensity=1.14f;
                } else if (n=="fill") lamp.intensity=.29f;
                else {
                    lamp.intensity=2.15f;
                    lamp.color={.83f,.95f,1.f};
                }
            });
        } else {
            for (auto& [e,lamp]:courtLamps) if (e.is_valid()) e.set<LightComponent>(lamp);
            courtLamps.clear();
        }
    }

    void switchLevel() {
        resetVolume();
        inClash=!inClash;
        showVenue(inClash);
        clash.sound(audio,inClash);
        refreshPad=true;
        pending={};
        accumulator=0;
        for (auto key:sharedKeys) {
            if (inClash) input->UnmapKeyboardAction(key.action,key.key);
            else input->MapKeyboardAction(key.action,key.key);
        }
        const auto parked=glm::translate(glm::mat4(1),glm::vec3(0,-25,0));
        if (net.is_valid()) scene->set_local_transform(net,inClash?parked:netTransform);
        if (inClash) {
            input->SetGameplayUsesMiddleMouse(false);
            scene->set_local_transform(roots[2],parked);
            clash.resume();
            for (int i=0;i<2;++i) {
                actors[i]->poseModifier=[this,i](SkeletonInstance& rig,const glm::mat4&) {
                    const auto& m=clash.match();
                    clash.poses[i].modify(rig,m.display(i),m.display(1-i));
                };
            }
            presentClash(0);
        } else {
            bindSingles();
            present(0,true);
        }
    }

    void UpdatePresentation(float) override {
        if (!match) return;
        if (inClash) {
            const auto& m=clash.match();
            clash.feedback.startFrame(m);
            for (int i=0;i<2;++i) {
                const auto& a=*actors[i];
                const auto& world=roots[i].get<WorldTransform>().matrix;
                const auto point=[&](const char* name) {
                    return world*a.globals[a.asset->FindNode(name)];
                };
                const auto socket=point("RacketSocket");
                auto& track=clash.feedback.track[i];
                track.knee[0]=glm::vec3(point("LeftLowerLeg")[3]);
                track.knee[1]=glm::vec3(point("RightLowerLeg")[3]);
                track.foot[0]=glm::vec3(point("LeftFoot")[3]);
                track.foot[1]=glm::vec3(point("RightFoot")[3]);
                track.record(m,i,glm::vec3(point("Head")[3]),glm::vec3(point("Chest")[3]),
                    glm::vec3(socket*glm::vec4(0,.32f,0,1)),glm::vec3(socket*glm::vec4(0,.59f,0,1)));
            }
            clash.feedback.finishFrame(m);
            return;
        }
        const bool contactFrame=impact[0].visible;
        if (contactFrame && match->hud.gm)
            solver.measure(*actors[0],*match);
        // Read the displayed arm after footwork, clip blending and IK, even
        // on frames that hold a sub-tick contact or a planted wrist.
        const auto& rig=*actors[0];
        const auto& root=roots[0].get<WorldTransform>().matrix;
        const auto joint=[&](int node){return glm::vec3(root*rig.globals[node][3]);};
        const auto hand=joint(handNode);
        const auto forearm=glm::mix(joint(elbowNode),hand,.5f);
        auto& hud=match->hud;
        hud.guardAnchor=glm::mix(forearm,joint(shoulderNode),glm::smoothstep(0.f,1.f,hud.stanceBlend));
        if (!cameraAfterPose) return;
        cameraAfterPose=false;
        const FocusFrame frame{
            hand,
            glm::vec3(root*rig.globals[socketNode]*glm::vec4(bedCenter,1)),
            contactFrame ? match->contact->cork : match->shuttle.pos, contactFrame,
            joint(headNode),joint(chestNode)
        };
        presentCourtCamera(cameraAdvance,&frame);
        PublishGameCameraPose(scene->get_world(),game->camera);
    }

    void Init(RenderSystem* render,SceneManager* world,PhysicsSystem*,InputSystem* keys,EventSystem*,
              GameplayState* state,AnimationSystem*,AudioSystem* sound) override {
        InitBase(render);
        renderer = render;
        scene = world;
        game = state;
        input = keys;
        audio = sound;
        // Use persistent scene IDs, independent of translated entity labels.
        auto& ecs = scene->get_world();
        ecs.each([&](flecs::entity e,const SceneEntityIdentity& id) {
            if (id.value=="Player_A") roots[0]=e;
            if (id.value=="Player_B") roots[1]=e;
            if (id.value=="Shuttle") roots[2]=e;
            if (id.value=="Net") net=e;
        });
        ecs.each([&](flecs::entity e,const ModelPartSource& part) {
            const bool visible=e.get<EntityStatus>().should_render;
            if (part.instance=="Depot02") depot.push_back({e,visible});
            if (part.instance=="Court") court.push_back({e,visible});
            if (part.instance=="RacketHall") stands.push_back({e,visible});
        });
        ecs.each([&](const ModelPartSource& source,const AnimatorComponent& animator) {
            if (source.instance=="Player_A") actors[0]=animator.instance;
            if (source.instance=="Player_B") actors[1]=animator.instance;
        });
        for (const auto& e:roots)
            if (!e.is_valid()) throw std::runtime_error("Badminton requires Player_A, Player_B and Shuttle in Main.");
        if (!actors[0] || !actors[1]) throw std::runtime_error("Badminton requires two animated players.");
        profiles={measure(*actors[0]),measure(*actors[1])};
        shoulderNode=actors[0]->asset->FindNode("RightUpperArm");
        elbowNode=actors[0]->asset->FindNode("RightLowerArm");
        handNode=actors[0]->asset->FindNode("RightHand");
        socketNode=actors[0]->asset->FindNode("RacketSocket");
        headNode=actors[0]->asset->FindNode("Head");
        chestNode=actors[0]->asset->FindNode("Chest");
        if (shoulderNode<0 || elbowNode<0 || handNode<0 || headNode<0 || chestNode<0)
            throw std::runtime_error("Badminton: missing racket arm, head or chest joints.");
        solver.bind(*actors[0]);
        if (net.is_valid() && !startOnSecond) netTransform=net.get<LocalTransform>().matrix;
#ifdef STEER_PLAYER_ONLY
        offline.emplace(profiles);
#else
        offline.emplace(profiles,true);
        inactive.emplace(profiles);
        for (auto key:renderKeys) input->UnmapKeyboardAction(key.action,key.key);
        for (auto key:gmBindings) input->MapKeyboardAction(key.action,key.key);
        for (int n=0;n<int(feedKeys.size());++n) {
            input->MapKeyboardAction(feedKeys[n],GLFW_KEY_0+n);
            input->MapKeyboardAction(feedKeys[n],GLFW_KEY_KP_0+n);
        }
#endif
        match=&*offline;
        menu.bind(*input);
        if (!startOnSecond) bindSingles();
        for (auto key:bindings) input->MapKeyboardAction(key.action,key.key);
        input->MapMouseButtonAction("Court.Light",GLFW_MOUSE_BUTTON_LEFT);
        input->MapMouseButtonAction("Court.Heavy",GLFW_MOUSE_BUTTON_RIGHT);
        input->MapMouseButtonAction("Court.FocusShot",GLFW_MOUSE_BUTTON_MIDDLE);
        if (audio) for (const char* cue:{"serve","hit","smash","net","floor","point"})
            audio->LoadSound(cue,std::string("Assets/Sounds/")+cue+".wav");
        CameraSettings settings;
        settings.mode = CameraMode::Free;
        settings.automaticFov = settings.occlusionFadeEnabled = false;
        const auto initialPose=camera.update(*match,0,viewAspect);
        settings.fov = camera.verticalFov();
        settings.nearPlane = .05f;
        settings.farPlane = 100.f;
        game->camera.ApplySettings(settings,initialPose,game->player.State());
        game->camera.BeginCinematic();
        renderer->SetGameContentUiEnabled(true);
        renderer->SetGameHudCallbacks([this](const HudData&, const ImVec2& origin,const ImVec2& size) {
            if (size.x<1 || size.y<1 || !match) return;
            const auto& lens = game->camera.State();
            auto& hud = match->hud;
            viewAspect=size.x/size.y;
            if (menu.visible()) {
                menu.draw(origin,size,inClash?clash.needsFocus:hud.needsFocus,inClash);
                return;
            }
            const auto vp=glm::perspectiveRH_ZO(glm::radians(lens.cameraFov),viewAspect,
                lens.nearPlane,lens.farPlane)*glm::inverse(lens.camera2world);
            if (inClash) {
                racket::drawHud(clash.match(),clash.side(),clash.online(),clash.isPaused(),
                                clash.needsFocus,vp,origin,size,clash.feedback,clash.selected(),
                                clash.freeView(),clash.showGuide(),clash.gamepad());
                if (clash.online() && !clash.showGuide()) menu.drawSpeed(origin,size,clash.rates(),true);
                return;
            }
            hud.viewProjection=vp;
            if (impact[0].visible && match->contact) {
                // The renderer skipped the contact tick. Draw the same
                // instant for both the shuttle mesh and its screen marker.
                auto sample=hud;
                sample.shuttle=match->contact->cork;
                sample.player=match->contact->base;
                sample.playerTurn=match->contact->turn;
                sample.focusOffset=match->contact->focusOffset;
                sample.jump=match->contact->jump;
                sample.pathNext=1;
                sample.tailCount=0;
                drawHud(sample,origin,size,reachMarkers);
            } else if (impact[1].visible) {
                auto sample=hud;
                sample.shuttle=offset(1,online->remote().contact->cork,0);
                sample.pathNext=1;
                sample.tailCount=0;
                drawHud(sample,origin,size,reachMarkers);
            } else drawHud(hud,origin,size,reachMarkers);
            if (hud.online) menu.drawSpeed(origin,size,online->rates(),false,hud.focused);
            if (!hud.online && !hud.paused && !hud.focused && !hud.serveDial()) racket::drawLevelHint(origin,size);
        },{});
        if (startOnSecond) switchLevel();
        else {
            showVenue(false);
            present(0,false);
        }
    }

    void poll(float dt) {
        auto& h = match->hud;
        auto& buffered=pending.controls;
        GLFWgamepadstate pad{};
        bool connected=false;
        for (int n=GLFW_JOYSTICK_1;n<=GLFW_JOYSTICK_LAST;++n) {
            if (glfwJoystickIsGamepad(n) && glfwGetGamepadState(n,&pad)) { connected=true; break; }
        }
        bool pressed[GLFW_GAMEPAD_BUTTON_LAST+1];
        for (int i=0;i<=GLFW_GAMEPAD_BUTTON_LAST;i++) {
            pressed[i]=!refreshPad && pad.buttons[i] && !previousPad[i];
            previousPad[i]=pad.buttons[i]!=0;
        }
        refreshPad=false;
        const auto edge = [&](int b) { return pressed[b]; };
        const auto key = [&](const char* action) { return input->IsGameplayActionPressed(action); };
        const bool gamepadStart = edge(GLFW_GAMEPAD_BUTTON_START);
        const bool gamepadA = edge(GLFW_GAMEPAD_BUTTON_A);
        const bool gamepadStance = edge(GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER);
        const bool gamepadView = edge(GLFW_GAMEPAD_BUTTON_RIGHT_THUMB);
        if (gamepadStart || gamepadA || gamepadStance || gamepadView || edge(GLFW_GAMEPAD_BUTTON_LEFT_BUMPER) ||
            edge(GLFW_GAMEPAD_BUTTON_X) || edge(GLFW_GAMEPAD_BUTTON_B) || edge(GLFW_GAMEPAD_BUTTON_Y) ||
            (connected && (std::abs(pad.axes[0])>.2f || std::abs(pad.axes[1])>.2f))) h.gamepad = true;
        for (auto b:bindings) if (key(b.action)) h.gamepad = false;
        if (key("MenuBack")) h.gamepad=false;
        if (key("Court.Trajectory")) h.showTrajectory=!h.showTrajectory;
        if (key("Court.View") || gamepadView) h.shoulderView=!h.shoulderView;
        if (key("Court.FirstPerson")) h.firstPerson=!h.firstPerson;
#ifndef STEER_PLAYER_ONLY
        if (key("Court.Zones")) h.showZones=!h.showZones;
        // Keep the full live match (including its ball, AI RNG and queued
        // return) suspended while the developer takes practice shots.
        if (!h.online && key("Court.Mode")) {
            std::swap(*match,*inactive);
            h.showTrajectory=inactive->hud.showTrajectory;
            h.showZones=inactive->hud.showZones;
            h.shoulderView=inactive->hud.shoulderView;
            h.firstPerson=inactive->hud.firstPerson;
            if (h.gm) match->resetPractice();
            h.gamepad=h.needsFocus=false;
            buffered={};
            accumulator=0;
            syncActors();
            return;
        }
#endif
        const bool paused = h.paused || h.phase==Phase::Finished;
#ifndef STEER_PLAYER_ONLY
        if (!paused && h.gm) {
            buffered.focusSpeedSteps+=int(key("Court.FocusFaster"))-int(key("Court.FocusSlower"));
            if (key("Court.Repeat")) buffered.toggleRepeat=!buffered.toggleRepeat;
            if (key("Court.ResetFeed")) buffered.resetFeed=true;
            for (int n=0;n<int(feedKeys.size());++n)
                if (key(feedKeys[n])) buffered.feed=n;
            if (buffered.feed>=0 || buffered.toggleRepeat || buffered.resetFeed) h.gamepad=false;
        }
#endif
        if (paused && (key("Court.Restart") || gamepadA)) {
            if (h.online) {
                pending.rematch=true;
                return;
            }
            match->restart();
            syncActors();
            buffered={};
            accumulator=0;
        } else if (!h.online && (key("MenuBack") || gamepadStart) && h.phase!=Phase::Finished) {
            h.paused=!h.paused;
            guardInput.reset();
            buffered={};
        } else if (!paused) {
            // The mouse reports one delta per rendered frame, even if the
            // fixed-step simulation below advances several times.
            // While locked, travel belongs to the shot and never to a
            // guard change. Accumulate only until the middle press.
            // A local selection may be several ticks ahead of the simulation.
            auto& guard=h.online ? pending.guard : h.guard;
            auto& assisted=h.online ? pending.assisted : h.assisted;
            const auto delta=input->GetMouseDelta();
            const bool focusKey=key("Court.Focus");
            if (h.ownServe() || h.focusGuard!=Guard::Neutral || buffered.toggleFocus) guardInput.reset();
            else {
                guard=guardInput.sample(delta,dt,guard);
                if (!focusKey) camera.mouseLook(h,delta);
            }
            const auto selected=h.focusGuard!=Guard::Neutral ? h.focusGuard : guard;
            if (focusKey) buffered.toggleFocus=!buffered.toggleFocus;
            const bool aiming=!h.swinging && (h.ownServe() ? !h.queued : h.focused && !buffered.toggleFocus);
            const bool locked=buffered.swing && buffered.swing->button==Swing::Button::Precision;
            if (aiming && !locked) {
                buffered.aimDelta+=delta;
                buffered.powerSteps+=input->GetScrollY();
                if (buffered.aimDelta!=glm::vec2{} || buffered.powerSteps!=0) h.gamepad=false;
            }
            const bool left=key("Court.Light"),right=key("Court.Heavy");
            if (aiming && key("Court.FocusShot")) {
                buffered.swing=Swing{selected,Swing::Button::Precision};
                h.gamepad=false;
            } else if (!locked && (left || right)) {
                const bool both=input->IsGameplayActionHeld("Court.Light") &&
                                input->IsGameplayActionHeld("Court.Heavy");
                bufferMouseSwing(buffered.swing,selected,left,right,both);
                h.gamepad=false;
            }
            if (key("Court.Assist") || edge(GLFW_GAMEPAD_BUTTON_LEFT_BUMPER)) assisted=!assisted;
            if (key("Court.Stance") || gamepadStance) buffered.toggleStance=!buffered.toggleStance;
            if (key("Court.Clear") || edge(GLFW_GAMEPAD_BUTTON_X)) buffered.stroke=Shot::Clear;
            if (key("Court.Drop") || gamepadA) buffered.stroke=Shot::Drop;
            if (key("Court.Drive") || edge(GLFW_GAMEPAD_BUTTON_B)) buffered.stroke=Shot::Drive;
            if (key("Court.Smash")) buffered.space=true;
            if (edge(GLFW_GAMEPAD_BUTTON_Y)) buffered.stroke=Shot::Smash;
            buffered.direction = {input->GetActionValue("StrafeRight")-input->GetActionValue("StrafeLeft"),
                                  input->GetActionValue("MoveForward")-input->GetActionValue("MoveBackward")};
            // Fast includes RT. Only a keyboard Shift chord selects a stance.
            // Latch the axis with the edge across sub-tick renders and GM steps.
            const bool shift=input->IsGameplayActionHeld("ReleaseMouseModifier");
            const bool release=input->IsGameplayActionHeld("ReleaseMouse");
            buffered.dashHeld=shift && !release;
            const bool chord=shift && (key("MoveForward") || key("MoveBackward"));
            if ((key("Fast") || chord) && !release) {
                buffered.dash=true;
                buffered.dashAxis=shift ? buffered.direction.y : 0.f;
                h.gamepad=!shift;
            }
        }
    }

    void leaveOnline(const char* error=nullptr) {
        if (error) menu.fail(error);
        actors[1]->poseModifier={};
        match=&*offline;
        online.reset();
        pending={};
        accumulator=0;
        syncActors();
    }

    bool updateMenu() {
        using Action=OnlineMenu::Action;
        const auto action=menu.update(*input);
        if (action==Action::Leave) {
            leaveOnline();
            return true;
        }
        if (action==Action::Host || action==Action::Join) {
            online=std::make_unique<OnlineMatch>(profiles,action==Action::Host,menu.address,menu.port,menu.scope());
            if (action==Action::Host) menu.listening(online->port());
        }
        if (online) {
            online->poll();
            if (const auto* error=online->error()) leaveOnline(error);
            else if (online->ready() && !match->hud.online) {
                match=&online->local();
                match->hud.shoulderView=offline->hud.shoulderView;
                match->hud.firstPerson=offline->hud.firstPerson;
                match->hud.showTrajectory=offline->hud.showTrajectory;
                menu.connected(match->hud.host);
                opponentSolver.bind(*actors[1]);
                actors[1]->poseModifier=[this](SkeletonInstance& rig,const glm::mat4&) {
                    if (online) opponentSolver.modify(rig,online->remote(),impact[1].visible);
                };
                syncActors();
                return true; // Do not carry the join/host key into the first serve.
            }
        }
        return menu.visible();
    }

    float advanceOffline(float dt) {
        auto& m=*match;
        auto& buffered=pending.controls;
        Controls c=buffered;
        float advance=std::clamp(dt,0.f,.10f);
#ifndef STEER_PLAYER_ONLY
        if (m.hud.gm) {
            auto& mode=m.hud.slowMode;
            if (input->IsGameplayActionPressed("Court.Speed")) mode=(mode+1)%3;
            const bool single=input->IsGameplayActionPressed("Court.Step");
            if (single) mode=2;
            if (mode==1) advance*=.25f;
            if (mode==2) {
                accumulator=0;
                advance=single?tick:0;
            }
        }
#endif
        accumulator+=advance;
        while (accumulator>=tick) {
            m.stepFrame(c);
            accumulator-=tick;
            c.stroke.reset();
            c.swing.reset();
            c.toggleStance=c.toggleRepeat=c.resetFeed=false;
            c.toggleFocus=c.space=c.dash=false;
            c.focusSpeedSteps=0;
            c.aimDelta={};
            c.powerSteps=0;
            c.feed=-1;
            buffered={};
        }
        return advance;
    }

    void Update(float dt) override {
        if (!match) return;
        menu.controls(*input,inClash);
        const bool focused=input->IsGameplayInputEnabled();
        if (firstUpdate && focused) {
            firstUpdate=false;
            if (!renderer->GetEditorPlayController() && !menu.localTest()) input->SetMouseCaptured(true);
        }
        if (!online && !clash.online() && !menu.visible() && input->IsGameplayActionPressed("Court.Level")) {
            switchLevel();
            return;
        }
        if (inClash) {
            presentClash(clash.update(*input,menu,audio,dt));
            return;
        }
        const bool inMenu=updateMenu();
        auto& m=*match;
        m.hud.needsFocus=!focused;
        if (inMenu || !focused) {
            refreshPad=true; // Ignore buttons held across focus/connection changes.
            guardInput.reset();
            pending.controls={};
            pending.rematch=false;
            if (inMenu || !m.hud.online) {
                pending={};
                present(0,true);
                return;
            }
        } else poll(dt);
        if (!m.hud.online && (m.hud.paused || m.hud.phase==Phase::Finished)) {
            present(0,true);
            return;
        }
        const auto hits=m.contacts, points=m.points;
        const auto previousPhase=m.hud.phase;
        float advance=0;
        if (m.hud.online) {
            // Losing focus sends neutral input; the other peer must keep playing.
            advance=tick*online->update(dt,pending,menu.inputWindow(focused),menu.speeds());
            if (const auto* error=online->error()) {
                leaveOnline(error);
                present(0,true);
                return;
            }
            if (previousPhase==Phase::Finished && m.hud.phase!=Phase::Finished) syncActors();
            if (m.hud.phase==Phase::Finished && previousPhase==Phase::Finished) advance=0;
        } else advance=advanceOffline(dt);
        if (audio && hits<m.contacts) {
            const auto shot=m.lastShot;
            audio->PlayOneShot(shot==Shot::Smash || shot==Shot::NetKill ? "smash" :
                shot==Shot::ShortServe || shot==Shot::LongServe ? "serve" : "hit");
        }
        const bool feedEnded = m.hud.gm && previousPhase==Phase::Rally && m.hud.phase==Phase::Practice &&
                               m.hud.verdict!=Verdict::None;
        if (audio && (points<m.points || feedEnded)) {
            audio->PlayOneShot(m.hud.verdict==Verdict::Net ? "net" : "floor");
            if (!feedEnded) audio->PlayOneShot("point");
        }
        present(dt,advance==0,advance);
    }

    void present(float dt,bool frozen,float advance=0) {
        const auto& m=*match;
        input->SetGameplayUsesMiddleMouse(!menu.visible() && (m.hud.focused || m.hud.ownServe()) && !m.hud.paused);
        const float scale=dt>0 && advance>0?advance/dt:fadeScale;
        impact[0].update(m);
        if (m.hud.online) impact[1].update(online->remote());
        match->hud.player=m.players[0].pos;
        match->hud.playerTurn=m.players[0].turn;
        presentVolume(advance);
        for (int i=0;i<2;++i) {
            auto p=m.players[i];
            const auto& view=playerView(i);
            if ((!i || m.hud.online) && p.striking()) p.elapsed=view.strokePoseTime(impact[i].held);
            if (impact[i].visible) {
                p.pos=offset(i,view.contact->base,0);
                p.turn=view.contact->turn;
                p.elapsed=view.contact->elapsed;
            }
            const float yaw = (i==1 ? glm::pi<float>() : 0.f)+p.turn;
            scene->set_local_transform(roots[i],glm::rotate(glm::translate(glm::mat4(1),p.pos),yaw,{0,1,0}));
            auto& a = actors[i]->animator;
            if (a.Fading() && scale!=fadeScale) {
                // Fade consumes real dt, independently of clip playback rate.
                a.fade.duration*=fadeScale/scale;
                a.fade.elapsed*=fadeScale/scale;
            }
            const auto& clips=actors[i]->asset->clips;
            const auto wanted=visualClip(i);
            // Repeated feeds may restart the same wind-up before it finishes.
            if (clips[a.animIndex].name!=wanted || (p.striking() && a.currentTime>p.elapsed+.0001f)) {
                const float phase=a.currentTime;
                const bool variant=p.motion==current[i] && !p.striking();
                const bool wasGuard = current[i]==Motion::ReadyLow || current[i]==Motion::ReadyHigh;
                const bool wasSwitch = current[i]==Motion::SwitchStance;
                const bool toGuard = p.motion==Motion::ReadyLow || p.motion==Motion::ReadyHigh;
                float fade = p.striking() ? .052f : .095f;
                if (wasGuard || wasSwitch || toGuard) fade = p.striking() ? .088f : .14f;
                if ((wasGuard && p.motion==Motion::SwitchStance) || (wasSwitch && toGuard)) {
                    const bool turning=clips[a.animIndex].name!=guardClip(current[i],view.hud.readyGuard(),view.hud.highStance);
                    fade = turning || a.Fading() ? .16f : .045f;
                }
                if (variant) fade = wasSwitch ? .15f : .21f;
                if (isDirect(p.motion)) fade=.065f;
                if (scale>0) fade/=scale;
                if (!a.Play(clips,wanted,fade))
                    throw std::runtime_error("Badminton: missing clip "+std::string(wanted));
                // Direction changes preserve the gait or breathing cycle.
                if (variant) a.currentTime=phase;
                // Do not advance an outgoing reverse step at the new clip's speed.
                // A focused snapshot already contains the post-animation extension.
                if (wasSwitch && !variant && view.hud.focusOffset==glm::vec3{})
                    a.fade.snapshot=actors[i]->pose;
                if (i==0 && isDirect(current[i])) solver.startFade(a);
                a.looping=!p.striking() && p.motion!=Motion::SwitchStance;
                current[i]=p.motion;
            }
            a.playing=!frozen;
            if (p.motion==Motion::SwitchStance) {
                a.currentTime=view.hud.stanceBlend*clips[a.animIndex].duration;
                if (a.Fading() && a.fade.source.first>=0 && clips[a.fade.source.first].name.starts_with("Switch"))
                    a.fade.time=a.currentTime;
                a.speed=0;
                continue;
            }
            // Advance to the same contact clock as the fixed-step simulation.
            // The animation system runs after gameplay and dispatches the marker.
            a.speed = p.striking() && dt>0 ? std::max(0.f,(p.elapsed-a.currentTime)/dt) : p.rate*scale;
        }
        fadeScale=scale;
        const int hitter=impact[1].visible ? 1 : 0;
        const auto* contact=impact[hitter].visible ? &*playerView(hitter).contact : nullptr;
        auto shuttle=glm::translate(glm::mat4(1),contact?offset(hitter,contact->cork,0):m.shuttle.pos);
        // Keep the feathers on the incoming side at the instant of impact.
        const auto velocity=contact?offset(hitter,contact->incoming,0):m.shuttle.vel;
        if (glm::length(velocity)>.001f)
            shuttle*=glm::mat4_cast(glm::rotation(glm::vec3(0,1,0),featherAxis(m,velocity,contact!=nullptr)));
        scene->set_local_transform(roots[2],shuttle);
        // Local look remains responsive between lockstep ticks and in GM slow motion.
        const bool eyes=m.hud.firstPerson || camera.blendingEyes();
        cameraAdvance=eyes ? std::clamp(dt,0.f,.10f) : advance;
        cameraAfterPose=eyes || m.hud.focused || camera.inCloseUp();
        reachMarkers.advance(m.hud,advance);
        if (!cameraAfterPose) presentCourtCamera(advance);
    }

    void Shutdown() override {
        if (inClash) clash.sound(audio,false);
        if (renderer) resetVolume();
        if (actors[0]) actors[0]->poseModifier={};
        if (actors[1]) actors[1]->poseModifier={};
        if (renderer) {
            renderer->SetGameHudCallbacks({},{});
            renderer->SetGameContentUiEnabled(false);
        }
        if (input) for (auto key:bindings) input->UnmapKeyboardAction(key.action,key.key);
        if (input) {
            if (inClash) for (auto key:sharedKeys) input->MapKeyboardAction(key.action,key.key);
            menu.unbind(*input);
            input->SetGameplayUsesMiddleMouse(false);
            input->UnmapMouseButtonAction("Court.Light",GLFW_MOUSE_BUTTON_LEFT);
            input->UnmapMouseButtonAction("Court.Heavy",GLFW_MOUSE_BUTTON_RIGHT);
            input->UnmapMouseButtonAction("Court.FocusShot",GLFW_MOUSE_BUTTON_MIDDLE);
        }
#ifndef STEER_PLAYER_ONLY
        if (input && inactive) {
            for (auto key:gmBindings) input->UnmapKeyboardAction(key.action,key.key);
            for (int n=0;n<int(feedKeys.size());++n) {
                input->UnmapKeyboardAction(feedKeys[n],GLFW_KEY_0+n);
                input->UnmapKeyboardAction(feedKeys[n],GLFW_KEY_KP_0+n);
            }
            for (auto key:renderKeys) input->MapKeyboardAction(key.action,key.key);
            inactive.reset();
        }
#endif
        if (game) game->camera.EndCinematic();
        match=nullptr;
        inClash=false;
        depot.clear();
        court.clear();
        stands.clear();
        courtLamps.clear();
        otherVenueLights.clear();
        otherLayout.clear();
        clash=racket::Level{};
        online.reset();
        offline.reset();
    }
};

} // namespace

std::unique_ptr<engine::GameScene> createMatchScene() { return std::make_unique<MatchScene>(); }
std::unique_ptr<engine::GameScene> createLocalScene(bool second,LocalOpponent opponent) {
    return std::make_unique<MatchScene>(second,std::move(opponent));
}
std::unique_ptr<engine::GameScene> createRacketScene() { return std::make_unique<MatchScene>(true); }

} // namespace badminton
