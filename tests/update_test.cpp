#include "updater.h"
#include "version.h"
#include <iostream>
int main() {
    const QString asset = STUDIO_RELEASE_NAME "-v1.10.0-windows-x64.exe";
    QJsonObject file{
        {"name", asset},
        {"state", "uploaded"},
        {"size", 512},
        {"digest", "sha256:" + QString(64, 'a')},
        {"browser_download_url", "https://github.com/" STUDIO_REPOSITORY "/releases/download/v1.10.0/" + asset}};
    QJsonObject meta{{"tag_name", "v1.10.0"}, {"draft", false}, {"prerelease", false}, {"assets", QJsonArray{file}}};
    if (studioRelease(meta, "1.9.9").filename != asset || !studioRelease(meta, "1.10.0").version.isEmpty() ||
        !studioRelease(meta, "2.0.0").version.isEmpty())
        return 1;
    for (auto field : {"digest", "browser_download_url", "state", "size"}) {
        auto bad = file;
        bad.remove(field);
        meta["assets"] = QJsonArray{bad};
        try {
            studioRelease(meta, "1.0.0");
            return 2;
        } catch (const std::exception &) {
        }
    }
    auto other = file;
    const QString opposite = QStringLiteral(STUDIO_RELEASE_NAME) == "CBA03Studio"
                                 ? "CBA03Studio-gsusb-v1.10.0-windows-x64.exe"
                                 : "CBA03Studio-v1.10.0-windows-x64.exe";
    other["name"] = opposite;
    other["browser_download_url"] = "https://github.com/" STUDIO_REPOSITORY "/releases/download/v1.10.0/" + opposite;
    meta["assets"] = QJsonArray{other};
    try {
        studioRelease(meta, "1.0.0");
        return 4;
    } catch (const std::exception &) {
    }
    meta["assets"] = QJsonArray{file};
    for (const auto &bad : QList<QJsonObject>{{{"prerelease", true}},
                                              {{"draft", "false"}},
                                              {{"draft", QJsonValue::Null}},
                                              {{"assets", QJsonArray{file, file}}},
                                              {{"tag_name", "v1.10.0\n"}},
                                              {{"tag_name", "v65536.0.0"}},
                                              {{"tag_name", "v9.004.3"}}}) {
        auto invalid = meta;
        invalid[bad.begin().key()] = bad.begin().value();
        try {
            studioRelease(invalid, "1.0.0");
            return 3;
        } catch (const std::exception &) {
        }
    }
    return 0;
}
