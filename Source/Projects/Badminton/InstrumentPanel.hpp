#pragma once
#include "Match.hpp"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace badminton::hud_detail {

// Physical pixels within the current Game Viewport. Fixed print and moving
// parts use the same polar/linear scales, including at the travel stops.
struct InstrumentPanel {
    ImDrawList* draw;
    using V = glm::vec2;
    static ImVec2 at(V p) { return {p.x,p.y}; }
    static V unit(float angle) { return {std::cos(angle),std::sin(angle)}; }
    static constexpr ImU32 pigment=IM_COL32(2,2,1,255);
    static constexpr ImU32 paper=IM_COL32(219,190,144,255);
    static constexpr ImU32 enamel=IM_COL32(250,226,179,255);
    static constexpr ImU32 vermilion=IM_COL32(208,13,1,255);
    static constexpr ImU32 brass=IM_COL32(127,97,57,255);
    static ImU32 shade(int opacity) { return IM_COL32(0,0,0,opacity); }

    void rule(V a,V b,ImU32 color,float weight=1.f) const {
        draw->AddLine(at(a),at(b),color,weight);
    }
    void spot(V center,float r,ImU32 color) const {
        draw->AddCircleFilled(at(center),r,color,20);
    }
    // Orbit stamp on the face and on the elbow of the two rulers.
    void orbit(V center,float r) const {
        const V offset=r*unit(-.51f);
        draw->AddEllipse(at(center),{r,.31f*r},pigment,-.51f,32,(std::max)(1.f,.052f*r));
        for (float sign:{-1.f,1.f}) spot(center+sign*offset,.15f*r,pigment);
    }

    // Fit the actual ink bounds, so the degree sign, CJK and Latin digits
    // share a centred baseline even at fractional viewport scales.
    void print(V center,const char* text,float height,float width,ImU32 color,float weight) const {
        const float font=std::round((std::max)(14.f,height*1.32f));
        const int first=draw->VtxBuffer.Size;
        draw->AddText(ImGui::GetFont(),font,draw->GetClipRectMin(),color,text);
        if (first==draw->VtxBuffer.Size) return;
        V lo(1e9f),hi(-1e9f);
        const int end=draw->VtxBuffer.Size;
        for (int i=first;i<end;++i) {
            const auto p=draw->VtxBuffer[i].pos;
            lo=glm::min(lo,V(p.x,p.y));
            hi=glm::max(hi,V(p.x,p.y));
        }
        const auto size=glm::max(hi-lo,V(1.f));
        const float sy=height/size.y;
        const float sx=(std::min)(width/size.x,sy);
        const int copies=1+int(std::ceil(weight));
        for (int i=1;i<copies;++i) draw->AddText(ImGui::GetFont(),font,draw->GetClipRectMin(),color,text);
        for (int i=first;i<draw->VtxBuffer.Size;++i) {
            auto& p=draw->VtxBuffer[i].pos;
            const int layer=(i-first)/(end-first);
            const float dx=weight>0 ? weight*(float(layer)/(copies-1)-.5f) : 0;
            p=at(center+(V(p.x,p.y)-(lo+hi)*.5f)*V(sx,sy)+V(dx,0));
        }
    }

    // A single concentric mesh shades the rolled rim, the inner shadow
    // under the glass and the dial paper without a stack of opaque discs.
    void face(V center,float radius) const {
        struct Ring { float radius; ImU32 top, bottom; };
        constexpr Ring rings[]={
            {0, paper,paper},
            {.73f, IM_COL32(235,207,166,255),IM_COL32(201,171,126,255)},
            {.86f, IM_COL32(214,184,141,255),IM_COL32(208,177,130,255)},
            {.916f, IM_COL32(127,96,55,255),IM_COL32(214,186,142,255)},
            {.932f, IM_COL32(36,24,10,255),IM_COL32(152,119,78,255)},
            {.939f, pigment, IM_COL32(74,52,27,255)},
            {.95f, brass,enamel},
            {.975f, enamel,IM_COL32(176,138,88,255)},
            {.987f, IM_COL32(255,252,242,255),brass},
            {1.f, IM_COL32(181,151,109,255),IM_COL32(51,35,16,255)}
        };
        const auto white=ImGui::GetFontTexUvWhitePixel();
        const int n=radius>85?112:72;
        draw->PrimReserve(6*n*(IM_ARRAYSIZE(rings)-1),n*IM_ARRAYSIZE(rings));
        for (int i=0;i<n;++i) {
            const auto normal=unit(glm::two_pi<float>()*i/n);
            const float t=.5f+glm::dot(normal,V(.21f,.452f));
            const unsigned base=draw->_VtxCurrentIdx;
            const unsigned next=i+1<n ? base+IM_ARRAYSIZE(rings) : base-(n-1)*IM_ARRAYSIZE(rings);
            for (int j=0;j<IM_ARRAYSIZE(rings);++j) {
                const auto& band=rings[j];
                const auto c=ImGui::ColorConvertFloat4ToU32(ImVec4(
                    glm::mix(float(band.top&255),float(band.bottom&255),t)/255,
                    glm::mix(float((band.top>>8)&255),float((band.bottom>>8)&255),t)/255,
                    glm::mix(float((band.top>>16)&255),float((band.bottom>>16)&255),t)/255,1));
                draw->PrimWriteVtx(at(center+normal*(radius*band.radius)),white,c);
                if (!j) continue;
                draw->PrimWriteIdx(ImDrawIdx(base+j-1)); draw->PrimWriteIdx(ImDrawIdx(base+j));
                draw->PrimWriteIdx(ImDrawIdx(next+j));   draw->PrimWriteIdx(ImDrawIdx(next+j));
                draw->PrimWriteIdx(ImDrawIdx(next+j-1)); draw->PrimWriteIdx(ImDrawIdx(base+j-1));
            }
        }
    }

