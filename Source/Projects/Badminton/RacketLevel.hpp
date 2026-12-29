#pragma once

#include "RacketOnline.hpp"
#include "RacketOpponent.hpp"
#include "RacketPose.hpp"
#include "RacketCamera.hpp"
#include "RacketInput.hpp"
#include "RacketAudio.hpp"
#include "RacketFeedback.hpp"
#include "RacketHud.hpp"
#include "OnlineMenu.hpp"
#include "Runtime/AudioSystem/AudioSystem.hpp"
#include <memory>

namespace badminton::racket {

// Each side has a local camera and an offline bout. Only the two streams
// of player commands are shared during a direct connection.
class Level {
    Match practice;
    Opponent cpu;
    std::unique_ptr<RacketOnline> network;
    StanceSelector gesture;
    Input pending;
    float remainder=0;
    bool paused=false,linked=false,refreshPad=true;
    GLFWgamepadstate lastPad{};
    DuelCamera rig;
    CourtAudio cues;
    bool loaded=false,musicEnabled=true;
    float volume=0;
    bool loose=false,guide=false,padControls=false,guidePaused=false;
    bool leftTrigger=false,rightTrigger=false;
    float chord=0;
    Move mouseEdge=Move::Ready;

    void clearInput() {
        gesture.reset();
        refreshPad=true;
        pending={};
        pending.guard=match().players[side()].guard;
        mouseEdge=Move::Ready;
        chord=0;
    }
    void setFree(bool enable) {
        if (loose==enable) return;
        loose=enable;
        gesture.reset();
        pending.action=Move::Ready;
    }
    void poll(engine::InputSystem& keys,float dt) {
        GLFWgamepadstate pad{};
        bool connected=false;
        for (int n=GLFW_JOYSTICK_1;n<=GLFW_JOYSTICK_LAST;++n)
            if (glfwJoystickIsGamepad(n) && glfwGetGamepadState(n,&pad)) { connected=true; break; }
        const auto button=[&](int i){return !refreshPad && pad.buttons[i] && !lastPad.buttons[i];};
        const auto key=[&](const char* k){return keys.IsGameplayActionPressed(k);};
        const auto held=[&](const char* k){return keys.IsGameplayActionHeld(k);};
        const auto mouse=keys.GetMouseDelta();
        const auto stick=keys.GetGamepadRightStick();
        const auto axis=[&](int n,bool active){
            return connected && pad.axes[n]>(active?-.68f:-.27f);
        };
        const bool lt=axis(GLFW_GAMEPAD_AXIS_LEFT_TRIGGER,leftTrigger);
        const bool rt=axis(GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER,rightTrigger);
        const bool heavyPad=!refreshPad && rt && !rightTrigger;
        const bool lockPad=connected && !refreshPad && leftTrigger!=lt;
        rightTrigger=rt;
        leftTrigger=lt;
        if (heavyPad || lockPad || glm::length(stick)>.35f ||
            (connected && (std::abs(pad.axes[0])>.2f || std::abs(pad.axes[1])>.2f))) padControls=true;
        for (int n=0;n<=GLFW_GAMEPAD_BUTTON_LAST;++n) if (button(n)) padControls=true;
        // Walking uses shared stick/key bindings. A left-stick movement alone
        // must not flip the guide back to keyboard controls.
        if (!connected || glm::length(mouse)>2 || key("Court.Light") || key("Court.Heavy") ||
            key("Court.Assist") || key("Racket.Lock") || key("Racket.Pause") || key("Racket.Left") ||
            key("Racket.Right") || key("Racket.Up") || key("Court.Clear") || key("Court.Drop") ||
            key("Court.FocusShot") || key("Court.Stance") || key("Court.Smash")) padControls=false;
        if (key("Court.Assist") || button(GLFW_GAMEPAD_BUTTON_DPAD_UP)) {
            guide=!guide;
            guidePaused=guide && !linked;
            clearInput();
            return;
        }
        if (!linked && match().stage!=Stage::Finished &&
            (key("Racket.Pause") || button(GLFW_GAMEPAD_BUTTON_START))) {
            if (guide) guide=guidePaused=false;
            else paused=!paused;
            clearInput();
            return;
        }
        if (match().stage==Stage::Finished && !guide) {
            if (key("Court.Restart") || button(GLFW_GAMEPAD_BUTTON_A)) pending.rematch=true;
        } else if (!isPaused() && !guide && (match().stage==Stage::Fight ||
                   (match().stage==Stage::Countdown && match().stageTicks<=hz/2))) {
            if (key("Racket.Lock") || key("Court.Stance")) setFree(!loose);
            if (lockPad) setFree(!lt);
            if (key("Court.View") || button(GLFW_GAMEPAD_BUTTON_RIGHT_THUMB)) rig.swapShoulder();
            const glm::vec2 stride{keys.GetActionValue("StrafeRight")-keys.GetActionValue("StrafeLeft"),
                                   keys.GetActionValue("MoveForward")-keys.GetActionValue("MoveBackward")};
            if (loose) {
                const glm::vec2 viewStick=glm::length(stick)>.20f?stick:glm::vec2{};
                rig.turn(mouse+viewStick*(dt*810.f));
            } else {
                pending.guard=gesture.sample(mouse,stick,dt,pending.guard);
            }
            if (held("Racket.Left")) pending.guard=Guard::Left;
            else if (held("Racket.Right")) pending.guard=Guard::Right;
            else if (held("Racket.Up")) pending.guard=Guard::Up;
            const bool tap=key("Court.Light") || key("Court.Clear") || button(GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER);
            const bool drive=key("Court.Heavy") || key("Court.Drop") || heavyPad;
            chord=std::max(0.f,chord-dt);
            const bool cross=(tap && drive) || (chord>0 &&
                ((mouseEdge==Move::Tap && drive) || (mouseEdge==Move::Drive && tap)));
            if (tap || drive) {
                chord=cross?0.f:.056f;
                mouseEdge=tap?Move::Tap:Move::Drive;
            }
            const bool shift=key("ReleaseMouseModifier") && !held("ReleaseMouse");
            Move action=Move::Ready;
            if (key("Racket.Cancel") || button(GLFW_GAMEPAD_BUTTON_B)) action=Move::Cancel;
            else if (key("Racket.Grip") || key("Court.FocusShot") || button(GLFW_GAMEPAD_BUTTON_X)) action=Move::Grip;
            else if (key("Racket.Parry")) action=Move::Parry;
            else if (key("Court.Focus") || button(GLFW_GAMEPAD_BUTTON_LEFT_BUMPER)) action=Move::Shove;
            else if (key("Court.Smash") || (shift && !loose) || button(GLFW_GAMEPAD_BUTTON_A)) action=Move::Slip;
            else if (key("Racket.Finish") || button(GLFW_GAMEPAD_BUTTON_Y)) action=Move::Smash;
            else if (cross || key("Court.Drive")) action=Move::Sweep;
            else if (drive) action=Move::Drive;
            else if (tap) action=Move::Tap;
            if (action!=Move::Ready) {
                if (action!=Move::Slip) setFree(false);
                pending.action=action;
            }
            pending.free=loose;
            pending.direction=loose?rig.worldDirection(stride):stride;
            pending.sprint=loose && (held("ReleaseMouseModifier") || pad.buttons[GLFW_GAMEPAD_BUTTON_LEFT_THUMB]);
        } else if (guide) clearInput();
        lastPad=pad;
        refreshPad=false;
    }

