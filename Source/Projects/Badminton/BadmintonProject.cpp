#include "BadmintonProject.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Animation/AnimationSystem.hpp"
#include "Runtime/AudioSystem/AudioSystem.hpp"
#include "Runtime/Input/InputSystem.hpp"
#include "Runtime/Scene/GameCameraEntity.hpp"
#include "Runtime/Scene/GameScene.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include "Runtime/UserState/GameplayState.hpp"
#include "CourtCamera.hpp"
#include "Guard.hpp"
#include "OnlineMatch.hpp"
#include "OnlineMenu.hpp"
#include "StrokePoseSolver.hpp"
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
    {"Court.Focus",GLFW_KEY_Q},
    {"Court.Clear",GLFW_KEY_J}, {"Court.Drop",GLFW_KEY_K}, {"Court.Drive",GLFW_KEY_L},
    {"Court.Smash",GLFW_KEY_SPACE}, {"Court.Assist",GLFW_KEY_H}, {"Court.Restart",GLFW_KEY_ENTER},
    {"Court.Stance",GLFW_KEY_TAB}, {"Court.Trajectory",GLFW_KEY_F8}, {"Court.View",GLFW_KEY_V}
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
    int handNode=-1, socketNode=-1, headNode=-1, chestNode=-1;
    float cameraAdvance=0;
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

    void UpdatePresentation(float) override {
        if (!match) return;
        const bool contactFrame=impact[0].visible;
        if (contactFrame && match->hud.gm)
            solver.measure(*actors[0],*match);
        if (!match->hud.focused && !camera.inCloseUp()) return;
        // The wrist and racket only reach their rendered positions after
        // footwork, clip blending and IK. Frame that same sample of the cork.
        const auto& rig=*actors[0];
        const auto& root=roots[0].get<WorldTransform>().matrix;
        const FocusFrame frame{
            glm::vec3(root*rig.globals[handNode][3]),
            glm::vec3(root*rig.globals[socketNode]*glm::vec4(bedCenter,1)),
            contactFrame ? match->contact->cork : match->shuttle.pos, contactFrame,
            glm::vec3(root*rig.globals[headNode][3]),
            glm::vec3(root*rig.globals[chestNode][3])
        };
        game->camera.SetCinematicTransform(camera.update(*match,cameraAdvance,viewAspect,&frame));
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
        });
        ecs.each([&](const ModelPartSource& source,const AnimatorComponent& animator) {
            if (source.instance=="Player_A") actors[0]=animator.instance;
            if (source.instance=="Player_B") actors[1]=animator.instance;
        });
        for (const auto& e:roots)
            if (!e.is_valid()) throw std::runtime_error("Badminton requires Player_A, Player_B and Shuttle in Main.");
        if (!actors[0] || !actors[1]) throw std::runtime_error("Badminton requires two animated players.");
        profiles={measure(*actors[0]),measure(*actors[1])};
        handNode=actors[0]->asset->FindNode("RightHand");
        socketNode=actors[0]->asset->FindNode("RacketSocket");
        headNode=actors[0]->asset->FindNode("Head");
        chestNode=actors[0]->asset->FindNode("Chest");
        if (handNode<0 || headNode<0 || chestNode<0)
            throw std::runtime_error("Badminton: focus requires RightHand, Head and Chest.");
        solver.bind(*actors[0]);
        actors[0]->poseModifier=[this](SkeletonInstance& rig,const glm::mat4&) {
            if (match) solver.modify(rig,*match,impact[0].visible);
        };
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
        syncActors();
        for (auto key:bindings) input->MapKeyboardAction(key.action,key.key);
        input->MapMouseButtonAction("Court.Light",GLFW_MOUSE_BUTTON_LEFT);
        input->MapMouseButtonAction("Court.Heavy",GLFW_MOUSE_BUTTON_RIGHT);
        input->MapMouseButtonAction("Court.FocusShot",GLFW_MOUSE_BUTTON_MIDDLE);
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
            if (menu.visible()) {
                menu.draw(origin,size,hud.needsFocus);
                return;
            }
            hud.viewProjection = glm::perspectiveRH_ZO(glm::radians(lens.cameraFov),viewAspect,
                lens.nearPlane,lens.farPlane)*glm::inverse(lens.camera2world);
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
                drawHud(sample,origin,size);
            } else if (impact[1].visible) {
                auto sample=hud;
                sample.shuttle=offset(1,online->remote().contact->cork,0);
                sample.pathNext=1;
                sample.tailCount=0;
                drawHud(sample,origin,size);
            } else drawHud(hud,origin,size);
        },{});
        present(0,false);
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
#ifndef STEER_PLAYER_ONLY
        if (key("Court.Zones")) h.showZones=!h.showZones;
        // Keep the full live match (including its ball, AI RNG and queued
        // return) suspended while the developer takes practice shots.
        if (!h.online && key("Court.Mode")) {
            std::swap(*match,*inactive);
            h.showTrajectory=inactive->hud.showTrajectory;
            h.showZones=inactive->hud.showZones;
            h.shoulderView=inactive->hud.shoulderView;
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
            if (h.focusGuard!=Guard::Neutral || buffered.toggleFocus) guardInput.reset();
            else guard=guardInput.sample(input->GetMouseDelta(),dt,guard);
            const auto selected=h.focusGuard!=Guard::Neutral ? h.focusGuard : guard;
            if (key("Court.Focus")) buffered.toggleFocus=!buffered.toggleFocus;
            const bool aiming=h.focused && !buffered.toggleFocus && !h.swinging;
            const bool locked=buffered.swing && buffered.swing->button==Swing::Button::Precision;
            if (aiming && !locked) {
                buffered.aimDelta+=input->GetMouseDelta();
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
            const bool chord=shift && (key("MoveForward") || key("MoveBackward"));
            if ((key("Fast") || chord) && !input->IsGameplayActionHeld("ReleaseMouse")) {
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
        if (action==Action::Host || action==Action::Join)
            online=std::make_unique<OnlineMatch>(profiles,action==Action::Host,menu.address,OnlineMenu::port);
        if (online) {
            online->poll();
            if (const auto* error=online->error()) leaveOnline(error);
            else if (online->ready() && !match->hud.online) {
                match=&online->local();
                match->hud.shoulderView=offline->hud.shoulderView;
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
        const bool focused=input->IsGameplayInputEnabled();
        if (firstUpdate && focused) {
            firstUpdate=false;
            if (!renderer->GetEditorPlayController()) input->SetMouseCaptured(true);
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
            advance=tick*online->update(dt,pending);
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
        input->SetGameplayUsesMiddleMouse(!menu.visible() && m.hud.focused && !m.hud.paused);
        const float scale=dt>0 && advance>0?advance/dt:fadeScale;
        impact[0].update(m);
        if (m.hud.online) impact[1].update(online->remote());
        match->hud.player=m.players[0].pos;
        match->hud.playerTurn=m.players[0].turn;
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
        cameraAdvance=advance;
        if (!m.hud.focused && !camera.inCloseUp())
            game->camera.SetCinematicTransform(camera.update(m,advance,viewAspect));
    }

    void Shutdown() override {
        if (actors[0]) actors[0]->poseModifier={};
        if (actors[1]) actors[1]->poseModifier={};
        if (renderer) {
            renderer->SetGameHudCallbacks({},{});
            renderer->SetGameContentUiEnabled(false);
        }
        if (input) for (auto key:bindings) input->UnmapKeyboardAction(key.action,key.key);
        if (input) {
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
        online.reset();
        offline.reset();
    }
};

} // namespace

std::unique_ptr<engine::GameScene> createMatchScene() { return std::make_unique<MatchScene>(); }

} // namespace badminton
