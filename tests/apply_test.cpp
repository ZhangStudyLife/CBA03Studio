#include "update_request.h"
int main() {
    const std::filesystem::path app = LR"(C:\Program Files\CBA03 Studio\CBA03Studio.exe)",
                                setup = LR"(D:\更新 文件\setup.exe)";
    const auto digest = L"0F" + std::wstring(60, L'9') + L"ab";
    auto valid = updateRequest(L"123", app, setup, digest);
    if (!valid || valid->pid != 123 || valid->app != app || valid->setup != setup || valid->sha256.front() != 0x0f ||
        valid->sha256.back() != 0xab)
        return 1;
    for (auto pid : {L"", L"0", L"-1", L"+1", L"9junk", L"4999999999999999999999"})
        if (updateRequest(pid, app, setup, digest))
            return 2;
    if (updateRequest(L"1", L"CBA03Studio.exe", setup, digest) || updateRequest(L"1", app, L"setup.exe", digest) ||
        updateRequest(L"1", setup, app, digest))
        return 3;
    for (const auto &bad : {digest.substr(1), digest + L"1", std::wstring(64, L'g'), std::wstring{}})
        if (updateRequest(L"1", app, setup, bad))
            return 4;
}
