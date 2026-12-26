# Lustage · Ubuntu EtherCAT 主站

现有设备的 SSH 别名为 ec3588，**部署目录**为 `/home/firefly/LUSTER/EtherCAT`。Windows 负责 HDR、标定、混色和人工操作。Ubuntu 收到整段计划后负责逐灯校验、分配站序、创建周期线程、收发 PDO 和检查反馈。工作台与主站同一时刻只需建立一个 SSH 会话，Windows 无需以 250 Hz 发送指令。

**实机验证范围**　ec3588 的 eth0 用于 SSH，eth1 用于 EtherCAT。已完成单灯试亮、双站维护和指定站 SII 写后整链验证。一台样机的 SPI 链路仍有间歇错读，双站同步控制尚未通过实机验收。实际 SYNC0 与光沿偏差需要独立测量。

## 1. 运行和更新

### 现有 ec3588

实机连接前可用 `systemctl is-active lustage-real-eth1.socket` 检查控制监听。确认实机维护会话已断开且只有隔离试验设备连接时，选择“实机 · 控制”，填写 `ec3588` 和 `eth1`。控制服务由 SSH 会话按需启动。监听状态仅表明服务入口可用。成功标志是“灯具与标定”出现真实设备的站序及 UID，且“刷新读数”成功。连接后停留在 PRE-OP，尚未启动 SYNC0 或周期输出。

控制服务在消费首条请求后才开始扫描。若设备检查失败，回复会保留原请求编号和具体错误，日志可用 `sudo journalctl -b -u 'lustage-real-eth1@*.service' -n 30 --no-pager` 查询。旧版本可能只提示 Connection reset by peer。遇到 `SDO read 0x1018:01` 时，先核实当前运行库是否包含 [SOEM 状态同步修正](native/soem_bus.cpp)。确认 AL 状态到达 PRE-OP 后，主站调用 ecx_readstate 刷新每站缓存并复核，再开始 CoE 邮箱访问。不要用重写 SII 或跳过身份检查来规避错误。

Windows 打开工作台，保持“模拟 · Ubuntu”和 `ec3588`，点击“连接主站”。工作台用 OpenSSH 远程启动 `python3 -B server.py --mode sim`，自动建立控制通道并载入三场示例。点击“预装并播放”。正常运行时四站的模拟 WKC 为 12，参与站反馈的 AppliedCycle 比本轮 TargetCycle 小 1，按 U16 回绕。再次打开同一模拟实例会被互斥锁拒绝。

也可关闭工作台后在 Ubuntu 独立执行以下命令。第一条测试请求只取设备列表，读到 EOF 后主站即退出。第二个测试用独立的临时配置，不覆盖界面保存的灯号。

```bash
cd /home/firefly/LUSTER/EtherCAT
printf '%s\n' '{"v":1,"id":1,"op":"hello","data":{}}' | python3 -B code/server.py --mode sim
python3 -B test_code/test_service.py
python3 -B test_code/test_relay.py
python3 -B test_code/test_startup_error.py
python3 -B test_code/test_retry.py
python3 -B test_code/test_chain_session.py
g++ -std=c++17 -Itest_code/mock_sii -Icode/native test_code/test_sii_chain.cpp code/native/soem_sii.cpp -o output/test_sii_chain
./output/test_sii_chain
```

测试覆盖了绑定和重连、重号、错误电流、过期配置、参与组、保持、黑场、继续、禁光优先、自然结束、失联和复位。默认虚拟灯号为 37、480、481、776，RGB 各 300 mA，仅用于计算与流程测试。

[转发测试](../test_code/test_relay.py) 对 real、maintenance 两条路径分别使用临时 Unix 套接字和模拟对端。测试不访问物理接口，不加载原生主站，不需要安装实机服务。它检查分段 UTF-8、大于 64 KiB 的双向传输以及输入结束后仍能收完回复。SSH 转发进程要保留标准输出，只有运行 SOEM 的进程才分离原生诊断与 JSON。通过此测试仍需在现场验证 systemd 权限和硬件。

