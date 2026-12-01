#include "update_request.h"
int main() {
    const std::filesystem::path app = LR"(C:\Program Files\CBA03 Studio\CBA03Studio.exe)",
                                setup = LR"(D:\更新 文件\setup.exe)";
    auto valid = updateRequest(L"123", app, setup);
    if (!valid || valid->pid != 123 || valid->app != app || valid->setup != setup)
        return 1;
    for (auto pid : {L"", L"0", L"-1", L"+1", L"9junk", L"4999999999999999999999"})
        if (updateRequest(pid, app, setup))
            return 2;
    if (updateRequest(L"1", L"CBA03Studio.exe", setup) || updateRequest(L"1", app, L"setup.exe") ||
        updateRequest(L"1", setup, app))
        return 3;
}
