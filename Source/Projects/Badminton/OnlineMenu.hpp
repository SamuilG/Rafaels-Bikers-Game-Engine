#pragma once

#include "Hud.hpp"
#include "Runtime/Input/InputSystem.hpp"
#include "Runtime/Network/LocalAddresses.hpp"
#include <array>
#include <cstdint>
#include <string>

namespace badminton {

// Use gameplay actions, not an ImGui text box. Capturing the game viewport
// disables ImGui keyboard input, including in the standalone player.
class OnlineMenu {
    enum class Page { Offline, Setup, Hosting, Joining, Playing };
    Page page=Page::Offline;
    std::string message, hostAddresses;

    static constexpr std::array digits{"Court.IP0","Court.IP1","Court.IP2","Court.IP3","Court.IP4",
                                       "Court.IP5","Court.IP6","Court.IP7","Court.IP8","Court.IP9"};
    template<class Map>
    static void bindings(Map map) {
        map("Court.Online",GLFW_KEY_F10);
        map("Court.Host",GLFW_KEY_H);
        map("Court.Join",GLFW_KEY_ENTER);
        map("Court.Join",GLFW_KEY_KP_ENTER);
        map("Court.Erase",GLFW_KEY_BACKSPACE);
        map("Court.ClearIP",GLFW_KEY_DELETE);
        map("Court.Dot",GLFW_KEY_PERIOD);
        map("Court.Dot",GLFW_KEY_KP_DECIMAL);
        for (int n=0;n<10;++n) {
            map(digits[n],GLFW_KEY_0+n);
            map(digits[n],GLFW_KEY_KP_0+n);
        }
    }

public:
    enum class Action { None, Host, Join, Leave };
    static constexpr std::uint16_t port=28770;
    std::string address;

    void bind(engine::InputSystem& input) {
        bindings([&](const char* action,int key){input.MapKeyboardAction(action,key);});
    }
    void unbind(engine::InputSystem& input) {
        bindings([&](const char* action,int key){input.UnmapKeyboardAction(action,key);});
        page=Page::Offline;
    }
    bool visible() const { return page!=Page::Offline && page!=Page::Playing; }
    void connected(bool) { page=Page::Playing; }
    void fail(const std::string& reason) {
        page=Page::Setup;
        message=reason;
    }

    Action update(engine::InputSystem& input) {
        const auto pressed=[&](const char* action){ return input.IsGameplayActionPressed(action); };
        if (pressed("Court.Online")) {
            message.clear();
            if (page==Page::Offline) {
                page=Page::Setup;
                return Action::None;
            }
            page=Page::Offline;
            return Action::Leave;
        }
        if (!visible()) return Action::None;
        if (page!=Page::Setup) {
            if (!pressed("Court.Erase")) return Action::None;
            page=Page::Setup;
            return Action::Leave;
        }
        if (pressed("Court.Host")) {
            page=Page::Hosting;
            message.clear();
            hostAddresses.clear();
            const auto local=engine::net::localIPv4Addresses();
            for (std::size_t i=0;i<3 && i<local.size();++i) {
                if (i) hostAddresses+="   /   ";
                hostAddresses+=local[i];
            }
            return Action::Host;
        }
        const auto previousSize=address.size();
        if (pressed("Court.ClearIP")) address.clear();
        else if (pressed("Court.Erase") && !address.empty()) address.pop_back();
        for (int n=0;n<10 && address.size()<15;++n)
            if (pressed(digits[n])) address+=char('0'+n);
        if (pressed("Court.Dot") && address.size()<15) address+='.';
        if (address.size()!=previousSize) message.clear();
        if (pressed("Court.Join")) {
            if (address.empty()) {
                message="请先输入房主的 IPv4 地址";
                return Action::None;
            }
            page=Page::Joining;
            message.clear();
            return Action::Join;
        }
        return Action::None;
    }

