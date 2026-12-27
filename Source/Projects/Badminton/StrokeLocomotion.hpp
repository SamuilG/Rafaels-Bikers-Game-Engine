#pragma once
#include "Match.hpp"
#include <glm/gtx/quaternion.hpp>

namespace badminton::footwork_detail {

using V=glm::vec3;
using Q=glm::quat;
inline V flat(V v) { return {v.x,0,v.z}; }
inline Q yaw(float angle) { return glm::angleAxis(angle,V(0,1,0)); }
inline Q pitch(float angle) { return glm::angleAxis(angle,V(1,0,0)); }
struct Base {
    V position;
    float turn;
    V point(V p) const { return position+rotate(p,turn); }
    V local(V p) const { return rotate(p-position,-turn); }
};
// Front edge of the flat sole, in Foot space (players.py::shoe).
inline constexpr V toe{0,-.088f,-.191f};
struct Shoe {
    V anchor{};
    Q rot{1,0,0,0};
    V ankle() const { return anchor-rot*toe; }
    void roll(float angle) { rot=rot*pitch(-angle); }
};
inline Shoe planted(V ankle,float turn) {
    const Q q=yaw(turn);
    return {flat(ankle+q*toe),q};
}
struct Pose {
    V hip{};
    Shoe feet[2];
};

// Directional lower-body clips. Distances are metres, rotations are
// radians. Each uses the same contact markers, so a diagonal and a Tab
// transition can interpolate without changing the loaded foot.
struct Pattern {
    float hip, width, stagger, lift, bounce, roll, interval;
    float pelvis, chest, lean, bank;
};
inline Pattern mixPattern(Pattern a,Pattern b,float u) {
    return {
        glm::mix(a.hip,b.hip,u),glm::mix(a.width,b.width,u),glm::mix(a.stagger,b.stagger,u),
        glm::mix(a.lift,b.lift,u),glm::mix(a.bounce,b.bounce,u),glm::mix(a.roll,b.roll,u),
        glm::mix(a.interval,b.interval,u),glm::mix(a.pelvis,b.pelvis,u),
        glm::mix(a.chest,b.chest,u),glm::mix(a.lean,b.lean,u),glm::mix(a.bank,b.bank,u)
    };
}
inline Pattern pattern(V dir,float high) {
    // W (drive), S (retreat), A and D (open and close). At the back
    // of the court the right hip opens and the left shoulder faces the net.
    constexpr Pattern low[]{
        {.748f,.153f,-.029f,.104f,.036f,.56f,.164f, .11f,-.09f,-.132f, .00f},
        {.769f,.195f,-.072f,.059f,.026f,.24f,.148f, .12f, .01f, .042f, .00f},
        {.744f,.301f,-.103f,.052f,.024f,.24f,.149f, .30f, .08f,-.046f, .151f},
        {.744f,.301f,-.085f,.055f,.024f,.27f,.149f,-.04f,-.12f,-.046f,-.151f}
    };
    constexpr Pattern tall[]{
        {.839f,.175f, .047f,.078f,.033f,.42f,.154f,-.21f, .23f,-.106f, .00f},
        {.852f,.171f, .145f,.094f,.041f,.31f,.156f,-.86f,-.17f, .005f, .04f},
        {.841f,.291f, .122f,.081f,.037f,.33f,.143f,-.34f, .16f,-.033f, .120f},
        {.844f,.291f, .117f,.076f,.037f,.31f,.143f,-.62f,-.05f,-.033f,-.120f}
    };
    const auto sample=[&](const Pattern* p) {
        return mixPattern(p[dir.z>0],p[dir.x>0?3:2],dir.x*dir.x);
    };
    return mixPattern(sample(low),sample(tall),high);
}
inline int openingFoot(V dir,float high) {
    if (std::abs(dir.x)>=std::abs(dir.z)-.001f) return dir.x>0?1:0;
    return (dir.z<0)==(high<.5f)?1:0;
}

// Complete the transfer in the air. Both shoe contacts have a stationary
// interval at either end, including when the render frame straddles touchdown.
inline float stride(float phase) {
    const float u=std::clamp((phase-.065f)/.87f,0.f,1.f);
    constexpr float ease=.245f;
    if (u<ease) return u*u/(2*ease*(1-ease));
    if (u>1-ease) return 1-(1-u)*(1-u)/(2*ease*(1-ease));
    return (u-.5f*ease)/(1-ease);
}
inline float clearanceArc(float phase) {
    const float u=std::clamp(phase,0.f,1.f);
    const float height=4*u*(1-u);
    return height*height;
}

// One clock per foot. In a fast chasse both shoes may briefly be off
// the ground. A planted shoe has no target tracking or root compensation.
class Locomotion {
    struct Foot {
        Shoe from{}, goal{}, rest{};
        float elapsed=0, duration=0, height=0, roll=0, heel=0;
        float air=0, opening=0;
        bool swinging() const { return elapsed<duration; }
    } feet[2];
    V centre{}, velocity{}, heading{};
    float sinceLift=0, interval=0, still=0, elapsed=0, braking=0;
    int next=0;
    bool running=false, returning=false;
    Pose pose{};
    static float ramp(float a,float b,float u) { return glm::smoothstep(a,b,u); }

