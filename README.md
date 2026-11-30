# CBA03 Studio

面向守护兽 CBA03 和达妙单通道 USB2CANFD 的 Windows C++ 上位机。发布目录中的 `CBA03Studio.exe` 可以直接双击运行。分发时复制整个 `dist` 目录，界面会从同目录启动通信程序 `CBA03Link.exe`。

## 下载与自动更新

从 [GitHub Releases](https://github.com/ZhangStudyLife/CBA03Studio/releases/latest) 下载带版本号的 Windows x64 安装包。安装到当前用户目录即可运行。设置页提供作者主页、项目 Star 入口和“检查并更新”。

首次支持自动更新的版本为 1.0.0。开启自动更新后，程序在启动时和运行期间每 6 小时检查一次 GitHub 稳定版。它核对发布包的名称、字节数和 Release 更新清单中的 SHA-256，再等待电机断开、采集和固件操作结束、对话框关闭后安装并重新启动。设置里可以关闭自动更新。升级保留原程序路径和用户设置。

## 连接这台电机

在达妙 DMTool 里关闭设备，保留电机供电。打开工作台，选择 **CyberBeast · 扩展帧**、**Classic · 1 Mbit/s**、节点 **1**，点 **连接电机**。工作台通过达妙 SDK 打开 USB 模块，连接栏选择的是 CAN 总线速率，无需填 COM 口或串口波特率。节点未知时，**查找节点** 会监听 1.5 秒心跳，只有一个节点时自动填入。关闭心跳的设备可直接输入已知节点号连接。

连接时只查询版本、端点和状态。主页可查看两条可切换的曲线、实时反馈和 CSV 记录。曲线还可选择实机返回的数值遥测端点，例如三相电流、编码器读数和速度误差。开始记录时选中的额外端点会写入 CSV。力矩与功率采用固件提供的估算值。Classic 与 FD 须匹配电机已生效的配置。

### 使用达妙 gs_usb 固件

单路模块刷入达妙官方 `dm_usb2canfd_gsusb_1003.enc` 后，Windows 应枚举出 `1D50:606F`、接口 `damiao_gscan_compat`。使用 gs_usb 版 Studio，连接参数仍是 **CyberBeast · 扩展帧 / Classic · 1 Mbit/s / 节点 1**。出厂固件对应默认构建。

在 MSYS2 MinGW64 安装 `mingw-w64-x86_64-libusb` 后运行 `.\build.ps1 -GsUsb`，程序生成在 `build/gsusb-dist/CBA03Studio.exe`。该构建使用 [gsusb-canfd](https://github.com/sorrowfeng/gsusb-canfd) 和 libusb，单独检查 gs_usb 发行包。Windows 实机已验证节点发现、版本、端点描述和 Classic CAN 遥测。

## 控制与维护

- **实时监测与控制**支持 MIT、位置 CSP、速度 CSV、输出轴力矩、电机 q 轴电流。MIT 位置使用 rad，CSP 位置使用度，CSV 速度使用 rpm。选择模式和目标后点“使能并开始周期控制”，运行期间通过“应用新的目标”更新。F6 向当前节点发停止指令，F12 发送 CyberBeast 全总线急停。
- 控制程序约每 10 ms 刷新目标，启动前读实机量程、标定、故障和超时配置。固件 1.0.5 在 `config.p_max = 0` 时按 ±1 rad 编解码 MIT 位置。对于版本号相同但位置编码不同的新构建，在 MIT 面板选择与固件匹配的量程。单节点控制默认走单播，支持该固件的节点掩码广播时也可以只选中当前节点。
- **设备参数与动作**从已连接的电机下载端点表并校验 CRC。可筛选名称，按权限读取、写入并读回，或执行固件声明的动作。校准、测量惯量、设零、齿槽校准、增益整定等动作由设备提供，执行前会要求确认。动作的接收应答只表示入口被调用，实际结果要看状态、故障或相应的 `system.*_status`。
- **维护与报文**提供 TX/RX 日志、配置备份和逐项恢复。备份内容是本机可读写的 `config.*` 端点，恢复先写 RAM。要跨断电保留配置，需单独执行“保存到 Flash”。中途恢复失败时，已成功写入的项仍在 RAM 中。
- **应用固件升级**支持 N32H473 的应用 BIN / Intel HEX。正常应用可请求进入 Bootloader，已经处于 Bootloader 的设备可从维护页独立连接。升级过程中只擦除镜像覆盖的应用页，读回校验通过才发启动指令。Bootloader 使用 Classic CAN 500 kbit/s，升级时总线上只接目标电机。
- **旧协议工具**用于已经配置为 11 位标准帧的设备。连接栏先选“旧协议 · 标准帧”，再选择对应 Classic 速率。支持变量读取、回包内容设置、位置速度、增益、前馈力矩、使能、失能、设零和 8 字节打包指令。该页每次点击发送一次；主页可显示该协议能提供的反馈。

## 构建

使用 Windows 64 位、Qt 6.8 或以上的 MinGW 工具链、CMake、Ninja 和达妙 DM_DeviceSDK 1.1.0。在 PowerShell 运行：

```powershell
.\build.ps1 -QtBin 'C:\msys64\mingw64\bin' -DmRoot 'E:\dm-tools\DM_DeviceSDK'
```

脚本编译程序、运行离线协议测试，部署 Qt 平台插件、C++ 运行库和达妙通信库到 `dist`。测试覆盖五种控制编码、Classic CAN 的 64 位分段读取与超时重试、模拟 Bootloader 的擦写和读回失败处理。

协议对应 [robot_mc](https://github.com/cyberbeast0829/robot_mc) 的 `Core/Src/can_cyberbeast.c`、`Core/Src/can_mit.c` 和 `tools/blcan.py`。

## CI 与发布

推送到 main 或提交 PR 后，GitHub Actions 会在 Windows x64 上编译、测试并打包。发布版本时修改仓库根目录的 `VERSION`，提交后推送对应的 `vX.Y.Z` 标签。标签与 `VERSION` 不一致会使构建失败。标签构建通过后，CD 将完整安装包 `CBA03Studio-vX.Y.Z-windows-x64.exe` 上传到 GitHub Releases，供客户端自动更新。

本地打包使用 Inno Setup 6。运行 `./build.ps1` 后执行 `./packaging/package.ps1 -Iscc 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'`，安装包输出到 `out`。若工作台正在使用默认的 `dist` 目录，可将两条命令的 `-Dist` 参数均指向其他目录。
