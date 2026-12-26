# Lustage · EtherCAT 环境光复现

Windows 工作台解析 HDR 图像，根据标定数据求解每盏灯的各通道占空比。Ubuntu 主站按灯号分配数据，用 4 ms 周期发送 EtherCAT PDO。STM32F407 从站通过 ET1100 接收命令，在 SYNC0 捕获中断中提交已准备的 PWM 波形。

| 部分 | 工程入口 | 主要功能 |
|---|---|---|
| STM32 光源从站 | [code](code/README.md) · [Keil 工程](code/MDK-ARM/code.uvprojx) | SSC、SPI、SYNC0、DAC 电流、六通道调光、温度和编号显示 |
| Ubuntu 主站 | [ubuntu_master/code](ubuntu_master/code/README.md) · [原生层](ubuntu_master/code/native/README.md) | SOEM、CoE、周期控制、同步反馈、SII 维护和模拟设备 |
| Windows 工作台 | [windows_app/code](windows_app/code/README.md) · [启动脚本](windows_app/code/Launch.cmd) | HDR 分区与混色、灯具配置、场景播放、单灯调试和同步诊断 |
| 离线测试 | [从站](output/从站测试/) · [Ubuntu](ubuntu_master/test_code/) · [Windows](output/主站测试/) | 端口故障、协议、配置读回、混光、维护保护及多灯操作 |

## 首次运行

建议先连接模拟主站。模拟链路可验证设备绑定、场景、同步诊断和停止流程，无需物理网卡权限或灯具。

1. 按 [Ubuntu 部署说明](ubuntu_master/code/README.md)准备主站。使用 [SOEM v2.0.1](https://github.com/OpenEtherCATsociety/SOEM/tree/49fc34923b973c17700592319159af22157350c9)，在 Linux 上构建原生库并运行模拟测试。仓库中的 `ubuntu_master/code` 对应部署机上的 `/home/firefly/LUSTER/EtherCAT/code`。仓库顶层的 `code` 是从站固件。
2. 在 Windows 配置 SSH 别名，安装 [Python 依赖](windows_app/code/requirements.txt)，运行 `windows_app/code/Launch.cmd`。选择“模拟 · Ubuntu”，填写 SSH 别名并连接。示例别名为 `ec3588`，远程程序目录在 [transport.py](windows_app/code/transport.py) 中指定。
3. 构建实物从站前，按[固件说明](code/README.md#build)从自行取得的 Beckhoff SSC V5.12 完整包本地导入协议栈，再用 Keil 构建。仓库不含授权 SSC 源包、生成的 SSC 文件、调试探针配置、现场 EEPROM 备份或固件镜像。
4. 实机调试需要独立的 EtherCAT 网口。先确认接线、供电和禁光条件。对未配置的模块，按[维护说明](windows_app/code/maintenance/README.md)选定物理站，保存原件并核对候选，再决定是否写入。已匹配的模块无需重写。

## 三端约定

- 灯号关联 HDR 分区，主站按 STM32 UID 恢复绑定。维护页的物理站序从主站出线口起依次编号，换线后需重连。
- 三端使用相同的 [ESI](code/EtherCAT/Device/LustageLight.xml)。每站的 RxPDO 为 16 B，TxPDO 为 4 B。Windows 与 Ubuntu 的 `directions.tsv` 逐字节一致。修改方向表或 ESI 时请同步维护各端副本。
- [混色算法与标定文件](windows_app/code/imaging/README.md)中的示例用于开发和验算。实机 HDR 播放前需使用对应灯具的实测数据。
- 已完成单灯控制和双站 SII 维护。多灯同步流程已做模拟测试，双灯同步仍待实机验证。比较光学同步精度时需要独立测量实际光沿。