    void start(const Pose& last,Base base,V dir,float high) {
        active=true;
        pose=last;
        centre=flat(last.hip)-rotate({.012f,0,.022f},base.turn);
        heading=dir;
        next=openingFoot(dir,high);
        for (int i=0;i<2;++i) {
            auto& f=feet[i];
            f.from=f.goal=last.feet[i];
            f.rest={base.local(f.from.anchor),yaw(-base.turn)*f.from.rot};
            f.rest.anchor.y=0;
            if (f.from.anchor.y>.012f) next=i;
        }
    }

    // Project the moving hip to touchdown plus half a support. The
    // outside foot opens wide. Its partner lands underneath the body.
    Shoe target(int i,Base base,const Pattern& clip,V dir,float speed,float remaining) const {
        const auto& f=feet[i];
        if (!running) return {base.point(f.rest.anchor),yaw(base.turn)*f.rest.rot};
        const float side=i?1.f:-1.f;
        const float lateral=dir.x*dir.x;
        const float width=clip.width-.043f*(1-ramp(.5f,3.4f,speed));
        const float lead=glm::mix(.058f,.037f,lateral);
        // Aim the opening foot into the run and let the trailing shoe
        // close underneath. A planted foot never goes through target().
        const float turn=glm::mix(clip.pelvis,-dir.x*(side*dir.x>0?.62f:.23f),lateral);
        const float opening=dir.z>.3f && turn<-.35f ? .28f : .20f;
        const V offset{side*width,0,side*clip.stagger};
        const float forecast=std::min(.27f,remaining+lead);
        const V hip=centre+rotate(dir*(speed*forecast),base.turn);
        return planted(hip+rotate(offset,base.turn),base.turn+turn-side*opening);
    }

    void lift(int i,Base base,const Pattern& clip,V dir,float speed,float duration) {
        auto& f=feet[i];
        f.from=pose.feet[i];
        f.duration=duration;
        f.elapsed=0;
        f.opening=running?(i?dir.x:-dir.x):0.f;
        f.goal=target(i,base,clip,dir,speed,duration);
        const float size=ramp(.04f,1.f,glm::distance(f.from.anchor,f.goal.anchor));
        f.height=running?glm::mix(.041f,clip.lift,size):.024f+.045f*size;
        f.roll=running?clip.roll*(.55f+.45f*size):.16f;
        f.heel=running?.145f*std::max(0.f,-dir.z):.055f;
        sinceLift=0;
        next=1-i;
    }

    void advanceFoot(int i,Base base,const Pattern& clip,V dir,float speed,float dt) {
        auto& f=feet[i];
        auto& shoe=pose.feet[i];
        if (!f.swinging()) return;
        f.elapsed=std::min(f.duration,f.elapsed+dt);
        const float t=f.elapsed/f.duration;
        if (t<.87f) {
            const auto to=target(i,base,clip,dir,speed,f.duration-f.elapsed);
            const auto shift=to.anchor-f.goal.anchor;
            const float gain=running?30.f:55.f;
            const float ease=1-ramp(.61f,.87f,t);
            const float k=ease*std::min(1-std::exp(-gain*dt),dt*10.f/std::max(.001f,glm::length(shift)));
            f.goal.anchor+=shift*k;
            if (!running && t>.67f && glm::length(shift)<.038f)
                f.goal.anchor=glm::mix(f.goal.anchor,to.anchor,ramp(.67f,.83f,t));
            f.goal.rot=glm::slerp(f.goal.rot,to.rot,ease*(1-std::exp(-(running?33.f:72.f)*dt)));
        }
        // Push off around the forefoot. Keep both translation and yaw
        // fixed through toe-off and heel contact, even for a short tap.
        const float progress=stride(t);
        const float u=progress+.14f*f.opening*progress*(1-progress);
        const float arc=clearanceArc(t);
        f.air=arc;
        shoe={glm::mix(f.from.anchor,f.goal.anchor,u),glm::slerp(f.from.rot,f.goal.rot,u)};
        shoe.anchor.y+=f.height*arc;
        const float push=ramp(0,.32f,t)*(1-ramp(.32f,.77f,t));
        shoe.roll(f.roll*push);
        constexpr V rear{0,0,.262f};
        const V heel=shoe.anchor+shoe.rot*rear;
        shoe.roll(-f.heel*ramp(.64f,.89f,t)*(1-ramp(.90f,1,t)));
        shoe.anchor=heel-shoe.rot*rear;
        if (!f.swinging()) shoe=f.goal;
    }

