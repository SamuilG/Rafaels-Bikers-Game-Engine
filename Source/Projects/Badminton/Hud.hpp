#pragma once

#include "Match.hpp"
#include "InstrumentPanel.hpp"
#include "TrajectoryReach.hpp"
#include "Runtime/UI/SceneViewport.hpp"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace badminton {
namespace hud_detail {

// Linear vertex colours for the engine's sRGB presentation surface.
constexpr ImU32 ink = IM_COL32(1, 2, 3, 229);
constexpr ImU32 slate = IM_COL32(8, 11, 11, 250);
constexpr ImU32 ivory = IM_COL32(255, 222, 168, 255);
constexpr ImU32 muted = IM_COL32(165, 151, 124, 255);
constexpr ImU32 gold = IM_COL32(252, 159, 53, 255);
constexpr ImU32 oxide = IM_COL32(224, 23, 3, 255);
constexpr ImU32 ember = IM_COL32(255, 48, 8, 255);
constexpr ImU32 cobalt = IM_COL32(11, 111, 255, 255);
constexpr ImU32 reachBlue = IM_COL32(4, 55, 255, 255);
constexpr ImU32 mint = IM_COL32(50, 249, 173, 255);
constexpr ImU32 ice = IM_COL32(83, 199, 255, 255);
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
        rect(x,y+1.5f,w,h,shadow,5);
        rect(x,y,w,h,color,5);
        draw->AddRect(point(x,y),point(x+w,y+h),fade(ivory,.45f),5*scale,0,scale);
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
        rect(x,y-8,w,18,IM_COL32(51,38,21,255),4);
        rect(x,y-9,w,17,pressed?pressed:InstrumentPanel::paper,4);
        text(x+.5f*w,y-1,keyName,14,InstrumentPanel::pigment);
    }

    float scoreWidth(bool gm) const {
        if (gm) return compact?170.f:198.f;
        return compact?132.f:168.f;
    }
    float practiceRow() const { return compact?22.f:26.f; }

    void replayControls(const HudView& h,float x,float y,float w) const {
        key(x+9,y,"F3",26,h.slowMode?gold:0);
        text(x+41,y,h.slowMode==2?"定格":h.slowMode==1?"1/4×":"1×",14,h.slowMode?gold:ivory,0);
        key(x+w-69,y,"F5",26);
        text(x+w-9,y,"单步",14,h.slowMode==2?mint:muted,1);
    }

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
        // Reserve the full readout before the first hit so the controls stay
        // put. In short viewports it fits under the camera controls instead.
        const float rowHeight=compact?20.f:23.f;
        const bool right=bottom+61+28+5*rowHeight>height-pad-40;
        const float x=right?width-pad-w:pad, top=right?pad+208:bottom+61;
        const float step=(std::min)(rowHeight,(height-pad-40-top-28)/5);
        const int rows=h.contactMeasured?5:h.attempt?2:0;
        panel(x,top,w,28+rows*step);
        replayControls(h,x,top+14,w);
        if (!rows) return;
        line(x+8,top+28,x+w-8,top+28,fade(muted,.3f));
        const float cy=top+28+.5f*step, font=compact?13.f:14.f;
        text(x+9,cy,h.attempt?h.attempt:"鼠标挥拍",font,ivory,0);
        if (h.contactMeasured)
            text(x+w-9,cy,h.stringHit?"贴拍":"未贴拍",font,h.stringHit?mint:ember,1);
        const auto distance=[&](int i,const char* label,float metres,bool mm=false) {
            char value[32];
            std::snprintf(value,sizeof(value),mm?"%.1f mm":"%.1f cm",metres*(mm?1000.f:100.f));
            text(x+9,cy+i*step,label,font,muted,0);
            text(x+w-9,cy+i*step,value,font,ivory,1);
        };
        distance(1,"参考拍距",h.contactError);
        if (h.contactMeasured) {
            distance(2,"IK 前拍距",h.faceBefore);
            distance(3,"IK 后拍距",h.faceAfter);
            distance(4,"线床间隙",h.planeGap,true);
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
        if (!h.online) {
            const float foot=y+2*row+header+5;
            panel(pad,foot,w,28);
            key(pad+9,foot+14,"F9",26);
            text(pad+42,foot+14,"GM 喂球",15,mint,0);
        }
#endif
        rect(pad+6,y,w-6,1,gold);
        char label[48];
        std::snprintf(label,sizeof(label),"%s  %d分",h.online?"联机":"单打",h.pointsToWin);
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
            text(pad+14,cy,i==0 ? "我方" : h.online ? "对手" : "电脑",compact?16.f:19.f,ivory,0);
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
        if (h.online) {
            text(x+w-9,pad+63,h.host?"P2P 房主":"P2P 客方",14,mint,1);
        } else {
            const float keyWidth=h.gamepad?40.f:31.f;
            key(x+w-41-keyWidth,pad+63,h.gamepad?"START":"Esc",keyWidth);
            text(x+w-9,pad+63,"暂停",14,ivory,1);
        }
        panel(x,pad+86,w,82);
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
        text(x+40,pad+127,h.shoulderView?"越肩":"全场",14,ivory,0);
        key(x+w-77,pad+127,"F10",34);
        text(x+w-9,pad+127,h.online?"离开":"联机",14,h.online?ivory:mint,1);
        key(x+9,pad+152,"C",26,h.firstPerson?gold:0);
        text(x+40,pad+152,h.firstPerson?(h.ownServe()?"第一人称 · 发球":"第一人称 · 鼠标环视"):"第一人称",14,h.firstPerson?gold:ivory,0);
    }

    // The result banner keeps the played shot. Return the controls to
    // the next guard as soon as follow-through starts.
    static bool lightSwing(const HudView& h) {
        return h.windingUp() && !h.swingHeavy && !h.swingAttack && !h.swingPrecision;
    }

    // A stance switch or releasing Q must not rename a stroke in progress.
    static bool spinLight(const HudView& h) {
        return lightSwing(h) ? h.swingSpin : h.focused && !h.highStance;
    }

    // Light lettering on the court uses a small dark keyline instead of
    // opaque control panels. This keeps the net and racket visible.
    void legend(float x,float y,const char* label,float font,float align=.5f,ImU32 tint=ivory) const {
        const float fs=std::round(font*scale);
        const auto p=point(x-textWidth(label,font)*align,y);
        const float px=std::round(p.x), py=std::round(p.y-.5f*fs);
        for (float i:{-1.f,1.f})
            draw->AddText(ImGui::GetFont(),fs,{px+i,py+1},IM_COL32(0,0,0,146),label);
        draw->AddText(ImGui::GetFont(),fs,{px,py},tint,label);
    }

    void lamp(float x,float y,float side) const {
        rect(x,y-side*.5f+1,side,side,shadow);
        rect(x,y-side*.5f,side,side,oxide);
        line(x,y-side*.5f,x+side,y-side*.5f,IM_COL32(255,113,42,204));
    }

    float footerRow() const { return (std::min)(compact?22.f:28.f,.052f*height); }
    float mouseY() const { return height-footerRow()*2.18f; }

    void focusShots(const HudView& h,float top,const std::optional<ImVec2>& head) const {
        const bool serve=h.serveDial();
        const auto& aim=serve?h.serveAim:h.focusAim;
        const float row=footerRow(), edge=compact?18.f:34.f;
        const auto screen=[&](float x,float y){return glm::vec2(origin.x+x*scale,origin.y+y*scale);};
        const InstrumentPanel instruments{draw};
        const float radius=(std::min)(.091f*width,(std::max)(68.f,.139f*height));
        const float cx=serve ? (std::max)(width*.22f,(h.online?220.f:scoreWidth(false)+32.f)+radius) :
                       h.readyGuard()==Guard::Left ? (std::max)(width*.348f,width*.5f-height*.112f) : width*.296f;
        const float cy=(std::max)(height*.29f,top+radius+40.f);
        const float thick=(std::max)(21.f,(std::min)(width*.025f,height*.038f));
        // Keep the overhead grip visible when the camera tilts up.
        const bool up=!serve && h.readyGuard()==Guard::Up;
        const float right=width*.949f, left=width*(up?.565f:.483f);
        const float lower=(std::min)(height*.778f,height-3.74f*row-1.76f*thick);
        const float upper=serve ? (std::min)(lower-2.4f*thick,(std::max)(height*.30f,top+185.f)) :
                          (std::max)(height*.26f,top+(compact?83.f:101.f)+.52f*thick);
        // Let the hand come back into view as a missed shuttle drops below
        // the reach volume. Keep both scales available on the way in.
        if (serve) {
            // Keep the controls legible over the sunlit end of the floor.
            const auto shade=IM_COL32(9,15,22,182);
            const auto y=height-row*3.5f;
            draw->AddRectFilledMultiColor(point(0,y-1.3f*row),point(width,y),0,0,shade,shade);
            rect(0,y,width,height-y,shade);
        }
        float visibility=1.f;
        if (head && h.receiver==0 && h.inRange==Guard::Neutral && h.tailCount>0 &&
            h.tail[(std::min)(int(h.tail.size()),h.tailCount)-1].y>h.shuttle.y) {
            const auto zone=reachZone(h.readyGuard(),h.zoneOffset());
            const float bottom=h.player.y+zone.center.y-zone.radii.y;
            visibility=glm::smoothstep(bottom-.04f,bottom+.14f,h.shuttle.y);
        }
        // Keep the scales still. Fade just the instrument the cork crosses,
        // leaving more room for the racket once a swing has been committed.
        const auto clearCork=[&](int begin,float distance) {
            const float gap=h.windingUp()?2.75f:.65f;
            const float alpha=visibility*glm::smoothstep(gap,gap+(h.windingUp()?2.5f:1.45f),distance/thick);
            if (alpha>=1) return;
            for (int i=begin;i<draw->VtxBuffer.Size;++i) {
                auto& color=draw->VtxBuffer[i].col;
                color=fade(color,alpha*alpha);
            }
        };
        const glm::vec2 ball=head?glm::vec2(head->x-origin.x,head->y-origin.y)/scale:glm::vec2(0);
        int first=draw->VtxBuffer.Size;
        instruments.powerDial(screen(cx,cy),radius*scale,aim);
        if (head) clearCork(first,glm::distance(ball,glm::vec2(cx,cy))-radius+.5f*thick);
        first=draw->VtxBuffer.Size;
        instruments.rulers(screen(left,lower),screen(right,lower),screen(right,upper),thick*scale,aim);
        if (head) {
            const glm::vec2 horizontal(std::clamp(ball.x,left,right),lower);
            const glm::vec2 vertical(right,std::clamp(ball.y,upper,lower));
            clearCork(first,(std::min)(glm::distance(ball,horizontal),glm::distance(ball,vertical)));
        }

        const float font=compact?16.f:20.f, y=height-row*3.f;
        const float inset=edge+row*.86f;
        lamp(edge,y,.46f*row);
        if (serve) {
            const float sub=compact?14.f:18.f;
            legend(inset,y,h.serveLocked?"已锁定 · 等待触球":"中键   确认发球",font,0,h.serveLocked?gold:ivory);
            line(inset,y+.57f*row,inset+font*9.8f,y+.57f*row,ivory);
            legend(inset,y+1.2f*row,"鼠标左右调方向，上下调仰角",sub,0);
            legend(inset,y+2.16f*row,"滚轮调整力度",sub,0);
            if (!h.serveLocked) {
                legend(width-edge,y,h.gamepad?"X   长发球     A   短发球":"J   长发球     K   短发球",font,1);
                legend(width-edge,y+1.2f*row,h.gamepad?"左杆调整快捷发球落点":"WASD 调整快捷发球落点",sub,1);
                legend(width-edge,y+2.16f*row,"左 / 右键试挥",sub,1);
            }
            return;
        }
        legend(inset,y,"中键",font,0);
        legend(inset+font*3.28f,y,"精确击球",font,0,h.windingUp() && h.swingPrecision?gold:ivory);
        const float sub=compact?14.f:18.f;
        const char* help=h.precisionAiming?"移动鼠标微调":"移动鼠标瞄准";
        const float len=font*7.42f;
        line(inset,y+.57f*row,inset+len,y+.57f*row,ivory);
        legend(inset,y+1.2f*row,help,sub,0);
        legend(inset,y+2.16f*row,"滚轮调整力度",sub,0);
        const float x=width-edge-6.4f*font;
        const auto shot=[&](int i,const char* button,const char* name,bool down) {
            const float sy=y+i*row;
            if (i==0 || down) lamp(x-row*.93f,sy,.46f*row);
            if (i) line(x,sy-row*.51f,width-edge,sy-row*.51f,ivory);
            legend(x,sy,button,font,0,down?gold:ivory);
            legend(width-edge,sy,name,font,1,down?gold:ivory);
        };
        const bool attack=h.windingUp() && h.swingAttack;
        shot(0,"左键",spinLight(h)?"搓球":up?"平抽":"放网",lightSwing(h));
        shot(1,"右键",up?"高远":"挑球",h.windingUp() && h.swingHeavy && !attack);
        shot(2,"左+右",attack?h.swingLabel:h.highStance?"扣杀":"扑杀",attack);
    }

    void focusMouse(const HudView& h) const {
        const float x=width*.5f,y=mouseY(), row=footerRow();
        const float half=.55f*row, tall=.96f*row;
        const float travel=(std::min)(.11f*width,5.f*row);
        const auto& beat=h.beats[int(h.readyGuard())];
        const bool moving=showBeats(h) && beat.active;
        const auto tint=moving && beat.ready?mint:ivory;
        for (float s:{-1.f,1.f}) {
            const float stop=x+s*row*1.65f;
            line(stop,y,x+s*travel,y,shadow,2.5f);
            line(stop,y,x+s*travel,y,tint,1.1f);
            if (moving) {
                // Once Q locks the guard, both markers count down to the
                // same stroke window on the lines flanking the mouse.
                const float note=glm::mix(x+s*travel,stop,beat.progress);
                const auto c=beat.ready?mint:oxide;
                rect(note-4,y-5,8,10,ink);
                rect(note-3,y-4,6,8,c);
                line(stop,y-5,stop,y+5,tint,2);
            }
        }
        for (const auto color:{shadow,tint}) {
            const float stroke=(color==shadow?4.f:2.f)*scale;
            draw->AddRect(point(x-half,y-tall),point(x+half,y+tall),color,half*scale,0,stroke);
            draw->AddLine(point(x-half,y-.10f*row),point(x+half,y-.10f*row),color,stroke);
            draw->AddLine(point(x,y-tall),point(x,y-.10f*row),color,stroke);
        }
        rect(x-.1f*row,y-.67f*row,.2f*row,.4f*row,h.windingUp() && h.swingPrecision?oxide:tint,3);
    }

    void focusLegend(const HudView& h,float pad,float y) const {
        const float edge=width-(compact?17.f:30.f), row=compact?22.f:29.f;
        const float font=compact?16.f:20.f, left=edge-font*7.4f;
        const float first=y+row*.51f;
        legend(left,first,"Q",font,0);
        legend(edge,first,"退出聚焦",font,1);
        line(left,first+row*.52f,edge,first+row*.52f,ivory);
        legend(left,first+row,h.gamepad?"RB":"Tab",font,0);
        legend(edge,first+row,h.highStance?"高重心":"低重心",font,1);
        char rate[56];
        std::snprintf(rate,sizeof(rate),h.gm?"球速 %.0f%%  目标 [%.0f%%]":"球速 %.0f%%  目标 %.0f%%",
                      h.flightScale*100,h.shuttleRate*h.focusSpeed*100);
        legend(edge,first+row*1.98f,rate,compact?13.f:15.f,1);
        if (h.gm && h.slowMode) {
            panel(pad,y,170,28);
            replayControls(h,pad,y+14,170);
        }
    }

    void focusControls(const HudView& h, float pad, float y) const {
        if (h.focused) {
            focusLegend(h,pad,y);
            return;
        }
        const float w=compact?170.f:184.f, x=width-pad-w, top=pad+174;
        panel(x,top,w,28);
        key(x+9,top+14,"Q",26);
        text(x+40,top+14,"聚焦",14,ivory,0);
        if (h.gm) {
            key(x+w-82,top+14,"[",16);
            key(x+w-25,top+14,"]",16);
        }
        char speed[24];
        std::snprintf(speed,sizeof(speed),h.gm?"%.0f%%":"降至 %.0f%%",h.shuttleRate*h.focusSpeed*100);
        if (h.gm) text(x+w-45.5f,top+14,speed,14,ivory);
        else text(x+w-9,top+14,speed,14,muted,1);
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
        Hint hints[9]{};
        int count=0;
        if (!h.jump.locksMovement()) {
            hints[count++]={gamepad?"左杆":"WASD",h.queued||serve?"瞄准":"跑位",h.queued?gold:ivory};
            if (h.phase==Phase::Rally || h.phase==Phase::Practice || h.phase==Phase::Feeding) {
                if (gamepad) hints[count++]={"RT",h.highStance?"并步后退":"箭步前冲"};
                else hints[count++]={"W/S+Shift",compact?"追球/后撤":"长按追球/后撤"};
            }
        }
        if (!gamepad) {
            const Guard direction=h.activeGuard();
            const bool side=direction==Guard::Left || direction==Guard::Right;
            const char* light=serve?"轻挥":side?"轻击 放网":"轻击 平抽";
            const char* heavy=serve?"重挥":side?"重击 挑球":"重击 高远";
            if (!serve && width<720) {
                light=side?"放网":"平抽";
                heavy=side?"挑球":"高远";
            }
            if (h.windingUp() && h.swingSpin) light=width<720?"搓球":"轻击 搓球";
            const bool attack=h.windingUp() && h.swingAttack;
            // A stance change during the stroke only affects the next attack.
            const char* finish=attack?h.swingLabel:serve?"试挥":h.highStance?"扣杀":"扑杀";
            hints[count++]={"左键",light,mint,true,lightSwing(h)};
            hints[count++]={"右键",heavy,gold,false,h.windingUp() && !attack && h.swingHeavy};
            hints[count++]={compact?"左+右":"左键+右键",finish,ember,false,attack};
        }
        const int shotStart=count;
        if (serve) {
            hints[count++]={gamepad?"X":"J","长发球",ivory,true};
            hints[count++]={gamepad?"A / Y":"K / 空格","短发球"};
        } else {
            hints[count++]={gamepad?"X":"J","高远",ivory,true};
            hints[count++]={gamepad?"A":"K","吊球"};
            hints[count++]={gamepad?"B":"L","平抽"};
            hints[count++]={gamepad?"Y":"空格","扣杀"};
        }
        const float gap=compact?11.f:19.f;
        const auto keyWidth=[&](const Hint& hint) { return (std::max)(22.f,textWidth(hint.key,14)+10.f); };
        const auto rowWidth=[&]() {
            float total=(count-1)*gap;
            for (int i=0;i<count;++i) total+=keyWidth(hints[i])+6+textWidth(hints[i].label,15);
            return total;
        };
        float total=rowWidth();
        if (!serve && !gamepad && total+28>width-2*pad) {
            count=shotStart;
            hints[count++]={"J/K/L/空格","选球",ivory,true};
            total=rowWidth();
        }
        float x=(width-total)*.5f, y=height-pad-17;
        panel(x-14,y-17,total+28,34);
        for (int i=0;i<count;++i) {
            const auto& hint=hints[i];
            const float w=keyWidth(hint);
            if (hint.divider) line(x-gap/2,y-7,x-gap/2,y+7,fade(muted,.32f));
            key(x,y,hint.key,w,hint.pressed?hint.color:0);
            text(x+w+6,y,hint.label,15,hint.color,0);
            x+=w+6+textWidth(hint.label,15)+gap;
        }
    }

    static bool showBeats(const HudView& h) {
        if (h.phase!=Phase::Rally || h.receiver!=0 || h.swinging || h.queued || h.recoveryLeft>0) return false;
        if (h.focusGuard!=Guard::Neutral) return h.beats[int(h.readyGuard())].active;
        return std::any_of(h.beats.begin(),h.beats.end(),[](const Beat& beat){return beat.active;});
    }

    void focusStatus(const HudView& h,float y,const char* title,const char* detail,bool recovering) const {
        const bool overhead=h.readyGuard()==Guard::Up;
        const float cx=width*.5f, cy=y+(compact?14.f:19.f);
        const float span=width-2*(compact?184.f:218.f);
        float font=compact?17.f:23.f;
        const auto advance=[&]{
            return textWidth(title,font)+(detail?textWidth(detail,font)+font*2.35f:0.f)+font;
        };
        if (advance()>span) font*=.97f*span/advance();
        const float w=advance(), start=cx-w/2, end=cx+w/2;
        const float flank=(std::min)(.137f*width,(span-w)*.5f-.75f*font);
        if (flank>5) for (float sign:{-1.f,1.f}) {
            const float x=cx+sign*(w*.5f+.75f*font);
            line(x,cy+1,x+sign*flank,cy+1,shadow,2);
            line(x,cy,x+sign*flank,cy,ivory);
        }
        lamp(start,cy,font*.52f);
        legend(start+font,cy,title,font,0);
        if (detail) {
            legend(start+font+textWidth(title,font)+font*1.18f,cy,"/",font);
            legend(end,cy,detail,font,1);
        }
        const float sub=compact?13.f:16.f;
        const float next=cy+font*1.28f;
        if (recovering) {
            const float amount=std::clamp(h.recoveryLeft/h.recoveryTotal,0.f,1.f);
            legend(cx-56,next,"后摇",sub,1);
            rect(cx-45,next-2,130,4,shadow);
            rect(cx-45,next-2,130*amount,4,oxide);
        } else if (h.jump.active()) {
            char lift[32];
            std::snprintf(lift,sizeof(lift),"击球区 +%.0f cm",h.jump.height()*100);
            legend(cx,next,h.jump.frame<=FocusJump::takeoff?"蹬地":h.jump.locksMovement()?lift:"落地缓冲",sub);
        } else if (h.canFocusJump() || (overhead && !h.highStance)) {
            legend(cx,next,h.highStance?"空格   起跳":"高重心可起跳",sub);
        }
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
            text(cx,cy-35,h.gm?"喂球暂停":h.paused?"比赛暂停":h.winner==0?"我方获胜":
                          h.online?"对手获胜":"电脑获胜",26,ivory);
            char score[36];
            std::snprintf(score,sizeof(score),"%d   -   %d",h.score[0],h.score[1]);
            if (h.gm) text(cx,cy+2,h.feed>=0?feeds[h.feed].label:"等待喂球",20,accent);
            else text(cx,cy+2,score,31,accent);
            const char* actions=h.gamepad ? (h.paused?"START  继续    A  重开":"A  再来一局")
                                          : (h.paused?"Esc  继续    Enter  重开":"Enter  再来一局");
            if (h.online) actions=h.gamepad?"A  再来一局    F10  离开":"Enter  再来一局    F10  离开";
            text(cx,cy+38,actions,16,ivory);
            return;
        }

        const char* title=nullptr;
        const char* detail=nullptr;
        ImU32 accent=gold;
        char timing[48];
        const bool swingResult=h.swingLabel && *h.swingLabel && h.feedbackLife>0 && h.feedback!=Feedback::None;
        const Guard direction=h.readyGuard();
        const auto& beat=h.beats[int(direction)];
        const bool rhythm=showBeats(h) && !h.gamepad;
        const bool recovering=!h.needsFocus && h.recoveryLeft>0 && h.recoveryTotal>0;
        if (h.needsFocus) {
            title="点击画面开始操作";
        } else if (h.tiredLife>0 && h.phase!=Phase::Point) {
            title="体力不足";
            accent=ember;
        } else if (rhythm && direction!=Guard::Neutral && beat.active) {
            title=direction==Guard::Left?"左侧高点":direction==Guard::Right?"右侧高点":"上方高点";
            detail=beat.ready?"现在出拍":"滑块贴边时出拍";
            accent=beat.ready?mint:gold;
        } else if (h.phase==Phase::Rally && !recovering && !h.swinging && !h.queued && h.receiver==0 && h.inRange!=Guard::Neutral) {
            title=h.inRange==Guard::Left?"左侧可接":h.inRange==Guard::Right?"右侧可接":"上方可接";
            detail=h.gamepad?"轻击 / 重击":h.focused?"精确击球":"轻击 / 重击 / 左+右";
            accent=mint;
        } else if (rhythm) {
            title="高点机会";
            detail="朝滑块方向备拍";
        } else if (h.swinging || (swingResult && !h.queued && h.phase!=Phase::Point)) {
            title=h.swingLabel;
            const bool miss=h.feedback==Feedback::Miss;
            detail=h.swingPrecision?"中键出拍":h.swingAttack?"左右键同按":h.swingHeavy?"重击":"轻击";
            accent=h.swingAttack?ember:h.swingHeavy?gold:mint;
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
                if (!h.gamepad) detail=direction==Guard::Neutral?"移动鼠标选向":"可直接挥拍";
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
            title=h.winner==0?"我方得分":h.online?"对手得分":"电脑得分";
            accent=h.winner==0 ? ember : cobalt;
            switch (h.verdict) {
                case Verdict::In: detail="界内"; break;
                case Verdict::Out: detail="出界"; break;
                case Verdict::Net: detail="下网"; break;
                case Verdict::ServiceFault: detail="发球违例"; break;
                default: break;
            }
        } else if (h.serveDial()) {
            title=h.serveLocked?"发球已锁定":h.score[0]%2?"左区发球":"右区发球";
            detail=h.servePreview==Verdict::Net?"预计下网":h.servePreview==Verdict::Out?"预计出界":
                   h.servePreview==Verdict::ServiceFault?"预计发球违例":"预计落入对角区";
            accent=h.servePreview==Verdict::In?mint:ember;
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
        } else if (recovering) {
            title="已出拍";
        } else if (!h.focused && h.assisted && !h.gamepad && !h.queued && h.receiver==0 && direction!=Guard::Neutral &&
                   (h.pressLight>=0 || h.pressHeavy>=0)) {
            // Suggest a lead time until the shuttle enters the selected zone.
            const bool light=h.pressHeavy<0 || (h.pressLight>=0 && h.pressLight<=h.pressHeavy);
            const float wait=light?h.pressLight:h.pressHeavy;
            const bool ready=wait<=.08f;
            const bool both=h.pressLight>=0 && h.pressHeavy>=0 &&
                (ready ? (std::max)(h.pressLight,h.pressHeavy)<=.08f : std::abs(h.pressLight-h.pressHeavy)<.035f);
            if (spinLight(h) && (both || light)) title=both?"搓球或重击":"左键搓球";
            else title=both?"轻击或重击":light?"左键轻击":"右键重击";
            accent=ready?mint:gold;
            if (ready) detail="可提前出拍";
            else {
                std::snprintf(timing,sizeof(timing),"%.2f s",wait);
                detail=timing;
            }
        } else if (!h.focused && h.assisted && h.receiver==0 && h.timeToHit>0) {
            const bool ready=h.timeToHit<=.45f && h.timeToHit>=.20f;
            title=ready?(h.gamepad?"现在选球":"键盘选球"):"准备接球";
            accent=ready?mint:gold;
            std::snprintf(timing,sizeof(timing),"%.2f s",h.timeToHit);
            detail=timing;
        }
        if (h.focused) {
            if (!title) {
                title=direction==Guard::Left?"左侧备拍":direction==Guard::Right?"右侧备拍":"上方备拍";
                detail="移动锁定";
            }
            focusStatus(h,pad,title,detail,recovering);
        } else if (title) {
            const float font=compact?17.f:20.f;
            const float mainWidth=textWidth(title,font);
            const float w=(std::max)(recovering?144.f:0.f,mainWidth+36+(detail?textWidth(detail,15)+21:0));
            const float x=cx-w/2;
            panel(x,pad,w,recovering?52.f:34.f);
            rect(x+6,pad,w-6,2,accent);
            text(x+(detail?18.f:.5f*w),pad+17,title,font,ivory,detail?0.f:.5f);
            if (detail) {
                line(x+28+mainWidth,pad+10,x+28+mainWidth,pad+24,fade(muted,.42f));
                text(x+w-18,pad+17,detail,15,accent,1);
            }
            if (recovering) {
                const float left=x+18, track=left+textWidth("后摇",14)+8, len=x+w-18-track;
                text(left,pad+39,"后摇",14,muted,0);
                rect(track,pad+37,len,4,fade(muted,.28f));
                rect(track,pad+37,len*std::clamp(h.recoveryLeft/h.recoveryTotal,0.f,1.f),4,gold);
            }
        }
    }

    float guardUnit() const { return (std::max)(.68f,scale); }
    float beatTravel() const { return compact?56.f:80.f; }

    // One curved sector, rotated around the mouse at 120 degree intervals.
    void guard(const HudView& h, ImVec2 centre, float opacity) const {
        const Guard selected=h.activeGuard();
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
            if (!rhythm || !beat.active || (h.focusGuard!=Guard::Neutral && !active)) return;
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

        // Mirror the clip clock beside the athlete, including unassisted play.
        if (h.recoveryLeft>0 && h.recoveryTotal>0) {
            constexpr float quarter=1.57079633f;
            const float fraction=std::clamp(h.recoveryLeft/h.recoveryTotal,0.f,1.f);
            draw->AddCircle(centre,14.f*unit,dark(.62f),32,5.f*unit);
            draw->PathArcTo(centre,14.f*unit,-quarter,(4.f*fraction-1.f)*quarter,32);
            draw->PathStroke(fade(gold,opacity),ImDrawFlags_None,3.5f*unit);
        }

        // Mouse silhouette, separate buttons and wheel.
        draw->AddRectFilled(at(-6,-9),at(6,9),dark(.91f),6*unit);
        draw->AddRectFilled(at(-4.5f,-7.5f),at(4.5f,7.5f),white(1),4.5f*unit);
        draw->AddLine(at(-4.5f,.1f),at(4.5f,.1f),dark(.95f),(std::max)(1.f,1.1f*unit));
        draw->AddLine(at(0,-7.5f),at(0,0),dark(.95f),(std::max)(1.f,1.1f*unit));
        draw->AddRectFilled(at(-1.8f,-6.1f),at(1.8f,-.6f),dark(.9f),1.8f*unit);
        draw->AddRectFilled(at(-.8f,-5.3f),at(.8f,-1.7f),white(.92f),unit);
    }

    // Project a small curved patch of the actual ellipsoid. Vertex alpha
    // fades to zero at its edge and rises slightly at grazing view angles.
    void reachSurface(const HudView& h,const auto& project,const ReachZone& zone,
                      glm::vec3 hit,float opacity,ReachMarkers::Style style) const {
        opacity*=style.opacity;
        if (opacity<=0) return;
        const auto tint=[&](ImU32 blue) {
            const auto c=ImGui::ColorConvertU32ToFloat4(blue);
            return glm::mix(glm::vec3(c.x,c.y,c.z),glm::vec3(1),style.pale);
        };
        const auto color=[](glm::vec3 c) {
            return ImGui::ColorConvertFloat4ToU32({c.x,c.y,c.z,1.f});
        };
        const auto blue=tint(reachBlue), wire=tint(ice);
        const auto fill=color(blue), line=color(wire);
        const auto n=glm::normalize((hit-zone.center)/zone.radii);
        const auto up=std::abs(n.y)<.98f?glm::vec3(0,1,0):glm::vec3(0,0,1);
        const auto u=glm::normalize(glm::cross(up,n)),v=glm::cross(n,u);
        const auto eye=glm::inverse(h.viewProjection)*glm::vec4(0,0,1,0);
        if (std::abs(eye.w)<.00001f) return;
        const auto localEye=rotate(glm::vec3(eye)/eye.w-h.player,-h.playerTurn);
        const auto view=(localEye-zone.center)/zone.radii;

        constexpr int half=ReachMarkers::half, spacing=ReachMarkers::spacing, side=2*half+1;
        struct Vertex { ImVec2 point; float glow; bool visible; };
        Vertex grid[side][side]{};
        const auto uv=ImGui::GetFontTexUvWhitePixel();
        draw->PrimReserve((side-1)*(side-1)*6,side*side);
        const unsigned base=draw->_VtxCurrentIdx;
        int skipped=0;
        for (int y=0;y<side;++y) for (int x=0;x<side;++x) {
            const glm::vec2 d{float(x-half)/half,float(y-half)/half};
            const auto q=glm::normalize(n+style.span*(d.x*u+d.y*v));
            const auto local=zone.center+zone.radii*q;
            auto& p=grid[y][x];
            p.visible=project(h.player+rotate(local,h.playerTurn),p.point);
            p.glow=opacity*(1-glm::smoothstep(0.f,1.f,glm::dot(d,d)));
            const auto ray=view-q;
            const float cosine=std::abs(glm::dot(q,ray))/std::max(.0001f,glm::length(ray));
            const float grazing=1-glm::smoothstep(0.f,.52f,cosine);
            const float film=style.fill(x-half,y-half);
            draw->PrimWriteVtx(p.point,uv,fade(fill,p.glow*(.21f+.13f*grazing)*film));
            if (!x || !y) continue;
            if (!p.visible || !grid[y-1][x].visible || !grid[y][x-1].visible || !grid[y-1][x-1].visible) {
                skipped+=6;
                continue;
            }
            const unsigned i=base+y*side+x;
            for (auto index:{i-side-1,i-side,i,i,i-1,i-side-1}) draw->PrimWriteIdx(ImDrawIdx(index));
        }
        if (skipped) draw->PrimUnreserve(skipped,0);

        // Clip both moving tips inside the segment so even a short stroke
        // grows continuously between grid vertices. The head stays white
        // while the blue trail settles to the normal thin ice-blue wire.
        const auto arc=[&](const Vertex& a,const Vertex& b,int distance) {
            if (!a.visible || !b.visible) return;
            const float glow=.5f*(a.glow+b.glow);
            if (glow<=0) return;
            const auto wave=style.stroke(distance);
            const auto point=[&](float t) {
                return ImVec2(glm::mix(a.point.x,b.point.x,t),glm::mix(a.point.y,b.point.y,t));
            };
            if (wave.blueTip>0) {
                const float s=wave.settled;
                const ImVec2 segment[]{a.point,point(wave.blueTip)};
                // Let the blue pick up the white tip before it cools to ice.
                const float mix=glm::smoothstep(0.f,1.f,wave.blueTip);
                const auto c=s>=1?line:color(glm::mix(glm::mix(glm::vec3(1),blue,mix),wire,s));
                draw->AddPolyline(segment,2,fade(c,glow*glm::mix(.86f,.42f,s)),0,
                                  glm::mix(1.4f,1.1f,s)*scale);
            }
            if (wave.whiteTip>wave.blueTip) {
                const ImVec2 segment[]{point(wave.blueTip),point(wave.whiteTip)};
                draw->AddPolyline(segment,2,fade(IM_COL32_WHITE,.80f*glow),0,1.3f*scale);
            }
        };
        for (int offset:{-spacing,0,spacing}) for (int sign:{-1,1}) for (int j=0;j<half;++j) {
            const int i=half+offset, from=half+sign*j, to=from+sign;
            const int distance=std::abs(offset)+j;
            arc(grid[i][from],grid[i][to],distance);
            arc(grid[from][i],grid[to][i],distance);
        }
    }

    void flightPath(const HudView& h, const auto& project, ImU32 tint,ReachMarkers& markers) const {
        int count=int(h.trajectory.size());
        const int next=std::clamp(h.pathNext,1,count);
        ImVec2 head, end;
        if (!project(h.shuttle,head)) return;
        // A deep clear can land behind the shoulder camera. Keep drawing
        // the visible part of the arc until the athlete retreats.
        while (count>next && !project(h.trajectory[count-1],end)) --count;

        const TrajectoryReach reach(h);
        // Both passes run backwards. The displayed shuttle replaces the
        // last simulated sample, including on a fractional contact frame.
        const auto sample=[&](int i){return i==next-1?h.shuttle:h.trajectory[i];};
        const auto walk=[&](int first,int last,float opacity,const auto& segment) {
            bool visible=true;
            for (int i=first;i>last && visible;--i) {
                reach.split(sample(i),sample(i-1),[&](glm::vec3 point,bool inside) {
                    ImVec2 p;
                    visible=visible && project(point,p);
                    if (visible) segment(p,inside?reachBlue:tint);
                },[&](const ReachZone& zone,glm::vec3 local,Guard direction,float t) {
                    // A tangent can produce almost identical roots on
                    // adjacent ticks. Avoid doubling the glow at the rim.
                    for (const auto& p:markers.patches)
                        if (p.direction==direction && glm::distance(p.hit,local)<.02f) return;
                    markers.patches.push_back({zone,local,direction,float(i)-t,opacity});
                });
            }
        };
        // Keep the solid history subdued, including the part in reach.
        if (next>1) {
            ImVec2 last=head;
            ImU32 color=0;
            draw->PathLineTo(head);
            walk(next-1,0,.38f,[&](ImVec2 p,ImU32 nextColor) {
                if (color && color!=nextColor) {
                    draw->PathStroke(fade(color,.38f),0,1.4f*scale);
                    draw->PathLineTo(last);
                }
                color=nextColor;
                draw->PathLineTo(p);
                last=p;
            });
            draw->PathStroke(fade(color,.38f),0,1.4f*scale);
        }
        if (next==count) return;

        // Anchor the dashes at the impact point and space them in screen
        // pixels. Their spacing stays readable even near a slow apex.
        ImU32 color=tint;
        const auto stroke=[&](ImVec2 a,ImVec2 b) {
            const float weight=color==reachBlue?2.5f:1.8f;
            draw->AddLine(a,b,shadow,(weight+1.8f)*scale);
            draw->AddLine(a,b,color,weight*scale);
        };
        ImVec2 a=end, start=end;
        bool gap=true;
        float remaining=6.f*scale;
        walk(count-1,next-1,1.f,[&](ImVec2 b,ImU32 nextColor) {
            // A boundary can bisect a dash. Keep the remaining length and
            // gap phase anchored to the landing point as the player moves.
            if (!gap && color!=nextColor) {
                stroke(start,a);
                start=a;
            }
            color=nextColor;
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
        });
        if (!gap) stroke(start,a);
    }

