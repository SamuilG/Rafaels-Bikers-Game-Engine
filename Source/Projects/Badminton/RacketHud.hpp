#pragma once

#include "Hud.hpp"
#include "RacketFeedback.hpp"

namespace badminton::racket {
namespace display {
using hud_detail::Canvas;
using hud_detail::fade;
using V=glm::vec2;
constexpr ImU32 soot=IM_COL32(7,12,17,235), white=IM_COL32(250,247,233,255),
    fog=IM_COL32(192,207,210,255), pale=IM_COL32(255,215,141,255), red=IM_COL32(255,10,7,255),
    amber=IM_COL32(255,145,44,255), sky=IM_COL32(69,195,255,255), green=IM_COL32(159,224,99,255);
inline ImU32 team(int side) { return side?IM_COL32(33,140,221,255):IM_COL32(227,94,27,255); }
inline const char* name(int side) { return side?"霜羽":"烬羽"; }

// The HUD is drawn in viewport coordinates, including in a docked editor.
struct Ink : Canvas {
    glm::mat4 vp;
    ImVec2 at(V a) const { return point(a.x,a.y); }
    V screen(glm::vec3 world) const {
        const auto p=vp*glm::vec4(world,1);
        if (p.w<.06f) return {-1.e4f,-1.e4f};
        return V(width*(1+p.x/p.w),height*(1-p.y/p.w))*.5f;
    }
    void quad(V a,V b,V c,V d,ImU32 tint) const {
        draw->AddQuadFilled(at(a),at(b),at(c),at(d),tint);
    }
    void tri(V a,V b,V c,ImU32 tint) const {
        draw->AddTriangleFilled(at(a),at(b),at(c),tint);
    }
    void bar(float x,float y,float w,float h,float skew,ImU32 tint) const {
        if (w<=0) return;
        quad({x+skew,y},{x+w+skew,y},{x+w,y+h},{x,y+h},tint);
    }
    void grad(float x,float y,float w,float h,ImU32 a,ImU32 b,bool vertical=false) const {
        draw->AddRectFilledMultiColor(point(x,y),point(x+w,y+h),a,vertical?a:b,b,vertical?b:a);
    }
    void label(float x,float y,const char* s,float fs,ImU32 tint=white,float align=.5f) const {
        text(x+1,y+1.5f,s,fs,fade(soot,((tint>>IM_COL32_A_SHIFT)&255)/255.f),align);
        text(x,y,s,fs,tint,align);
    }
    void diamond(V p,float s,ImU32 tint) const {
        quad(p+V(-s,0),p+V(0,-s),p+V(s,0),p+V(0,s),tint);
    }
    void crest(float x,float y,float u,ImU32 tint) const {
        for (float side:{-1.f,1.f})
            bar(x+side*.28f*u-.13f*u,y-.54f*u,.26f*u,1.06f*u,u*.41f*side,tint);
        bar(x-.126f*u,y-1.03f*u,.252f*u,1.55f*u,0,tint);
        tri({x-.34f*u,y+.68f*u},{x+.34f*u,y+.68f*u},{x,y+1.08f*u},tint);
    }
    void haze(V p,float radius,ImU32 color) const {
        // One radial gradient. Share the outer vertices so the warning does
        // not produce concentric hard edges or overlap at the seams.
        if (!(color & IM_COL32_A_MASK)) return;
        constexpr unsigned n=24;
        const auto uv=ImGui::GetFontTexUvWhitePixel();
        draw->PrimReserve(n*3,n+1);
        const auto first=draw->_VtxCurrentIdx;
        draw->PrimWriteVtx(at(p),uv,fade(color,.65f));
        for (unsigned i=0;i<n;++i) {
            const float a=glm::two_pi<float>()*i/n;
            draw->PrimWriteVtx(at(p+V(std::cos(a),std::sin(a))*radius),uv,fade(color,0));
            draw->PrimWriteIdx(ImDrawIdx(first));
            draw->PrimWriteIdx(ImDrawIdx(first+1+i));
            draw->PrimWriteIdx(ImDrawIdx(first+1+(i+1)%n));
        }
    }
    void badge(int i,V p,float size,ImU32 tint=white) const {
        if (!i) { crest(p.x,p.y,size,tint); return; }
        // Split flights for the away shirt. Distinct at a glance even in
        // grayscale or when the local player is the guest.
        for (float side:{-1.f,1.f}) {
            const V a=p+V(side*.88f,-.53f)*size;
            const V b=p+V(side*.27f,.15f)*size;
            quad(a,a+V(0,.48f)*size,p+V(0,1.03f)*size,b,tint);
        }
        diamond(p-V(0,.43f)*size,size*.42f,tint);
    }
};

// Restrict color to the current teams, the amber break and the red threat.
// No permanent instruction strip across the fight.
inline void score(const Ink& c,const Match& m,int local,float top) {
    const float x=c.width*.5f,y=top+19;
    const int seconds=(m.timeLeft+hz-1)/hz;
    char label[64];
    c.grad(x-203,top-6,203,58,0,fade(soot,.85f));
    c.grad(x,top-6,203,58,fade(soot,.85f),0);
    c.bar(x-51,y-22,94,46,8,soot);
    std::snprintf(label,sizeof(label),"%02d:%02d",seconds/60,seconds%60);
    c.label(x,y-2,m.golden?"决胜":label,m.golden?21.f:25.f,m.golden || seconds<=15?amber:white);
    std::snprintf(label,sizeof(label),"第 %d 回合",m.round);
    c.label(x,y+20,label,13,fog);
    for (int side=0;side<2;++side) {
        const int i=side?1-local:local;
        float sign=side?1.f:-1.f;
        const float a=x+sign*78;
        const auto tint=team(i);
        c.bar(a-31,y-21,54,38,8,fade(tint,.94f));
        c.bar(a-23,y-21,54,2,0,fade(white,.75f));
        c.bar(a-31,y+14,54,3,0,fade(soot,.4f));
        std::snprintf(label,sizeof(label),"%d",m.score[i]);
        c.label(a,y-3,label,28);
        c.badge(i,{a+sign*55,y-3},13);
        for (int n=0;n<wins;++n) {
            const V pip(a+sign*(n-1)*15,y+26);
            c.diamond(pip,6.f,soot);
            c.diamond(pip,4.f,n<m.score[i]?pale:fade(fog,.35f));
        }
    }
}

inline void vitals(const Ink& c,const Match& m,int i,const Feedback::Track& track,V p,bool own,bool online) {
    const auto& f=m.players[i];
    const float w=own?std::min(310.f,c.width*.334f):169.f;
    const float h=own?13.f:9.f, x=p.x, y=p.y, slope=h*.21f;
    const float health=w*f.hp/100;
    const auto hp=f.hp<=22?IM_COL32(255,93,60,255):white;
    const auto tint=team(i);
    const float s=own?20.f:13.f;
    c.grad(x-28,y-s-8,w*.73f+28,s+h+23,fade(soot,.88f),0);
    c.diamond({x-s-6,y+h*.4f},s+2,soot);
    c.diamond({x-s-6,y+h*.4f},s,tint);
    c.badge(i,{x-s-6,y+h*.4f},s*.51f);
    c.label(x+2,y-s*.62f-4,name(i),own?18.f:15.f,white,0);
    if (!own && !online) c.label(x+44,y-s*.62f-4,"AI",13,fog,0);
    c.bar(x-2,y-2,w+4,h+4,slope,soot);
    c.bar(x,y,w,h,slope,IM_COL32(46,48,51,240));
    c.bar(x,y,w*track.lost/100,h,slope,IM_COL32(209,69,32,249));
    c.bar(x,y,health,h,slope,hp);
    c.bar(x,y+h*.69f,health,h*.31f,slope*.31f,fade(soot,.24f));
    for (int n=1;n<5;++n) c.bar(x+w*n/5,y,1.6f,h,slope,fade(soot,.94f));
    c.bar(x-2,y+h+2,w+2,own?8.f:6.f,1,soot);
    c.bar(x-.5f,y+h+3,(w-1)*f.stamina/100,(own?5.5f:3.5f),1,f.tired?amber:green);
    for (int n=0;n<3;++n) {
        const float tip=x+w-49+18*n;
        if (f.charge==3) c.haze({tip+9,y-8},18.f,fade(amber,.46f));
        c.bar(tip-1,y-13,16,9,4,soot);
        c.bar(tip,y-12,14,7,4,f.charge>n?(f.charge==3?amber:pale):fade(fog,.24f));
    }
    if (f.tired) c.label(x+w*.5f,y+h+19,"力竭",15,amber);
}

inline void ring(const Ink& c,const Fighter& target,float time,const Feedback& fx) {
    // A split ellipse grounded in the world. The open centre leaves both
    // feet visible. Two short ticks tell the near side from the far side.
    const auto f=forwardOf(target.yaw);
    const auto right=rightOf(f);
    const float r=.52f+.012f*std::sin(time*3.6f);
    const auto point=[&](float a,float offset) {
        return c.screen(target.pos+glm::vec3(0,.017f,0)+(std::cos(a)*f+std::sin(a)*right)*(r+offset));
    };
    struct Leg { V hip,knee,ankle; float size; };
    Leg legs[4]{};
    int count=0;
    for (const auto& body:fx.track) if (body.valid) {
        const auto hip=c.screen(body.centre-glm::vec3(0,.31f,0));
        const float size=std::min(c.height*.084f,.33f*glm::distance(c.screen(body.centre),hip));
        for (int j=0;j<2;++j)
            legs[count++]={hip,c.screen(body.knee[j]),c.screen(body.foot[j]),size};
    }
    const auto overLeg=[](V p,V a,V b,float radius) {
        const auto d=b-a;
        const float f=std::clamp(glm::dot(p-a,d)/std::max(1.f,glm::dot(d,d)),0.f,1.f);
        return glm::distance(p,a+f*d)<radius;
    };
    const auto behindLeg=[&](V p) {
        for (int j=0;j<count;++j) {
            const auto& leg=legs[j];
            if (overLeg(p,leg.hip,leg.knee,leg.size) || overLeg(p,leg.knee,leg.ankle,leg.size*.80f)) return true;
        }
        return false;
    };
    for (int i=0;i<80;++i) {
        if (i%20==0 || i%20==19) continue;
        const float a=i*.078539816f,b=a+.078539816f;
        const V p=point(a,0),q=point(b,0);
        if (p.x<-500 || q.x<-500) continue;
        if (behindLeg((p+q)*.5f)) continue;
        c.draw->AddLine(c.at(p),c.at(q),fade(soot,.68f),4.2f*c.scale);
        c.draw->AddLine(c.at(p),c.at(q),fade(white,.87f),2.0f*c.scale);
        if (i%20<=3) c.draw->AddLine(c.at(point(a,.026f)),c.at(point(b,.026f)),white,2*c.scale);
    }
}

inline V axisOf(Guard lane) {
    return lane==Guard::Up ? V(0,-1) : V(lane==Guard::Left?-.90f:.90f,.436f);
}

// A guard is a fan of three separate feathers. The wide root faces out,
// the inner point faces the fighter. Bright flank = active guard, red
// flank = incoming strike. The inner white flash marks the parry window.
inline void feather(const Ink& c,V centre,Guard g,float size,ImU32 color,float width,bool hot) {
    const auto d=axisOf(g);
    const V lateral(-d.y,d.x);
    const auto at=[&](float x,float y){return centre+size*(lateral*x+d*y);};
    const auto geom=[&](float a,float b,ImU32 col) {
        c.quad(at(-width-a,1.10f+b),at(0,1.28f+b),at(width+a,1.10f+b),at(0,.44f-b),col);
    };
    geom(.095f,.08f,IM_COL32(2,5,8,216));
    geom(.043f,.034f,fade(white,.59f));
    geom(.0f,.0f,color);
    c.tri(at(-width,1.1f),at(0,1.28f),at(0,.44f),fade(soot,hot?.16f:.33f));
    if (hot) {
        c.tri(at(-.31f,.86f),at(0,.24f),at(.31f,.86f),color);
        c.draw->AddLine(c.at(at(-.35f,1.22f)),c.at(at(0,1.35f)),white,2*c.scale);
        c.draw->AddLine(c.at(at(.35f,1.22f)),c.at(at(0,1.35f)),white,2*c.scale);
    }
}
inline void fan(const Ink& c,V anchor,Guard selected,bool active,bool enemy,float radius,int delay=0) {
    for (auto g:{Guard::Left,Guard::Up,Guard::Right}) {
        const bool on=selected==g;
        const auto tint=on && active?white:on?IM_COL32(117,130,132,238):IM_COL32(12,17,23,220);
        if (on && active && !enemy) c.haze(anchor+axisOf(g)*radius,radius*.90f,fade(white,.36f));
        feather(c,anchor,g,radius*(on?1.08f:.86f),tint,on?.41f:.38f,on && active);
        if (on && delay) {
            const auto d=axisOf(g);
            const V across(-d.y,d.x);
            const V start=anchor+d*radius*1.55f;
            const float t=1.f-float(delay)/guardTicks;
            for (float dir:{-1.f,1.f}) {
                const auto end=start+(across*(dir*.47f)-d*.2f)*radius;
                c.draw->AddLine(c.at(start),c.at(end),soot,4.f*c.scale);
                c.draw->AddLine(c.at(start),c.at(glm::mix(start,end,t)),white,2.f*c.scale);
            }
        }
    }
    c.diamond(anchor,4.5f,soot);
    c.diamond(anchor,2.5f,active?white:fog);
}
inline void threat(const Ink& c,V centre,Guard from,float r,float phase,bool parry,ImU32 color) {
    const V axis=axisOf(from), lateral(-axis.y,axis.x);
    const V inner=centre+axis*(r*(.49f-.28f*phase));
    const float radius=r*(1.30f+.27f*phase);
    const auto pt=[&](float x,float y){return inner+radius*(lateral*x+axis*y);};
    c.haze(pt(0,.97f),radius*1.56f,color);
    feather(c,inner,from,radius,color,.54f,true);
    // Closing vanes communicate the timing even without the color change.
    const float outer=1.43f+.51f*(1-phase);
    for (float sign:{-1.f,1.f}) {
        const V start=pt(0,outer),end=pt(.62f*sign,outer-.26f);
        c.draw->AddLine(c.at(start),c.at(end),soot,(parry?7.f:4.4f)*c.scale);
        c.draw->AddLine(c.at(start),c.at(end),parry?white:color,(parry?4.f:2.1f)*c.scale);
        if (parry) c.tri(pt(0,.35f),pt(.34f*sign,1.02f),pt(0,.86f),white);
    }
    c.diamond(centre,4.f,soot);
    c.diamond(centre,2.2f,parry?white:color);
}
inline void opponent(const Ink& c,const Match& m,int local,const Feedback& fx,float top,bool freeView,bool online) {
    const int i=1-local;
    const auto& rival=m.players[i];
    const auto& me=m.players[local];
    const auto& track=fx.track[i];
    const auto crown=c.screen(track.valid?track.crown+glm::vec3(0,.235f,0):rival.pos+glm::vec3(0,1.76f,0));
    if (freeView && (crown.x<0 || crown.x>c.width || crown.y<0 || crown.y>c.height)) return;
    const float x=std::clamp(crown.x,124.f,c.width-124.f);
    const float y=std::clamp(crown.y-36,top+79,c.height-107);
    vitals(c,m,i,track,{x-72,y},false,online);
    if (freeView || m.stage!=Stage::Fight) return;
    const auto apex=c.screen(track.valid?track.centre:rival.pos+glm::vec3(0,1.22f,0));
    const float r=std::clamp(glm::distance(apex,crown)*.25f,24.f,33.f);
    V centre(std::clamp(apex.x,r*2,c.width-r*2),std::clamp(apex.y+27.f,y+55.f,c.height-77));
    const auto from=incoming(rival.guard);
    const bool press=rival.winding() && !blade(rival.move);
    if (!rival.free && !rival.winding() && (rival.move==Move::Ready || rival.move==Move::Parry))
        fan(c,centre,from,rival.defending() || rival.parrying(),true,r*.81f);
    if (rival.winding()) {
        const float phase=float(rival.age)/spec(rival.move).hit;
        if (press) {
            const bool grip=rival.move==Move::Grip;
            c.haze(centre,52.f,amber);
            c.diamond(centre,28.f,soot);
            c.diamond(centre,24.f,amber);
            c.diamond(centre,19.f,soot);
            c.label(centre.x,centre.y,grip?"抓":"!",grip?17.f:24.f,amber);
            c.label(centre.x,centre.y+40,grip?"破防":"推击",15,white);
        } else {
            const bool parry=rival.untilHit()<=parryTicks;
            const bool smash=rival.move==Move::Smash, sweep=rival.move==Move::Sweep;
            const auto color=smash?amber:sweep?sky:red;
            threat(c,centre,from,r,phase,parry,color);
            if (smash || sweep) c.label(centre.x,centre.y+76.f,smash?"扣杀":"横扫",16,smash?pale:sky);
        }
    }
    if (me.move==Move::Caught || me.move==Move::Hold) {
        c.diamond(centre,25.f,soot);
        c.diamond(centre,21.f,amber);
        c.label(centre.x,centre.y,me.move==Move::Hold?"掷":me.counterable()?"反":"!",18,white);
    }
}

inline void trails(const Ink& c,const Match& m,const Feedback& fx) {
    for (int side=0;side<2;++side) {
        const auto& f=m.display(side);
        const auto& path=fx.track[side];
        const auto tint=f.move==Move::Smash?amber:f.move==Move::Sweep?sky:white;
        for (int j=1;j<path.count;++j) {
            const auto& a=path.samples[j-1];
            const auto& b=path.samples[j];
            const float life=1-float(m.clock-b.tick)/13;
            if (life<=0) break;
            V u=c.screen(a.tip),v=c.screen(b.tip),l=c.screen(a.base),k=c.screen(b.base);
            if (u.x<-500 || v.x<-500 || l.x<-500 || k.x<-500 || glm::distance(v,u)>c.width*.28f) break;
            const float alpha=life*std::clamp(glm::distance(v,u)/13.f,.0f,1.f);
            c.quad(u,l,k,v,fade(tint,alpha*.16f));
            c.draw->AddLine(c.at(u),c.at(v),fade(tint,alpha*.78f),c.scale*2.1f);
        }
    }
}

inline void spray(const Ink& c,const Match& m,int local,const Feedback& fx) {
    if (m.eventAge>39) return;
    const bool deflect=m.event==Event::Parry || m.event==Event::Clash || m.event==Event::Block || m.event==Event::Tech;
    const bool body=m.event==Event::Hit || m.event==Event::Smash || m.event==Event::Break || m.event==Event::Line;
    if (!body && !deflect) return;
    const bool perfect=m.event==Event::Parry || m.event==Event::Smash;
    const float u=float(m.eventAge)/39.f;
    const V p=c.screen(fx.impact);
    if (p.x<0) return;
    const auto glow=deflect?pale:m.source==local?amber:red;
    const float r=perfect?1.45f:m.event==Event::Block?.73f:1.f;
    c.haze(p,r*(53+u*37),fade(glow,std::max(0.f,1-u*1.72f)));
    if (u<.26f) {
        const float rr=(1-u/.26f)*r;
        c.quad(p-V(71,4)*rr,p-V(0,5)*rr,p+V(71,4)*rr,p+V(0,5)*rr,white);
        c.quad(p-V(13,32)*rr,p+V(4,-1)*rr,p+V(13,32)*rr,p+V(-4,1)*rr,pale);
    }
    for (int i=0;i<(perfect?31:17);++i) {
        const float a=2.39996f*i+m.eventId%71;
        const float speed=.44f+.066f*((i*31+7)%11);
        const V dir(std::cos(a),.79f*std::sin(a));
        const float t=std::sqrt(u);
        const V head=p+(dir*(8.f+112.f*speed*t)+V(0,u*u*67.f))*r;
        const V tail=head-dir*r*(6+18.f*speed)*(1-t);
        const V off(-dir.y,dir.x);
        const float width=(.84f+.31f*(i%4))*r*(1-u);
        c.tri(head,tail-off*width,tail+off*width,fade(i%3?glow:white,1-u*u));
    }
}

inline const char* feedback(const Match& m,int local) {
    const bool own=m.source==local;
    switch(m.event) {
    case Event::Parry:return own?"招架":"被招架";
    case Event::Block:return own?"格挡":nullptr;
    case Event::Clash:return "撞拍";
    case Event::Tech:return "拆解";
    case Event::Break:return own?"破势":"失衡";
    case Event::Dodge:return own?"闪避":nullptr;
    case Event::Tired:return own?"体力不足":nullptr;
    case Event::Empty:return own?"扣杀需三格":nullptr;
    case Event::Line:return own?"压线":"撞线";
    case Event::Throw:return own?"抛掷":nullptr;
    case Event::Smash:return own?"扣杀":nullptr;
    default:return nullptr;
    }
}
inline void player(const Ink& c,const Match& m,int local,const Feedback& fx,Guard selected,bool freeView,bool pad) {
    const auto& me=m.players[local];
    const auto& tr=fx.track[local];
    const float w=c.width,h=c.height;
    const V corner(66.f,h-55.f);
    vitals(c,m,local,tr,corner,true,false);
    const char* hint=nullptr;
    if (me.counterable()) hint=pad?"X   反制":"中键   反制";
    else if (me.move==Move::Hold) hint=pad?"方向 + X   抛掷":"方向 + 中键   抛掷";
    else if (me.move==Move::Caught) hint="失衡";
    else if (freeView) hint=pad?"LT   锁定":"Ctrl   锁定";
    else if (me.canLink && !me.tired) hint=me.chain==2?"二连  ·  换向收招":"换向追击";
    else if (me.charge==3 && !me.tired) hint=pad?"Y   扣杀":"X   扣杀";
    if (hint) c.label(corner.x+124,corner.y-17,hint,15,pale);
    if (!freeView) {
        const auto p=c.screen(tr.valid?tr.centre:me.pos+glm::vec3(0,1.22f,0));
        const auto centre=V(std::clamp(p.x,.18f*w,.82f*w),std::clamp(p.y+55.f,h*.44f,h*.71f));
        const auto lane=me.attacking()?me.guard:selected;
        fan(c,centre,lane,me.defending() || me.parrying(),false,36.f,me.move==Move::Ready?me.guardDelay:0);
        if (me.attacking() && me.canFeint()) {
            const auto a=centre+V(0,40);
            c.label(a.x,a.y,pad?"B  取消":"E  取消",13,white);
        }
    }
    const auto result=feedback(m,local);
    const float duration=m.event==Event::Block?43.f:84.f;
    if (result && m.eventAge<duration) {
        const float u=m.eventAge/duration;
        const float opacity=1-glm::smoothstep(.49f,1.f,u);
        const float cx=w*.5f,cy=h*.717f-18*glm::smoothstep(.0f,.46f,u);
        const auto tint=m.source==local?pale:white;
        c.grad(cx-109,cy-16,109,33,0,fade(soot,.68f*opacity));
        c.grad(cx,cy-16,109,33,fade(soot,.68f*opacity),0);
        const float span=c.textWidth(result,21)*.5f+12.f+u*8.f;
        for (float sign:{-1.f,1.f}) {
            c.diamond({cx+sign*span,cy},3.f,fade(tint,opacity));
            c.line(cx+sign*(span+5),cy,cx+sign*(span+29),cy,fade(tint,.74f*opacity),1);
        }
        c.label(cx,cy,result,21,fade(tint,opacity));
    }
    const auto assist=pad?"十字键上   招式":"H   招式";
    c.label(w-32,h-37,assist,15,white,1);
}
inline void stinger(const Ink& c,const Match& m,int local,bool online,bool pad) {
    const bool intro=m.stage==Stage::Countdown;
    const bool finished=m.stage==Stage::Finished;
    const bool won=local==m.winner;
    const float left=float(m.stageTicks)/hz;
    const float age=intro?2.4f-left:3.f-left;
    const float opacity=intro ? glm::smoothstep(.01f,.3f,age)*glm::smoothstep(.09f,.59f,left)
        : glm::smoothstep(.24f,.56f,age)*(finished?1:glm::smoothstep(0.f,.53f,left));
    const float x=c.width*.5f,y=std::max(90.f,c.height*(intro?.187f:.16f));
    const float trim=opacity*(intro?33.f:24.f);
    c.rect(0,0,c.width,trim,IM_COL32(3,7,10,240));
    c.rect(0,c.height-trim,c.width,trim,IM_COL32(3,7,10,240));
    if (opacity<=0) return;
    const float span=(intro?267.f:343.f)*std::min(1.f,c.width/790.f)*(.84f+.16f*opacity);
    const auto tint=intro?pale:team(m.winner);
    const auto rim=fade(tint,opacity);
    c.grad(x-span,y-57,span,114,0,fade(soot,.86f*opacity));
    c.grad(x,y-57,span,114,fade(soot,.86f*opacity),0);
    for (float sign:{-1.f,1.f}) {
        const float stem=x+sign*21;
        c.line(stem,y-46,x+sign*span*.74f,y-46,fade(rim,.82f),1.3f);
        c.diamond({stem,y-46},3,rim);
        c.line(x+sign*6,y+49,x+sign*span*.38f,y+49,fade(rim,.88f),1.3f);
    }
    c.crest(x,y-46,10,rim);
    c.diamond({x,y+49},4,rim);
    char text[64];
    std::snprintf(text,sizeof(text),"第  %d  回合",m.round);
    const char* title=intro?text:finished?(won?"对决胜利":"对决落败"):(won?"赢下回合":"回合失利");
    c.label(x,y-10+(1-opacity)*10,title,36,fade(white,opacity));
    if (intro) std::snprintf(text,sizeof(text),"拍 锋     /     五 局 三 胜");
    else std::snprintf(text,sizeof(text),"%s   %d    /    %d   %s",name(local),m.score[local],m.score[1-local],name(1-local));
    c.label(x,y+25,text,16,fade(white,opacity));
    if (finished) {
        c.label(x,c.height-54,online?(pad?"A  再战       F10  离开":"Enter  再战       F10  离开"):
            (pad?"A  再战":"Enter  再战       F2  第一关"),18,fade(white,opacity));
    } else if (intro) {
        c.label(x,c.height-54,pad?"右摇杆  换向    RB  轻击    RT  重击 / 招架    A  闪避    十字键上  招式":
            "鼠标  换向      左键  轻击      右键  重击 / 招架      空格  闪避      H  招式",16,fade(white,opacity));
    }
}

inline void help(const Ink& c,bool pad,bool online) {
    c.rect(0,0,c.width,c.height,IM_COL32(0,2,5,161));
    const float x=c.width*.5f,y=c.height*.5f;
    const float w=std::min(c.width-36.f,966.f),h=std::min(c.height-36.f,538.f);
    const float l=x-w*.5f,t=y-h*.5f,b=t+h;
    const float pane=w*.275f;
    c.rect(l,t,w,h,IM_COL32(3,7,11,252));
    c.grad(l,t,pane,h,IM_COL32(8,19,31,245),IM_COL32(3,8,14,232),true);
    c.grad(l,t,pane,3,team(0),pale);
    c.grad(l+pane,t,w-pane,3,pale,team(1));
    c.line(l+pane,t+21,l+pane,b-22,fade(fog,.22f));
    c.crest(l+32,t+36,14,pale);
    c.label(l+55,t+36,"拍锋   /   攻防",22,white,0);
    const char* state=online?"联机中，比赛继续":"本地对决已暂停";
    c.label(l+w-24,t+36,state,15,online?amber:fog,1);

    // A looping diagram uses exactly the same warning as the live opponent.
    const float u=std::fmod(float(ImGui::GetTime()),5.4f);
    const Guard lane=u<1.8f?Guard::Left:u<3.6f?Guard::Up:Guard::Right;
    const float beat=std::fmod(u,1.8f);
    const float phase=glm::smoothstep(.26f,1.48f,beat);
    const bool flash=phase>=1-float(parryTicks)/spec(Move::Drive).hit;
    const float cx=l+pane*.5f;
    const V aim(cx,t+h*.305f);
    c.draw->AddCircle(c.at(aim),73.f*c.scale,fade(fog,.29f),72,1.f*c.scale);
    c.draw->AddCircle(c.at(aim),68.f*c.scale,fade(fog,.13f),72,1.f*c.scale);
    for (auto g:{Guard::Left,Guard::Up,Guard::Right}) if (g!=lane)
        feather(c,aim,g,28.f,IM_COL32(17,25,30,235),.40f,false);
    threat(c,aim,lane,31.f,phase,flash,red);
    c.label(cx,aim.y+91.f,flash?(pad?"闪白时按 RT":"闪白时按右键"):"向来招方向换防",18,flash?pale:white);
    c.label(cx,aim.y+118.f,flash?"招架成功可以反击":"提前对准即可格挡",15,fog);
    const float guideY=b-149.f;
    for (int i=0;i<3;++i) {
        const float cy=guideY+35.f*i;
        const auto color=i==0?sky:i==1?amber:pale;
        c.diamond({l+30,cy},6.f,color);
        c.label(l+47,cy,i==0?"横扫":i==1?"抓防":"扣杀",16,color,0);
        const char* note=i==0?"防守，别侧闪":i==1?(pad?"按 X 拆解":"按中键拆解"):"招架或闪避";
        c.label(l+pane-21,cy,note,14,white,1);
    }

    const float a=l+pane+24;
    c.label(a,t+36,pad?"手柄操作":"键鼠操作",20,pale,0);
    const char* rows[][4]={
        {"W A S D","左摇杆","步法","前后控制距离，左右绕步"},
        {"Ctrl / Tab","LT","锁定","解除后可转动镜头，按住 Shift 或 L3 冲刺"},
        {"鼠标 / 方向键","右摇杆","守势","左、上、右三个方向，换向后保持即可格挡"},
        {"左键 / J","RB","轻击","命中后换向接轻击或重击，最多三连"},
        {"右键 / K","RT","重击","格挡仍会损血。来招闪白时同向重击可招架"},
        {"E","B","佯攻","取消重击、推击或扣杀的起手"},
        {"空格 + 方向","A + 方向","闪避","默认后撤，闪避途中可接轻击、重击或推击"},
        {"中键 / G","X","抓防","抓住后接攻击，或加方向再抓一次抛掷"},
        {"Q","LB","推击","能破格挡和招架。推至边线可延长失衡"},
        {"双键 / L","RB + RT","横扫","追踪闪避，仍可格挡或招架"},
        {"X","Y","扣杀","积满三格可打穿格挡。命中加一格，招架加两格"},
        {"V","R3","换肩","切换越肩镜头的左右位置"}
    };
    const float row=(h-112.f)/IM_ARRAYSIZE(rows);
    const float left=a+201;
    for (int i=0;i<IM_ARRAYSIZE(rows);++i) {
        const float cy=t+61+row*(i+.5f);
        const float fs=std::min(16.f,row*.58f);
        const auto key=rows[i][pad?1:0];
        const float width=std::max(34.f,c.textWidth(key,fs-1)+19.f);
        const float height=std::min(23.f,row-5);
        c.bar(a,cy-height*.5f,width,height,4,IM_COL32(21,32,40,255));
        c.bar(a,cy+height*.5f-2,width,2,0,IM_COL32(50,69,85,245));
        c.label(a+2+width*.5f,cy-1,key,fs-1,white);
        c.label(a+126,cy,rows[i][2],fs,white,0);
        c.label(left,cy,rows[i][3],std::min(fs-1,(l+w-18-left)*15.f/c.textWidth(rows[i][3],15)),fog,0);
    }
    c.line(a,b-43,l+w-23,b-43,fade(fog,.32f));
    c.label(cx,b-24,pad?"十字键上   关闭":"H   关闭招式表",16,pale);
    c.label(a,b-23,online?"M   配乐开关       F10   离开联机":
        pad?"START   暂停       M   配乐开关       F10   联机":
        "P   暂停       M   配乐开关       F2   第一关       F10   联机",15,fog,0);
}

inline void modal(const Ink& c,bool needsFocus,bool online,bool pad) {
    c.rect(0,0,c.width,c.height,IM_COL32(0,4,9,163));
    c.crest(c.width*.5f,c.height*.5f-61,16,pale);
    c.label(c.width*.5f,c.height*.5f-13,needsFocus?"点击画面继续":"对决暂停",32);
    const char* hint=needsFocus?(online?"联机对局仍在进行":"点击后恢复操作"):pad?"START  继续        十字键上  招式":
        "P  继续        H  招式        M  配乐        F2  第一关        F10  联机";
    c.label(c.width*.5f,c.height*.5f+37,hint,17,pale);
}
} // namespace display

inline void drawHud(const Match& m,int local,bool online,bool paused,bool needsFocus,
                    const glm::mat4& vp,ImVec2 origin,ImVec2 size,const Feedback& fx,Guard selected,
                    bool freeView,bool guide,bool pad) {
    if (size.x<240 || size.y<140) return;
    auto cv=hud_detail::canvas(origin,size);
    cv.scale=std::min({std::max(.75f,std::min(size.x/1280.f,size.y/720.f)),size.x/865.f,size.y/485.f});
    cv.width=size.x/cv.scale;
    cv.height=size.y/cv.scale;
    const display::Ink c{cv,vp};
    const bool embedded=(ImGui::GetIO().ConfigFlags&ImGuiConfigFlags_NoMouse) &&
                        size.y<ImGui::GetMainViewport()->Size.y-1;
    const float top=embedded?std::max(18.f,38.f/c.scale):c.compact?11.f:20.f;
    c.draw->PushClipRect(origin,{origin.x+size.x,origin.y+size.y},true);
    const auto& me=m.players[local];
    const float t=float(m.clock)/hz;
    const ImU32 black=IM_COL32(2,5,9,112);
    c.grad(0,0,c.width,c.height*.19f,black,0,true);
    c.grad(0,c.height*.79f,c.width,c.height*.21f,0,black,true);
    if (m.stage==Stage::Fight) {
        const unsigned hit=fx.track[local].hurt;
        const float hurt=hit?std::max(0.f,1-(m.clock-hit)/43.f):0;
        const float stress=me.hp<25?.26f+.072f*std::sin(5*t):0;
        const auto hue=hud_detail::fade(IM_COL32(167,13,3,205),stress+hurt*.8f);
        c.grad(0,0,c.width*.17f,c.height,hue,0);
        c.grad(c.width*.83f,0,c.width*.17f,c.height,0,hue);
        if (!freeView) display::ring(c,m.players[1-local],t,fx);
        display::trails(c,m,fx);
        display::spray(c,m,local,fx);
        display::opponent(c,m,local,fx,top,freeView,online);
        display::player(c,m,local,fx,selected,freeView,pad);
        display::score(c,m,local,top);
    } else if (!paused && !needsFocus) {
        display::trails(c,m,fx);
        display::spray(c,m,local,fx);
        display::stinger(c,m,local,online,pad);
    }
    if (guide && !needsFocus) display::help(c,pad,online);
    else if (paused || needsFocus) display::modal(c,needsFocus,online,pad);
    c.draw->PopClipRect();
}

inline void drawLevelHint(ImVec2 origin,ImVec2 size) {
    if (size.x<240 || size.y<140) return;
    const auto c=hud_detail::canvas(origin,size);
    const float pad=c.compact?9.f:18.f, w=c.compact?170.f:184.f;
    // In narrow viewports practice measurements move below the right-hand panel.
    const bool left=c.compact && c.height<379+std::max(pad,34.f/c.scale);
    const float x=left?pad:c.width-pad-w, y=left?c.height-pad-68:pad+183;
    c.draw->PushClipRect(origin,{origin.x+size.x,origin.y+size.y},true);
    c.panel(x,y,w,28);
    c.key(x+9,y+14,"F2",26,hud_detail::gold);
    c.text(x+41,y+14,"第二关",14,hud_detail::ivory,0);
    c.text(x+w-9,y+14,"拍锋",15,hud_detail::gold,1);
    c.draw->PopClipRect();
}

} // namespace badminton::racket