    void advance(const Pose& raw,Base base,V delta,float high,float dt) {
        if (dt<=0) return;
        elapsed+=dt;
        sinceLift+=dt;
        const V travel=delta/dt;
        const float speed=glm::length(travel);
        const bool moving=speed>.10f;
        const float previousSpeed=glm::length(velocity);
        if (running && (!moving || glm::dot(velocity,travel)<0))
            braking=ramp(.35f,3.5f,previousSpeed);
        braking*=std::exp(-dt*13.f);
        velocity=glm::mix(velocity,travel,1-std::exp(-dt*32.f));
        centre=glm::mix(centre,flat(base.position),1-std::exp(-dt*31.f));
        const V dir=moving?rotate(travel/speed,-base.turn):heading;
        const bool starting=moving && (!running || glm::dot(dir,heading)<-.45f);
        if (starting) heading=dir;
        if (moving) {
            const V into=glm::mix(heading,dir,1-std::exp(-dt*23.f));
            heading=glm::length(into)>.45f?glm::normalize(into):dir;
        }
        const auto clip=pattern(dir,high);
        still=moving?0.f:still+dt;
        running=moving;
        if (starting) {
            next=openingFoot(dir,high);
            interval=0;
        }
        // Forecast a short acceleration only on the opening step. After
        // this, the court displacement sets both cadence and step length.
        const float pace=std::min(5.15f,speed+std::max(0.f,.105f-elapsed)*29.f);
        if (running) {
            // Release a loaded shoe before an abrupt change of direction
            // could pull it beyond the hip's reachable disc.
            for (int i=0;i<2;++i) if (!feet[i].swinging() && sinceLift>.071f) {
                // The closing shoe must not catch the outside ankle.
                // Allow the latter to leave early on a tight reversal.
                const auto& trail=feet[1-i];
                if (trail.swinging() && (i?dir.x:-dir.x)>.52f &&
                    trail.elapsed>.49f*trail.duration &&
                    (i?1.f:-1.f)*rotate(pose.feet[i].ankle()-trail.goal.ankle(),-base.turn).x<.06f) {
                    next=i;
                    interval=sinceLift;
                    break;
                }
                const V thigh=centre+rotate({i?.09f:-.09f,0,.022f},base.turn);
                const V lag=flat(thigh-pose.feet[i].ankle());
                if (glm::dot(lag,velocity)>0 && glm::length(lag+velocity*.030f)>.515f-.086f*high) {
                    next=i;
                    interval=std::min(interval,sinceLift);
                    break;
                }
            }
            if (sinceLift>=interval && !feet[next].swinging()) {
                const bool first=interval==0 && speed<3.2f;
                const float beat=clip.interval+.017f*(1-ramp(1.f,3.8f,speed));
                const float flight=beat*glm::mix(1.23f,1.29f,dir.x*dir.x);
                const float opening=(next?1.f:-1.f)*dir.x;
                const auto& other=feet[1-next];
                const float overlap=std::max(0.f,other.duration-other.elapsed-.076f);
                lift(next,base,clip,dir,pace,first?.148f:flight+std::min(.018f,overlap*.5f));
                interval=first?.086f:beat+.023f*opening-.008f*dir.x*dir.x;
            }
        } else {
            // Ignore the outgoing Move sample during the guard fade.
            // Restore actual guard coordinates after Tab or a mouse flick.
            if (still>.15f) for (int i=0;i<2;++i) {
                feet[i].rest={base.local(raw.feet[i].anchor),yaw(-base.turn)*raw.feet[i].rot};
                feet[i].rest.anchor.y=0;
            }
            if (still>.032f && !feet[0].swinging() && !feet[1].swinging()) {
                auto error=[&](int i) {
                    const auto to=target(i,base,clip,dir,0,0);
                    return glm::distance(to.anchor,pose.feet[i].anchor)
                          +(returning?1.45f:.25f)*glm::distance(to.ankle(),pose.feet[i].ankle());
                };
                const int i=error(0)>error(1)?0:1;
                const float distance=error(i);
                if (distance>(returning?.0015f:.004f))
                    lift(i,base,clip,dir,0,glm::mix(.091f,.149f,ramp(.08f,.83f,distance)));
                else if (still>.21f) {
                    active=false;
                    pose=raw;
                    return;
                }
            }
        }
        for (int i=0;i<2;++i) advanceFoot(i,base,clip,dir,pace,dt);
        // At a reversal only the airborne shoes may move out of the
        // way. Measure separation at the ankle, not at the turned toes.
        const auto right=rotate({1,0,0},base.turn);
        const float width=glm::dot(right,pose.feet[1].ankle()-pose.feet[0].ankle());
        if (width<.306f) {
            const int closing=dir.x>0?0:1;
            auto& f=feet[closing];
            if (f.swinging() && f.air>.022f) {
                const float separation=width<.09f ? .198f-width : (.306f-width)*(.306f-width)/.432f;
                const auto push=right*((closing?1.f:-1.f)*separation*ramp(.022f,.10f,f.air));
                pose.feet[closing].anchor+=push;
                if (f.elapsed>.55f*f.duration) f.goal.anchor+=push;
            }
        }

        const auto body=pattern(heading,high);
        const float height=1-std::abs(feet[0].air-feet[1].air);
        const float shift=feet[0].air-feet[1].air;
        const float run=ramp(.06f,3.75f,glm::length(velocity));
        const float settle=ramp(.063f,.213f,still);
        const float weight=1-std::exp(-dt*27.f);
        const float y=body.hip+body.bounce*height-.047f*braking;
        const float hip=glm::mix(pose.hip.y,y,weight);
        pose.hip=centre+rotate({.012f+.019f*shift,hip,.022f},base.turn);
        pose.hip=glm::mix(pose.hip,raw.hip,settle);
        for (int i=0;i<2;++i) {
            auto& f=feet[i];
            if (!f.swinging()) continue;
            auto& shoe=pose.feet[i];
            const auto joint=pose.hip+rotate({i?.098f:-.098f,0,0},base.turn+body.pelvis);
            const auto offset=flat(shoe.ankle()-joint);
            const float d=glm::length(offset);
            const float rise=std::max(0.f,joint.y-shoe.ankle().y);
            const float limit=std::sqrt(std::max(.14f,.883f*.883f-rise*rise));
            if (running && d>limit && f.air>.04f) {
                const auto pull=offset*((1-limit/d)*ramp(.04f,.42f,f.air));
                shoe.anchor-=pull;
                if (f.elapsed>.62f*f.duration) f.goal.anchor-=pull;
            }
        }
        blend=glm::mix(blend,run,weight)*(1-settle);
        pelvis=glm::mix(pelvis,body.pelvis,weight);
        chest=glm::mix(chest,body.chest,weight);
        twist=glm::mix(twist,shift*heading.z,weight);
        bank=glm::mix(bank,body.bank+.041f*shift,weight);
        lean=glm::mix(lean,body.lean,weight);
    }

public:
    bool active=false;
    float pelvis=0, chest=0, twist=0, bank=0, lean=0, blend=0;

