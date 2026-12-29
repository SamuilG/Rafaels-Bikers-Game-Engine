// Windows integration test. Run from the repository root after building Demo.
#include "Applications/Editor/LocalPlayWindows.hpp"
#include <iostream>
#include <stdexcept>

using engine::LocalPlayStatus;
using engine::apps::LocalPlayChannel;
using engine::apps::LocalPlayWindows;
namespace fs=std::filesystem;

static void check(bool ok,const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

static void testChannel() {
    const auto id=std::to_wstring(GetCurrentProcessId());
    auto owner=LocalPlayChannel::Map(id,true);
    // A mapped view alone does not keep the name open on Windows.
    auto host=LocalPlayChannel::Map(id,false);
    auto guest=LocalPlayChannel::Map(id,false);
    check(!LocalPlayChannel::read(guest->port),"New channel already has a port");
    InterlockedExchange(&host->port,32001);
    check(LocalPlayChannel::read(guest->port)==32001,"Guest did not see host port");
}

static void runMatch(LocalPlayWindows& windows,const fs::path& demo,const std::wstring& scene) {
    const auto project=fs::absolute("Projects/Badminton/Badminton.steerproj");
    const auto command=L"\""+demo.wstring()+L"\" --project \""+project.wstring()+L"\" --scene "+scene;
    const auto error=windows.start(demo,command,{0,0});
    check(error.empty(),error);
    check(windows.active(),"The editor must already yield GPU time during startup");
    check(!windows.start(demo,command,{0,0}).empty(),"Duplicate launch was accepted");
    const auto wait=[&](LocalPlayStatus::Step step) {
        const auto deadline=GetTickCount64()+95000;
        for (;;) {
            const auto state=windows.poll();
            check(state.error.empty(),state.error);
            if (state.step==step) return;
            check(GetTickCount64()<deadline,"Unexpected play state");
            Sleep(50);
        }
    };
    wait(LocalPlayStatus::Connected);
    std::wcout<<scene<<L" connected"<<std::endl;
    Sleep(2500);
    check(windows.poll().step==LocalPlayStatus::Connected,"Connection dropped");
    windows.stop();
    wait(LocalPlayStatus::Idle);
    check(!windows.active(),"Editor frame cap was not released");
    std::wcout<<scene<<L" stopped"<<std::endl;
}

int wmain(int argc,wchar_t** argv) try {
    testChannel();
    LocalPlayWindows windows;
    check(windows.poll().step==LocalPlayStatus::Idle,"Expected idle at startup");
    if (argc==2) {
        const auto demo=fs::absolute(argv[1]);
        runMatch(windows,demo,L"main");
        runMatch(windows,demo,L"level2");
    }
    std::cout<<"Local play tests passed."<<std::endl;
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<std::endl;
    return 1;
}
