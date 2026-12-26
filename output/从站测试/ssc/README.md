# 从站 SSC 离线集成测试

在项目根目录执行 `python EtherCAT/output/从站测试/ssc/run.py`。本机用 Python 3.9、MinGW GCC 验证通过。脚本在本目录生成临时程序，每个场景使用独立进程，退出时清理。单场景超时 5 秒，断言失败或者进程挂起均返回非零退出码。

测试从原工程编译 7 个 SSC 源文件，以及 `light_objects.c`、`light_ssc.c`、`light_app.c`。测试通过 ESC 字节寄存器、SM0/SM1 邮箱及 SM2/SM3 过程数据与从站交互。AL 状态转换、CoE 应答、SDO 拒绝码、PDI 事件处理、SYNC0 栈逻辑和应用层提交由这些真实源码执行。ESI 另核对身份、SM、固定 PDO、DC 字段，未进行完整 XSD 验证。

| 场景 | 主要检查 |
| --- | --- |
| mapping、commission | 主站从邮箱读固定映射及设备信息，核对编号边界、UID、辅助功能和电流配置的暂存、校验、提交。 |
| rgb、six、pulse | 由 INIT 经过 PREOP、SAFEOP 进入 OP。禁光等待就绪，发送下一周期数据，在模拟 SYNC0 提交并检查状态、周期号及 6 路占空比。分别覆盖应答模式和脉冲模式。检查 AL 掩码写入保护、屏蔽计数恢复和空 IRQ 防重复处理。 |
| wrap、restore | 连续 101 次提交跨过 16 位周期回卷，故障恢复后重新开灯。 |
| bad-sm、bad-dc、bad-wd、bad-unclocked | 注入 SM2 长度、DC 周期、看门狗配置和 DC 使能错误，核对 PREOP + ERROR 及原因码。 |
| sm-stuck、watchdog、sync-loss | SM2 写不生效需有界退出。注入看门狗过期、SYNC0 丢失，检查禁光和 AL 状态。 |
| miss、exit、late、forbidden、spi-loss | 漏帧、退出 OP、过期周期、HDR 下非 RGB 通道和 DC 读取失败均须停光。 |

`rx`、`tx` 是完整读写过程映像的次数，`commits` 为模拟 PWM 提交次数，包含零亮度配方。通过的负向场景允许最终 AL 状态带 ERROR 位。应用故障停光时，AL 状态也可能仍为 OP。

模拟时钟为 4 ms 周期、零相位，平时在同步沿后约 1 ms 注入 PDO。模拟 ESC 仅覆盖测试用到的寄存器语义。SPI 物理层、真实 ET1100、以太网、SII 烧录、STM32 中断抢占、PWM/DAC 电气行为和光学延迟均未参与测试。测试结果不能用来估计实物同步精度。
