#pragma once

#ifdef _WIN32
#include "Runtime/Project/EditorProjectActions.hpp"
#include "Runtime/Project/ProjectDescriptor.hpp"
#include <windows.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <chrono>
#include <fstream>
#include <optional>

namespace engine::apps {

// One job across editor world changes. The worker owns a saved scene, never a
// renderer or a live workspace, and may finish even if the editor exits.
class GamePackager {
    using Path = std::filesystem::path;
    using Clock = std::chrono::steady_clock;
    Path root;
    Path progress;
    HANDLE process = nullptr;
    GamePackageStatus status;
    Clock::time_point nextPoll{};

    static Path Interpreter() {
        // The editor's current directory can belong to a third-party project.
        // Search the user's PATH explicitly instead of the project directory.
        std::wstring path(32768, L'\0'), executable(32768, L'\0');
        const auto n = GetEnvironmentVariableW(L"PATH", path.data(), DWORD(path.size()));
        if (n && n < path.size()) {
            for (auto name : {L"py.exe", L"python.exe"}) {
                const auto count = SearchPathW(path.c_str(), name, nullptr, DWORD(executable.size()), executable.data(), nullptr);
                if (count && count < executable.size()) return Path(executable.substr(0, count));
            }
        }
        throw std::runtime_error("Python 3 was not found on PATH. Install Python 3 and restart the editor.");
    }

    static std::wstring Quote(const std::wstring& value) {
        // Windows argument quoting, including an output directory ending in '\'.
        std::wstring quoted = L"\"";
        size_t slashes = 0;
        for (wchar_t c : value) {
            if (c == L'\\') { ++slashes; continue; }
            quoted.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
            quoted += c;
            slashes = 0;
        }
        return quoted.append(2 * slashes, L'\\') + L"\"";
    }

    static std::string ChooseDirectory() {
        const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(initialized)) throw std::runtime_error("Cannot initialize the Windows folder picker.");
        struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
        Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
        if (FAILED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) ||
            FAILED(dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST)))
            throw std::runtime_error("Cannot create the Windows folder picker.");
        const auto result = dialog->Show(GetActiveWindow());
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
        Microsoft::WRL::ComPtr<IShellItem> item;
        PWSTR path = nullptr;
        if (FAILED(result) || FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            throw std::runtime_error("Could not select the output folder.");
        Path selected(path);
        CoTaskMemFree(path);
        return ProjectPathText(selected);
    }

public:
    explicit GamePackager(Path directory) : root(std::move(directory)) {}
    GamePackager(const GamePackager&) = delete;
    GamePackager& operator=(const GamePackager&) = delete;
    ~GamePackager() { if (process) CloseHandle(process); }

    void Start(const Path& project, const GamePackageRequest& request) {
        if (process) throw std::runtime_error("A package is already building.");
        if (!std::filesystem::u8path(request.outputDirectory).is_absolute())
            throw std::runtime_error("Choose an absolute output directory.");
        const Path python = Interpreter();
        const Path script = root / "Tools/Package-Game.py";
        if (!std::filesystem::is_regular_file(script)) throw std::runtime_error("Cannot find Tools/Package-Game.py.");
        const auto job = std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(std::chrono::system_clock::now().time_since_epoch().count());
        const auto jobs = root / "Intermediate/Packaging";
        progress = jobs / (job + L".json");
        std::wstring command = Quote(python.native());
        if (python.filename() == L"py.exe") command += L" -3";
        command += L" -E -s -B -X utf8 " + Quote(script.native()) + L" --job=" + job +
            L" --project=" + Quote(project.native()) +
            L" --scene=" + Quote(std::filesystem::u8path(request.sceneId).native()) +
            L" --name=" + Quote(std::filesystem::u8path(request.name).native()) +
            L" --output-dir=" + Quote(std::filesystem::u8path(request.outputDirectory).native());
        if (!request.zip) command += L" --no-zip";
        if (request.reusePlayer) command += L" --skip-build";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(python.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                            nullptr, root.c_str(), &startup, &child))
            throw std::runtime_error("Cannot start Python (Windows error " + std::to_string(GetLastError()) + ").");
        CloseHandle(child.hThread);
        process = child.hProcess;
        status = {};
        status.step = GamePackageStatus::Reading;
        status.log = ProjectPathText(jobs / (job + L".log"));
        nextPoll = {};
    }

    const GamePackageStatus& Poll() {
        if (!process || Clock::now() < nextPoll) return status;
        nextPoll = Clock::now() + std::chrono::milliseconds(250);
        const bool finished = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
        std::ifstream input(progress);
        const auto report = input ? nlohmann::json::parse(input, nullptr, false) : nlohmann::json();
        const int step = report.is_object() ? report.value("step", 0) : 0;
        if (!finished) {
            if (step >= GamePackageStatus::Reading && step <= GamePackageStatus::Archiving)
                status.step = static_cast<GamePackageStatus::Step>(step);
            return status;
        }
        DWORD code = 1;
        GetExitCodeProcess(process, &code);
        CloseHandle(process);
        process = nullptr;
        if (code == 0 && step == GamePackageStatus::Complete) {
            status.step = GamePackageStatus::Complete;
            status.output = report.value("output", "");
            status.executable = report.value("exe", "");
        } else {
            status.step = GamePackageStatus::Failed;
            status.error = step == GamePackageStatus::Failed ? report.value("error", "") :
                "Package worker stopped (exit " + std::to_string(code) + "). Check Python 3 and the build log.";
        }
        return status;
    }

    void Configure(EditorProjectActions& actions, const std::optional<ProjectDescriptor>& project) {
        actions.packageDirectory = ProjectPathText(root / "Bin/Packages");
        actions.packageGame = [this, &project](const GamePackageRequest& request) {
            if (!project) throw std::runtime_error("Save the project first.");
            Start(project->filePath, request);
        };
        actions.packageStatus = [this]() -> const GamePackageStatus& { return Poll(); };
        actions.choosePackageDirectory = ChooseDirectory;
        actions.showPackagePath = [](const std::string& value) {
            const Path path = std::filesystem::u8path(value);
            if (!std::filesystem::exists(path) ||
                reinterpret_cast<INT_PTR>(ShellExecuteW(GetActiveWindow(), L"open", path.c_str(),
                                                       nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                throw std::runtime_error("Could not open " + value);
        };
    }
};

} // namespace engine::apps
#endif
