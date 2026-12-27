#pragma once
#include "StrokeWrist.hpp"

namespace badminton::stroke {

// Additive rotations, in degrees in player space. All are relative to the
// same solved pose, so the shoulder carries the elbow and wrist with it.
struct Detail {
    glm::vec3 spine{}, chest{}, neck{}, collar{}, upper{}, lower{}, hand{};
    glm::vec3 freeCollar{}, freeUpper{}, freeLower{}, freeHand{};
    // Opening from the curled bind pose, in order from index to thumb.
    std::array<float,5> open{};
};

// The clock follows the simulation, independent of guard changes, running
// clip playback speed and how many times a paused pose is evaluated.
struct Rhythm {
    unsigned step=0;
    float phase=0, weight=0, side=0, exertion=0;
    std::optional<Shot> selection;
    void advance(const Match& m) {
        if (m.simulationStep<step) *this={};
        const float dt=(m.simulationStep-step)*tick;
        step=m.simulationStep;
        if (dt==0) return;
        const auto& h=m.hud;
        const auto& p=m.players[0];
        if (const auto queued=m.selectedReturn()) selection=queued;
        else if (!p.striking() || isDirect(p.motion)) selection.reset();
        const auto guard=h.readyGuard();
        const float towards=guard==Guard::Left?-1.f:guard==Guard::Right?1.f:0.f;
        side=glm::mix(side,towards,1-std::exp(-14.f*dt));
        exertion=glm::mix(exertion,1-p.energy,1-std::exp(-1.4f*dt));
        phase=std::fmod(phase+dt*(2.18f+.91f*exertion),glm::two_pi<float>());
        float amount=guard==Guard::Neutral?.54f:guard==Guard::Up?.80f:1.f;
        if (p.motion==Motion::Move) amount*=.32f;
        if (p.dash.active() || h.jump.active() || p.striking()) amount=0;
        weight=glm::mix(weight,amount,1-std::exp(-dt*(amount<weight?14.f:6.f)));
    }