#ifndef STEER_PLAYER_ONLY
    void reachAreas(const HudView& h, const auto& project) const {
        // In ellipsoid-local unit coordinates the apparent rim is the
        // circle of tangent points q satisfying dot(q, eye) = 1.
        const glm::vec4 eye=glm::inverse(h.viewProjection)*glm::vec4(0,0,1,0);
        if (std::abs(eye.w)<.00001f) return;
        const auto localEye=rotate(glm::vec3(eye)/eye.w-h.player,-h.playerTurn);
        const Guard selected=h.activeGuard();
        const auto drawZone=[&](Guard direction,bool outer=false) {
            const auto zone=outer?focusSlowZone(direction,h.zoneOffset()):reachZone(direction,h.zoneOffset());
            const auto view=(localEye-zone.center)/zone.radii;
            const float d2=glm::dot(view,view);
            const bool active=direction==selected, ready=!outer && direction==h.inRange;
            const auto tint=outer?ice:ready?mint:active?gold:ivory;
            const auto ring=[&](glm::vec3 centre,glm::vec3 u,glm::vec3 v,bool rim) {
                // A close-up can crop part of the ellipsoid or put it behind
                // the eye. Draw each visible arc without joining across a cut.
                ImVec2 points[48];
                int count=0;
                const float alpha=rim?((active||ready)?1.f:.48f):(active?.47f:.21f);
                const auto stroke=[&](ImDrawFlags flags) {
                    if (count<2) return;
                    if (rim) {
                        const auto edge=ready?IM_COL32(3,35,41,222):fade(shadow,alpha);
                        draw->AddPolyline(points,count,edge,flags,(ready?5.4f:3.f)*scale);
                    }
                    const float weight=rim&&ready?2.8f:rim&&active?1.8f:1.1f;
                    draw->AddPolyline(points,count,fade(tint,alpha),flags,weight*scale);
                };
                for (int i=0;i<=IM_ARRAYSIZE(points);++i) {
                    if (count==IM_ARRAYSIZE(points)) return stroke(ImDrawFlags_Closed);
                    const float t=i*(6.2831853f/IM_ARRAYSIZE(points));
                    const auto local=zone.center+zone.radii*(centre+std::cos(t)*u+std::sin(t)*v);
                    if (project(h.player+rotate(local,h.playerTurn),points[count])) ++count;
                    else { stroke(0); count=0; }
                }
                stroke(0);
            };
            ring({},{1,0,0},{0,0,1},false);
            ring({},{0,1,0},{0,0,1},false);
            // The close-up can put the eye inside the slow zone. Its
            // third meridian remains visible even without a tangent rim.
            if (outer) ring({},{1,0,0},{0,1,0},false);
            if (!(d2>1)) return;
            const auto n=glm::normalize(view);
            const auto axis=std::abs(n.y)<.98f?glm::vec3(0,1,0):glm::vec3(1,0,0);
            const auto u=glm::normalize(glm::cross(n,axis))*std::sqrt(1.f-1.f/d2);
            ring(view/d2,u,glm::cross(n,u),true);
        };
        // A locked guard has a single playable zone. Only show that
        // concentric pair until the player leaves the close-up.
        if (h.focused && selected!=Guard::Neutral) drawZone(selected,true);
        else for (const auto direction:{Guard::Left,Guard::Right,Guard::Up})
            if (selected!=direction) drawZone(direction);
        if (selected!=Guard::Neutral) drawZone(selected);
    }

    void returnArrows(const HudView& h, const auto& project) const {
        if (!h.gm || h.phase!=Phase::Rally || h.receiver!=1 || h.contactHeight<=0 ||
            h.trajectory.empty() || h.feedbackLife<=.25f) return;
        // The first prediction sample is the swept contact, even after
        // the player and the F6 volumes have moved on with the follow-through.
        const auto cork=h.trajectory.front();
        ImVec2 start;
        if (!project(cork,start)) return;
        const float alpha=std::clamp((h.feedbackLife-.25f)*5.f,0.f,1.f);
        const auto arrow=[&](glm::vec3 vector,ImU32 color) {
            ImVec2 end;
            if (!project(cork+vector,end)) return;
            const float dx=end.x-start.x,dy=end.y-start.y;
            const float pixels=std::hypot(dx,dy);
            if (pixels<3.f*scale) return;
            const float k=(std::min)(9.f*scale/pixels,.45f);
            const ImVec2 a{end.x-k*(dx-.5f*dy),end.y-k*(dy+.5f*dx)};
            const ImVec2 b{end.x-k*(dx+.5f*dy),end.y-k*(dy-.5f*dx)};
            for (const auto tint:{shadow,color}) {
                const float weight=scale*(tint==shadow?5.f:2.5f);
                for (const auto p:{start,a,b}) draw->AddLine(p,end,fade(tint,alpha),weight);
            }
        };
        arrow(h.rawNormal*.52f,gold);
        arrow(h.returnDirection*.78f,mint);
        draw->AddCircleFilled(start,3.f*scale,fade(ivory,alpha));
    }
