#pragma once
#include <algorithm>
#include <array>
#include <cerrno>
#include <cwchar>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

struct UpdateRequest {
    unsigned long pid;
    std::wstring app, setup;
    std::array<unsigned char, 32> sha256;
};
// Qt uses forward slashes. Keep plain absolute paths for the installer command line.
inline bool normalizeUpdatePath(std::wstring &path) {
    std::replace(path.begin(), path.end(), L'/', L'\\');
    if (_wcsnicmp(path.c_str(), L"\\\\?\\UNC\\", 8) == 0)
        path.replace(0, 8, L"\\\\");
    else if (path.starts_with(L"\\\\?\\")) {
        path.erase(0, 4);
        if (path.starts_with(L'\\'))
            return false;
    }
    if (path.empty() || path.ends_with(L'\\') || path.ends_with(L'.') || path.ends_with(L' ') ||
        std::any_of(path.begin(), path.end(), [](wchar_t c) { return c < 32; }) ||
        path.find_first_of(L"\"<>|?*") != path.npos || path.find(L"\\.\\") != path.npos ||
        path.find(L"\\..\\") != path.npos)
        return false;
    if (!path.starts_with(L"\\\\"))
        return path.size() > 3 && ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
               path[1] == L':' && path[2] == L'\\' && path.find(L':', 2) == path.npos;

    // UNC needs a server, a non-device share and a filename below the share.
    const auto serverEnd = path.find(L'\\', 2);
    if (serverEnd == path.npos || serverEnd == 2 || path.find(L':') != path.npos)
        return false;
    const auto shareEnd = path.find(L'\\', serverEnd + 1);
    if (shareEnd == path.npos || shareEnd == serverEnd + 1)
        return false;
    const auto share = path.c_str() + serverEnd + 1;
    return _wcsnicmp(share, L"pipe\\", 5) != 0 && _wcsnicmp(share, L"mailslot\\", 9) != 0;
}

// DOS devices are also recognized as filenames, even with an extension.
inline bool isUpdateDevice(const std::wstring &path) {
    const auto start = path.rfind(L'\\') + 1;
    auto stem = path.substr(start, path.find(L'.', start) - start);
    while (stem.ends_with(L' '))
        stem.pop_back();
    for (const auto name : {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"})
        if (_wcsicmp(stem.c_str(), name) == 0)
            return true;
    return stem.size() == 4 && std::wcschr(L"123456789¹²³", stem.back()) &&
           (_wcsnicmp(stem.c_str(), L"COM", 3) == 0 || _wcsnicmp(stem.c_str(), L"LPT", 3) == 0);
}

inline std::optional<UpdateRequest> updateRequest(std::wstring_view parent, std::wstring app, std::wstring setup,
                                                  std::wstring_view digest) {
    if (parent.empty() || !std::all_of(parent.begin(), parent.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
        return {};
    errno = 0;
    unsigned long pid = std::wcstoul(std::wstring(parent).c_str(), nullptr, 10);
    if (errno == ERANGE || !pid || !normalizeUpdatePath(app) || !normalizeUpdatePath(setup) ||
        !app.ends_with(L"\\CBA03Studio.exe") || isUpdateDevice(setup))
        return {};
    UpdateRequest request{pid, std::move(app), std::move(setup), {}};
    if (digest.size() != 2 * request.sha256.size())
        return {};
    auto digit = [](wchar_t c) -> int {
        if (c >= L'0' && c <= L'9')
            return c - L'0';
        if (c >= L'a' && c <= L'f')
            return c - L'a' + 10;
        if (c >= L'A' && c <= L'F')
            return c - L'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < request.sha256.size(); ++i) {
        int hi = digit(digest[2 * i]), lo = digit(digest[2 * i + 1]);
        if (hi < 0 || lo < 0)
            return {};
        request.sha256[i] = static_cast<unsigned char>(hi * 16 + lo);
    }
    return request;
}