    void breathe(Detail& out,float amount) const {
        // A shorter inhale, followed by a longer settling exhale. Delay
        // the free elbow and then the hands, never mirror the two arms.
        const auto wave=[&](float lag) {
            const float u=phase-lag;
            return amount*(1+.28f*exertion)*(std::sin(u)+.14f*std::sin(2*u));
        };
        const float rib=wave(0), shoulder=wave(.21f), elbow=wave(.41f);
        const float balance=wave(.58f), fingers=wave(.83f);
        out.chest={1.45f*rib,-.74f*side*rib,.54f*side*shoulder};
        out.collar={0,-1.28f*shoulder,2.76f*shoulder};
        out.upper={.77f*elbow,-.65f*elbow,-1.50f*shoulder};
        out.lower={1.15f*elbow,.54f*side*fingers,.81f*side*elbow};
        out.hand={-1.75f*fingers,.91f*side*fingers,-1.14f*side*fingers};
        out.freeCollar={0,1.64f*shoulder,-3.05f*shoulder};
        out.freeUpper={1.64f*balance,2.46f*elbow,-1.55f*balance};
        out.freeLower={-2.78f*fingers,-2.15f*balance,1.86f*balance};
        out.freeHand={-2.65f*fingers,1.48f*fingers,2.24f*balance};
    }
};

inline float effort(const Match& m,const Style& style) {
    const auto& h=m.hud;
    if (h.swingPrecision) return m.precisionPower();
    if (style.brush) return .10f;
    if (h.swingAttack) return m.players[0].motion>=Motion::HighLeftSmash?1.f:.79f;
    if (style.net) return .19f;
    return style.lift?.68f:style.overhead?.81f:.51f;
}

// The last three fingers draw the handle into the palm. The forefinger
// guides a soft shot, the thumb bears earlier on a backhand. Keep the
// socket rigid and release the little finger last after a hard hit.
inline std::array<float,5> grip(float t,float remaining,float power,float breath,float backhand) {
    constexpr std::array rest{5.f,7.f,10.f,13.f,6.f};
    const std::array lead{.064f,.079f,.092f,.097f,.067f+.038f*backhand};
    const std::array hold{.37f,.54f,.71f,.81f,.48f+.17f*backhand};
    std::array<float,5> open;
    for (int i=0;i<5;++i) {
        const float close=glm::smoothstep(-lead[i],-.006f,t);
        const float end=remaining*(.34f+hold[i]*(.26f+.43f*power));
        const float release=glm::smoothstep(end*.16f,end,t);
        const float squeeze=close*(1-release);
        const float pressure=.30f+.70f*power;
        const float guide=i==0?.23f:i==4?.38f*backhand:0.f;
        open[i]=rest[i]*glm::mix(1.f+.11f*breath,(1-pressure)*(1-guide),squeeze);
    }
    return open;
}

inline void follow(Detail& out,const Style& style,float t,float remaining,float power) {
    // Stay off the hit tangent, and leave the entire tangential brush to
    // spinNet. Return to the source pose before the next input can unlock.
    const float start=style.brush?.118f:.020f;
    if (t<=start || t>=remaining || remaining<=start) return;
    const float u=(t-start)/(remaining-start);
    const auto arc=[&](float peak,float end) {
        return glm::smoothstep(0.f,peak,u)*(1-glm::smoothstep(peak,end,u));
    };
    const float shoulder=arc(.25f+.09f*power,.78f+.19f*power);
    const float forearm=arc(.32f+.09f*power,.87f+.12f*power);
    const float wrist=arc(.42f+.07f*power,1.f);
    const float side=style.side;
    // Continue through a clear before folding the arm. A smash pulls
    // down sooner and more steeply, with the counter-arm gathering behind.
    const glm::vec3 axis=style.clear?glm::vec3(-.22f,.87f,-.25f):
        style.overhead?glm::vec3(-.76f,.81f,-.56f):
        style.net?glm::vec3(.75f,.42f*side,0):
        style.lift?glm::vec3(1,.50f*side,.20f*side):glm::vec3(-.55f,.84f*side,-.21f*side);
    const float extent=style.brush?.47f:style.net?(.54f+5.f*power):(1.f+6.6f*power);
    out.upper=axis*(extent*shoulder);
    out.lower=axis*(extent*.47f*forearm);
    // A soft grip yields first. A firm one holds the line and then lets
    // the head settle, independently of the elbow's return.
    const float give=glm::mix(-2.7f,3.6f,power)*forearm-(.81f+power)*wrist;
    out.hand=axis*(give*(style.brush?.25f:1.f));
    out.freeUpper=glm::vec3(-.35f,-.47f*side,.32f)*(extent*forearm);
    out.freeLower=glm::vec3(.52f,-.26f*side,.11f)*(extent*wrist);
}

inline Detail detail(const Match& m,const Rhythm& rhythm,float elapsed,float duration,bool impact) {
    Detail out;
    const auto& p=m.players[0];
    const bool direct=isDirect(p.motion);
    const auto& h=m.hud;
    const float marker=p.striking()?m.strokeMarker():0;
    float breathing=rhythm.weight;
    if (p.striking()) breathing*=1-glm::smoothstep(0.f,std::clamp(marker,tick,.09f),elapsed);
    // Suppress movement at full reach, including the ease out of Q.
    breathing*=1-.94f*glm::smoothstep(0.f,focusReach,glm::length(h.focusOffset));
    if (impact) breathing=0;
    if (breathing>0) rhythm.breathe(out,breathing);

    // Hold the squeeze throughout a late swept contact. A miss receives
    // its own release from the end of the sweep, without a second stroke.
    const bool hit=direct && m.contact && m.contact->swing==m.swingId;
    const bool waiting=direct && h.windingUp() && !hit;
    const float anchor=hit?m.contact->elapsed:direct && h.recoveryTotal>0?
        duration-h.recoveryTotal*Match::swingTempo:marker;
    const float t=impact?0.f:waiting?std::min(elapsed-marker,0.f):elapsed-anchor;
    const float remaining=std::max(tick,duration-anchor);
    float power=0, backhand=std::max(0.f,-rhythm.side);
    if (direct) {
        const auto type=style(m);
        power=effort(m,type);
        backhand=float(type.side<0);
        follow(out,type,t,remaining,power);
    } else if (p.striking()) {
        // Keyboard/gamepad clips are chosen by reach. Keep the intended
        // effort even after the queue clears or the opponent returns.
        const Shot shot=rhythm.selection.value_or(Shot::Drive);
        const bool soft=shot==Shot::Drop || shot==Shot::ShortServe;
        power=soft?.24f:shot==Shot::Smash?1.f:shot==Shot::Clear?.81f:.51f;
        backhand=float(p.motion==Motion::Backhand);
        const Style type{backhand?-1.f:1.f,0,0,soft,p.motion==Motion::Low,p.motion==Motion::Overhead,
                         false,shot==Shot::Clear && p.motion==Motion::Overhead};
        if (p.motion!=Motion::Serve) follow(out,type,t,remaining,power);
    }
    out.open=grip(p.striking()?t:-1.f,remaining,power,.92f*std::sin(rhythm.phase-.8f),backhand);
    return out;
}

} // namespace badminton::stroke
