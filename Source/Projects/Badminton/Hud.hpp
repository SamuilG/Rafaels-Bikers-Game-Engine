#pragma once

#include "Match.hpp"
#include "Runtime/UI/SceneViewport.hpp"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace badminton {
namespace hud_detail {

// Linear vertex colours for the engine's sRGB presentation surface.
constexpr ImU32 ink = IM_COL32(1, 3, 8, 244);
constexpr ImU32 slate = IM_COL32(5, 10, 19, 250);
constexpr ImU32 ivory = IM_COL32(248, 242, 219, 255);
constexpr ImU32 muted = IM_COL32(141, 166, 189, 255);
constexpr ImU32 gold = IM_COL32(255, 170, 56, 255);
constexpr ImU32 ember = IM_COL32(255, 54, 10, 255);
constexpr ImU32 cobalt = IM_COL32(11, 111, 255, 255);
constexpr ImU32 mint = IM_COL32(50, 249, 173, 255);
constexpr ImU32 shadow = IM_COL32(0, 1, 3, 135);

inline ImU32 fade(ImU32 color, float alpha) {
    const auto a = static_cast<ImU32>((color >> IM_COL32_A_SHIFT) * std::clamp(alpha, 0.f, 1.f));
    return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

struct Canvas {
    ImDrawList* draw;
    ImVec2 origin, size;
    float scale, width, height;
    bool compact;

    ImVec2 point(float x, float y) const { return {origin.x + scale*x, origin.y + scale*y}; }
    void line(float x, float y, float x2, float y2, ImU32 color, float thickness=1) const {
        draw->AddLine(point(x,y), point(x2,y2), color, scale*thickness);
    }
    void rect(float x, float y, float w, float h, ImU32 color, float r=0) const {
        draw->AddRectFilled(point(x,y), point(x+w,y+h), color, r*scale);
    }
    void panel(float x, float y, float w, float h, ImU32 color=ink) const {
        // Chamfer opposite corners to echo the diagonal in the shuttle mark.
        const ImVec2 v[] = {point(x+6,y), point(x+w,y), point(x+w,y+h-6),
                            point(x+w-6,y+h), point(x,y+h), point(x,y+6)};
        draw->AddConvexPolyFilled(v, 6, color);
    }
    float textWidth(const char* s, float pixels) const {
        return ImGui::GetFont()->CalcTextSizeA(std::round(pixels*scale), 1.e5f, 0, s).x / scale;
    }
    void text(float x, float y, const char* s, float pixels, ImU32 color, float align=.5f) const {
        // Quantize font sizes so resizing a dock will not bake fractional sizes.
        const float fs = std::round(pixels*scale);
        const auto p = point(x - textWidth(s,pixels)*align, y);
        draw->AddText(ImGui::GetFont(), fs, {std::round(p.x),std::round(p.y-.5f*fs)}, color, s);
    }
    void key(float x, float y, const char* keyName, float w, ImU32 pressed=0) const {
        rect(x, y-9, w, 18, pressed?pressed:IM_COL32(17, 27, 43, 255), 3);
        text(x+.5f*w,y,keyName,14,pressed?ink:ivory);
    }

    float scoreWidth(bool gm) const {
        if (gm) return compact?170.f:198.f;
        return compact?132.f:168.f;
    }
    float practiceRow() const { return compact?22.f:26.f; }

    void practice(const HudView& h, float pad, float y) const {
        const float w=scoreWidth(true), row=practiceRow();
        const float bottom=y+31+5*row;
        panel(pad,y,w,bottom-y+55);
        rect(pad+6,y,w-6,2,mint);
        text(pad+10,y+16,"GM 喂球",16,mint,0);
        key(pad+w-72,y+16,"F9",26);
        text(pad+w-10,y+16,"对局",15,ivory,1);
        line(pad+8,y+30,pad+w-8,y+30,fade(muted,.3f));
        for (int i=0;i<10;++i) {
            const int digit=(i+1)%10;
            const float x=pad+9+(i%2)*w*.5f, cy=y+31+(i/2+.5f)*row;
            const bool selected=h.feed==digit;
            const char label[]={char('0'+digit),0};
            if (selected) {
                rect(x,cy-9,21,18,gold,3);
                text(x+10.5f,cy,label,15,ink);
            } else key(x,cy,label,21);
            text(x+26,cy,feeds[digit].label,compact?14.f:16.f,selected?gold:ivory,0);
        }
        line(pad+8,bottom,pad+w-8,bottom,fade(muted,.3f));
        key(pad+9,bottom+14,"F7",26);
        text(pad+41,bottom+14,h.repeat?"连续喂球  开":"连续喂球  关",14,h.repeat?mint:muted,0);
        key(pad+9,bottom+38,"Backspace",74);
        text(pad+89,bottom+38,"清球回中",14,muted,0);
        if (h.attempt) {
            char error[32];
            std::snprintf(error,sizeof(error),"拍距 %.1f cm",h.contactError*100);
            panel(pad,bottom+61,w,27);
            text(pad+9,bottom+74,h.attempt,compact?13.f:15.f,ivory,0);
            text(pad+w-9,bottom+74,error,compact?13.f:14.f,h.rally>1?mint:ember,1);
        }
    }

    void scoreboard(const HudView& h, float pad, float y) const {
        if (h.gm) {
            practice(h,pad,y);
            return;
        }
        const float w = scoreWidth(false);
        const float row = compact ? 26.f : 32.f;
        const float header = compact ? 21.f : 25.f;
        const float right = pad+w;
        panel(pad, y, w, 2*row + header);
#ifndef STEER_PLAYER_ONLY
        const float foot=y+2*row+header+5;
        panel(pad,foot,w,28);
        key(pad+9,foot+14,"F9",26);
        text(pad+42,foot+14,"GM 喂球",15,mint,0);
#endif
        rect(pad+6,y,w-6,1,gold);
        char label[48];
        std::snprintf(label,sizeof(label),"单打  %d分",h.pointsToWin);
        text(pad+10,y+header/2,label,14,muted,0);
        std::snprintf(label,sizeof(label),"%d 拍",h.rally);
        text(right-10,y+header/2,label,14,gold,1);
        line(pad+7,y+header,right,y+header,fade(muted,.26f));
        line(pad+7,y+header+row,right,y+header+row,fade(muted,.12f));
        for (int i=0;i<2;++i) {
            const float cy=y+header+(i+.5f)*row;
            const ImU32 team=i==0 ? ember : cobalt;
            rect(pad,cy-row/2+2,4,row-4,team);
            rect(right-38,cy-row/2+1,36,row-2,fade(team,.14f));
            text(pad+14,cy,i==0 ? "我方" : "电脑",compact?16.f:19.f,ivory,0);
            std::snprintf(label,sizeof(label),"%d",h.score[i]);
            text(right-20,cy,label,compact?21.f:25.f,ivory);
            if (h.server==i && h.phase!=Phase::Finished) {
                const float x=right-58;
                // A gold feather fan and cork mark the serving side.
                draw->AddCircleFilled(point(x-4,cy+4),2.6f*scale,gold);
                for (int k=-1;k<=1;++k)
                    line(x-2+k,cy+2+k,x+5+k*4,cy-5+k*4,gold,1.8f);
            }
        }
    }

    void stamina(const HudView& h, float pad) const {
        const float w=compact ? 170.f : 184.f;
        const float x=width-pad-w;
        const float value=std::clamp(h.stamina,0.f,1.f);
        panel(x,pad,w,81);
        text(x+10,pad+14,"体力",14,ivory,0);
        const float len=w-53;
        rect(x+43,pad+11,len,6,slate);
        if (value>0) rect(x+43,pad+11,len*value,6,value<.25f ? ember : gold);
        for (int i=1;i<5;++i) rect(x+43+len*i/5,pad+11,1,6,ink);
        key(x+9,pad+38,h.gamepad?"RB":"Tab",29);
        text(x+44,pad+38,h.highStance?"高重心":"低重心",15,ivory,0);
        const float cx=x+w-77;
        line(cx,pad+32,cx,pad+44,fade(muted,.55f),2);
        draw->AddCircleFilled(point(cx,pad+44-h.stanceBlend*12),3.2f*scale,gold);
        text(x+w-9,pad+38,h.highStance?"前进减速":"后退减速",14,muted,1);
        key(x+9,pad+63,h.gamepad?"LB":"H",29);
        text(x+44,pad+63,h.assisted?"辅助开":"辅助关",14,h.assisted?mint:muted,0);
        const float keyWidth=h.gamepad?40.f:31.f;
        key(x+w-41-keyWidth,pad+63,h.gamepad?"START":"Esc",keyWidth);
        text(x+w-9,pad+63,"暂停",14,ivory,1);
        panel(x,pad+86,w,57);
        key(x+9,pad+101,"F8",26,h.showTrajectory?gold:0);
#ifdef STEER_PLAYER_ONLY
        text(x+40,pad+101,"显示球路",14,ivory,0);
        text(x+w-9,pad+101,h.showTrajectory?"开":"关",14,h.showTrajectory?gold:muted,1);
#else
        text(x+40,pad+101,h.showTrajectory?"球路开":"球路关",14,h.showTrajectory?ivory:muted,0);
        key(x+w-82,pad+101,"F6",26,h.showZones?mint:0);
        text(x+w-9,pad+101,h.showZones?"范围开":"范围关",14,h.showZones?ivory:muted,1);
#endif
        key(x+9,pad+127,h.gamepad?"RS":"V",26);
        text(x+40,pad+127,"切换视角",14,ivory,0);
        text(x+w-9,pad+127,h.shoulderView?"越肩":"全场",14,mint,1);
    }

    void controls(const HudView& h, float pad) const {
        struct Hint {
            const char* key;
            const char* label;
            ImU32 color=ivory;
            bool divider=false, pressed=false;
        };
        const bool serve=h.phase==Phase::Serve && h.server==0;
        const bool gamepad=h.gamepad;
        Hint hints[8]{};
        int count=0;
        hints[count++]={gamepad?"左杆":"WASD",h.queued||serve?"瞄准":"跑位",h.queued?gold:ivory};
        if (!serve) hints[count++]={gamepad?"RT":"Shift","冲刺"};
        if (!gamepad) {
            const Guard direction=h.swinging?h.swingGuard:h.guard;
            const bool side=direction==Guard::Left || direction==Guard::Right;
            const char* light=serve?"轻挥":side?"轻击 放网":"轻击 平抽";
            const char* heavy=serve?"重挥":side?"重击 挑球":"重击 高远";
            hints[count++]={"左键",light,mint,true,h.swinging && !h.swingHeavy};
            hints[count++]={"右键",heavy,gold,false,h.swinging && h.swingHeavy};
        }
        if (serve) {
            hints[count++]={gamepad?"X":"J","长发球",ivory,true};
            hints[count++]={gamepad?"A / Y":"K / 空格","短发球"};
        } else if (!gamepad && width<780) {
            hints[count++]={"J / K / L / 空格","选球",ivory,true};
        } else {
            hints[count++]={gamepad?"X":"J","高远",ivory,true};
            hints[count++]={gamepad?"A":"K","吊球"};
            hints[count++]={gamepad?"B":"L","平抽"};
            hints[count++]={gamepad?"Y":"空格","扣杀"};
        }
        const float gap=compact?11.f:19.f;
        float total=0;
        for (int pass=0;pass<2;++pass) {
            float x=(width-total)*.5f, y=height-pad-17;
            if (pass) panel(x-14,y-17,total+28,34);
            for (int i=0;i<count;++i) {
                const auto& hint=hints[i];
                const float keyWidth=(std::max)(22.f,textWidth(hint.key,14)+10.f);
                if (pass) {
                    if (hint.divider) line(x-gap/2,y-7,x-gap/2,y+7,fade(muted,.32f));
                    key(x,y,hint.key,keyWidth,hint.pressed?hint.color:0);
                    text(x+keyWidth+6,y,hint.label,15,hint.color,0);
                }
                x+=keyWidth+6+textWidth(hint.label,15)+gap;
            }
            if (!pass) total=x-width/2-gap;
        }
    }

    static bool showBeats(const HudView& h) {
        return h.phase==Phase::Rally && h.receiver==0 && !h.swinging && !h.queued &&
               std::any_of(h.beats.begin(),h.beats.end(),[](const Beat& beat){return beat.active;});
    }

    void status(const HudView& h, float pad) const {
        const bool finished=h.phase==Phase::Finished;
        const float cx=width/2;
        if (finished || h.paused) {
            const float cy=height/2;
            rect(0,0,width,height,IM_COL32(0,1,4,104));
            panel(cx-159,cy-61,318,122);
            const auto accent=h.paused ? gold : h.winner==0 ? ember : cobalt;
            rect(cx-153,cy-61,312,2,accent);
            text(cx,cy-35,h.gm?"喂球暂停":h.paused?"比赛暂停":h.winner==0?"我方获胜":"电脑获胜",26,ivory);
            char score[36];
            std::snprintf(score,sizeof(score),"%d   -   %d",h.score[0],h.score[1]);
            if (h.gm) text(cx,cy+2,h.feed>=0?feeds[h.feed].label:"等待喂球",20,accent);
            else text(cx,cy+2,score,31,accent);
            const char* actions=h.gamepad ? (h.paused?"START  继续    A  重开":"A  再来一局")
                                          : (h.paused?"Esc  继续    Enter  重开":"Enter  再来一局");
            text(cx,cy+38,actions,16,ivory);
            return;
        }

        const char* title=nullptr;
        const char* detail=nullptr;
        ImU32 accent=gold;
        char timing[48];
        const bool swingResult=h.swingLabel && *h.swingLabel && h.feedbackLife>0 && h.feedback!=Feedback::None;
        const auto& beat=h.beats[int(h.guard)];
        const bool rhythm=showBeats(h) && !h.gamepad;
        if (h.needsFocus) {
            title="点击画面开始操作";
        } else if (rhythm && h.guard!=Guard::Neutral && beat.active) {
            title=h.guard==Guard::Left?"左侧高点":h.guard==Guard::Right?"右侧高点":"上方高点";
            detail=beat.ready?"现在出拍":"滑块贴边时出拍";
            accent=beat.ready?mint:gold;
        } else if (h.phase==Phase::Rally && !h.swinging && !h.queued && h.receiver==0 && h.inRange!=Guard::Neutral) {
            title=h.inRange==Guard::Left?"左侧可接":h.inRange==Guard::Right?"右侧可接":"上方可接";
            detail="轻击 / 重击";
            accent=mint;
        } else if (rhythm) {
            title="高点机会";
            detail="朝滑块方向备拍";
        } else if (h.swinging || (swingResult && !h.queued && h.phase!=Phase::Point)) {
            title=h.swingLabel;
            const bool miss=h.feedback==Feedback::Miss;
            detail=h.swingHeavy?"重击":"轻击";
            accent=h.swingHeavy?gold:mint;
            if (swingResult) {
                detail=miss?"挥空":h.peakHit?"高点击球":"击中";
                if (h.gm && !miss && h.contactHeight>0) {
                    std::snprintf(timing,sizeof(timing),"%s  %.2f m",detail,h.contactHeight);
                    detail=timing;
                }
                accent=miss?ember:mint;
            }
        } else if (h.phase==Phase::Practice) {
            if (h.feed<0) {
                title="按数字键喂球";
                if (!h.gamepad) detail=h.guard==Guard::Neutral?"移动鼠标选向":"可直接挥拍";
                accent=mint;
            } else {
                title=feeds[h.feed].label;
                if (h.rally<2) detail=h.attempt?"挥空":"未回击";
                else if (h.verdict==Verdict::Net) detail="回球下网";
                else if (h.verdict==Verdict::Out) detail="回球出界";
                else { detail="回球界内"; accent=mint; }
            }
        } else if (h.phase==Phase::Feeding) {
            title=feeds[h.feed].label;
            detail="引拍";
        } else if (h.phase==Phase::Point) {
            title=h.winner==0?"我方得分":"电脑得分";
            accent=h.winner==0 ? ember : cobalt;
            switch (h.verdict) {
                case Verdict::In: detail="界内"; break;
                case Verdict::Out: detail="出界"; break;
                case Verdict::Net: detail="下网"; break;
                case Verdict::ServiceFault: detail="发球违例"; break;
                default: break;
            }
        } else if (h.queued && h.shot && *h.shot) {
            title=h.shot;
            detail=h.gamepad?"左杆瞄准":"WASD 瞄准";
        } else if (h.phase==Phase::Serve) {
            title=h.server==0 ? "我方发球" : "准备接发";
            accent=h.server==0 ? ember : cobalt;
        } else if (h.feedbackLife>0 && h.feedback!=Feedback::None) {
            switch (h.feedback) {
                case Feedback::Perfect: title="完美击球"; accent=mint; break;
                case Feedback::Good: title="击球到位"; break;
                case Feedback::Stretched: title="勉强回球"; break;
                case Feedback::Miss: title="挥空"; accent=ember; break;
                case Feedback::Low: title="击球点偏低"; accent=ember; break;
                default: break;
            }
        } else if (h.assisted && !h.gamepad && !h.queued && h.receiver==0 && h.guard!=Guard::Neutral &&
                   (h.pressLight>=0 || h.pressHeavy>=0)) {
            // Suggest a lead time until the shuttle enters the selected zone.
            const bool light=h.pressHeavy<0 || (h.pressLight>=0 && h.pressLight<=h.pressHeavy);
            const float wait=light?h.pressLight:h.pressHeavy;
            const bool ready=wait<=.08f;
            const bool both=h.pressLight>=0 && h.pressHeavy>=0 &&
                (ready ? (std::max)(h.pressLight,h.pressHeavy)<=.08f : std::abs(h.pressLight-h.pressHeavy)<.035f);
            title=both?"轻击或重击":light?"左键轻击":"右键重击";
            accent=ready?mint:gold;
            if (ready) detail="可提前出拍";
            else {
                std::snprintf(timing,sizeof(timing),"%.2f s",wait);
                detail=timing;
            }
        } else if (h.assisted && h.receiver==0 && h.timeToHit>0) {
            const bool ready=h.timeToHit<=.45f && h.timeToHit>=.20f;
            title=ready?(h.gamepad?"现在选球":"键盘选球"):"准备接球";
            accent=ready?mint:gold;
            std::snprintf(timing,sizeof(timing),"%.2f s",h.timeToHit);
            detail=timing;
        }
        if (title) {
            const float font=compact?17.f:20.f;
            const float mainWidth=textWidth(title,font);
            const float w=mainWidth+36+(detail?textWidth(detail,15)+21:0);
            const float x=cx-w/2;
            panel(x,pad,w,34);
            rect(x+6,pad,w-6,2,accent);
            text(x+18,pad+17,title,font,ivory,0);
            if (detail) {
                line(x+28+mainWidth,pad+10,x+28+mainWidth,pad+24,fade(muted,.42f));
                text(x+w-18,pad+17,detail,15,accent,1);
            }
        }
    }

    float guardUnit() const { return (std::max)(.50f,.70f*scale); }
    float beatTravel() const { return compact?56.f:80.f; }

    // One curved sector, rotated around the mouse at 120 degree intervals.
    void guard(const HudView& h, ImVec2 centre, float opacity) const {
        const Guard selected=h.swinging?h.swingGuard:h.guard;
        const bool rhythm=showBeats(h);
        const float unit=guardUnit();
        auto at=[&](float x,float y) {
            return ImVec2(centre.x+unit*x,centre.y+unit*y);
        };
        constexpr ImU32 black=IM_COL32(0,0,0,255);
        const auto dark=[&](float alpha) { return fade(black,opacity*alpha); };
        const auto white=[&](float alpha) { return fade(IM_COL32_WHITE,opacity*alpha); };

        // Translucent centre with curved sides meeting just under the seams.
        draw->PathLineTo(at(-26,-15));
        draw->PathBezierCubicCurveTo(at(-9,-21),at(9,-21),at(26,-15),10);
        draw->PathBezierCubicCurveTo(at(23,3),at(15,19),at(0,30),10);
        draw->PathBezierCubicCurveTo(at(-15,19),at(-23,3),at(-26,-15),10);
        draw->PathFillConvex(dark(.40f));

        auto sector=[&](Guard direction, float c, float s) {
            const bool active=selected==direction;
            auto p=[&](float x,float y) { return at(c*x-s*y,s*x+c*y); };
            // Clockwise outline. The inside edge bows away from the mouse.
            const ImVec2 edge[]={
                p(-26,-16),p(-17,-20),p(-10,-23),p(-5,-25.5f),p(-2,-28.5f),
                p(0,-32.5f),p(2,-28.5f),p(5,-25.5f),p(10,-23),p(17,-20),p(26,-16),
                p(21.5f,-13.4f),p(15,-16),p(8,-18),p(0,-18.8f),p(-8,-18),p(-15,-16),p(-21.5f,-13.4f)
            };
            draw->AddPolyline(edge,IM_ARRAYSIZE(edge),dark(active?.78f:.38f),ImDrawFlags_Closed,unit*(active?3.6f:2.6f));
            draw->AddConcavePolyFilled(edge,IM_ARRAYSIZE(edge),active?white(1):dark(.48f));
            if (active) {
                // The two swept wings meet along a silver bevel.
                const ImVec2 bevel[]={p(-10,-23),p(-5,-25.5f),p(-2,-28.5f),p(0,-32.5f),
                                      p(0,-18.8f),p(-8,-18)};
                const int start=draw->VtxBuffer.Size;
                draw->AddConcavePolyFilled(bevel,IM_ARRAYSIZE(bevel),dark(.6f));
                for (int i=start;i<draw->VtxBuffer.Size;++i) {
                    auto& vertex=draw->VtxBuffer[i];
                    const float along=c*(vertex.pos.x-centre.x)+s*(vertex.pos.y-centre.y);
                    vertex.col=fade(vertex.col,1.f+along/(10*unit));
                }
                draw->AddPolyline(edge,IM_ARRAYSIZE(edge),white(.16f),ImDrawFlags_Closed,unit*1.3f);
            } else {
                draw->AddPolyline(edge,IM_ARRAYSIZE(edge),white(.14f),ImDrawFlags_Closed,1.f);
            }

            // The note travels along the normal of its own edge. All three
            // lanes share the guard's rotation, including the two lower ones.
            const auto& beat=h.beats[int(direction)];
            if (!rhythm || !beat.active) return;
            const float travel=beatTravel();
            const float gap=(1.f-beat.progress)*travel;
            const float alpha=(active?1.f:.78f)*(std::max)(opacity,.65f);
            const auto tint=beat.ready?mint:gold;
            for (int i=1;i<=4;++i) {
                const float t=travel*i/5.f;
                if (t>=gap-8) break;
                const auto mark=p(0,-32.f-t);
                draw->AddCircleFilled(mark,2.7f*unit,fade(ink,.75f*alpha));
                draw->AddCircleFilled(mark,1.5f*unit,fade(tint,.95f*alpha));
            }
            // A short inset of the silver wing leaves its white tips visible
            // at contact, so a second lane never conceals the chosen guard.
            const auto n=[&](float x,float y) { return p(x,y-gap); };
            const ImVec2 note[]={
                n(-19,-19),n(-8,-24),n(-3,-27),n(0,-31),n(3,-27),n(8,-24),n(19,-19),
                n(16,-15),n(8,-17),n(0,-18),n(-8,-17),n(-16,-15)
            };
            if (beat.ready)
                draw->AddPolyline(note,IM_ARRAYSIZE(note),fade(mint,.36f*alpha),ImDrawFlags_Closed,11.f*unit);
            draw->AddPolyline(note,IM_ARRAYSIZE(note),fade(ink,alpha),ImDrawFlags_Closed,4.6f*unit);
            draw->AddConcavePolyFilled(note,IM_ARRAYSIZE(note),fade(tint,alpha));
            draw->AddLine(n(-8,-20),n(8,-20),fade(ivory,alpha),2.f*unit);
        };
        sector(Guard::Up,1,0);
        sector(Guard::Left,-.5f,-.8660254f);
        sector(Guard::Right,-.5f,.8660254f);

        // Mouse silhouette, separate buttons and wheel.
        draw->AddRectFilled(at(-6,-9),at(6,9),dark(.91f),6*unit);
        draw->AddRectFilled(at(-4.5f,-7.5f),at(4.5f,7.5f),white(1),4.5f*unit);
        draw->AddLine(at(-4.5f,.1f),at(4.5f,.1f),dark(.95f),(std::max)(1.f,1.1f*unit));
        draw->AddLine(at(0,-7.5f),at(0,0),dark(.95f),(std::max)(1.f,1.1f*unit));
        draw->AddRectFilled(at(-1.8f,-6.1f),at(1.8f,-.6f),dark(.9f),1.8f*unit);
        draw->AddRectFilled(at(-.8f,-5.3f),at(.8f,-1.7f),white(.92f),unit);
    }

    void flightPath(const HudView& h, const auto& project, ImU32 tint) const {
        int count=int(h.trajectory.size());
        const int next=std::clamp(h.pathNext,1,count);
        ImVec2 head, end;
        if (!project(h.shuttle,head)) return;
        // A deep clear can land behind the shoulder camera. Keep drawing
        // the visible part of the arc until the athlete retreats.
        while (count>next && !project(h.trajectory[count-1],end)) --count;

        // A subdued solid line shows the part of this flight already flown.
        if (next>1) {
            ImVec2 p;
            for (int i=0;i<next-1;i+=3)
                if (project(h.trajectory[i],p)) draw->PathLineTo(p);
            draw->PathLineTo(head);
            draw->PathStroke(fade(tint,.38f),0,1.4f*scale);
        }
        if (next==count) return;

        // Anchor the dashes at the impact point and space them in screen
        // pixels. Their spacing stays readable even near a slow apex.
        const auto stroke=[&](ImVec2 a,ImVec2 b) {
            draw->AddLine(a,b,shadow,3.6f*scale);
            draw->AddLine(a,b,tint,1.8f*scale);
        };
        ImVec2 a=end, start=end;
        bool gap=true;
        float remaining=6.f*scale;
        for (int i=count-2;i>=next-1;--i) {
            ImVec2 b=head;
            if (i>=next && !project(h.trajectory[i],b)) return;
            const float dx=b.x-a.x, dy=b.y-a.y;
            const float distance=std::hypot(dx,dy);
            float s=0;
            while (distance-s>=remaining) {
                s+=remaining;
                const float t=s/distance;
                const ImVec2 p{a.x+t*dx,a.y+t*dy};
                if (gap) start=p;
                else stroke(start,p);
                gap=!gap;
                remaining=(gap?5.f:9.f)*scale;
            }
            remaining-=distance-s;
            a=b;
        }
        if (!gap) stroke(start,head);
    }

#ifndef STEER_PLAYER_ONLY
    void reachAreas(const HudView& h, const auto& project) const {
        // In ellipsoid-local unit coordinates the apparent rim is the
        // circle of tangent points q satisfying dot(q, eye) = 1.
        const glm::vec4 eye=glm::inverse(h.viewProjection)*glm::vec4(0,0,1,0);
        if (std::abs(eye.w)<.00001f) return;
        const auto localEye=rotate(glm::vec3(eye)/eye.w-h.player,-h.playerTurn);
        const Guard selected=h.swinging?h.swingGuard:h.guard;
        const auto drawZone=[&](Guard direction) {
            const auto zone=reachZone(direction);
            const auto view=(localEye-zone.center)/zone.radii;
            const float d2=glm::dot(view,view);
            if (!(d2>1)) return;
            const bool active=direction==selected, ready=direction==h.inRange;
            const auto tint=ready?mint:active?gold:ivory;
            const auto ring=[&](glm::vec3 centre,glm::vec3 u,glm::vec3 v,bool rim) {
                ImVec2 points[48];
                for (int i=0;i<IM_ARRAYSIZE(points);++i) {
                    const float t=i*(6.2831853f/IM_ARRAYSIZE(points));
                    const auto local=zone.center+zone.radii*(centre+std::cos(t)*u+std::sin(t)*v);
                    if (!project(h.player+rotate(local,h.playerTurn),points[i])) return;
                }
                const float alpha=rim?(active?1.f:.48f):(active?.47f:.21f);
                // The mint cue needs its own dark edge against the green court.
                if (rim && ready) {
                    draw->AddPolyline(points,IM_ARRAYSIZE(points),IM_COL32(3,35,41,222),
                                      ImDrawFlags_Closed,5.4f*scale);
                    draw->AddPolyline(points,IM_ARRAYSIZE(points),mint,ImDrawFlags_Closed,2.8f*scale);
                    return;
                }
                if (rim)
                    draw->AddPolyline(points,IM_ARRAYSIZE(points),fade(shadow,alpha),ImDrawFlags_Closed,3.f*scale);
                draw->AddPolyline(points,IM_ARRAYSIZE(points),fade(tint,alpha),ImDrawFlags_Closed,
                                  scale*(rim&&active?1.8f:1.1f));
            };
            const auto n=glm::normalize(view);
            const auto axis=std::abs(n.y)<.98f?glm::vec3(0,1,0):glm::vec3(1,0,0);
            const auto u=glm::normalize(glm::cross(n,axis))*std::sqrt(1.f-1.f/d2);
            ring({},{1,0,0},{0,0,1},false);
            ring({},{0,1,0},{0,0,1},false);
            ring(view/d2,u,glm::cross(n,u),true);
        };
        for (const auto direction:{Guard::Left,Guard::Right,Guard::Up})
            if (selected!=direction) drawZone(direction);
        if (selected!=Guard::Neutral) drawZone(selected);
    }
#endif

    void court(const HudView& h) const {
        // Project the actual XZ circles. Camera pitch and aspect determine the ellipse.
        auto project=[&](glm::vec3 pos, ImVec2& p) {
            const auto clip=h.viewProjection*glm::vec4(pos,1);
            if (!(clip.w>.001f) || std::abs(clip.x)>clip.w*2 || std::abs(clip.y)>clip.w*2) return false;
            p={origin.x+size.x*.5f*(1+clip.x/clip.w),origin.y+size.y*.5f*(1-clip.y/clip.w)};
            return std::isfinite(p.x) && std::isfinite(p.y);
        };
#ifndef STEER_PLAYER_ONLY
        if (h.showZones && h.phase!=Phase::Finished && h.phase!=Phase::Point)
            reachAreas(h,project);
#endif
        const bool trace=h.showTrajectory && h.phase==Phase::Rally && h.trajectory.size()>1;
        const auto pathColor=h.receiver==0?gold:mint;
        if (trace) flightPath(h,project,pathColor);
        auto marker=[&](glm::vec3 center, float radius, ImU32 color, int arcs, const char* label) {
            ImVec2 c;
            if (!project(center,c)) return;
            ImVec2 ring[65];
            float bottom=c.y;
            for (int i=0;i<=64;++i) {
                const float a=i*(6.2831853f/64);
                if (!project(center+glm::vec3(std::cos(a)*radius,0,std::sin(a)*radius),ring[i])) return;
                bottom=(std::max)(bottom,ring[i].y);
            }
            for (int i=0;i<64;i+=64/arcs) {
                const int n=arcs==1 ? 65 : (64/arcs)*3/4+1;
                draw->AddPolyline(ring+i,n,shadow,0,3.5f*scale);
                draw->AddPolyline(ring+i,n,color,0,1.9f*scale);
            }
            draw->AddCircleFilled(c,3.5f*scale,shadow);
            draw->AddCircleFilled(c,2.2f*scale,color);
            if (label && !compact) {
                const float x=(c.x-origin.x)/scale, y=(bottom-origin.y)/scale+13;
                rect(x-19,y-9,38,18,shadow,3);
                text(x,y,label,14,color);
            }
        };
        if (trace && h.pathNet) {
            ImVec2 hit;
            if (project(h.trajectory.back(),hit)) {
                const float x=(hit.x-origin.x)/scale, y=(hit.y-origin.y)/scale;
                for (float d:{-5.f,5.f}) {
                    line(x-d,y-5,x+d,y+5,shadow,4.f);
                    line(x-d,y-5,x+d,y+5,ember,2.2f);
                }
                if (!compact) {
                    rect(x-19,y-28,38,18,ink,3);
                    text(x,y-19,"触网",14,ember);
                }
            }
        } else if (trace) marker(h.trajectory.back(),.24f,pathColor,16,nullptr);
        else if (h.assisted && h.showLanding) marker(h.landing,.24f,gold,16,nullptr);
        if (h.assisted && h.showIntercept) marker(h.intercept,.42f,mint,4,showBeats(h)?nullptr:"站位");
        if (h.showAim) marker(h.aim,.29f,ivory,1,"瞄准");
        // Draw the guard and notes over court markers but under the shuttle.
        ImVec2 waist, ball;
        const auto anchor=h.player+glm::vec3(.035f,.93f+.09f*h.stanceBlend,.04f);
        if (!h.paused && !h.needsFocus && h.phase!=Phase::Finished && h.phase!=Phase::Point &&
            project(anchor,waist)) {
            // Reserve room for both diagonal lanes above the controls, even
            // before a note appears, to keep the anchor from jumping.
            const float space=(compact?43.f:52.f)*scale+(34.f+.5f*beatTravel())*guardUnit();
            waist.y=(std::min)(waist.y,origin.y+size.y-space);
            float opacity=1;
            if (h.phase==Phase::Rally && project(h.shuttle,ball)) {
                const float d=std::hypot(waist.x-ball.x,waist.y-ball.y)/scale;
                opacity=std::clamp((d-22.f)/33.f,.25f,1.f);
            }
            guard(h,waist,opacity);
        }
        if (h.phase!=Phase::Rally) return;
        ImVec2 head;
        if (!project(h.shuttle,head)) return;
        ImVec2 from=head;
        const int n=std::clamp(h.tailCount,0,static_cast<int>(h.tail.size()));
        for (int i=0;i<n;++i) {
            ImVec2 to;
            if (!project(h.tail[i],to)) break;
            const float f=1.f-static_cast<float>(i)/n;
            draw->AddLine(from,to,fade(gold,.22f*f*f),scale*6*f);
            draw->AddLine(from,to,fade(ivory,.88f*f*f),scale*2*f);
            from=to;
        }
        draw->AddCircleFilled(head,8*scale,fade(gold,.13f));
        draw->AddCircleFilled(head,5*scale,fade(gold,.32f));
        draw->AddCircleFilled(head,2.7f*scale,IM_COL32_WHITE);
    }
};
} // namespace hud_detail

inline void drawHud(const HudView& h, ImVec2 origin, ImVec2 size) {
    if (size.x<240 || size.y<140) return;
    auto* draw=engine::SceneViewport::GetDrawList();
    if (!draw) draw=ImGui::GetForegroundDrawList();
    const float factor=(std::min)(size.x/1280.f,size.y/720.f);
    const float s=(std::min)({std::clamp(factor,.82f,1.75f),size.x/648,size.y/336});
    const bool compact=size.x/s<920 || size.y/s<510;
    const hud_detail::Canvas c{draw,origin,size,s,size.x/s,size.y/s,compact};
    const float pad=compact?9.f:18.f;
    // Leave the editor's capture hint above the scoreboard and centre prompt.
    const bool embedded=(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NoMouse) &&
                        (size.y<ImGui::GetMainViewport()->Size.y-1);
    const float y=embedded ? (std::max)(pad,34.f/s) : pad;
    draw->PushClipRect(origin,ImVec2(origin.x+size.x,origin.y+size.y),true);
    c.court(h);
    c.scoreboard(h,pad,y);
    c.stamina(h,pad);
    if (!h.paused && h.phase!=Phase::Finished) c.controls(h,pad);
    c.status(h,embedded && size.x<1080 ? y : pad);
    draw->PopClipRect();
}
} // namespace badminton
