#define WIN32_LEAN_AND_MEAN
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>
#include <bcrypt.h>

// Shell declarations depend on the Windows base types above.
#include <shellapi.h>
#include <winver.h>

#include "version.h"
#include "update_request.h"

static std::wstring nativeFile(const std::wstring &path) {
    if (path.size() < MAX_PATH)
        return path;
    return path.starts_with(L"\\\\") ? L"\\\\?\\UNC\\" + path.substr(2) : L"\\\\?\\" + path;
}
static std::wstring directory(const std::wstring &file) {
    const auto slash = file.rfind(L'\\');
    return file.substr(0, slash == 2 ? 3 : slash); // Preserve the slash in a drive root.
}
static std::wstring quote(const std::wstring &path) { return L"\"" + path + L"\""; }
static DWORD launch(const std::wstring &program, const std::wstring &arguments, bool wait) {
    const auto executable = nativeFile(program);
    const auto folder = directory(program);
    std::wstring command = quote(program) + L" " + arguments;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    // Windows needs space for a trailing backslash and NUL in the current directory.
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        folder.size() < MAX_PATH - 1 ? folder.c_str() : nullptr, &startup, &process))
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
static bool matchesDigest(HANDLE file, const std::array<unsigned char, 32> &expected) {
    LARGE_INTEGER size;
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileSizeEx(file, &size) || size.QuadPart <= 0 ||
        size.QuadPart > 512LL * 1024 * 1024)
        return false;
    BCRYPT_ALG_HANDLE provider = nullptr;
    if (BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        return false;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = BCryptCreateHash(provider, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    unsigned char data[64 * 1024];
    while (ok) {
        DWORD count = 0;
        ok = ReadFile(file, data, sizeof(data), &count, nullptr) != FALSE;
        if (!ok || !count)
            break;
        ok = BCryptHashData(hash, data, count, 0) >= 0;
    }
    std::array<unsigned char, 32> digest{};
    ok = ok && BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0;
    if (hash)
        BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(provider, 0);
    return ok && digest == expected;
}
static bool matchesChannel(const std::wstring &setup) {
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
    if (!argv)
        return 2;
    const auto request = count == 5 ? updateRequest(argv[1], argv[2], argv[3], argv[4]) : std::nullopt;
    LocalFree(argv);
    if (!request)
        return 2;
    const auto &[pid, app, setup, digest] = *request;
    if (HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
        auto result = WaitForSingleObject(parent, 60000);
        CloseHandle(parent);
        if (result != WAIT_OBJECT_0)
            return 3;
    } else if (GetLastError() != ERROR_INVALID_PARAMETER)
        return 3;
    const auto folder = directory(app);
    std::wstring flags = L"/VERYSILENT /SUPPRESSMSGBOXES /SP- /NORESTART /NOCLOSEAPPLICATIONS /DIR=" + quote(folder);
    const auto uninstaller = app.substr(0, app.rfind(L'\\') + 1) + L"unins000.dat";
    if (GetFileAttributesW(nativeFile(uninstaller).c_str()) == INVALID_FILE_ATTRIBUTES)
        flags += L" /PORTABLE=1";
    // A staged update may wait for hours. Recheck it after the parent exits, keeping the file
    // open without write/delete sharing until the installer finishes.
    const auto nativeSetup = nativeFile(setup);
    HANDLE locked = CreateFileW(nativeSetup.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    const bool verified =
        locked != INVALID_HANDLE_VALUE && matchesDigest(locked, digest) && matchesChannel(nativeSetup);
    const auto result = verified ? launch(setup, flags, true) : ERROR_INVALID_DATA;
    if (locked != INVALID_HANDLE_VALUE)
        CloseHandle(locked);
    if (verified)
        DeleteFileW(nativeSetup.c_str());
    const auto restart = launch(app, result ? L"--update-failed " + std::to_wstring(result) : L"", false);
    if (restart)
        MessageBoxW(nullptr, L"请从原目录重新打开 CBA03 Studio。", L"CBA03 Studio", MB_OK | MB_ICONWARNING);
    if (!verified)
        return 4;
    return result ? 1 : 0;
}
