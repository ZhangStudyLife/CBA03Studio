#define WIN32_LEAN_AND_MEAN
#include <filesystem>
#include <string>
#include <windows.h>

// Shell declarations depend on the Windows base types above.
#include <shellapi.h>

namespace fs = std::filesystem;

// Paths passed by Studio are absolute Windows filenames, which cannot contain a quote.
static std::wstring quote(const fs::path &path) { return L"\"" + path.wstring() + L"\""; }
static DWORD launch(const fs::path &program, const std::wstring &arguments, bool wait) {
    std::wstring command = quote(program) + L" " + arguments;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        program.parent_path().c_str(), &startup, &process))
        return GetLastError();
    CloseHandle(process.hThread);
    DWORD result = 0;
    if (wait) {
        WaitForSingleObject(process.hProcess, INFINITE);
        GetExitCodeProcess(process.hProcess, &result);
    }
    CloseHandle(process.hProcess);
    return result;
}
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    int count = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!argv || count != 4)
        return 2;
    const DWORD pid = wcstoul(argv[1], nullptr, 10);
    fs::path app = argv[2], setup = argv[3];
    LocalFree(argv);
    if (!pid || !app.is_absolute() || !setup.is_absolute() || app.filename() != L"CBA03Studio.exe")
        return 2;
    if (HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
        auto result = WaitForSingleObject(parent, 60000);
        CloseHandle(parent);
        if (result != WAIT_OBJECT_0)
            return 3;
    } else if (GetLastError() != ERROR_INVALID_PARAMETER)
        return 3;
    const auto folder = app.parent_path();
    std::wstring flags =
        L"/VERYSILENT /SUPPRESSMSGBOXES /SP- /NORESTART /NOCLOSEAPPLICATIONS /DIR=" + quote(folder);
    if (GetFileAttributesW((folder / L"unins000.dat").c_str()) == INVALID_FILE_ATTRIBUTES)
        flags += L" /PORTABLE=1";
    const auto result = launch(setup, flags, true);
    DeleteFileW(setup.c_str());
    const auto restart = launch(app, result ? L"--update-failed " + std::to_wstring(result) : L"", false);
    if (restart)
        MessageBoxW(nullptr, L"请从原目录重新打开 CBA03 Studio。", L"CBA03 Studio", MB_OK | MB_ICONWARNING);
    return result ? 1 : 0;
}