    void powerDial(V center,float r,const FocusAim& aim) const {
        const auto local=[&](float x,float y){return center+r*V(x,y);};
        for (int i=5;i>0;--i)
            draw->AddCircleFilled(at(local(.013f,.05f)),r*(1+i*.019f),shade(10+12*(5-i)),80);
        face(center,r);
        draw->AddCircle(at(center),r,shade(140),96,1.f);
        const auto spoke=[](float fraction){return unit(glm::radians(156.f+228.f*fraction));};
        const int divisions=r>=95?100:40;
        for (int i=0;i<=divisions;++i) {
            const bool major=i%(divisions/20)==0, end=i%(divisions/4)==0;
            const auto u=spoke(float(i)/divisions);
            const float a=major?.54f:.567f, b=end?.64f:major?.622f:.605f;
            const bool hot=i>=divisions*17/20;
            rule(center+u*(r*a),center+u*(r*b),hot?vermilion:pigment,
                 (std::max)(.86f,r*(hot?.016f:major?.011f:.0065f)));
        }
        const char* labels[]={"0","25","50","75","100"};
        for(int i=0;i<5;++i) {
            const float f=r<82?.156f:.14f;
            const auto p=center+spoke(i*.25f)*(.79f*r);
            print(p,labels[i],f*r,(i==4?.198f:.16f)*r,pigment,.009f*r);
        }
        orbit(local(-.195f,-.28f),.113f*r);

        char value[24];
        std::snprintf(value,sizeof(value),"%.0f%%",aim.power*100);
        print(local(0,.345f),value,.286f*r,(aim.power>.994f?.72f:.61f)*r,pigment,.021f*r);
        const auto window=[&](float w,float h,float y,ImU32 c) {
            draw->AddRectFilled(at(local(-w,y-h)),at(local(w,y+h)),c,.055f*r);
        };
        window(.439f,.14f,.657f,enamel);
        window(.436f,.138f,.646f,brass);
        window(.422f,.124f,.65f,IM_COL32(0,0,0,255));
        window(.409f,.109f,.66f,IM_COL32(3,3,2,255));
        std::snprintf(value,sizeof(value),"%.1f m/s",glm::length(precisionVelocity(aim)));
        print(local(0,.651f),value,std::clamp(10.f,.145f*r,.166f*r),.732f*r,enamel,.004f*r);

        const V pivot=local(0,.012f), u=spoke(aim.power), side(-u.y,u.x);
        const auto blade=[&](float offset,float half,ImU32 c) {
            const auto a=pivot+V(0,r*offset), b=a+u*(.626f*r);
            draw->AddQuadFilled(at(a+side*(half*r)),at(a-side*(half*r)),
                at(b-side*(half*.40f*r)),at(b+side*(half*.40f*r)),c);
        };
        blade(.027f,.031f,shade(55));
        blade(.013f,.025f,shade(90));
        blade(0,.023f,IM_COL32(90,4,0,255));
        blade(0,.017f,vermilion);
        rule(pivot+side*(r*.01f),pivot+u*(r*.615f),IM_COL32(255,87,20,220),r*.008f);
        spot(pivot+V(0,r*.026f),r*.079f,shade(65));
        spot(pivot,r*.068f,pigment);
        spot(pivot-V(.007f,.012f)*r,.046f*r,IM_COL32(10,9,8,255));
        spot(pivot-V(.014f,.021f)*r,.015f*r,IM_COL32(67,60,47,255));
        draw->AddEllipseFilled(at(local(-.42f,-.682f)),{.223f*r,.037f*r},IM_COL32(255,255,255,142),-.59f,32);
        draw->AddEllipseFilled(at(local(-.43f,-.68f)),{.17f*r,.016f*r},IM_COL32(255,255,255,160),-.59f,24);
    }

