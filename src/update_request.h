#pragma once
#include <algorithm>
#include <array>
#include <cerrno>
#include <cwchar>
#include <filesystem>
#include <optional>
#include <string_view>

struct UpdateRequest {
    unsigned long pid;
    std::filesystem::path app, setup;
    std::array<unsigned char, 32> sha256;
};
inline std::optional<UpdateRequest> updateRequest(std::wstring_view parent, const std::filesystem::path &app,
                                                  const std::filesystem::path &setup, std::wstring_view digest) {
    if (parent.empty() || !std::all_of(parent.begin(), parent.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
        return {};
    errno = 0;
    unsigned long pid = std::wcstoul(std::wstring(parent).c_str(), nullptr, 10);
    if (errno == ERANGE || !pid || !app.is_absolute() || !setup.is_absolute() || app.filename() != L"CBA03Studio.exe")
        return {};
    UpdateRequest request{pid, app, setup, {}};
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