### 从源码迁移或更新

从仓库根目录执行以下 PowerShell 命令。只部署 `ubuntu_master` 下的主站和测试，仓库顶层的 `code` 是 STM32 工程。同步前结束主站会话，先备份目标机上自主修改过的文件，保留远端 output 下的配置。

```powershell
ssh ec3588 "mkdir -p /home/firefly/LUSTER/EtherCAT/output"
scp -r ubuntu_master/code ubuntu_master/test_code ec3588:/home/firefly/LUSTER/EtherCAT/
```

在 Ubuntu 22.04 ARM64 上使用 Python 3.10 标准库、CMake 3.22、G++ 11 和 SOEM v2.0.1。其他机器需具备 C++17 工具链、CMake ≥ 3.16、Python 3.10 或更新版本、iproute2 和 OpenSSH 服务端。跨机器重新生成 build 目录，避免复用另一平台的缓存和库。无需 pip 安装 SOEM。

若在 Linux 上直接克隆完整仓库，请进入 `ubuntu_master` 目录执行下方步骤。使用上述 SCP 方式的用户先切换到部署目录。首次构建通过 Git 获取 [SOEM v2.0.1](https://github.com/OpenEtherCATsociety/SOEM/tree/49fc34923b973c17700592319159af22157350c9)。已有完整的同版源码时可跳过下载，也可在 CMake 配置时指定 `-DSOEM=/路径/SOEM`。

```bash
# SCP 部署时先运行 cd /home/firefly/LUSTER/EtherCAT
set -e
mkdir -p output
if [ ! -d code/vendor/soem ]; then
    git clone --branch v2.0.1 --depth 1 https://github.com/OpenEtherCATsociety/SOEM.git code/vendor/soem
    test "$(git -C code/vendor/soem rev-parse HEAD)" = 49fc34923b973c17700592319159af22157350c9
fi
cmake -S code/native -B code/build -DCMAKE_BUILD_TYPE=Release
cmake --build code/build --parallel 4
python3 -B test_code/test_service.py
```

构建产物为 `code/build/liblustage.so`。模拟测试可以用普通登录用户完成。更新实机版本还要按第 5 节部署受保护的运行副本，工作目录中的变更不会自动写入该副本。

## 2. 结构与职责

| 文件 | 作用 |
|---|---|
| [server.py](server.py) | 校验网卡、模式和权限，实例互斥，处理 SSH 标准流和请求编号 |
| [relay.py](relay.py) | 将普通登录用户的请求转发到本地受限 Unix 套接字 |
| [session.py](session.py) | 设备扫描结果、UID 绑定、配置读回、场景校验、展开和启动授权 |
| [native_api.py](native_api.py) | ctypes 与 C ABI 之间的类型转换、设备信息和诊断统计 |
| [native/engine.cpp](native/engine.cpp) | C++ 周期线程、虚拟站、播放状态机、DC 相位、失联和禁光 |
| [native/soem_bus.cpp](native/soem_bus.cpp) | 专口、ET1100 身份、CoE、PDO、WKC、DC 和状态转换 |
| [native/soem_sii.cpp](native/soem_sii.cpp) · [sii_codec.py](sii_codec.py) | 分站 EEPROM、ESI 模板校验、差异写入和读回 |
| [directions.tsv](directions.tsv) · [LustageLight.xml](LustageLight.xml) | 与 Windows 匹配的方向和实验版 ESI |
| [deployment/generate_units.py](deployment/generate_units.py) | 为核准的专口生成可审阅的 systemd 配置，脚本本身不会安装 |
| [SOEM v2.0.1](https://github.com/OpenEtherCATsociety/SOEM/tree/49fc34923b973c17700592319159af22157350c9) | 外部依赖，默认目录为 `code/vendor/soem`，见上游 [LICENSE](https://github.com/OpenEtherCATsociety/SOEM/blob/49fc34923b973c17700592319159af22157350c9/LICENSE.md) |
| [../test_code](../test_code/test_service.py) | 独立于运行目录的模拟测试 |

### 身份、电流与显示

- **UID** 是 `0x2006:01…03` 三个 U32 的大写十六进制拼接，共 24 个字符，跟随驱动板。**LampID** 是方向表里的光源编号，也是数码管显示的号码。**station** 是本次总线扫描得到的物理站号，从 1 起。插拔和换序后须重连。
- 在 PRE-OP 选择指定 UID，写入 `0x2001:01` 灯号和 `0x2004` 显示、指示灯、风扇。将模式及六个支路电流暂存到 `0x2005`，有绑定和非零电流时提交 `:08=1`。只有 `:09=1` 且 `0x2003` 六路已应用值与暂存值一致才认可非零档。这里读到的是电流设定值，实际电流需另行测量。
- 写入、读回或绑定落盘失败会作废旧计划。失败回复在顶层附带 `inventory`，其中 `ready=false`，`pending` 列出待重提的 UID，暂时按六路零档处理。保持禁光，在同一连接核对、重提交该站的全部参数，或明确将电流档全部清零。单纯刷新不会认可半写入的参数。刷新超时请先重试刷新，换站、身份或标定版本变化需要重新连接。
- 发生 `0x2005:08` 错误时，查看 SDO abort。参数错误为 `0x06090030`，DAC 设置失败为 `0x06060000`，对应从站故障 7。新版固件的 `0x2002:08=1`，可按 `0x2007:01/02` 查看芯片、传输阶段、应答或字节差异。旧固件版本为 0，主站跳过扩展对象。重提成功后如仍有故障 7，先在同步诊断中执行禁光故障恢复，待结束后刷新读数再预装。恢复过程中进入 OP 并发送全零占空比，控制字依次为 0、2、0。保存配置本身不会启动 OP 或同步。
- 修改主站后需一起部署 Python 和原生库。执行 `python3 -B test_code/test_retry.py` 可离线注入提交失败、读回超时、绑定文件替换失败等情况，检查同会话重试和旧播放令牌失效。
- 按 UID 持久化灯号、数码管开关、指示灯及周期。模拟位置为 `output/bindings-sim.json`，下述受限实机服务使用 `/var/lib/lustage/bindings-real.json`。保存使用临时文件和替换，已保存且暂时离线的设备也占用其灯号。换板前先解除旧绑定。实机每次接入须确认电流。未改写从站 Flash。
- 未绑定用 0 表示，六路电流须全零。允许使用方向表中有覆盖的非零编号，当前最高为 776。外部方向表含 757 个非连续方向，使用时需要和实际灯位清单核对。温度按 0.1 °C 读取，失效返回 null，只供显示。

## 3. Windows ↔ Ubuntu 协议 v1

Windows 的 QProcess 用 `ssh.exe -T` 在管理网络建立会话。应用层用 UTF-8 单行 JSON，单请求含换行不超过 16 MiB。stdin 接收请求，stdout 只给响应，stderr 供排错。无需另开对外 TCP 监听。SSH 主机指纹及账户权限由系统管理。每次会话的请求编号为严格递增正整数，值不需要连续。

```json
{"v":1,"id":1,"op":"hello","data":{}}
{"v":1,"id":2,"op":"status","data":{}}
```

响应使用同一 id，成功时带 `ok=true` 与 `data`，失败时带 `ok=false` 与 `error`。下表给出 data 内容。上位机负责色度、标定和用户确认，主站只校验设备配置和可执行指令，不能仅凭占空比断定混光结果或负载安全。

| op | 输入和返回 |
|---|---|
| hello | 返回 mode、devices、version、protocol=512、cycle_ns=4000000、ready、pending |
| configure | uid、lamp、display、fan、led、period、mode、ma，返回新设备清单和 version |
| refresh | 在 PRE-OP 重新核对身份与配置，读取温度、故障码、计数器 |
| upload | version、active（UID 列表）、bindings、provenance、frames（每场包含 cycles 和 duties），返回 token 和 plan_sha256 |
| play | token、repeat 布尔值，实机还要求 confirm 为 ENABLE。收到应答后仍需观察 status |
| status | 轮询心跳和快照，含 active、mode、error、setup_preop、frame、cycles、wkc、expected、target、tx、last_command、调度和计时统计 |
| hold / black / run | 保持当前场、在同步沿提交全零、继续计时。保持期间可能持续发光 |
| stop | 作废计划并请求禁光，等待 active=false、confirmed=1 并检查错误。停止指令优先于后续继续 |
| reset | 仅停机时执行，控制字按 0 → 2 → 0 复位，保持禁光 |
| sii_read / sii_write | 仅维护会话。hello 返回 stations。多站必传 station，1 表示最靠近主站。读取返回 station、count、hex、sha256 和 chain_sha256。写入要求最近同站备份 backup_sha256、chain_sha256、候选 hex 及 confirm=WRITE SII，成功返回 verified 和 station |

工作台的限时试亮发送 `kind=single`、`repeat=false` 和 100 个 4 ms 周期。主站拒绝对非循环单灯任务发送 hold、black 和 run，以免驻留计数暂停。stop 仍然有效。普通“应用到所选灯”使用循环单灯任务。

控制连接在 PRE-OP 逐项读取 `0x1C00:00…04`，预期 `4,1,2,3,4`。旧版 F407 SSC 的类型值为 `2,1,4,3` 时，SOEM 解析的 SM2 与 SM3 方向相反，应更新 F407 并复核固件。不要调整 SII 补偿字节序，也不要放宽 RxPDO 16 B、TxPDO 4 B 和 WKC 检查。

启动失败时，只有重新核实所有站均处于 PRE-OP 且未发使能，才给出 `setup_preop=true`。运行期结束仍须检查 `confirmed`，该字段要求实际禁光反馈。上次启动失败信息与 SDO 错误分开保存，便于再次排查。对映射不完整的实例应按提示断开再连接，重新扫描从站。

灯具配置中 display、fan 为布尔值，led 取 0/1/2，period 为 2…65535 ms。mode 为 0（RGB）或 1（六色装调）。ma 和 duties 顺序均为 R、G、B、W、A、C。支路电流 0 表示关闭，非零范围 RGB 为 100…1400 mA，W/A/C 为 110…1400 mA。软件允许的范围不等于实物安全范围。RGB 模式后三路必须为 0。上位机整段使用逐灯固定电流，播放只变占空比。

每场驻留 1…21600000 个周期，duties 用十进制灯号字符串作键，恰好覆盖 active 对应灯号。每盏灯取六个 0…65535 的整数，禁用电流的通道不能有非零指令。下例为一盏初始模拟灯驻留 1 s，version 要使用当前 hello 的返回值。

```json
{"version":"从当前会话取得","active":["53494D000000000000000002"],"bindings":{"53494D000000000000000002":[480,0,300,300,300,0,0,0]},"provenance":{"kind":"single"},"frames":[{"cycles":250,"duties":{"480":[13000,4000,10,0,0,0]}}]}
```

单段最多 4096 场，场数乘以全部在线站数不超过 250000，同时满足报文上限。主站按本次站序展开紧凑数组，未参与站始终发控制字 0。重新绑定、刷新、停止、重新预装或会话断开会丢弃旧计划。模拟、控制、维护分别以 sim、real、maintenance 指定，控制与维护共用 physical.lock。

bindings 是逐 UID 的灯号、模式与六个电流值，逐站同读回值核对。provenance.kind 可为 demo（仅模拟）、single（仅一盏）或 hdr。HDR 还携带方向表原始文件摘要 centers、采样结果摘要 targets、标定摘要 calibration、整段增益 gain、等像素选项 equal、动态压缩 compress 和实测验算确认 verified。实机要求方向表与主站文件逐字节一致及 verified 为真。验算由 Windows 负责，主站检查字段与声明。plan_sha256 对绑定、来源和有序帧列表作摘要，用于关联 CSV 和该次播放。循环开关单列。

## 4. 周期算法和故障判据

1. 真实控制扫描核对 SII、CoE 身份、固定映射和 UID。播放前设置 SM2 看门狗 10 ms、DC SYNC0 周期 4 ms、移相 0，持续发送禁光帧，通过 SAFE-OP 进入 OP。随后 16 个周期预热。详细寄存器、上电状态和调试方法见 [原生层说明](native/README.md)。
2. 每站 RxPDO 共 16 B，依次为控制字、目标周期号和六路占空比，均为 U16。TxPDO 共 4 B，为状态字与 AppliedCycle。每次交换核对实际 WKC 和 SOEM 映射期望值，参与站还检查 Ready、SyncOK、故障锁存、Enabled、AppliedValid 和上一目标的 AppliedCycle。
3. 用单调时钟绝对唤醒，以上次 DC 加经过的时间预测当前公共周期 k，发送目标为 (k+1) mod 65536。以 +0.8 ms 为目标相位，稳态每轮修正相位误差的四分之一，限幅 ±100 µs。实机使能时预测相位 ≥2.8 ms 或跳周期会中止，给从站的 3.5 ms 准备截止点留出裕量。4 ms 是设定周期，不代表同步误差。
4. Windows 约每 200 ms 轮询一次。若周期线程超过 2 s 没有管理心跳，会退出输出。控制连接 EOF 也触发停止。正常停机发送控制字 0，核对反馈再退回 PRE-OP。连接异常、禁光确认失败或掉电时，按输出未知处理。软件停止不能替代独立硬件断电。
5. 实机默认尝试 CPU 7、FIFO 50 和锁定当前内存，实际值看 pinned、fifo、locked。调度未成功不会自动阻止运行。诊断统计包含错过窗口、WKC 失败、反馈错误、相位、最大延迟和 P99/P99.9（10 µs 分桶下界）。管理 CSV 为约 5 Hz 的快照。模拟时 DC 按理想步长推进，WKC 和反馈由软件生成，不能据此给出实体灯同步精度或 756 站容量结论。

诊断的 dc_ns 是当前周期采集的 DC 时间，first_target 为计划第一个目标的完整周期号，last_checked 为最近一次通过参与站反馈核对的完整周期号。后两项为 0 表示尚无相应记录。它们不会随 PDO 的低 16 位回绕，可用于核对长时间实验。停机后保留本次统计直至下一次启动或断开。

## 5. 实机部署与验收

**以下为首次安装或升级操作，现有 ec3588 无需重复部署。** 先按 [专口核对与接线](native/README.md) 区分 SSH 管理口和专用 EtherCAT 口，检查 MAC、路由、地址、桥接、对端和链路。不要用原 485 控制 RJ45。主站拒绝默认路由口、可识别的 SSH 回程、带全局 IP 或无载波的接口。选择实机控制即会扫描并改变链上从站状态。

使用 [systemd 套接字激活](https://man7.org/linux/man-pages/man5/systemd.socket.5.html) 和[独立服务身份](https://man7.org/linux/man-pages/man5/systemd.exec.5.html)将网卡能力限定到审阅过的服务进程。工作台仍以普通账号连接，转发到本机套接字。不要把能力直接授予系统 Python 或普通用户可改写的代码。管理员需核对服务及其依赖的来源，确保 /opt 下的运行文件均由 root 管理。

先在 Ubuntu 的同一个 Bash 终端生成并检查配置。下列示例使用用户 firefly，未预设任何物理网口。

```bash
cd /home/firefly/LUSTER/EtherCAT
ip -br link
ip -br address
ip route show default
ip -6 route show default
if [ -n "$SSH_CONNECTION" ]; then ip route get "${SSH_CONNECTION%% *}"; fi
read -r -p '已核实的 EtherCAT 专口名称 ' NIC
python3 code/deployment/generate_units.py --nic "$NIC" --operator firefly
cat "output/units/lustage-real-$NIC.socket" "output/units/lustage-real-$NIC@.service"
```

确认生成成功，核实内容、服务身份和目标目录，关闭所有实机会话再安装。首次仅烧录 STM32 固件且 SII 未知时，请先检查维护入口生成的文件。下面启动两个监听入口，不设置开机自启。

```bash
getent passwd lustage-ec || sudo useradd --system --home-dir /nonexistent --shell /usr/sbin/nologin lustage-ec
sudo install -d -o root -g root -m 0755 /opt/lustage/code /opt/lustage/code/build
sudo install -o root -g root -m 0644 code/*.py code/directions.tsv code/LustageLight.xml /opt/lustage/code/
sudo install -o root -g root -m 0644 code/build/liblustage.so /opt/lustage/code/build/
for mode in real maintenance; do
    name="lustage-$mode-$NIC"
    sudo install -o root -g root -m 0644 "output/units/$name.socket" "output/units/$name@.service" /etc/systemd/system/
done
sudo systemctl daemon-reload
sudo systemctl start "lustage-maintenance-$NIC.socket" "lustage-real-$NIC.socket"
systemctl is-active "lustage-maintenance-$NIC.socket" "lustage-real-$NIC.socket"
```

两个监听入口可共存。新开会话时两个进程共用 `physical.lock`，同一时间仅允许一个会话占用总线。进入维护前先禁光，等退出 OP 再断开控制。维护完毕先断开再连控制。监听启动后无需另开常驻 Python 程序。系统重启后若未启用自启动，需重新启动入口。若只启用了一个入口，另一个模式会提示具体启动命令。

- 混接原厂与已配置的 DPORT V2 时，先在“实机 · 维护”按从主站起的物理站位选择待处理模块。保持供电、站数和线序固定。已匹配的站无须重写。主站会在控制扫描前检查整链身份和邮箱，遇到不匹配的站请先维护。进入扫描后若某站始终处于 INIT，请检查 F407 的 SPI、接线、共地和供电。PDI errors 为累计计数，比较前后增量。控制初始化期间显示 0000 时，先核对 `/var/lib/lustage/bindings-real.json`，完整握手后按 UID 恢复。
- 从站均就绪后可以上传 `provenance={"kind":"sync_test"}`。至少两个 UID，各有有效独立灯号、电流和无故障读回值。仅接收一场 1250 周期、全零占空比，禁止循环，运行中只允许停止和读状态。每次断开重连均需重新提交所用电流档。
- Windows 选择“实机 · 控制”，填写同一个接口名。完整测试顺序为单站断开灯负载、核对身份与温度、改号并观测数码管、核对同步与禁光、受控电流下单色、实测标定、严格模式 HDR、双灯交换站序并测量 SYNC0 和光电信号。不要初次直接挂接运行中的系统。
- 退出时先在工作台禁光并断开。若不再需要监听，可执行 `sudo systemctl stop "lustage-real-$NIC.socket" "lustage-maintenance-$NIC.socket"`。停止监听不能代替关闭已有会话。
- 如需写 EEPROM，仅支持本型号、匹配板级模板、容量 2048 B 的 SII。先核验接线和 PDI，双读另存原始 BIN，核对候选差异。XML 是生成依据。镜像不一致、供电不稳或型号不符时停止。维护风险和读回步骤见 [SII 维护](native/README.md)。STM32 固件需另行通过 SWD 下载。
- 故障时检查 `systemctl list-units 'lustage-*'` 和对应服务实例的 journal、专口载波、独占状态、版本及现场供电。身份不匹配优先核实固件和 SII，不应跳过检查。每次升级后重新验证模拟与隔离单站。
