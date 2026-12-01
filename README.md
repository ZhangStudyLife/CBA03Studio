# CBA03 Studio

面向守护兽 CBA03 和达妙单通道 USB2CANFD 的 Windows C++ 上位机。发布目录中的 `CBA03Studio.exe` 可以直接双击运行。分发时复制整个 `dist` 目录，界面会从同目录启动通信程序 `CBA03Link.exe`。

## 自动化接口

同一个 EXE 也可供命令行、Python 和其他 Agent 调用。运行 `CBA03Studio.exe --help` 查看命令，`CBA03Studio.exe schema` 获取机器可读的接口表。`bench` 测量关节跟踪，`api` 提供多节点 JSONL 请求，`script` 运行 Python 脚本。安装包自带运行环境。[自动化接口与示例](automation/INTERFACES.md)

## 下载与自动更新

当前 [GitHub 正式版](https://github.com/ZhangStudyLife/CBA03Studio/releases/latest) 使用达妙原厂固件，是 main 的稳定更新渠道。后续原厂 DLL 安装包的公开分发等待 SDK 授权核实。gs_usb 分支使用独立安装目录，可从对应 Actions 运行下载测试产物。

首次支持自动更新的版本为 1.0.0。开启自动更新后，程序在启动时和运行期间每 6 小时检查一次 GitHub 稳定版。它核对发布包的名称、字节数和 Release 更新清单中的 SHA-256，再等待电机断开、采集和固件操作结束、对话框关闭后安装并重新启动。设置里可以关闭自动更新。升级保留原程序路径和用户设置。

## 连接这台电机

main 使用原厂固件。现有实机配置已验证 CAN FD 1M/5M。gs_usb 实验版使用已刷 gs_usb 固件的单通道适配器，已验证 Classic 1M。连接前请关闭占用适配器的软件，并保留电机供电。工作台默认使用 CyberBeast，选择节点号后点击 **连接电机**。工作台先利用适配器当前速率监听心跳，并用目标节点的应答确认 Classic 或 CAN FD；需要时再尝试所选速率、上次成功的速率和其他预设。连接成功后会显示并记住实际速率。关闭心跳的设备会通过只读查询识别。节点号未知时，**查找节点** 仍可在所选速率下监听 1.5 秒心跳。

连接时只查询版本、端点和状态。主页可查看两条可切换的曲线、实时反馈和 CSV 记录。曲线还可选择实机返回的数值遥测端点，例如三相电流、编码器读数和速度误差。开始记录时选中的额外端点会写入 CSV。力矩与功率采用固件提供的估算值。Classic 与 FD 须匹配电机已生效的配置。

### 使用达妙 gs_usb 固件

单路模块刷入达妙官方 `dm_usb2canfd_gsusb_1003.enc` 后，Windows 应枚举出 `1D50:606F`、接口 `damiao_gscan_compat`。使用 gs_usb 版 Studio，连接参数仍是 **CyberBeast · 扩展帧 / Classic · 1 Mbit/s / 节点 1**。由原厂固件切换时，按达妙说明刷写适配器，再手动安装 gs_usb 版。两种构建使用独立安装目录。同渠道可原地更新，新安装器会拒绝覆盖另一渠道。gs_usb 实验包从对应 Actions 运行获取并手动更新。

按构建章节安装同一工具链的 libusb，并运行 gs_usb 构建。程序生成在 `build/gsusb-dist/CBA03Studio.exe`。该构建使用 [gsusb-canfd](https://github.com/sorrowfeng/gsusb-canfd) 和 libusb，单独检查 gs_usb 发行包。Windows 实机已验证节点发现、版本、端点描述和 Classic CAN 遥测。

## 控制与维护

- **实时工作台**支持 MIT、位置 CSP、速度 CSV、输出轴力矩、电机 q 轴电流。MIT 位置使用 rad，CSP 位置使用度，CSV 速度使用 rpm。选择模式和目标后点“使能并开始控制”，运行期间通过“更新目标”生效。F6 向当前节点发停止指令，F12 发送 CyberBeast 全总线急停。
- 控制程序约每 10 ms 刷新目标，启动前读实机量程、标定、故障和超时配置。固件 1.0.5 在 `config.p_max = 0` 时按 ±1 rad 编解码 MIT 位置。对于版本号相同但位置编码不同的新构建，在 MIT 面板选择与固件匹配的量程。单节点控制默认走单播，可在 **设置 → CAN 协议与兼容** 启用当前节点的位掩码广播。
- **设备参数**从已连接的电机下载端点表并校验 CRC。可筛选名称，按权限读取、写入并读回，或执行固件声明的动作。校准、测量惯量、设零、齿槽校准、增益整定等动作由设备提供，执行前会要求确认。动作的接收应答只表示入口被调用，实际结果要看状态、故障或相应的 `system.*_status`。
- **设备维护**提供校准、设零、清除故障、保存到 Flash 和配置备份。展开 **高级维护与诊断** 可以查看操作记录和 CAN 报文、重启设备或从备份恢复。本机备份包含可读写的 `config.*` 端点。恢复逐项写入 RAM，中途失败时已写入的项会保留。要跨断电保留配置，需单独执行“保存到 Flash”。
- **应用固件升级**支持 N32H473 的应用 BIN / Intel HEX。应用运行时可从设备维护页直接升级。设备已停在 Bootloader 时，先从 **高级维护与诊断 → 连接 Bootloader** 接入。升级过程中只擦除镜像覆盖的应用页，读回校验通过才发启动指令。Bootloader 使用 Classic CAN 500 kbit/s，升级时总线上只接目标电机。
- **设置 → CAN 协议与兼容** 用于切换工作台的连接协议。对已经配置为 11 位标准帧的设备，断开连接后选择“旧协议 · 标准帧”，再点“连接旧协议电机”。同一设置区会显示变量读取、回包设置、位置速度、增益、前馈力矩、使能、失能、设零和 8 字节打包指令。每次点击发送一次，主页仍可查看设备反馈。

## 构建

使用 Windows 64 位、Qt 6.8 或更高版本、CMake、Ninja，以及含 Tcl/Tk 的 x64 CPython 3.12。首次打包会下载固定版本的 Python 依赖。gs_usb 实验构建使用 MSYS2 UCRT64，在 PowerShell 中运行以下命令。

```powershell
.\build.ps1 -QtBin 'C:\msys64\ucrt64\bin' -GsUsb -Strict
```

原厂固件用户可以自行安装达妙 DM_DeviceSDK 1.1.0，再使用原厂构建。

```powershell
.\build.ps1 -QtBin 'C:\msys64\ucrt64\bin' -DmRoot 'E:\dm-tools\DM_DeviceSDK'
```

gs_usb 构建需要对应工具链的 Qt6 和 libusb。Windows CI 中的 MSYS2 步骤列出完整软件包。脚本编译、运行 ctest 并部署运行时。gs_usb 默认输出 build/gsusb-dist，原厂构建默认输出 dist。

协议对应 [robot_mc](https://github.com/cyberbeast0829/robot_mc) 的 `Core/Src/can_cyberbeast.c`、`Core/Src/can_mit.c` 和 `tools/blcan.py`。

## 软件结构与测试

工作台由三个 Windows 程序组成。

| 模块 | 职责 | 对应测试 |
| --- | --- | --- |
| CBA03Studio | 页面布局、连接状态、参数操作、遥测曲线 | `style_test`、`plot_test`、`window_test`、`application_startup` |
| Studio 与 Link 的标准输入输出 | 命令以 JSON 行传输，事件以 `CBA ` 开头，接收端重组分段数据 | `ipc_test`、`workspace_link_session` |
| CBA03Link | 会话调度、报文缓冲、适配器收发、自动速率识别 | `session_test`、`channel_test`、`adapter_test`、`can_rates_test`、`workspace_link_session` |
| 电机协议与固件维护 | 参数编解码、镜像解析、擦写与读回校验 | `protocol_test`、`firmware_image_test` |
| 软件更新 | 版本与渠道校验、安装助手、原地更新 | `update_test`、`update_download_test`、`apply_test`、安装包冒烟测试 |

工作台与通信进程的集成测试在独立目录启动同名通信程序，复用生产会话和协议实现，仅在链接时替换 USB 适配器。它覆盖 CyberBeast、旧协议和 Bootloader 三种连接，以及参数读回、CSV 采样、配置备份与恢复、使能与停止、报文追踪、错误返回和断开清理。两种构建分别运行对应后端的单元测试。

`build.ps1` 自动运行全部 CTest 项目，并在对应构建目录写入 `test-results.xml`。需要单跑时，把本次构建的 Qt bin 加到 PATH 首位，运行 `ctest --test-dir build/cmake -L unit --output-on-failure` 或把标签换成 `integration`。gs_usb 的构建目录为 `build/gsusb-cmake`。

## CI 与发布

向 main 和 gs_usb 提交 PR 时运行格式检查、原厂与 gs_usb 后端严格编译、单元和集成测试、cppcheck、CodeQL 和 Windows 打包冒烟。CI 从厂家仓库获取固定版本的原厂 SDK，原厂运行时仅用于该次验证。测试结果以 JUnit XML 作为 Actions 产物保存。公共改动先合入 main，再同步到 gs_usb。

预览版更新 VERSION 和 CHANGELOG.md 后，从 gs_usb 提交打 gsusb-vX.Y.Z 标签。CI 上传并复验安装 EXE、免安装 ZIP、SHA256SUMS.txt 和对应第三方源码，生成待确认的预发行草稿。实机验收后可手动公开为预发行版。vX.Y.Z 稳定版的公开发布等待达妙 SDK 再分发授权。

项目自有源码和素材采用 [MIT](LICENSE)。随安装包和 ZIP 附带 THIRD_PARTY_LICENSES.md 和完整许可文件。对应源码和替换 Qt、libusb 的方法见 [运行时许可说明](packaging/RUNTIME-LICENSES.md)。原厂 SDK 由原厂构建用户自行取得。

## Code signing policy

详见 [代码签名政策](CODE_SIGNING.md)。每个 Release 标明实际签名状态。