    void draw(ImVec2 origin,ImVec2 size,bool needsFocus=false,bool racket=false) const {
        if (!visible() || size.x<240 || size.y<140) return;
        using namespace hud_detail;
        const auto c=canvas(origin,size);
        constexpr float w=534, h=262;
        const float x=(c.width-w)*.5f, y=(c.height-h)*.5f, cx=c.width*.5f;
        const float left=x+22, right=x+w-22;
        const auto fit=[&](const char* text,float font) {
            return std::clamp(font*(right-left)/c.textWidth(text,font),12.f,font);
        };
        c.draw->PushClipRect(origin,{origin.x+size.x,origin.y+size.y},true);
        c.rect(0,0,c.width,c.height,IM_COL32(0,1,4,132));
        c.panel(x,y,w,h);
        c.rect(x+6,y,w*.5f-8,3,ember);
        c.rect(cx+2,y,w*.5f-2,3,cobalt);
        c.text(left,y+31,racket?"拍锋联机":"联机单打",24,ivory,0);
        char protocol[32];
        std::snprintf(protocol,sizeof(protocol),"P2P   /   TCP %u",unsigned(port));
        c.text(left+115,y+32,protocol,15,muted,0);
        c.key(right-105,y+31,"F10",35);
        c.text(right,y+31,"返回单机",15,ivory,1);
        c.line(left,y+57,right,y+57,fade(muted,.32f));

        if (page==Page::Setup) {
            c.text(left,y+91,"创建比赛",19,ivory,0);
            c.text(left+104,y+91,"把本机的 IPv4 地址告诉对手",16,muted,0);
            c.key(right-90,y+91,"H",44,gold);
            c.text(right,y+91,"创建",16,gold,1);
            c.line(left,y+124,right,y+124,fade(muted,.18f));
            c.text(left,y+156,"加入比赛",19,ivory,0);
            c.rect(left+93,y+137,270,38,slate,3);
            c.rect(left+93,y+173,270,2,mint);
            if (address.empty()) c.text(left+104,y+156,"输入房主的 IPv4 地址",16,muted,0);
            else c.text(left+104,y+156,address.c_str(),21,ivory,0);
            c.key(right-90,y+156,"Enter",44,mint);
            c.text(right,y+156,"加入",16,mint,1);
            c.text(left+104,y+194,"数字和小数点    退格删除    Del 清空",14,muted,0);
        } else {
            const bool hosting=page==Page::Hosting;
            c.text(cx,y+94,hosting?"等待对手加入":"正在连接房主",23,hosting?gold:mint);
            if (!hosting) {
                c.text(cx,y+131,address.c_str(),21,ivory);
                c.text(cx,y+161,"请保持窗口打开",15,muted);
            } else if (!hostAddresses.empty()) {
                const char* ips=hostAddresses.c_str();
                c.text(cx,y+131,ips,fit(ips,21),ivory);
                c.text(cx,y+161,"请对手输入同一网络下的地址并按 Enter",15,muted);
            } else {
                c.text(cx,y+131,"请对手输入你的 IPv4 地址并按 Enter",18,ivory);
#ifdef _WIN32
                c.text(cx,y+161,"可在命令提示符中运行 ipconfig 查看本机地址",15,muted);
#else
                c.text(cx,y+161,"可在终端中运行 ifconfig 查看本机地址",15,muted);
#endif
            }
            c.key(cx-69,y+193,"Backspace",77);
            c.text(cx+18,y+193,"取消",15,ivory,0);
        }

        c.line(left,y+216,right,y+216,fade(muted,.32f));
        const char* note=needsFocus?"点击画面开始操作":!message.empty()?message.c_str():
            racket?"双方进入第二关后，在同一局域网内或通过可直连的地址游玩":
                   "请在同一局域网内游玩，或确保双方可以直接连接";
        c.draw->PushClipRect(c.point(left,y+217),c.point(right,y+h),true);
        c.text(cx,y+239,note,fit(note,15),needsFocus || !message.empty()?gold:muted);
        c.draw->PopClipRect();
        c.draw->PopClipRect();
    }
};

} // namespace badminton
