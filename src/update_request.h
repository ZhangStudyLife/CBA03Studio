#pragma once
#include <algorithm>
#include <cerrno>
#include <cwchar>
#include <filesystem>
#include <optional>
#include <string_view>

struct UpdateRequest {
    unsigned long pid;
    std::filesystem::path app, setup;
};
inline std::optional<UpdateRequest> updateRequest(std::wstring_view parent, const std::filesystem::path &app,
                                                  const std::filesystem::path &setup) {
    if (parent.empty() || !std::all_of(parent.begin(), parent.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
        return {};
    errno = 0;
    unsigned long pid = std::wcstoul(std::wstring(parent).c_str(), nullptr, 10);
    if (errno == ERANGE || !pid || !app.is_absolute() || !setup.is_absolute() || app.filename() != L"CBA03Studio.exe")
        return {};
    return UpdateRequest{pid, app, setup};
}