#endif

    std::optional<ImVec2> court(const HudView& h,ReachMarkers& markers) const {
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
        markers.patches.clear();
        if (trace) flightPath(h,project,pathColor,markers);
        markers.resolve();
        for (const auto& p:markers.patches)
            reachSurface(h,project,p.zone,p.hit,p.opacity,markers.style(p.direction));
#ifndef STEER_PLAYER_ONLY
        if (h.showZones) returnArrows(h,project);
#endif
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
        const bool serveNet=h.serveDial() && h.servePreview==Verdict::Net;
        if (serveNet || (trace && h.pathNet)) {
            ImVec2 hit;
            if (project(serveNet?h.aim:h.trajectory.back(),hit)) {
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
        } else if (trace) marker(h.trajectory.back(),h.landingRadius,pathColor,16,nullptr);
        else if (h.assisted && h.showLanding) marker(h.landing,h.landingRadius,gold,16,nullptr);
        if (h.assisted && h.showIntercept && !h.focused)
            marker(h.intercept,h.interceptRadius,mint,4,showBeats(h)?nullptr:"站位");
        if (h.showAim && !serveNet) {
            const auto color=h.serveDial() ? (h.servePreview==Verdict::In?mint:ember) : ivory;
            marker(h.aim,.29f,color,1,h.serveDial()?"落点":"瞄准");
        }
        // Draw the guard and notes over court markers but under the shuttle.
        ImVec2 badge, ball;
        if (!h.paused && !h.needsFocus && !h.serveDial() && h.phase!=Phase::Finished && h.phase!=Phase::Point &&
            (h.focused || h.firstPerson || project(h.guardAnchor,badge))) {
            // Q locks one direction and has its own timing indicator.
            const float unit=guardUnit();
            if (h.focused) focusMouse(h);
            else {
                // The forearm can be behind the near plane while looking around.
                if (h.firstPerson) badge=point(width*.5f,height-112.f);
                const bool rhythm=showBeats(h);
                const auto gap=[&](Guard g) {
                    const auto& beat=h.beats[int(g)];
                    return rhythm && beat.active ? (1.f-beat.progress)*beatTravel() : 0.f;
                };
                const float left=gap(Guard::Left), right=gap(Guard::Right);
                badge.x=std::clamp(badge.x,origin.x+(34.f+.87f*left)*unit,
                                  origin.x+size.x-(34.f+.87f*right)*unit);
                badge.y=std::clamp(badge.y,origin.y+(34.f+gap(Guard::Up))*unit,
                    origin.y+size.y-(34.f+.5f*(std::max)(left,right))*unit-(compact?43.f:52.f)*scale);
                float opacity=1;
                if (h.phase==Phase::Rally && project(h.shuttle,ball)) {
                    const float d=std::hypot(badge.x-ball.x,badge.y-ball.y)/unit;
                    opacity=std::clamp((d-29.f)/35.f,.25f,1.f);
                }
                guard(h,badge,opacity);
            }
        }
        ImVec2 head;
        if (h.phase!=Phase::Rally || !project(h.shuttle,head)) return std::nullopt;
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
        return head;
    }

    void cork(ImVec2 head) const {
        draw->AddCircleFilled(head,8*scale,fade(gold,.13f));
        draw->AddCircleFilled(head,5*scale,fade(gold,.32f));
        draw->AddCircleFilled(head,2.7f*scale,IM_COL32_WHITE);
    }
};
inline Canvas canvas(ImVec2 origin, ImVec2 size) {
    auto* draw=engine::SceneViewport::GetDrawList();
    if (!draw) draw=ImGui::GetForegroundDrawList();
    const float factor=(std::min)(size.x/1280.f,size.y/720.f);
    const float s=(std::min)({std::clamp(factor,.82f,1.75f),size.x/648,size.y/336});
    const bool compact=size.x/s<920 || size.y/s<510;
    return {draw,origin,size,s,size.x/s,size.y/s,compact};
}
} // namespace hud_detail

