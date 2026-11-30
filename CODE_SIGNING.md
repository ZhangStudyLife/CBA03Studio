# Code signing policy

SignPath Foundation 签名计划适用于 gs_usb 开源构建。达妙 DLL 渠道按 SDK 授权单独处理。每个 Release 标注该版本实际是否签名。

SignPath Foundation 批准后，GitHub Actions 从公开仓库构建，SignPath.io 负责签名。仓库维护者负责源代码和构建配置，受信任维护者审查外部 PR 并人工批准生产签名。维护者的 GitHub 和 SignPath 账号须启用双因素认证。

生产作业先签 CBA03Studio.exe、CBA03Link.exe、CBA03Apply.exe，再打包并签安装器。Windows 冒烟任务核对签名者、时间戳和产品版本。SignPath 项目使用项目 slug cba03studio、策略 release-signing 和产物配置 windows-application、windows-installer。三个应用 EXE 与安装器的元数据使用同一产品名 CBA03 Studio，产品版本对应 VERSION。申请获准后，将根目录的两个产物 XML 导入对应配置，设置 SIGNPATH_ORGANIZATION_ID 和 SIGNPATH_API_TOKEN，验证人工审批后再启用 SIGNPATH_ENABLED。

软件会连接 GitHub 检查和下载更新，用户可以关闭自动检查。软件通过本机 USB-CAN 适配器与用户连接的设备通信。
