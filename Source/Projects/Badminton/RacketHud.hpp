#pragma once

#include "Hud.hpp"
#include "RacketMatch.hpp"

namespace badminton::racket {
namespace display {
using namespace hud_detail;

inline ImU32 team(int i) { return i==0 ? ember : cobalt; }

inline void scoreboard(const Canvas& c, const Match& m, int local, bool online, float top) {
    const float cx=c.width*.5f, w=std::min(350.f,cx-(c.compact?58.f:68.f));
    const int seconds=(m.timeLeft+hz-1)/hz;
    const auto clockColor=m.golden || seconds<=10 ? gold : ivory;
    char label[48];
    c.panel(cx-45,top,90,64);
    std::snprintf(label,sizeof(label),"第 %d 局",m.round);
    c.text(cx,top+15,label,15,muted);
    std::snprintf(label,sizeof(label),"%d:%02d",seconds/60,seconds%60);
    c.text(cx,top+42,m.golden?"金拍决胜":label,m.golden?18.f:30.f,clockColor);
    for (int side=0;side<2;++side) {
        const int i=side ? 1-local : local;
        const auto& f=m.players[i];
        const float x=side?cx+49:cx-49-w;
        const auto tint=team(i);
        // Mirror both gauges, with the local player always on the left.
        const auto gauge=[&](float u,float y,float span,float height,float fraction,ImU32 color) {
            const float left=side ? x+w-u-span : x+u;
            const float fill=span*std::clamp(fraction,0.f,1.f);
            c.rect(left,top+y,span,height,fade(muted,.22f));
            if (fill>0) c.rect(side?left:left+span-fill,top+y,fill,height,color);
        };
        c.panel(x,top,w,64);
        const float sign=side?-1.f:1.f, outer=side?x+w-11:x+11;
        c.text(outer,top+15,side?(online?"对手":"电脑"):"我方",17,ivory,float(side));
        for (int n=0;n<wins;++n) {
            const auto p=c.point(outer+sign*(49.f+17*n),top+15);
            const float r=6*c.scale;
            c.draw->AddQuadFilled({p.x,p.y-r},{p.x+r,p.y},{p.x,p.y+r},{p.x-r,p.y},
                                  n<m.score[i]?gold:fade(muted,.26f));
        }
        std::snprintf(label,sizeof(label),"%d",f.hp);
        c.text(outer+sign*(w-22),top+15,label,20,f.hp<=20?gold:ivory,float(1-side));
        const float bar=w-22;
        gauge(11,28,bar,9,f.hp/100.f,tint);
        for (int j=1;j<=3;++j) c.rect(x+11+bar*.25f*j,top+28,1,9,fade(ink,.54f));
        const ImU32 energy=f.tired>0?ember:f.stamina<22?gold:mint;
        c.text(outer,top+50,f.tired>0?"虚弱":"体力",14,f.tired>0?gold:muted,float(side));
        gauge(46,48,w-166,4,f.stamina/100.f,energy);
        c.text(outer+sign*(w-111),top+50,"扣杀",14,f.charge>=3?gold:muted,float(side));
        for (int n=0;n<3;++n) {
            const float u=outer+sign*(w-65+16*n);
            c.draw->AddQuadFilled(c.point(u-4,top+46),c.point(u+7,top+46),
                                  c.point(u+4,top+54),c.point(u-7,top+54),
                                  n<f.charge?gold:fade(muted,.22f));
        }
    }
}

// Return the top edge for the direction strip. Fold whole groups in the
// editor's smaller viewports rather than making every key harder to read.
inline float bindings(const Canvas& c,const Fighter& f,bool online) {
    struct Hint { const char* key; const char* label; Move move=Move::Ready; };
    const Hint hints[]={
        {"WASD","移动"},{"鼠标","换向"},{"左键","轻击",Move::Tap},{"右键","重击",Move::Drive},
        {"F","招架",Move::Parry},{"E","推拍",Move::Shove},{"Q","佯攻",Move::Cancel},
        {"Shift","滑步",Move::Slip},{"空格","扣杀",Move::Smash},
        {"F10",online?"离开":"联机"},{"F2","切关"},{"P","暂停"}
    };
    const int n=online?10:IM_ARRAYSIZE(hints);
    const float gap=c.compact?9.f:15.f;
    const auto keyWidth=[&](int i) { return std::max(21.f,c.textWidth(hints[i].key,14)+9); };
    const auto hintWidth=[&](int i) { return keyWidth(i)+5+c.textWidth(hints[i].label,14); };
    auto span=[&](int a,int b) {
        float total=-gap;
        for (int i=a;i<b;++i) total+=gap+hintWidth(i);
        return total;
    };
    const bool split=span(0,n)+50>c.width;
    const float w=split?std::max(span(0,6),span(6,n)):span(0,n);
    const float top=c.height-(c.compact?8:16)-(split?58:34);
    c.panel((c.width-w)*.5f-12,top,w+24,split?58.f:34.f);
    const auto row=[&](int a,int b,float cy) {
        float x=(c.width-span(a,b))*.5f;
        for(int i=a;i<b;++i) {
            const auto& item=hints[i];
            const bool active=item.move!=Move::Ready && f.move==item.move;
            const auto accent=item.move==Move::Smash && f.charge>=3 ? gold : active?mint:ivory;
            c.key(x,cy,item.key,keyWidth(i),active?accent:0);
            c.text(x+keyWidth(i)+5,cy,item.label,14,accent,0);
            x+=hintWidth(i)+gap;
        }
    };
    row(0,split?6:n,top+17);
    if (split) row(6,n,top+41);
    return top;
}

inline const char* feedback(const Match& m,int local) {
    const bool own=m.source==local;
    switch (m.event) {
    case Event::Hit:    return own?"命中":"被击中";
    case Event::Block:  return own?"格挡成功":"对手格挡";
    case Event::Parry:  return own?"招架成功":"遭到招架";
    case Event::Break:  return own?"破防成功":"被破防";
    case Event::Dodge:  return own?"闪避成功":"对手闪避";
    case Event::Smash:  return own?"扣杀命中":"遭到扣杀";
    case Event::Clash:  return "双拍相撞";
    case Event::Miss:   return own?"挥空":"对手挥空";
    case Event::Cancel: return own?"佯攻":"对手佯攻";
    case Event::Tired:  return own?"体力不足":"对手体力不足";
    default: return nullptr;
    }
}

inline void arrow(const Canvas& c,float x,float y,Guard guard,float r,ImU32 color) {
    const float dx=guard==Guard::Left?-1.f:guard==Guard::Right?1.f:0.f,dy=guard==Guard::Up?-1.f:0.f;
    c.line(x-r*dx,y-r*dy,x+r*dx,y+r*dy,color,r/3);
    for (float s:{-.8f,.8f})
        c.line(x+r*dx,y+r*dy,x+r*(.2f*dx+s*dy),y+r*(.2f*dy-s*dx),color,r/3);
}

inline void defense(const Canvas& c,const Match& m,int local,const glm::mat4& vp,float top,float bottom) {
    const auto& me=m.players[local];
    const auto& rival=m.players[1-local];
    const bool threat=rival.winding();
    const auto from=incoming(rival.guard);
    const bool shove=threat && rival.move==Move::Shove;
    const bool smash=threat && rival.move==Move::Smash;
    const bool defending=(me.move==Move::Parry && me.age<24) ||
                         (me.move==Move::Ready && !me.guardDelay && !me.tired);
    const bool aligned=defending && me.guard==from && !shove && (!smash || me.move==Move::Parry);
    const ImU32 warning=aligned?mint:gold;
    const float mid=c.width*.5f, cy=bottom-24;
    c.panel(mid-145,cy-18,290,36);
    const Guard guards[]={Guard::Left,Guard::Up,Guard::Right};
    for (int i=0;i<3;++i) {
        const auto g=guards[i];
        const bool selected=me.guard==g, alert=threat && !shove && from==g;
        const float x=mid-118+34*i;
        c.rect(x-15,cy-11,30,22,selected?(defending?ivory:muted):slate,3);
        arrow(c,x,cy,g,6,selected?ink:muted);
        if (alert) {
            c.draw->AddTriangleFilled(c.point(x-7,cy-23),c.point(x+7,cy-23),c.point(x,cy-13),warning);
            c.rect(x-14,cy+12,28,3,warning);
        }
    }
    char message[64];
    ImU32 tint=ivory;
    const auto last=feedback(m,local);
    if (threat) {
        const char* lane=from==Guard::Up?"上":from==Guard::Left?"左":"右";
        const char* type=smash?"扣杀":rival.move==Move::Tap?"轻击":"重击";
        if (shove) std::snprintf(message,sizeof(message),"推拍   滑步躲避");
        else std::snprintf(message,sizeof(message),"%s路%s   %s",lane,type,
            aligned?"已对准":smash?"招架或闪":me.guard==from?"未就绪":"切换方向");
        tint=warning;
        const float progress=float(rival.age)/spec(rival.move).hit;
        // Keep the warning close to the opponent, offset from their face.
        const float side=shove || from==Guard::Up ? 0.f : from==Guard::Left ? -1.f : 1.f;
        const auto p=vp*glm::vec4(rival.pos+glm::vec3(0,side?1.55f:1.96f,0),1.f);
        if (p.w>.001f && top+92<cy-48) {
            const float x=std::clamp(.5f*c.width*(1+p.x/p.w)+side*58,22.f,c.width-22);
            const float y=std::clamp(.5f*c.height*(1-p.y/p.w)-(side?0.f:17.f),top+90,cy-48);
            c.draw->AddCircleFilled(c.point(x,y),20*c.scale,ink,32);
            c.draw->AddCircle(c.point(x,y),18*c.scale,slate,32,3*c.scale);
            if (progress>0) {
                c.draw->PathArcTo(c.point(x,y),18*c.scale,-1.571f,progress*6.283f-1.571f,32);
                c.draw->PathStroke(warning,0,3*c.scale);
            }
            if (shove) c.text(x,y,"!",24,warning);
            else arrow(c,x,y,from,9,warning);
        }
    } else if (me.tired) {
        std::snprintf(message,sizeof(message),"虚弱   等待恢复");
        tint=gold;
    } else if (me.canLink) {
        std::snprintf(message,sizeof(message),"命中   换向连击");
        tint=mint;
    } else if (m.eventAge<hz/2 && last) {
        std::snprintf(message,sizeof(message),"%s",last);
        tint=m.source==local?mint:gold;
    } else {
        const float distance=glm::distance(me.pos,rival.pos);
        const char* status=me.winding()?"出拍":!defending?"调整中":me.move==Move::Parry?"招架中":
                           me.charge>=3?"扣杀就绪":"同向格挡";
        std::snprintf(message,sizeof(message),"%s   %.1f m",status,distance);
        tint=defending && me.charge>=3?gold:ivory;
    }
    c.text(mid+52,cy,message,16,tint);
}

inline void impact(const Canvas& c,const Match& m,const glm::mat4& vp) {
    if (m.eventAge>=hz/5 || (m.event!=Event::Hit && m.event!=Event::Block && m.event!=Event::Parry &&
        m.event!=Event::Smash && m.event!=Event::Break && m.event!=Event::Clash)) return;
    const auto p=vp*glm::vec4(m.contact,1.f);
    if (!(p.w>.001f)) return;
    const float x=.5f*c.width*(1+p.x/p.w), y=.5f*c.height*(1-p.y/p.w);
    const float t=float(m.eventAge)/(hz/5), r=m.event==Event::Smash?62.f:40.f;
    const auto tint=m.event==Event::Parry?mint:m.event==Event::Block?ice:gold;
    c.draw->AddCircle(c.point(x,y),(6+t*r)*c.scale,fade(tint,.75f*(1-t)),26,2*c.scale);
    for (int i=0;i<10;++i) {
        const float theta=i*.62831853f+.14f;
        const float a=(.1f+.88f*t)*r, b=a+(i%2?.35f:.7f)*(1-t)*r;
        c.line(x+std::cos(theta)*a,y+std::sin(theta)*a,x+std::cos(theta)*b,y+std::sin(theta)*b,
               fade(i%2?tint:ivory,1-t),i%2?2.f:3.f);
    }
}

inline void announcement(const Canvas& c,const Match& m,int local,bool online,bool paused,bool needsFocus) {
    const float cx=c.width*.5f;
    const bool finished=m.stage==Stage::Finished, countdown=m.stage==Stage::Countdown;
    const bool modal=finished || paused || needsFocus;
    const bool won=m.winner==local;
    const float cy=modal?c.height*.5f:c.height*.43f;
    const auto tint=paused || needsFocus?gold:countdown?mint:team(m.winner);
    if (modal) c.rect(0,0,c.width,c.height,IM_COL32(0,1,4,108));
    const char* title=needsFocus?"点击画面继续":paused?"对决暂停":finished?(won?"比赛胜利":"比赛落败"):
                      countdown?"拍锋   /   RACKET CLASH":won?"拿下本局":"对手得分";
    char line[80];
    if (countdown && !modal)
        std::snprintf(line,sizeof(line),"第 %d 局     %d",m.round,(m.stageTicks+hz-1)/hz);
    else std::snprintf(line,sizeof(line),"%d   -   %d",m.score[local],m.score[1-local]);
    const char* hint=needsFocus?(online?"联机对局仍在进行":"点击后恢复操作"):paused?"P  继续       F2  切关":
        finished?(online?"Enter  再战       F10  离开":"Enter  再战       F2  切关"):
        countdown?"命中加一格，招架加两格，三格可扣杀":"准备下一局";
    c.panel(cx-176,cy-59,352,118);
    c.rect(cx-170,cy-59,346,2,tint);
    c.text(cx,cy-32,title,countdown && !modal ? 21.f:24.f,ivory);
    c.text(cx,cy+1,line,28,tint);
    c.text(cx,cy+36,hint,16,muted);
}
} // namespace display

inline void drawHud(const Match& m,int local,bool online,bool paused,bool needsFocus,
                    const glm::mat4& vp,ImVec2 origin,ImVec2 size) {
    if (size.x<240 || size.y<140) return;
    const auto c=hud_detail::canvas(origin,size);
    const bool embedded=(ImGui::GetIO().ConfigFlags&ImGuiConfigFlags_NoMouse) &&
                        size.y<ImGui::GetMainViewport()->Size.y-1;
    const float top=embedded?std::max(9.f,34.f/c.scale):c.compact?9.f:16.f;
    c.draw->PushClipRect(origin,{origin.x+size.x,origin.y+size.y},true);
    display::impact(c,m,vp);
    display::scoreboard(c,m,local,online,top);
    if (!paused && !needsFocus && m.stage!=Stage::Finished) {
        const float bottom=display::bindings(c,m.players[local],online);
        if (m.stage==Stage::Fight) display::defense(c,m,local,vp,top,bottom);
    }
    if (paused || needsFocus || m.stage!=Stage::Fight)
        display::announcement(c,m,local,online,paused,needsFocus);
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