    void disconnect(OnlineMenu& menu,const char* reason=nullptr) {
        if (reason) menu.fail(reason);
        linked=false;
        network.reset();
        resume();
    }

    void mix(engine::AudioSystem& audio,float dt,bool quiet) {
        const float want=!musicEnabled?0.f:quiet?.10f:CourtAudio::musicGain(match());
        volume=glm::mix(volume,want,1.f-std::exp(-std::clamp(dt,0.f,.1f)*7.f));
        if (volume<.001f) volume=0;
        audio.SetRuntimeVolume(music,volume);
    }

public:
    Feedback feedback;
    Pose poses[2];
    bool needsFocus=false;
    const Match& match() const { return linked?network->match():practice; }
    int side() const { return linked?network->side():0; }
    bool online() const { return linked; }
    MatchSpeed rates() const { return network->rates(); }
    bool isPaused() const { return (paused || guidePaused) && !linked; }

    void sound(engine::AudioSystem* audio,bool enabled) {
        if (!audio) return;
        if (!enabled) {
            if (loaded) audio->Stop(music);
            return;
        }
        if (!loaded) {
            for (const char* cue:cueNames) audio->LoadSound(cue,std::string("Assets/Sounds/")+cue+".wav");
            loaded=true;
        }
        volume=0;
        audio->SetRuntimeVolume(music,0);
        audio->PlayLoop(music);
    }

