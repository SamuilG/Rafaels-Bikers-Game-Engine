#pragma once

#ifdef _WIN32
#include "../LocalPlayChannel.hpp"
#include "Runtime/Project/EditorProjectActions.hpp"
#include <filesystem>

namespace engine::apps {

// One pair belongs to one open editor workspace. Never discover or kill
// processes by executable name: unrelated standalone games may be running.
class LocalPlayWindows {
    using Status=LocalPlayStatus;
    HANDLE job=nullptr;
    HANDLE players[2]{};
    std::shared_ptr<LocalPlayChannel> channel;
    ULONGLONG deadline=0;
    Status::Step step=Status::Idle;

    void reset() {
        if (job) CloseHandle(job);
        job=nullptr;
        for (auto& player:players) {
            if (player) CloseHandle(player);
            player=nullptr;
        }
        channel.reset();
        step=Status::Idle;
    }
    static bool running(HANDLE player) {
        return player && WaitForSingleObject(player,0)==WAIT_TIMEOUT;
    }
    static BOOL CALLBACK closeWindow(HWND window,LPARAM owner) {
        DWORD pid=0;
        GetWindowThreadProcessId(window,&pid);
        if (pid==static_cast<DWORD>(owner) && IsWindowVisible(window))
            PostMessageW(window,WM_CLOSE,0,0);
        return TRUE;
    }
    void launch(const std::filesystem::path& exe,std::wstring command,HANDLE& player) {
        STARTUPINFOW startup{};
        startup.cb=sizeof(startup);
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,
            CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,exe.parent_path().c_str(),&startup,&child))
            throw std::runtime_error("Could not start Demo (Windows error "+std::to_string(GetLastError())+").");
        player=child.hProcess;
        const bool started=AssignProcessToJobObject(job,player) && ResumeThread(child.hThread)!=DWORD(-1);
        const auto error=GetLastError();
        CloseHandle(child.hThread);
        if (!started) {
            TerminateProcess(player,1); // still suspended, may not have joined our job
            throw std::runtime_error("Could not manage the test window (Windows error "+std::to_string(error)+").");
        }
    }

public:
    LocalPlayWindows()=default;
    LocalPlayWindows(const LocalPlayWindows&)=delete;
    LocalPlayWindows& operator=(const LocalPlayWindows&)=delete;
    bool active() const { return job!=nullptr; }
    ~LocalPlayWindows() {
        stop();
        if (players[0] && players[1]) WaitForMultipleObjects(2,players,TRUE,1500);
        reset();
    }

    std::string start(const std::filesystem::path& exe,const std::wstring& command,POINT editorCenter) {
        if (job) return "A local match is already running.";
        if (!std::filesystem::is_regular_file(exe)) return "Build Demo before starting a local match.";
        MONITORINFO monitor{sizeof(MONITORINFO)};
        if (!GetMonitorInfoW(MonitorFromPoint(editorCenter,MONITOR_DEFAULTTONEAREST),&monitor))
            return "Could not determine the monitor work area.";
        try {
            const auto id=std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
            channel=LocalPlayChannel::Map(id,true);
            channel->workArea=monitor.rcWork;
            job=CreateJobObjectW(nullptr,nullptr);
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
            limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            if (!job || !SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limits,sizeof(limits)))
                throw std::runtime_error("Could not create the local play process group.");
            launch(exe,command+L" --local-play host "+id,players[0]);
            launch(exe,command+L" --local-play guest "+id,players[1]);
            step=Status::Starting;
            deadline=GetTickCount64()+90000;
            return {};
        } catch (...) {
            reset();
            throw;
        }
    }

    void stop() {
        if (!job || step==Status::Stopping) return;
        step=Status::Stopping;
        deadline=GetTickCount64()+3000;
        for (const auto player:players) {
            if (running(player)) EnumWindows(closeWindow,GetProcessId(player));
        }
    }

    Status poll() {
        if (!job) return {};
        const bool left=running(players[0]), right=running(players[1]);
        std::string error;
        if (step!=Status::Stopping) {
            const LONG host=LocalPlayChannel::read(channel->players[0]);
            const LONG guest=LocalPlayChannel::read(channel->players[1]);
            if (!left || !right || host<0 || guest<0) {
                if (step==Status::Starting) error="Local play ended before connecting. Check the saved scene and Demo build.";
                stop();
            } else if (host==1 && guest==1) step=Status::Connected;
            else if (GetTickCount64()>=deadline) {
                error="Local play timed out while waiting for both players.";
                stop();
            }
        }
        if (step==Status::Stopping && ((!left && !right) || GetTickCount64()>=deadline)) reset();
        return {step,error};
    }
};

} // namespace engine::apps
#endif
