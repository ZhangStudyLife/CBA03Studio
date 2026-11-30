#define WIN32_LEAN_AND_MEAN
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>

// Shell declarations depend on the Windows base types above.
#include <shellapi.h>
#include <winver.h>

#include "version.h"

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
static bool matchesChannel(const fs::path &setup) {
    const DWORD size = GetFileVersionInfoSizeW(setup.c_str(), nullptr);
    if (!size)
        return false;
    std::vector<unsigned char> info(size);
    if (!GetFileVersionInfoW(setup.c_str(), 0, size, info.data()))
        return false;
    void *description = nullptr;
    UINT length = 0;
    // Inno Setup stores its loader's version strings under this fixed translation.
    if (!VerQueryValueW(info.data(), L"\\StringFileInfo\\000004b0\\FileDescription", &description, &length))
        return false;
    std::wstring_view title(static_cast<const wchar_t *>(description), length);
    while (!title.empty() && (title.back() == L' ' || title.back() == L'\0'))
        title.remove_suffix(1);
    return title == STUDIO_SETUP_DESCRIPTION;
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
    std::wstring flags = L"/VERYSILENT /SUPPRESSMSGBOXES /SP- /NORESTART /NOCLOSEAPPLICATIONS /DIR=" + quote(folder);
    if (GetFileAttributesW((folder / L"unins000.dat").c_str()) == INVALID_FILE_ATTRIBUTES)
        flags += L" /PORTABLE=1";
    const bool sameChannel = matchesChannel(setup);
    const auto result = sameChannel ? launch(setup, flags, true) : ERROR_INVALID_DATA;
    DeleteFileW(setup.c_str());
    const auto restart = launch(app, result ? L"--update-failed " + std::to_wstring(result) : L"", false);
    if (restart)
        MessageBoxW(nullptr, L"请从原目录重新打开 CBA03 Studio。", L"CBA03 Studio", MB_OK | MB_ICONWARNING);
    if (!sameChannel)
        return 4;
    return result ? 1 : 0;
}