    // Start the return from the two real landing contacts. Keep a
    // separate neutral pose so the end of a stroke cannot become a
    // new idle clip. The first step carries the trailing leg through.
    void resume(const Pose& contact,const Pose& ready,Base base,V speed,int first,float high) {
        *this={};
        const auto dir=glm::length(speed)>.1f?rotate(glm::normalize(speed),-base.turn):V(0,0,-1);
        start(contact,base,dir,high);
        velocity=speed;
        returning=true;
        next=first;
        running=true;
        elapsed=.15f;
        for (int i=0;i<2;++i)
            feet[i].rest={base.local(ready.feet[i].anchor),yaw(-base.turn)*ready.feet[i].rot};
    }

    Pose walk(const Pose& raw,const Pose& last,Base base,V lastBase,float high,float dt) {
        const V motion=flat(base.position-lastBase);
        if (!active) {
            if (dt<=0 || glm::length(motion)<.0001f) return raw;
            *this={};
            start(last,{lastBase,base.turn},rotate(glm::normalize(motion),-base.turn),high);
        }
        const int count=std::max(1,int(std::round(dt/tick)));
        const V delta=motion/float(count);
        for (int i=count-1;i>=0 && active;--i)
            advance(raw,{base.position-float(i)*delta,base.turn},delta,high,dt/count);
        return pose;
    }
};

} // namespace badminton::footwork_detail
