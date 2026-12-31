# CBA03 Studio

面向守护兽 CBA03 和达妙单通道 USB2CANFD 的 Windows C++ 上位机。发布目录中的 `CBA03Studio.exe` 可以直接双击运行。分发时复制整个 `dist` 目录，界面会从同目录启动通信程序 `CBA03Link.exe`。

## 自动化接口

同一个 EXE 也可供命令行、Python 和其他 Agent 调用。运行 `CBA03Studio.exe --help` 查看命令，`CBA03Studio.exe schema` 获取机器可读的接口表。`session` 直接转发原生通信进程的输入输出，`bench` 测量关节跟踪，`api` 提供多节点 JSONL 请求，`script` 运行 Python 脚本。安装包自带 robotmc 0.6.0 及其运行环境。[自动化接口与示例](automation/INTERFACES.md)

## 下载与自动更新

当前 [GitHub 正式版](https://github.com/ZhangStudyLife/CBA03Studio/releases/latest) 适用于达妙原厂适配器固件。完整安装包随附 DM_DeviceSDK 1.1.0 运行库和 Studio 自动化环境。gs_usb 使用独立安装目录，可从对应 Actions 运行下载测试产物。

开启原厂版自动更新后，程序在启动时和运行期间每 6 小时检查一次 GitHub 稳定版。它核对安装包的渠道、文件名、字节数和更新清单中的 SHA-256。工作台会等待电机断开、采集与编译结束、对话框关闭及其他 Studio 和 Link 进程退出。安装助手再次核对摘要和渠道，锁定文件后执行原地升级。可在 **设置 → 软件更新** 关闭自动更新。

## 跟踪守护兽源码与电机 CAN OTA

电机固件和 Studio 软件分别更新。Studio 的自动更新不会刷写电机。

1. 在 **设备维护 → CBA03 开源固件** 点击 **检查官方源码**。程序只查询 [守护兽 robot_mc 的 CBA03_v4.2.89 分支](https://github.com/cyberbeast0829/robot_mc/tree/CBA03_v4.2.89)，从同一提交读取硬件版本、固件版本和开发版标记。可选的 **启动时检查源码更新** 默认关闭。提交变化会提示，版本号相同也能发现。
2. 如需本地构建，将 [Arm GNU Toolchain](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads) 的 `arm-none-eabi-gcc` 和 `arm-none-eabi-objcopy` 加入 PATH，点击 **编译 BIN…** 并选择新文件。编译不连接 CAN，也不执行下载的仓库脚本。分支已变化、标为开发版、硬件不匹配或构建文件发生变化时会停止。生成的文件属于本机编译产物，使用前请核对变更和板型。
3. 停止电机和 CSV 记录，备份配置。总线上只连接目标电机。使用 **应用固件升级** 选择本地 BIN 或 Intel HEX，核对节点、硬件、擦除页和镜像 SHA-256，再确认写入。已有应用镜像可直接选择，无需安装交叉编译器。
4. 擦写期间保持供电和连接。Studio 只擦除镜像覆盖的应用页，地址范围为 `0x08008000` 至 `0x0807BFFF`。读回校验通过后才请求启动。重新连接后核对 FW 版本、配置、标定和故障状态。旧协议设备需使用对应的升级方式。

应用不能启动时，先到 **高级维护与诊断 → 连接 Bootloader**，再选镜像。引导通道使用 Classic CAN 500 kbit/s。若未停在引导器中，确认升级后按提示在握手窗口内给单台目标设备重新上电。此模式无法读取应用的硬件版本，需要先确认板型。引导器 ID 匹配不能代替板型核对。

## 连接这台电机

main 使用原厂固件。现有实机配置已验证 CAN FD 1M/5M。gs_usb 实验版使用已刷 gs_usb 固件的单通道适配器，已验证 Classic 1M。连接前请关闭占用适配器的软件，并保留电机供电。工作台默认使用 CyberBeast，选择节点号后点击 **连接电机**。工作台先利用适配器当前速率监听心跳，并用目标节点的应答确认 Classic 或 CAN FD；需要时再尝试所选速率、上次成功的速率和其他预设。连接成功后会显示并记住实际速率。关闭心跳的设备会通过只读查询识别。节点号未知时，**查找节点** 仍可在所选速率下监听 1.5 秒心跳。

连接时只查询版本、端点和状态。主页可查看两条可切换的曲线、实时反馈和 CSV 记录。曲线还可选择实机返回的数值遥测端点，例如三相电流、编码器读数和速度误差。开始记录时选中的额外端点会写入 CSV。力矩与功率采用固件提供的估算值。Classic 与 FD 须匹配电机已生效的配置。

### 使用达妙 gs_usb 固件

单路模块刷入达妙官方 `dm_usb2canfd_gsusb_1003.enc` 后，Windows 应枚举出 `1D50:606F`、接口 `damiao_gscan_compat`。使用 gs_usb 版 Studio，连接参数仍是 **CyberBeast · 扩展帧 / Classic · 1 Mbit/s / 节点 1**。由原厂固件切换时，按达妙说明刷写适配器，再手动安装 gs_usb 版。两种构建使用独立安装目录。同渠道可原地更新，新安装器会拒绝覆盖另一渠道。gs_usb 实验包从对应 Actions 运行获取并手动更新。

按构建章节安装同一工具链的 libusb，并运行 gs_usb 构建。程序生成在 `build/gsusb-dist/CBA03Studio.exe`。该构建使用 [gsusb-canfd](https://github.com/sorrowfeng/gsusb-canfd) 和 libusb，单独检查 gs_usb 发行包。Windows 实机已验证节点发现、版本、端点描述和 Classic CAN 遥测。

## 控制与维护

- **实时工作台**支持 MIT、位置 CSP、速度 CSV、输出轴力矩、电机 q 轴电流。MIT 位置使用 rad，CSP 位置使用度，CSV 速度使用 rpm。选择模式和目标后点“使能并开始控制”，运行期间通过“更新目标”生效。F6 向当前节点发停止指令，F12 发送 CyberBeast 全总线急停。
- 控制程序以 10 ms 为目标周期，启动前读实机量程、标定、故障、心跳和超时配置。Windows 调度和 USB 链路仍会影响实际周期。固件 1.0.5 在 `config.p_max = 0` 时按 ±1 rad 编解码 MIT 位置。存在版本号和端点表完全相同、量程不同的 1.0.7 构建，请在 MIT 面板选择与实际固件对应的量程。修改量程前需停止控制。单节点控制默认走单播，可在 **设置 → CAN 协议与兼容** 启用当前节点的位掩码广播。
- **设备参数**从已连接的电机下载端点表并校验 CRC。可筛选名称，按权限读取、写入并读回，或执行固件声明的动作。校准、测量惯量、设零、齿槽校准、增益整定等动作由设备提供，执行前会要求确认。动作的接收应答只表示入口被调用，实际结果要看状态、故障或相应的 `system.*_status`。
- **设备维护**提供校准、设零、清除故障、保存到 Flash 和配置备份。展开 **高级维护与诊断** 可以查看操作记录和 CAN 报文、重启设备或从备份恢复。本机备份包含可读写的 `config.*` 端点。恢复逐项写入 RAM，中途失败时已写入的项会保留。要跨断电保留配置，需单独执行“保存到 Flash”。
- **设置 → CAN 协议与兼容** 用于切换工作台的连接协议。对已经配置为 11 位标准帧的设备，断开连接后选择“旧协议 · 标准帧”，再点“连接旧协议电机”。同一设置区会显示变量读取、回包设置、位置速度、增益、前馈力矩、使能、失能、设零和 8 字节打包指令。每次点击发送一次，主页仍可查看设备反馈。

## 构建

使用 Windows 64 位、Git、Qt 6.8 或更高版本、CMake、Ninja、GCC 和包含 Tcl/Tk、头文件及导入库的 x64 CPython 3.12。首次打包会下载固定版本的 Python 依赖和 [Pillow 安全修复的构建输入](packaging/RUNTIME-LICENSES.md)。gs_usb 实验构建使用 MSYS2 UCRT64，在 PowerShell 中运行以下命令。

```powershell
.\build.ps1 -QtBin 'C:\msys64\ucrt64\bin' -GsUsb -Strict
```

原厂构建使用 [CI 锁定的达妙 DM_DeviceSDK 1.1.0 文件树](.github/actions/dm-sdk/action.yml)。将 `-DmRoot` 指向该版本的 SDK 根目录。

```powershell
.\build.ps1 -QtBin 'C:\msys64\ucrt64\bin' -DmRoot 'E:\dm-tools\DM_DeviceSDK' -Strict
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
| 电机协议与固件维护 | 参数编解码、镜像解析、擦写与读回校验 | `protocol_test`、`firmware_image_test`、`upgrade_test` |
| 官方源码与自动化 | 提交核对、固件构建、CLI、脚本与 Python SDK | `tests/firmware_source_test.py`、`tests/automation_test.py` |
| 软件更新 | 版本与渠道校验、安装助手、原地更新 | `update_test`、`update_download_test`、`apply_test`、安装包冒烟测试 |

工作台与通信进程的集成测试在独立目录启动同名通信程序，复用生产会话和协议实现，仅在链接时替换 USB 适配器。它覆盖 CyberBeast、旧协议和 Bootloader 三种连接，以及参数读回、CSV 采样、配置备份与恢复、使能与停止、报文追踪、错误返回和断开清理。两种构建分别运行对应后端的单元测试。

`build.ps1` 自动运行全部 CTest 项目，并在对应构建目录写入 `test-results.xml`。需要单跑时，把本次构建的 Qt bin 加到 PATH 首位，运行 `ctest --test-dir build/cmake -L unit --output-on-failure` 或把标签换成 `integration`。gs_usb 的构建目录为 `build/gsusb-cmake`。

## CI 与发布

PR 和主分支推送会运行格式检查、ShellCheck、两个后端的严格编译、单元与集成测试、cppcheck、CodeQL 和 Windows 安装包测试。CodeQL 覆盖两种适配器的 C++ 实现、Python 和 Actions 工作流。CI 核对原厂 SDK，保存 JUnit XML，在运行摘要中列出部署和安装器大小。

CI 还会针对[已核对的官方提交](https://github.com/cyberbeast0829/robot_mc/commit/c29399ed598f2898c488222900a1a191c3523f20)运行 `make check`、`make hosttest` 和 `make all`，再用同一 Arm GCC 逐字节比较 Studio 和官方 Makefile 的 BIN。调整构建参数、Makefile 或链接脚本后，需要重新对照并同步更新锁定的提交与文件摘要。此检查不执行实机刷写。

更新 VERSION 和 CHANGELOG.md 后，在 main 上打 vX.Y.Z 标签。CI 在两个渠道的安装测试及固件构建对照通过后核对安装器、第三方源码和 OTA 清单，再公开原厂稳定版。较旧的标签不能回退稳定更新渠道。gs_usb 按[签名政策](CODE_SIGNING.md)使用独立的预发行草稿。

项目自有源码和素材采用 [MIT](LICENSE)。第三方运行库的来源及许可见安装目录中的 THIRD_PARTY_LICENSES.md 和 licenses 目录。对应源码和替换 Qt、libusb 的方法见 [运行时许可说明](packaging/RUNTIME-LICENSES.md)。

## Code signing policy

详见 [代码签名政策](CODE_SIGNING.md)。每个 Release 标明实际签名状态。
