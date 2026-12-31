#include "update_request.h"
int main() {
    const std::wstring app = LR"(C:\Program Files\CBA03 Studio\CBA03Studio.exe)", setup = LR"(D:\更新 文件\setup.exe)";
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

    auto mixed = updateRequest(L"1", LR"(C:/Program Files\CBA03 Studio/CBA03Studio.exe)",
                               LR"(\\?\D:/更新 文件\setup.exe)", digest);
    if (!mixed || mixed->app != app || mixed->setup != setup)
        return 5;
    auto share = updateRequest(L"1", LR"(//server/share/CBA03Studio.exe)", LR"(\\?\UNC\主机\共享/升级.exe)", digest);
    if (!share || share->app != LR"(\\server\share\CBA03Studio.exe)" || share->setup != LR"(\\主机\共享\升级.exe)")
        return 6;
    const auto folder = L"C:\\" + std::wstring(150, L'甲') + L"\\" + std::wstring(150, L'乙');
    auto longPath = updateRequest(L"1", LR"(\\?\)" + folder + L"\\CBA03Studio.exe", folder + L"\\setup.exe", digest);
    if (!longPath || longPath->app != folder + L"\\CBA03Studio.exe" || longPath->setup != folder + L"\\setup.exe")
        return 7;
    if (!updateRequest(L"1", LR"(c:\CBA03Studio.exe)", LR"(D:\setup.exe)", digest))
        return 8;
    for (auto bad : {L"",
                     LR"(C:CBA03Studio.exe)",
                     LR"(\CBA03Studio.exe)",
                     LR"(1:\CBA03Studio.exe)",
                     LR"(C:\bad"dir\CBA03Studio.exe)",
                     LR"(C:\bad\CBA03Studio.exe:extra)",
                     LR"(\\server\CBA03Studio.exe)",
                     LR"(\\server\\CBA03Studio.exe)",
                     LR"(\\\share\CBA03Studio.exe)",
                     LR"(\\server\share\)",
                     LR"(\\.\C:\CBA03Studio.exe)",
                     LR"(\\?\GLOBALROOT\Device\CBA03Studio.exe)",
                     LR"(\\?\UNC\host\CBA03Studio.exe)",
                     LR"(\\host\PIPE\CBA03Studio.exe)",
                     LR"(\\host\mailslot\CBA03Studio.exe)",
                     LR"(\\host\..\CBA03Studio.exe)",
                     LR"(C:\..\CBA03Studio.exe)",
                     LR"(D:\NUL)",
                     LR"(D:\con .exe)",
                     LR"(D:\COM1.exe)",
                     LR"(D:\LPT².exe)",
                     LR"(D:\AUX.txt.exe)",
                     LR"(D:\CONOUT$)"})
        if (updateRequest(L"1", app, bad, digest) || updateRequest(L"1", bad, setup, digest))
            return 9;
    if (updateRequest(L"1", app, setup + L'\0' + L"extra", digest))
        return 10;
}
