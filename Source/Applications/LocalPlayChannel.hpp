#pragma once

#ifdef _WIN32
#include <windows.h>
#include <memory>
#include <stdexcept>
#include <string>

namespace engine::apps {

// This page coordinates startup, shutdown and window focus. Each process
// runs an independent game, including its normal TCP transport.
struct LocalPlayChannel {
    RECT workArea;
    LONG port;
    LONG players[2]; // 0 loading, 1 joined, -1 disconnected
    LONG windows[2], owners[2], handoff[2]; // 1 free cursor, 2 captured

    void registerWindow(int side,HWND window) {
        InterlockedExchange(&owners[side],LONG(GetCurrentProcessId()));
        InterlockedExchange(&windows[side],HandleToLong(window));
    }

    bool switchWindow(int side,bool captured) {
        const int target=1-side;
        const auto window=static_cast<HWND>(LongToHandle(read(windows[target])));
        DWORD owner=0;
        if (read(players[target])!=1 || !window ||
            HandleToLong(GetForegroundWindow())!=read(windows[side]) ||
            !GetWindowThreadProcessId(window,&owner) || owner!=DWORD(read(owners[target]))) return false;
        // Request activation from the foreground process while it owns the
        // key press. The destination restores the mouse only after focus.
        InterlockedExchange(&handoff[target],captured?2:1);
        if (IsIconic(window)) ShowWindowAsync(window,SW_RESTORE);
        if (SetForegroundWindow(window)) return true;
        InterlockedExchange(&handoff[target],0);
        return false;
    }

    static std::shared_ptr<LocalPlayChannel> Map(const std::wstring& id, bool create) {
        if (id.empty() || id.size()>64 || id.find_first_not_of(L"0123456789-")!=std::wstring::npos)
            throw std::runtime_error("Invalid local play session ID.");
        const auto name=L"Local\\Steer.LocalPlay."+id;
        HANDLE mapping=create
            ? CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(LocalPlayChannel),name.c_str())
            : OpenFileMappingW(FILE_MAP_WRITE,FALSE,name.c_str());
        if (!mapping) throw std::runtime_error("Could not open the editor's local play session.");
        const bool collision=create && GetLastError()==ERROR_ALREADY_EXISTS;
        auto* view=collision ? nullptr : static_cast<LocalPlayChannel*>(
            MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(LocalPlayChannel)));
        if (!view) {
            CloseHandle(mapping);
            throw std::runtime_error("Could not map the local play session.");
        }
        // A view keeps the bytes alive, but new instances also need the
        // name. Keep the mapping handle open until the last local owner exits.
        return {view, [mapping](LocalPlayChannel* p) {
            UnmapViewOfFile(p);
            CloseHandle(mapping);
        }};
    }

    static LONG read(LONG& value) { return InterlockedCompareExchange(&value,0,0); }
};
} // namespace engine::apps
#endif