    void resume() {
        cues.reset(match());
        feedback={};
        for (auto& p:poses) p.reset();
        rig.reset();
        loose=guide=guidePaused=false;
        remainder=0;
        clearInput();
    }

    float update(engine::InputSystem& keys,OnlineMenu& menu,engine::AudioSystem* audio,float dt) {
        needsFocus=!keys.IsGameplayInputEnabled();
        using Action=OnlineMenu::Action;
        const auto action=menu.update(keys);
        if (!needsFocus && !menu.visible() && keys.IsGameplayActionPressed("Racket.Music"))
            musicEnabled=!musicEnabled;
        if (audio) mix(*audio,dt,needsFocus || menu.visible() || guide || isPaused());
        if (action==Action::Leave) {
            disconnect(menu);
            return 0;
        }
        if (action==Action::Host || action==Action::Join) {
            network=std::make_unique<RacketOnline>(action==Action::Host,menu.address,menu.port,menu.scope());
            if (action==Action::Host) menu.listening(network->port());
        }
        if (network) {
            network->poll();
            if (const auto* error=network->error()) {
                disconnect(menu,error);
                return 0;
            }
            if (network->ready() && !linked) {
                linked=true;
                menu.connected(side()==0);
                resume();
                return 0;
            }
        }
        if (menu.visible() || needsFocus) {
            guide=guidePaused=false;
            clearInput();
            if (!linked) return 0;
        } else poll(keys,dt);
        if (isPaused()) return 0;

        const auto stage=match().stage;
        unsigned ticks=0;
        if (linked) {
            ticks=network->update(dt,pending,menu.inputWindow(!needsFocus),menu.speeds());
            if (const auto* error=network->error()) {
                disconnect(menu,error);
                return 0;
            }
        } else {
            remainder+=std::clamp(dt,0.f,.1f);
            while (remainder>=1.f/hz) {
                practice.step(pending,cpu.think(practice));
                pending.action=Move::Ready;
                pending.rematch=false;
                ++ticks;
                remainder-=1.f/hz;
            }
        }
        if (stage!=match().stage && match().stage==Stage::Countdown) {
            setFree(false);
            for (auto& p:poses) p.reset();
            clearInput();
        }
        if (audio && ticks) cues.update(match(),side(),[audio](const char* name,float level,float pitch) {
            audio->SetRuntimeVolume(name,level);
            const auto base=audio->GetPitch(name);
            audio->SetPitch(name,base*pitch);
            audio->PlayOneShot(name);
            audio->SetPitch(name,base);
        });
        if (stage==Stage::Finished && match().stage!=stage) resume();
        return float(ticks)/hz;
    }

    glm::mat4 camera(float dt,float aspect) { return rig.update(match(),side(),dt,aspect,loose); }
    float fov() const { return rig.fov(); }
    bool freeView() const { return loose; }
    bool showGuide() const { return guide; }
    bool gamepad() const { return padControls; }
    Guard selected() const { return pending.guard; }
};

} // namespace badminton::racket