    void rulers(V start,V corner,V top,float t,const FocusAim& aim) const {
        // A continuous bent housing, with matching round end caps. Offset
        // strokes put a lit lip above the face and a brass edge below it.
        const auto casing=[&](float depth,float width,ImU32 tint) {
            const V shift(0,t*depth);
            ImVec2 path[15];
            path[0]=at(start+shift);
            const auto hub=corner+shift-V(t,t);
            for (int i=0;i<=12;++i) path[1+i]=at(hub+t*unit(glm::radians(90.f-i*7.5f)));
            path[14]=at(top+shift);
            draw->AddPolyline(path,IM_ARRAYSIZE(path),tint,ImDrawFlags_None,t*width);
            for (const auto p:{start,top}) spot(p+shift,t*width*.5f,tint);
        };
        for (int n=5;n>0;--n) casing(.16f,1.f+.085f*n,shade(11+8*(5-n)));
        casing(.045f,1.04f,IM_COL32(49,34,17,255));
        casing(.025f,1.01f,brass);
        casing(-.025f,.965f,enamel);
        casing(-.009f,.91f,IM_COL32(252,238,203,255));
        casing(.008f,.86f,paper);
        casing(.035f,.78f,IM_COL32(210,179,133,255));
        casing(-.035f,.67f,paper);
        orbit(corner-V(.26f,.26f)*t,.405f*t);

        // Both rulers point along increasing values. Tick positions are
        // real degrees; the pitch origin is below the middle of its range.
        const auto ruler=[&](V a,V b,float low,float high,float degrees,bool vertical) {
            const auto pos=[&](float v) {return glm::mix(a,b,(v-low)/(high-low));};
            const V inward=vertical ? V(-1,0) : V(0,-1);
            const int step=glm::distance(a,b)<260.f ? 5:2;
            const float hair=(std::max)(1.f,.030f*t);
            for (int i=int(low);i<=int(high);++i) {
                const bool major=i%10==0;
                if (!major && i%step && i!=low && i!=high) continue;
                const auto p=pos(float(i));
                const float length=i==0?.43f:major?.355f:.224f;
                rule(p-inward*t*(major?.13f:0.f),p+inward*(t*length),pigment,hair*(major?1.5f:1.f));
            }
            rule(a,b,pigment,.09f*t);

            const auto p=pos(degrees);
            const V side=vertical ? V(0,1) : V(1,0);
            const V plate=p+inward*(t*(vertical?2.5f:-1.25f));
            char readout[32];
            const int n=int(std::lround(degrees));
            const char* label=vertical?(n>0?"上仰":n<0?"下压":"水平"):(n>0?"右":n<0?"左":"正前");
            std::snprintf(readout,sizeof(readout),"%s %d°",label,std::abs(n));
            const float w=vertical?1.51f:1.39f;
            const auto flag=[&](float down,float inset,ImU32 tint) {
                const V mid=plate+V(0,t*down);
                const V half=t*V(w-inset,.47f-inset);
                const V toward=vertical ? V(1,0) : V(0,-1);
                const V root=mid+t*toward*(vertical?1.39f:.38f);
                draw->AddTriangleFilled(at(root+t*side*(.46f-inset)),at(root-t*side*(.46f-inset)),
                                        at(root+t*toward*(vertical?.81f:.56f)),tint);
                draw->AddRectFilled(at(mid-half),at(mid+half),tint,.22f*t);
            };
            flag(.14f,-.08f,shade(58));
            flag(.09f,-.04f,shade(102));
            flag(.036f,.0f,brass);
            flag(-.025f,.01f,enamel);
            flag(.0f,.06f,paper);
            print(plate,readout,.602f*t,(2*w-.36f)*t,pigment,.030f*t);

            const V heel=p+inward*(t*.50f);
            const V tip=p-inward*(t*(vertical?.09f:.41f));
            const auto pointer=[&](float depth,float width,ImU32 tint) {
                const auto shift=V(0,depth*t);
                draw->AddTriangleFilled(at(heel+shift-side*t*width),at(heel+shift+side*t*width),at(tip+shift),tint);
            };
            pointer(.085f,.30f,shade(110));
            pointer(.025f,.263f,IM_COL32(65,5,0,255));
            pointer(0,.234f,vermilion);
            draw->AddTriangleFilled(at(heel-side*(t*.21f)),at(heel),at(tip),IM_COL32(255,41,5,255));
        };
        ruler(start,corner-V(t*1.38f,0),-aim.maxYaw,aim.maxYaw,aim.yaw,false);
        ruler(corner-V(0,t*1.18f),top,aim.minPitch,aim.maxPitch,aim.pitch,true);
    }
};
} // namespace badminton::hud_detail
