#include "BadmintonProject.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Animation/AnimationSystem.hpp"
#include "Runtime/AudioSystem/AudioSystem.hpp"
#include "Runtime/Input/InputSystem.hpp"
#include "Runtime/Scene/GameScene.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include "Runtime/UserState/GameplayState.hpp"
#include "CourtCamera.hpp"
#include "Guard.hpp"
#include "Hud.hpp"
#include <glm/gtx/quaternion.hpp>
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
    {"Court.Clear",GLFW_KEY_J}, {"Court.Drop",GLFW_KEY_K}, {"Court.Drive",GLFW_KEY_L},
    {"Court.Smash",GLFW_KEY_SPACE}, {"Court.Assist",GLFW_KEY_H}, {"Court.Restart",GLFW_KEY_ENTER},
    {"Court.Stance",GLFW_KEY_TAB}, {"Court.Trajectory",GLFW_KEY_F8}, {"Court.View",GLFW_KEY_V}
};
#ifndef STEER_PLAYER_ONLY
constexpr Key gmBindings[] = {
    {"Court.Mode",GLFW_KEY_F9}, {"Court.Repeat",GLFW_KEY_F7}, {"Court.ResetFeed",GLFW_KEY_BACKSPACE},
    {"Court.Zones",GLFW_KEY_F6}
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

class MatchScene final : public GameScene {
    SceneManager* scene = nullptr;
    InputSystem* input = nullptr;
    RenderSystem* renderer = nullptr;
    GameplayState* game = nullptr;
    AudioSystem* audio = nullptr;
    flecs::entity roots[3];
    std::shared_ptr<SkeletonInstance> actors[2];
    std::unique_ptr<SkeletonInstance> armSample;
    size_t armChain=0;
    int racketSocket=-1;
    std::optional<Match> match;
#ifndef STEER_PLAYER_ONLY
    std::optional<Match> inactive;
#endif
    Controls buffered{}; // keep edges until the next simulation tick
    GuardInput guardInput;
    bool firstUpdate = true;
    float accumulator = 0;
    CourtCamera camera;
    float viewAspect = 16.f/9.f;
    bool previousPad[GLFW_GAMEPAD_BUTTON_LAST+1]{};
    std::array<Motion,2> current{Motion::Ready,Motion::Ready};

    std::string_view visualClip(int i) const {
        const auto& h=match->hud;
        return guardClip(match->players[i].motion,i==0 ? h.guard : Guard::Neutral,h.highStance);
    }

    void syncActors() {
        guardInput.reset();
        for (int i=0;i<2;++i) {
            const auto& p=match->players[i];
            current[i]=p.motion;
            auto& actor=*actors[i];
            actor.animator.looping = !p.striking() && p.motion!=Motion::SwitchStance;
            if (!actor.animator.Play(actor.asset->clips,visualClip(i)))
                throw std::runtime_error("Badminton: missing clip "+std::string(visualClip(i)));
            actor.animator.currentTime = p.elapsed;
        }
    }

    void setupArm() {
        auto& rig=*actors[0];
        const auto& asset=*rig.asset;
        racketSocket=asset.FindNode("RacketSocket");
        TwoBoneIK arm{asset.FindNode("RightUpperArm"),asset.FindNode("RightLowerArm"),
                      asset.FindNode("RightHand")};
        if (!asset.Valid(arm.root) || !asset.Valid(arm.mid) || !asset.Valid(arm.end)) return;
        arm.weight=0;
        armChain=rig.chains.size();
        rig.chains.push_back(arm);
        armSample=std::make_unique<SkeletonInstance>(rig.asset);
    }

    void updateArm() {
        auto& rig=*actors[0];
        if (!armSample || armChain>=rig.chains.size()) return;
        auto& arm=rig.chains[armChain];
        arm.weight=0;
        const auto correction=match->racketCorrection();
        if (glm::dot(correction,correction)<.000001f) return;

        // Sample the unmodified stroke. Reading last frame's solved wrist
        // would feed the IK back into itself as the player moves.
        auto& raw=*armSample;
        if (raw.animator.animIndex!=rig.animator.animIndex)
            raw.animator.Play(rig.asset->clips,rig.animator.animIndex);
        raw.animator.currentTime=match->players[0].elapsed;
        AnimationSystem::EvaluatePreview(raw,glm::mat4(1));
        const auto joint=[&](int node){return glm::vec3(raw.globals[node][3]);};
        const auto shoulder=joint(arm.root);
        const auto face=glm::vec3(raw.globals[racketSocket]*glm::vec4(0,.462f,0,1));
        const auto from=face-shoulder, to=from+correction;
        if (glm::length(from)<.001f || glm::length(to)<.001f) return;
        // Aim the strings, keeping both the authored elbow bend and wrist
        // grip. Limit the correction for balls at the edge of the volume.
        const auto rotation=glm::rotation(glm::normalize(from),glm::normalize(to));
        const auto turn=glm::slerp(glm::quat(1,0,0,0),rotation,
            std::min(1.f,glm::radians(32.f)/std::max(.0001f,glm::angle(rotation))));
        arm.target=shoulder+turn*(joint(arm.end)-shoulder);
        arm.pole=shoulder+turn*(joint(arm.mid)-shoulder);
        arm.weight=1.f;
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
        });
        ecs.each([&](const ModelPartSource& source,const AnimatorComponent& animator) {
            if (source.instance=="Player_A") actors[0]=animator.instance;
            if (source.instance=="Player_B") actors[1]=animator.instance;
        });
        for (const auto& e:roots)
            if (!e.is_valid()) throw std::runtime_error("Badminton requires Player_A, Player_B and Shuttle in Main.");
        if (!actors[0] || !actors[1]) throw std::runtime_error("Badminton requires two animated players.");
        const Profiles profiles{measure(*actors[0]),measure(*actors[1])};
        setupArm();
#ifdef STEER_PLAYER_ONLY
        match.emplace(profiles);
#else
        match.emplace(profiles,true);
        inactive.emplace(profiles);
        for (auto key:renderKeys) input->UnmapKeyboardAction(key.action,key.key);
        for (auto key:gmBindings) input->MapKeyboardAction(key.action,key.key);
        for (int n=0;n<int(feedKeys.size());++n) {
            input->MapKeyboardAction(feedKeys[n],GLFW_KEY_0+n);
            input->MapKeyboardAction(feedKeys[n],GLFW_KEY_KP_0+n);
        }
#endif
        syncActors();
        for (auto key:bindings) input->MapKeyboardAction(key.action,key.key);
        input->MapMouseButtonAction("Court.Light",GLFW_MOUSE_BUTTON_LEFT);
        input->MapMouseButtonAction("Court.Heavy",GLFW_MOUSE_BUTTON_RIGHT);
        if (audio) for (const char* cue:{"serve","hit","smash","net","floor","point"})
            audio->LoadSound(cue,std::string("Assets/Sounds/")+cue+".wav");
        CameraSettings settings;
        settings.mode = CameraMode::Free;
        settings.automaticFov = settings.occlusionFadeEnabled = false;
        settings.fov = CourtCamera::fov;
        settings.nearPlane = .05f;
        settings.farPlane = 100.f;
        game->camera.ApplySettings(settings,camera.update(*match,0,viewAspect),game->player.State());
        game->camera.BeginCinematic();
        renderer->SetGameContentUiEnabled(true);
        renderer->SetGameHudCallbacks([this](const HudData&, const ImVec2& origin,const ImVec2& size) {
            if (size.x<1 || size.y<1 || !match) return;
            const auto& lens = game->camera.State();
            auto& hud = match->hud;
            viewAspect=size.x/size.y;
            hud.viewProjection = glm::perspectiveRH_ZO(glm::radians(lens.cameraFov),viewAspect,
                lens.nearPlane,lens.farPlane)*glm::inverse(lens.camera2world);
            drawHud(hud,origin,size);
        },{});
        present(0,false);
    }

    Controls poll(float dt) {
        auto& h = match->hud;
        GLFWgamepadstate pad{};
        bool connected=false;
        for (int n=GLFW_JOYSTICK_1;n<=GLFW_JOYSTICK_LAST;++n) {
            if (glfwJoystickIsGamepad(n) && glfwGetGamepadState(n,&pad)) { connected=true; break; }
        }
        bool pressed[GLFW_GAMEPAD_BUTTON_LAST+1];
        for (int i=0;i<=GLFW_GAMEPAD_BUTTON_LAST;i++) {
            pressed[i]=pad.buttons[i] && !previousPad[i];
            previousPad[i]=pad.buttons[i]!=0;
        }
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
#ifndef STEER_PLAYER_ONLY
        if (key("Court.Zones")) h.showZones=!h.showZones;
        // Keep the full live match (including its ball, AI RNG and queued
        // return) suspended while the developer takes practice shots.
        if (key("Court.Mode")) {
            std::swap(*match,*inactive);
            h.showTrajectory=inactive->hud.showTrajectory;
            h.showZones=inactive->hud.showZones;
            h.shoulderView=inactive->hud.shoulderView;
            if (h.gm) match->resetPractice();
            h.gamepad=h.needsFocus=false;
            buffered={};
            accumulator=0;
            syncActors();
            return buffered;
        }
#endif
        const bool paused = h.paused || h.phase==Phase::Finished;
#ifndef STEER_PLAYER_ONLY
        if (!paused && h.gm) {
            if (key("Court.Repeat")) buffered.toggleRepeat=!buffered.toggleRepeat;
            if (key("Court.ResetFeed")) buffered.resetFeed=true;
            for (int n=0;n<int(feedKeys.size());++n)
                if (key(feedKeys[n])) buffered.feed=n;
            if (buffered.feed>=0 || buffered.toggleRepeat || buffered.resetFeed) h.gamepad=false;
        }
#endif
        if (paused && (key("Court.Restart") || gamepadA)) {
            match->restart();
            guardInput.reset();
            buffered={};
            accumulator=0;
        } else if ((key("MenuBack") || gamepadStart) && h.phase!=Phase::Finished) {
            h.paused=!h.paused;
            guardInput.reset();
            buffered={};
        } else if (!paused) {
            // The mouse reports one delta per rendered frame, even if the
            // fixed-step simulation below advances several times.
            h.guard=guardInput.sample(input->GetMouseDelta(),dt,h.guard);
            const bool heavy=key("Court.Heavy");
            if (heavy || key("Court.Light")) {
                buffered.swing=Swing{h.guard,heavy};
                h.gamepad=false;
            }
            if (key("Court.Assist") || edge(GLFW_GAMEPAD_BUTTON_LEFT_BUMPER)) h.assisted=!h.assisted;
            if (key("Court.Stance") || gamepadStance) buffered.toggleStance=!buffered.toggleStance;
            if (key("Court.Clear") || edge(GLFW_GAMEPAD_BUTTON_X)) buffered.stroke=Shot::Clear;
            if (key("Court.Drop") || gamepadA) buffered.stroke=Shot::Drop;
            if (key("Court.Drive") || edge(GLFW_GAMEPAD_BUTTON_B)) buffered.stroke=Shot::Drive;
            if (key("Court.Smash") || edge(GLFW_GAMEPAD_BUTTON_Y)) buffered.stroke=Shot::Smash;
            buffered.direction = {input->GetActionValue("StrafeRight")-input->GetActionValue("StrafeLeft"),
                                  input->GetActionValue("MoveForward")-input->GetActionValue("MoveBackward")};
            buffered.sprint = input->GetActionValue("Fast")>.25f;
        }
        return buffered;
    }

    void Update(float dt) override {
        if (!match) return;
        auto& m = *match;
        m.hud.needsFocus=!input->IsGameplayInputEnabled();
        if (m.hud.needsFocus) {
            guardInput.reset();
            buffered={};
            present(0,true);
            return;
        }
        if (firstUpdate) {
            firstUpdate=false;
            if (!renderer->GetEditorPlayController()) input->SetMouseCaptured(true);
        }
        Controls c=poll(dt);
        if (m.hud.paused || m.hud.phase==Phase::Finished) {
            present(0,true);
            return;
        }
        const auto hits=m.contacts, points=m.points;
        const auto previousPhase=m.hud.phase;
        accumulator+=std::clamp(dt,0.f,.10f);
        while (accumulator>=tick) {
            m.stepFrame(c);
            accumulator-=tick;
            c.stroke.reset();
            c.swing.reset();
            c.toggleStance=c.toggleRepeat=c.resetFeed=false;
            c.feed=-1;
            buffered={};
        }
        if (audio && hits!=m.contacts) {
            const auto shot=m.lastShot;
            audio->PlayOneShot(shot==Shot::Smash ? "smash" :
                shot==Shot::ShortServe || shot==Shot::LongServe ? "serve" : "hit");
        }
        const bool feedEnded = m.hud.gm && previousPhase==Phase::Rally && m.hud.phase==Phase::Practice &&
                               m.hud.verdict!=Verdict::None;
        if (audio && (points!=m.points || feedEnded)) {
            audio->PlayOneShot(m.hud.verdict==Verdict::Net ? "net" : "floor");
            if (!feedEnded) audio->PlayOneShot("point");
        }
        present(dt,false);
    }

    void present(float dt,bool frozen) {
        const auto& m=*match;
        match->hud.player=m.players[0].pos;
        match->hud.playerTurn=m.players[0].turn;
        for (int i=0;i<2;++i) {
            const auto& p=m.players[i];
            const float yaw = (i==1 ? glm::pi<float>() : 0.f)+p.turn;
            scene->set_local_transform(roots[i],glm::rotate(glm::translate(glm::mat4(1),p.pos),yaw,{0,1,0}));
            auto& a = actors[i]->animator;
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
                    const bool turning=clips[a.animIndex].name!=guardClip(current[i],m.hud.guard,m.hud.highStance);
                    fade = turning || a.Fading() ? .16f : .045f;
                }
                if (variant) fade = wasSwitch ? .15f : .21f;
                if (isDirect(p.motion)) fade=.065f;
                if (!a.Play(clips,wanted,fade))
                    throw std::runtime_error("Badminton: missing clip "+std::string(wanted));
                // Direction changes preserve the gait or breathing cycle.
                if (variant) a.currentTime=phase;
                // Do not advance an outgoing reverse step at the new clip's speed.
                if (wasSwitch && !variant) a.fade.snapshot=actors[i]->pose;
                a.looping=!p.striking() && p.motion!=Motion::SwitchStance;
                current[i]=p.motion;
            }
            a.playing=!frozen;
            if (p.motion==Motion::SwitchStance) {
                a.currentTime=m.hud.stanceBlend*clips[a.animIndex].duration;
                if (a.Fading() && a.fade.source.first>=0 && clips[a.fade.source.first].name.starts_with("Switch"))
                    a.fade.time=a.currentTime;
                a.speed=0;
                continue;
            }
            // Advance to the same contact clock as the fixed-step simulation.
            // The animation system runs after gameplay and dispatches the marker.
            a.speed = p.striking() && dt>0 ? std::max(0.f,(p.elapsed-a.currentTime)/dt) : p.rate;
        }
        updateArm();
        auto shuttle=glm::translate(glm::mat4(1),m.shuttle.pos);
        if (glm::length(m.shuttle.vel)>.001f)
            shuttle*=glm::mat4_cast(glm::rotation(glm::vec3(0,1,0),-glm::normalize(m.shuttle.vel)));
        scene->set_local_transform(roots[2],shuttle);
        game->camera.SetCinematicTransform(camera.update(m,std::clamp(dt,0.f,.10f),viewAspect));
    }

    void Shutdown() override {
        if (armSample) {
            auto& chains=actors[0]->chains;
            if (armChain<chains.size()) chains.erase(chains.begin()+armChain);
            armSample.reset();
        }
        if (renderer) {
            renderer->SetGameHudCallbacks({},{});
            renderer->SetGameContentUiEnabled(false);
        }
        if (input) for (auto key:bindings) input->UnmapKeyboardAction(key.action,key.key);
        if (input) {
            input->UnmapMouseButtonAction("Court.Light",GLFW_MOUSE_BUTTON_LEFT);
            input->UnmapMouseButtonAction("Court.Heavy",GLFW_MOUSE_BUTTON_RIGHT);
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
        match.reset();
    }
};

} // namespace

std::unique_ptr<engine::GameScene> createMatchScene() { return std::make_unique<MatchScene>(); }

} // namespace badminton
