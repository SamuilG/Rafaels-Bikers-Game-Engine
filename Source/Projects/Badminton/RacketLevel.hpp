#pragma once

#include "RacketOnline.hpp"
#include "RacketOpponent.hpp"
#include "RacketPose.hpp"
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
    GuardInput gesture;
    Input pending;
    float remainder=0;
    bool paused=false,linked=false,refreshPad=true;
    GLFWgamepadstate lastPad{};
    glm::vec3 aim{},center{};
    float gap=0;
    int lastRound=0;

    void clearInput() {
        gesture.reset();
        refreshPad=true;
        pending={};
        pending.guard=match().players[side()].guard;
    }

    void poll(engine::InputSystem& keys,float dt) {
        GLFWgamepadstate pad{};
        for (int n=GLFW_JOYSTICK_1;n<=GLFW_JOYSTICK_LAST;++n)
            if (glfwJoystickIsGamepad(n) && glfwGetGamepadState(n,&pad)) break;
        const auto button=[&](int i){return !refreshPad && pad.buttons[i] && !lastPad.buttons[i];};
        const auto key=[&](const char* k){return keys.IsGameplayActionPressed(k);};
        const auto held=[&](const char* k){return keys.IsGameplayActionHeld(k);};
        if (!linked && match().stage!=Stage::Finished &&
            (key("Racket.Pause") || button(GLFW_GAMEPAD_BUTTON_START))) {
            paused=!paused;
            clearInput();
            return;
        }
        if (match().stage==Stage::Finished) {
            if (key("Court.Restart") || button(GLFW_GAMEPAD_BUTTON_A)) pending.rematch=true;
        } else if ((!paused || linked) && match().stage==Stage::Fight) {
            pending.direction={keys.GetActionValue("StrafeRight")-keys.GetActionValue("StrafeLeft"),
                               keys.GetActionValue("MoveForward")-keys.GetActionValue("MoveBackward")};
            const auto mouse=gesture.sample(keys.GetMouseDelta(),dt,pending.guard);
            if (mouse!=Guard::Neutral) pending.guard=mouse;
            const auto stick=keys.GetGamepadRightStick();
            if (glm::length(stick)>.5f) {
                if (std::abs(stick.x)>std::abs(stick.y)) pending.guard=stick.x<0?Guard::Left:Guard::Right;
                else if (stick.y<0) pending.guard=Guard::Up;
            }
            if (held("Racket.Left")) pending.guard=Guard::Left;
            else if (held("Racket.Right")) pending.guard=Guard::Right;
            else if (held("Racket.Up")) pending.guard=Guard::Up;
            else if (key("Court.Stance")) pending.guard=Guard(int(pending.guard)%3+1);

            if (key("Court.Focus") || button(GLFW_GAMEPAD_BUTTON_B)) pending.action=Move::Cancel;
            else if (key("Racket.Parry") || button(GLFW_GAMEPAD_BUTTON_LEFT_BUMPER)) pending.action=Move::Parry;
            else if (key("Racket.Shove") || button(GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER)) pending.action=Move::Shove;
            else if ((key("ReleaseMouseModifier") && !held("ReleaseMouse")) || button(GLFW_GAMEPAD_BUTTON_A)) pending.action=Move::Slip;
            else if (key("Court.Smash") || button(GLFW_GAMEPAD_BUTTON_Y)) pending.action=Move::Smash;
            else if (key("Court.Heavy") || key("Court.Drop") ||
                     (!refreshPad && pad.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER]>.1f &&
                       lastPad.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER]<=.1f)) pending.action=Move::Drive;
            else if (key("Court.Light") || key("Court.Clear") || button(GLFW_GAMEPAD_BUTTON_X)) pending.action=Move::Tap;
        }
        lastPad=pad;
        refreshPad=false;
    }

    void disconnect(OnlineMenu& menu,const char* reason=nullptr) {
        if (reason) menu.fail(reason);
        linked=false;
        network.reset();
        resume();
    }

    void playCue(engine::AudioSystem& sound,Stage before,std::uint32_t previous) const {
        const auto& game=match();
        if (game.stage!=before && game.stage==Stage::Fight) sound.PlayOneShot("serve");
        if (game.eventId!=previous) {
            switch (game.event) {
            case Event::Hit: sound.PlayOneShot("hit"); break;
            case Event::Block: case Event::Clash: sound.PlayOneShot("net"); break;
            case Event::Parry: case Event::Smash: sound.PlayOneShot("smash"); break;
            case Event::Break: sound.PlayOneShot("floor"); break;
            default: break;
            }
        }
        if (before==Stage::Fight && game.stage!=before) sound.PlayOneShot("point");
    }

public:
    Pose poses[2];
    bool needsFocus=false;
    const Match& match() const { return linked?network->match():practice; }
    int side() const { return linked?network->side():0; }
    bool online() const { return linked; }
    bool isPaused() const { return paused && !linked; }

    void resume() {
        for (auto& p:poses) p.reset();
        lastRound=0;
        remainder=0;
        clearInput();
    }

    float update(engine::InputSystem& keys,OnlineMenu& menu,engine::AudioSystem* audio,float dt) {
        needsFocus=!keys.IsGameplayInputEnabled();
        using Action=OnlineMenu::Action;
        const auto action=menu.update(keys);
        if (action==Action::Leave) {
            disconnect(menu);
            return 0;
        }
        if (action==Action::Host || action==Action::Join)
            network=std::make_unique<RacketOnline>(action==Action::Host,menu.address,OnlineMenu::port);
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
            clearInput();
            if (!linked) return 0;
        } else poll(keys,dt);
        if (isPaused()) return 0;

        const auto stage=match().stage;
        const auto eventId=match().eventId;
        unsigned ticks=0;
        if (linked) {
            ticks=network->update(dt,pending);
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
        if (audio) playCue(*audio,stage,eventId);
        if (stage==Stage::Finished && match().stage!=stage) resume();
        return float(ticks)/hz;
    }

    glm::mat4 camera(float dt,float aspect) {
        const auto& m=match();
        const auto me=m.players[side()].pos, other=m.players[1-side()].pos;
        const auto toward=glm::normalize(other-me);
        const bool snap=lastRound!=m.round;
        lastRound=m.round;
        const float follow=snap?1.f:1.f-std::exp(-dt*16);
        // Smooth the orbit separately from knockback. The camera always
        // frames the local athlete in the foreground, including on the guest.
        aim=glm::normalize(glm::mix(aim,toward,follow));
        center=glm::mix(center,glm::mix(me,other,.45f),follow);
        gap=glm::mix(gap,glm::distance(me,other),follow);
        // At arm's length the stronger side angle keeps both rackets visible.
        // Move back along the line of play as the athletes separate.
        const float back=2.10f+.54f*gap+std::max(0.f,1.35f-aspect)*gap;
        const auto eye=center-aim*back+rightOf(aim)*(3.f+.09f*gap)+glm::vec3(0,2.f+.065f*gap,0);
        return glm::inverse(glm::lookAt(eye,center+glm::vec3(0,.88f,0),glm::vec3(0,1,0)));
    }
};

} // namespace badminton::racket
