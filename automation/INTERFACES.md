# CBA03 Studio 自动化接口 v1

双击打开工作台。在终端运行 `CBA03Studio.exe --help` 列出命令，运行 `CBA03Studio.exe schema` 获取 UTF-8 JSON 命令表、参数、请求格式和接口版本。这两条命令均可离线执行。`CBA03Studio.exe version` 显示 Studio 与 RMC 的版本。

## 命令行

```powershell
.\CBA03Studio.exe scan --seconds 2
.\CBA03Studio.exe tree --can-id 2
.\CBA03Studio.exe get config.i_max --can-id 2
.\CBA03Studio.exe monitor telemetry.position --can-id 2 --count 20
.\CBA03Studio.exe bench --can-id 2 --json
```

默认通过本发行版的 USB-CAN 适配器以 Classic 1 Mbit/s 通信。设备使用 FD 时加 `--fd --data-bitrate 5000000`，节点号与速率应匹配设备。也可以选用 RMC 支持的其他 CAN 后端、开发板 CDC 串口或 vendor USB，具体见子命令帮助。图形工作台和自动化会话分时使用同一适配器。

RMC 0.6.0 的 `tree`、`get`、`monitor` 和 JSONL `api` 可以用 `--protocol legacy` 或 `--protocol canopen` 访问对应的 Classic CAN 设备。默认使用 `cyberbeast`。Legacy 和 CANopen 的端点表由 SDK 合成，显示端点表不能证明设备已响应。Legacy 连接会将反馈格式设为位置和速度。`motion` 可以预览位置、速度、力矩和电流指令，加入 `--enable` 后会驱动电机。`bench` 只支持 CyberBeast。Studio 的固件写入统一走原生 `session` 的 `upgrade` 或工作台。

`bench` 默认读取设备身份、模式和位置。显式指定 `--input-mode`、`--can-timeout` 或 `--save` 会更改或保存配置。`--enable` 才运行运动测试。支持 hold、sine、step，位置和幅值以输出轴 rad 表示。示例为 `bench --can-id 2 --enable --profile sine --amplitude 0.05 --duration 3 --json`。固件的 `config.p_max` 为零时，按实际构建指定 `--position-range 1` 或 `12.5`。输出包括新收到的反馈样本数、位置跟踪平均绝对误差、均方根误差、峰值误差，以及伺服发送频率、最大帧间隔和丢帧计数。运动退出时请求并检查空闲模式。

启控前会核对空闲状态、故障、标定、量程和 CAN 超时。记录到故障会停止测试，不会自动清除。命令周期必须短于设备的 CAN 超时和 500 ms 反馈超时，且设备 CAN 超时至少为 30 ms。

## Python 与多节点

使用 `CBA03Studio.exe script 文件.py 参数`，或 `runtime\python.exe 文件.py`。安装包已包含 Python、RMC、绘图依赖与本版适配器接口。脚本可直接使用 RMC 的实时主站、伺服环及数据类型。使用 `shell` 可进入交互式多设备终端。

```python
from cba03studio import Network, bench

with Network(fd=True, data_bitrate=5000000) as bus:
    for node_id in (1, 2):
        motor = bus.node(node_id)
        print(node_id, motor.read("telemetry.position"))

report = bench(node_id=2, fd=True)  # 检查设备
```

## 其他语言与 Agent

启动 `CBA03Studio.exe api`，使用 UTF-8 向标准输入逐行写 JSON。每个请求返回一行 JSON，原样带回 id。连接在第一次访问节点时建立，关闭输入会释放共享通道。请求失败返回 error，其余请求仍可继续。

```json
{"id":1,"node":2,"method":"get","params":{"name":"config.i_max"}}
```

成功示例为 `{"id":1,"result":12}`。通过 `tree` 查看当前固件实际提供的端点及权限，再调用 `get`、`set` 或 `call`。API 的 `restore` 默认仅预览差异，`params.apply=true` 才写入 RAM。单次 CLI 命令的非零退出码表示失败，诊断写往标准错误。

`api` 每行最多 262,144 个字符，拒绝非有限数值。接收队列满时会丢弃未读帧并报告溢出，后续请求仍可使用原连接。写入或执行动作时如遇通信错误，请先核对当前状态，避免重复执行。

外部 Python 可以只用标准库调用已安装的 EXE。以下示例读取接口表，设备无需上电。

```python
import json
import subprocess

exe = r"C:\工具\CBA03Studio\CBA03Studio.exe"
contract = json.loads(subprocess.check_output([exe, "schema"]))
print(contract["api_version"], list(contract["commands"]))
```

## Studio 原生通信

### 检查和编译开源固件

`CBA03Studio.exe firmware` 查询守护兽 `robot_mc` 的 `CBA03_v4.2.89` 分支，返回完整提交号、硬件版本、固件版本、开发版标记和提交链接。该命令不打开 CAN。编译时使用 PATH 中的 Arm GNU Toolchain，指定上一步的完整提交号和一个尚不存在的 BIN 路径。

```powershell
$info = .\CBA03Studio.exe firmware | ConvertFrom-Json
.\CBA03Studio.exe firmware --build $info.commit --output ".\CBA03-$($info.commit.Substring(0,8)).bin"
```

构建前重新核对分支、硬件、开发版标记、Makefile 和链接脚本。返回的 `sha256` 对应本地 BIN，可用于下方的 upgrade。编译器版本可能影响结果，编译成功不代表已在目标硬件上验证。

### 原生会话

`session --can-id 2 --mode auto-app` 启动图形工作台使用的 JSONL 通信进程，也支持 auto-legacy、boot 和 scan。连接成功后先等 ready、legacyready 或 bootready 事件。标准输入每行发送一条 op，输出可交错出现 sample、frame、progress 等异步事件。串行发送操作并等待 done、error 或 fatal。quit 或关闭输入结束会话。

原生通信每行最多 256 KiB，最多排队 64 条命令。格式损坏、超长或积压超限时，通信进程将停止已接管的控制并结束会话。急停优先于排队命令。

- 参数示例为 `{"op":"read","name":"config.gr"}`，读回值在 value 事件中。watch 接受 names 数组，trace 接受 enabled 布尔值。
- start 与 update 接受 mode 和 values。模式 0 为 MIT（p/v/kp/kd/tau），1 为 CSP（p/rpm/i），2 为 CSV（v/i），3 为力矩（tau），4 为电流（amps）。沿用工作台单位，CSP 位置为度，CSV 速度为 rpm，MIT 位置为 rad。持续控制时须定期发送 pulse，界面通常每 60 ms 一次，超过 300 ms 中止。stop 停当前节点，estop 发送总线急停。
- upgrade 的 path 是应用 BIN 或 HEX 的绝对路径。可用 sha256 传入预期的 64 位十六进制摘要，校验对象是实际写入的应用字节（HEX 的地址空隙补 `0xff`）。只连接目标 CBA03 4.2.89，先停止电机并备份配置。引导模式下无法读取应用的硬件版本，需自行核对。flashed 表示读回校验通过且已请求启动，重新连接后再确认实际版本。
- legacy 的 opcode、a、b、hex 对应旧协议面板的单次指令。完整操作名称和字段可从 schema 的 session 段获取。
