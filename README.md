# CartOS (`PseudoPower/cartos`)

> 面向 ESP32 与嵌入式 Linux 的**卡带式微内核宿主 OS（Cartridge-style Microkernel Host OS）**：用一套与硬件、显示介质和领域完全解耦的 C11 宿主内核、零拷贝数据面与声明式原生控件树 ABI，让重型原生引擎与后台服务驻留宿主共享，让应用以轻量沙箱卡带（`.cart` 字节码）免刷机即插即跑、退出即净。

CartOS 并非替代 FreeRTOS 或 Linux 内核的传统 RTOS，而是运行在其之上的**嵌入式应用运行时与能力总线**：
- **通用内核**：可驱动墨水屏阅读器、OLED/LCD 掌机与桌面终端、音频播放器、传感器仪表盘或树莓派嵌入式一体机；
- **首个官方参考硬件配置**：ESP32-S31（Metalio `470`, 4.7" 墨水屏）与 ESP32-S3（`397`, 3.97" 墨水屏），配合树莓派 / Linux 与 macOS / Linux SDL2 桌面模拟器。

## 核心文档

- 架构与详细设计：[docs/design.md](docs/design.md)
- 宿主核心最小接口骨架：[runtime/include/cart_host.h](runtime/include/cart_host.h)

## 首个参考配置与 PseudoPower 生态复用

CartOS 内核本身零业务依赖；在其首个墨水屏阅读器参考配置中，以**只读依赖**组合既有纯 C11 核心库：

| 仓库 | 定位 | 与 CartOS 的关系 |
|---|---|---|
| [`PseudoPower/inkbook`](https://github.com/PseudoPower/inkbook) | `.ikb` / `.ikc` 格式与 `libikb` | 外部核心依赖（供引擎与书源使用） |
| [`PseudoPower/ibreader`](https://github.com/PseudoPower/ibreader) | 零浮点排版与 `I1/I4/L8` 软光栅引擎 | 封装为 L2 模块 `mod_ibreader`（`reader.v1`） |
| [`PseudoPower/libweread`](https://github.com/PseudoPower/libweread) | 微信读书协议、缓存与 `WRP/WRQ` 同步 | 封装为 L2 模块 `mod_weread`（`weread.v1`） |
| [`PseudoPower/eink-firmware`](https://github.com/PseudoPower/eink-firmware) | 现有板级固件（`470` / `397`） | 保留作线上稳定基线与 BSP 参考 |
| [`PseudoPower/weread-app`](https://github.com/PseudoPower/weread-app) | 现有微信读书客户端与 `rd_source_weread` | 保留作功能对照与业务逻辑参考 |
| **`PseudoPower/cartos`（本仓库）** | **通用卡带式嵌入式宿主 OS、ABI 与首批应用孵化仓** | Phase 0~1 单仓孵化；VM 后续独立建仓，ABI 冻结后拆分应用仓 |

## 规划目录结构

```text
cartos/
├── docs/                   # 架构设计、ADR 与阶段验收文档
├── abi/                    # (Phase 0) 唯一契约源：core / ui_tree / reader / audio IDL 与代码生成
├── runtime/                # L3 通用宿主内核（完全显示/领域无关：Host Core、Handle Table、Event Queue）
│   ├── include/cart_host.h # 宿主核心最小骨架头文件
│   └── runners/            # native（Phase 0）与 rv32vm（Phase 1）执行器适配
├── modules/                # (Phase 0) L2 可插拔原生能力（ui_lvgl / mod_audio / mod_ibreader / mod_weread）
├── ports/                  # (Phase 0) L1 平台外壳（posix_sdl 模拟器 / esp32_470 固件 / 未来 OLED/Linux）
└── apps/                   # (Phase 0) L4 卡带微应用（严格仅依赖 abi/，ABI v1.0 后可独立拆仓）
```

## 当前状态

- **Phase 0 架构设计阶段**：已完成总体架构设计与 `cart_host.h` 最小核心接口定义，详见 [docs/design.md](docs/design.md)。