inline void drawHud(const HudView& h, ImVec2 origin, ImVec2 size,hud_detail::ReachMarkers& markers) {
    if (size.x<240 || size.y<140) return;
    const auto c=hud_detail::canvas(origin,size);
    auto* draw=c.draw;
    const float s=c.scale;
    const bool compact=c.compact;
    const float pad=compact?9.f:18.f;
    // Leave the editor's capture hint above the scoreboard and centre prompt.
    const bool embedded=(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NoMouse) &&
                        (size.y<ImGui::GetMainViewport()->Size.y-1);
    const float y=embedded ? (std::max)(pad,34.f/s) : pad;
    draw->PushClipRect(origin,ImVec2(origin.x+size.x,origin.y+size.y),true);
    const auto head=c.court(h,markers);
    // In a small editor viewport the top prompt can cover a high clear.
    // Keep just the live cork above the prompt, leaving its trail behind.
    const bool foreground=!h.paused && !h.needsFocus &&
                          (h.focused || (h.shoulderView && h.receiver==0 && h.showLanding && h.landing.z>4.8f));
    if (head && !foreground) c.cork(*head);
    if (!h.focused) {
        c.scoreboard(h,pad,y);
        c.stamina(h,pad);
        if (!h.paused && !h.serveDial() && h.phase!=Phase::Finished) c.controls(h,pad);
    }
    if (h.phase!=Phase::Finished) {
        if (!h.serveDial() || h.focused) c.focusControls(h,pad,y);
        if (!h.paused && (h.serveDial() || (h.focused && !h.gamepad && !h.ownServe()))) c.focusShots(h,y,head);
    }
    c.status(h,embedded && size.x<1080 ? y : pad);
    if (head && foreground) c.cork(*head);
    draw->PopClipRect();
}
} // namespace badminton
