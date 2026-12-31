# InkOS (`PseudoPower/inkos`)

> 面向墨水屏设备的跨平台**微内核宿主运行时（Slotted Host）**与**通用能力胶水层**：用一套稳定的 C11 宿主内核、零拷贝数据面与声明式原生控件树 ABI，连接 `ibreader` 等领域引擎、后台共享原生服务（音频/协议/存储）与可免刷机热更新的外置微应用（Tiny VM 字节码）。

目标平台覆盖 **ESP32-S31（Metalio 470, 4.7"）**、**ESP32-S3（397, 3.97"）**、**树莓派 / Linux 墨水屏设备** 以及 **macOS / Linux 桌面模拟器（SDL2）**。

## 核心文档

- 架构与详细设计：[docs/design.md](docs/design.md)
- 宿主核心最小接口骨架：[runtime/include/glue_host.h](runtime/include/glue_host.h)

## 在 PseudoPower 生态中的定位

InkOS 不重写底层格式、排版引擎或协议 SDK，而是作为新一代跨平台硬件宿主与多应用运行时，以**只读依赖**组合既有纯 C11 核心库：

| 仓库 | 定位 | 与 InkOS 的关系 |
|---|---|---|
| [`PseudoPower/inkbook`](https://github.com/PseudoPower/inkbook) | `.ikb` / `.ikc` 格式与 `libikb` | 外部核心依赖（供引擎与书源使用） |
| [`PseudoPower/ibreader`](https://github.com/PseudoPower/ibreader) | 零浮点排版与 `I1/I4/L8` 软光栅引擎 | 封装为 L2 模块 `mod_ibreader`（`reader.v1`） |
| [`PseudoPower/libweread`](https://github.com/PseudoPower/libweread) | 微信读书协议、缓存与 `WRP/WRQ` 同步 | 封装为 L2 模块 `mod_weread`（`weread.v1`） |
| [`PseudoPower/eink-firmware`](https://github.com/PseudoPower/eink-firmware) | 现有板级固件（`470` / `397`） | 保留作线上稳定基线与 BSP 参考 |
| [`PseudoPower/weread-app`](https://github.com/PseudoPower/weread-app) | 现有微信读书客户端与 `rd_source_weread` | 保留作功能对照与业务逻辑参考 |
| **`PseudoPower/inkos`（本仓库）** | **新一代微内核宿主、ABI 与首批应用孵化仓** | Phase 0~1 单仓孵化；VM 后续独立建仓，ABI 冻结后拆分 `firmware-apps` |

## 规划目录结构

```text
inkos/
├── docs/                   # 架构设计、ADR 与阶段验收文档
├── abi/                    # (Phase 0) 唯一契约源：core / ui_tree / reader / audio IDL 与代码生成
├── runtime/                # L3 通用胶水内核（Host Core、Handle Table、Event Queue、Runner 抽象）
│   ├── include/glue_host.h # 宿主核心最小骨架头文件
│   └── runners/            # native（Phase 0）与 rv32vm（Phase 1）执行器适配
├── modules/                # (Phase 0) L2 原生能力适配层（ui_lvgl / mod_ibreader / mod_weread / mod_audio）
├── ports/                  # (Phase 0) L1 平台外壳（posix_sdl 模拟器 / esp32_470 固件）
└── apps/                   # (Phase 0) L4 编排微应用（严格仅依赖 abi/，ABI v1.0 后可独立拆仓）
```

## 当前状态

- **Phase 0 架构设计阶段**：已完成总体架构设计与 `glue_host.h` 最小核心接口定义，详见 [docs/design.md](docs/design.md)。
