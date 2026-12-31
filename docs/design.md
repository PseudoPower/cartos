# CartOS 架构与详细设计（v0.2 Draft）

> **定位**：面向 ESP32 与嵌入式 Linux 的**卡带式微内核宿主 OS（Cartridge-style Microkernel Host OS）**——提供与硬件、显示介质、业务领域完全解耦的 C11 宿主内核（`cart_host`）、共享原生能力总线、零拷贝数据面与声明式原生控件树 ABI，使应用以轻量沙箱卡带（`.cart` 字节码）形态在资源受限设备上免刷机运行、共享重引擎且绝不崩主机。
>
> 本文档定义 CartOS 的通用分层架构、核心内核机制（`cart_host`）、多应用资源共享与生命周期、首批服务契约草案（以墨水屏阅读器 + 后台音频作为首个参考产品配置）、Tiny VM 演进路线及分阶段验收标准。
>
> **修订说明（v0.2）**：已吸收 [第一轮宿主接口评审（2026-12-31-review-r1）](2026-12-31-review-r1.md) 的全部 6 项 P1/P2 意见，重点收紧了异步资源所有权转移、启动状态机、单调时钟截止时间与异步加载、来源服务合并键、异步完成槽预留及启动参数深拷贝/Blob 读取契约。

---

## 目录

1. [定位、目标与首个参考产品画像](#1-定位目标与首个参考产品画像)
2. [核心架构原则](#2-核心架构原则)
3. [四层「卡带式微内核宿主」总览](#3-四层卡带式微内核宿主总览)
4. [通用宿主内核设计（`cart_host`）](#4-通用宿主内核设计cart_host)
5. [多卡带共享引擎与生命周期（ESP32 与 Linux 同构）](#5-多卡带共享引擎与生命周期esp32-与-linux-同构)
6. [首批核心 Service 契约草案（ABI v0.1）](#6-首批核心-service-契约草案abi-v01)
7. [执行载体与 Tiny VM 演进设计](#7-执行载体与-tiny-vm-演进设计)
8. [仓库拓扑、代码边界与分阶段路线图](#8-仓库拓扑代码边界与分阶段路线图)
9. [待收敛开放问题](#9-待收敛开放问题)

---

## 1. 定位、目标与首个参考产品画像

### 1.1 什么是 CartOS

传统 MCU 嵌入式系统通常直接把驱动、UI 界面和所有应用逻辑静态焊死在同一份固件里；而桌面/Linux 的“每个应用自带全套依赖进程”在 ESP32 这类 Flash 和 RAM 紧凑的 MCU 上又完全行不通。

**CartOS 采用「主机 + 卡带（Console + Cartridge）」隐喻**，运行在 ESP-IDF（FreeRTOS）或 Linux/POSIX 之上：

- **主机底座（Host Firmware）**：固件里只编译一份稳定、高性能的共享原生能力——`cart_host` 内核、UI 控件后端（如 LVGL）、领域引擎（如排版渲染引擎 `ibreader`、音频解码引擎、传感器/网络服务）以及极小沙箱 VM 解释器。
- **卡带应用（`.cart` 微应用）**：业务编排与界面状态机被编译成几十 KB 的跨架构字节码文件存放在 SD 卡 / Flash 文件系统中，像游戏卡带一样按需插拔加载、退出即一键清空资源，**不重编译固件、不泄漏内存、崩溃只退回桌面不重启整机**。

CartOS 内核本身**不绑定任何显示介质或业务领域**：今天它可以驱动 4.7" 墨水屏阅读器，明天可以驱动 OLED/LCD 掌机、桌面信息屏、便携音乐播放器或树莓派工业/智能终端。

### 1.2 首个官方参考硬件与生态底座

CartOS 的首个落地验证目标直接对接 `PseudoPower` 现有五仓沉淀的硬件与纯 C11 核心库：

| 仓库 / 硬件 | 现有核心职责 | 在 CartOS 首个参考配置中的角色 |
|---|---|---|
| `PseudoPower/inkbook` | `.ikb` / `.ikc` 二进制电子书容器（`libikb`） | 外部只读核心依赖 |
| `PseudoPower/ibreader` | 零浮点 CJK 混排、原生 `I1/I4/L8` 软光栅（`< 512 B` 栈预算） | 封装为 L2 模块 `mod_ibreader`（`reader.v1`） |
| `PseudoPower/libweread` | 微信读书协议、流式清洗、离线缓存与 `WRP/WRQ` 同步（`wr_hal_t`） | 封装为 L2 模块 `mod_weread`（`weread.v1`） |
| `PseudoPower/weread-app` | 现有微信读书客户端与 `rd_source_weread` | 保留作功能对照基线 |
| `PseudoPower/eink-firmware` | 现有板级固件（`470` / `397` / `397-lite`） | 保留作线上稳定版本与 BSP 参考 |

**首批目标运行平台**：

| 平台 | 架构 / OS | 关键硬件与资源特征 |
|---|---|---|
| **Metalio E-Ink4-Plus (`470`)** | ESP32-S31（RISC-V） / ESP-IDF 6.1 | 16 MB Flash（单 OTA 槽约 4.375 MiB）、Octal PSRAM @ 200 MHz、4.7" 并口屏 ED047TC2（物理 1216×684 / 竖屏逻辑 680×1212）、EPDiy + TPS65185、FT6336U 触控、冷暖前光、TCA9555 实体键、震动马达、I2S 音频、SDMMC 4-bit |
| **Metalio E-Ink 4 (`397` / `397-lite`)** | ESP32-S3（Xtensa） / ESP-IDF 5.x | 3.97" SPI 墨水屏、资源较 `470` 更紧凑 |
| **未来通用嵌入式板卡** | ESP32-S3/S31/P4 / ARM Linux | SPI/RGB LCD、OLED、旋钮/实体键、传感器、音频设备（复用同一 `cart_host` 内核，仅换 L1 BSP 与 L2 模块） |
| **桌面开发模拟器** | macOS / Linux | LVGL SDL2 窗口（可配置任意分辨率与像素格式）+ 无头自动化录制回放测试 |

### 1.3 为什么不继续走“原生 ELF 插件”路线

`eink-firmware` 已有面向 SD 卡的原生 ELF App 机制，但原生机器码路线存在三个根本限制：
1. **不跨芯片架构**：ESP32-S3（Xtensa）、ESP32-S31（RISC-V）、树莓派（ARM）、macOS（arm64）必须分别编译与分发；
2. **无内存沙箱与超时隔离**：插件野指针或死循环直接带崩整机（Guru Meditation / Task Watchdog 重启）；
3. **紧耦合固件内部符号**：固件升级或 LVGL 内部变更容易导致旧 ELF 二进制失效。

### 1.4 设计目标（Goals）

1. **通用宿主内核**：`cart_host` 零显示/零领域耦合，仅负责能力总线、代际句柄、事件调度、预算切片与卡带生命周期；可自由装配任意引擎和 UI 后端。
2. **统一视觉与设备质感**：不向卡带下放像素级画框原语，而是由宿主提供原生控件树 ABI，让所有卡带天然共享一致的交互手感、主题、触控热区、震动与显示刷新策略。
3. **MCU 多应用共享重引擎与 VM**：固件只存一份 `LVGL`、`ibreader`、`mp3` 与 Tiny VM 解释器；多款应用（如 `weread.cart`、`inkbook.cart`、`music.cart`）以极小字节码放 SD 卡，RAM 按单前台槽位复用，切应用零泄漏。
4. **确定性防卡机**：主循环由宿主掌握，高频物理/媒体流拦截在 Native 层，事件队列支持合并覆盖，可中断执行器受指令预算与单调时钟截止时间双重约束，慢速镜像加载移出主循环。
5. **平滑演进**：先用纯 Native Runner + 可控模拟 Runner 验证完整 ABI 与故障恢复骨架（Phase 0），再零业务改动接入极小 RV32IM VM（Phase 1）。

### 1.5 显式非目标（Non-Goals）

- **不替代底层 RTOS / Linux 内核**：不自行实现进程调度、TCP/IP 协议栈或底层驱动框架，直接站在 ESP-IDF / POSIX 之上。
- **不在 MCU 上实现原生 `.so` 动态链接器**：ESP32 上原生驱动、UI 后端、领域引擎全部编译期静态链接 + 启动时注册。
- **不在 VM 中跑重计算**：排版、软光栅、图片解码、压缩/加解密、音频解码、TLS 握手全部留在宿主 Native 侧。
- **不做多窗口或并发多前台 VM**：同一时刻只运行 1 个前台卡带，避免多 VM 内存叠加与跨沙箱 IPC 复杂度。

---

## 2. 核心架构原则

### 原则 A：逻辑边界（接口契约）与交付形态（静态 / `.so` / 字节码）分离

模块化依赖稳定的 C 接口契约，而不等价于把一切拆成 `.so`：

| 边界类型 | 跨越的层级 | 粘合机制 | ESP32 交付形态 | Linux / macOS 交付形态 |
|---|---|---|---|---|
| **宿主内部边界** | Host ↔ BSP/HAL、UI 后端、领域引擎、后台服务 | C11 vtable + `cart_register_service()` | **编译期静态链接**（单固件、零开销） | 静态链接，或按需通过 `dlopen` 调 `cartos_module_init()` |
| **宿主 ↔ 卡带边界** | Host Core ↔ 外置微应用 | 固定 7 个核心原语 + IDL 生成强类型桩 | **运行时动态加载 `.cart` 字节码** | **完全同一份 `.cart` 字节码** |

### 原则 B：控制面（VM）与数据面（零拷贝直通）彻底分离

VM 绝不站在大块数据流（帧缓冲、位图、章节正文、音频 PCM）的传输路径上：
- **控制面走 VM**：应用状态机、页面路由、语义事件、几十到几百字节的 UI Patch 与服务调用指令。
- **数据面留宿主**：渲染引擎产出的位图/帧缓冲留在宿主 RAM/PSRAM，通过带代际校验的整型句柄 `SurfaceHandle` 标识；超 64 B 的只读响应数据留在宿主 `CART_TYPE_BLOB` 句柄中，由卡带经 `blob_read()` 分块读取。

### 原则 C：宿主握主循环、管引擎、管硬件；VM 只是被动引擎

所有 L2 引擎（`ui_lvgl`、`mod_ibreader`、`mod_audio`、未来传感器/BLE/游戏引擎）均注册在 **Host Capability Bus** 上，与 `cart_runner_t` 平级，而非隶属于某个 VM 实例：
- 宿主可绕过卡带直接响应系统级事件（物理音量键控音频、低电量弹窗、锁屏休眠）；
- 弹出旧卡带或强杀失控 VM 时，系统级后台服务（如 MP3 播放）不受影响；
- 无论底层是 ESP-IDF FreeRTOS 任务还是桌面 SDL2 主循环，均由宿主周期调用非阻塞的 `cart_host_pump()` 驱动。

### 原则 D：硬件特性折叠为语义提示

- **通用系统外设**（内存池、文件系统、网络/TLS、KV/NVS、时钟、随机数）：采用 C vtable 依赖注入（如 `libweread` 的 `wr_hal_t` 模式），注入对应 L2 模块。
- **显示与交互专有外设**（如 EPDiy 波形 LUT、局部/全局刷新、`EpdContentPolicy`、OLED 省电、震动马达）：封装在 UI 后端与板级 BSP 之间。内核只传递显示无关的 `cart_refresh_hint_t`（`AUTO / FAST / QUALITY / FULL`），由具体显示后端翻译为对应硬件行为。

### 原则 E：双模编译（Phase 0 Native → Phase 1 Tiny VM）

卡带源码从第一天起严禁 `#include` 任何宿主/LVGL/引擎私有头文件，只能调用 `abi/` 生成的客户端桩函数。借助 `cart_runner_t` 抽象：
- **Phase 0**：`native_runner` 在同进程直接执行 C 版卡带验证业务闭环，配合可中断的 `mock_runner` 验证预算耗尽与超时恢复；
- **Phase 1**：同一份 C 源码切换目标编成 RV32IM `.cart`，宿主切到 `rv32vm_runner`，业务代码与宿主内核零重写。

---

## 3. 四层「卡带式微内核宿主」总览

```text
┌─────────────────────────────────────────────────────────────────────────────┐
│ L4  卡带应用层（Phase 0: Native App / Phase 1: RV32IM .cart on SD/Flash）    │
│     - launcher / inkbook_reader / weread / music / 未来 dashboard, tools     │
│     - 共享 Guest 静态库：apps/sdk（声明式 UI 构建器 + 领域共享组件库）        │
│     - 仅通过 abi/ 生成接口与宿主交互，零硬件/LVGL/引擎内部依赖                  │
└────────────────────────────────────▲────────────────────────────────────────┘
                                     │ 固定核心原语（svc_bind / svc_call / svc_start /
                                     │ handle_drop / blob_read / launch_app / log / yield）
┌────────────────────────────────────▼────────────────────────────────────────┐
│ L3  CartOS 通用宿主内核（runtime/cart_host：显示无关、领域无关的“主板”）       │
│     - Service Registry  : 按 (name, version) 路由到 L2 原生能力模块            │
│     - Handle Table      : gen16|slot16 代际校验 + APP/SYSTEM 两级生命周期      │
│     - Async Slot Table  : 预留异步完成槽 + 资源所有权移交 + 原子句柄绑定        │
│     - Event Queue       : 线程安全 + 四元组 Coalescing + target_app_gen 过滤   │
│     - Lifecycle FSM     : PAUSING -> LOADING -> STARTING -> RUNNING           │
│     - Runner Adapter    : 可插拔执行器（支持指令预算 + 单调时钟 deadline_us）  │
└───────────▲────────────────────────▲────────────────────────▲───────────────┘
            │ cart_register_service()│ （MCU 静态注册 / Linux 可选 dlopen）
┌───────────┴──────────┐ ┌───────────┴──────────┐ ┌───────────┴───────────────┐
│ L2a  UI 后端模块      │ │ L2b  领域渲染/计算引擎│ │ L2c  系统与后台共享服务    │
│  modules/ui_lvgl     │ │  modules/mod_ibreader│ │  modules/mod_audio (MP3)  │
│  实现 "ui.tree" v1   │ │  实现 "reader" v1    │ │  modules/mod_weread       │
│  - Retained 控件树   │ │  - 包装 ibreader     │ │  未来: net/fs/kv/sensor   │
│  - 虚拟化 ListView   │ │  - 产出 Surface 移交 │ │  - 后台 Worker 异步执行    │
│  - 映射 refresh_hint │ │  - 未来: pdf/comic   │ │  - SYSTEM 服务跨卡带存活   │
└───────────▲──────────┘ └───────────▲──────────┘ └───────────▲───────────────┘
            │ 依赖注入平台 HAL vtable │                         │
┌───────────┴────────────────────────┴────────────────────────┴───────────────┐
│ L1  平台与板级适配层（ports/）                                                │
│     - ports/esp32_470 : ESP32-S31 BSP（EPDiy、FT6336U、TCA9555、SDMMC、I2S）  │
│     - ports/posix_sdl : macOS/Linux POSIX HAL + LVGL SDL2 仿真               │
│     - 未来：ports/esp32_397、OLED/LCD 板卡、树莓派 Linux 终端                 │
└─────────────────────────────────────────────────────────────────────────────┘
```

### 3.1 装配根（Composition Root）示例

不同硬件产品只需编写极薄的 `main()` 装配根，选择所需的 L1 BSP 与 L2 能力插槽：

- **ESP32-S31 (`470`) 墨水屏固件入口**：
  1. 初始化板级外设（PSRAM 池、SDMMC、Wi-Fi/SNTP、NVS、EPDiy + FT6336U + 马达 + 实体键、I2S 音频）；
  2. 创建 `cart_host_t`（配置 Runner、非阻塞 `cart_app_loader_t`——其中 `fallback_app_id = "launcher"` 优先内置于 Flash XIP 实现毫秒级零 I/O 回落）；
  3. 静态注册 L2 服务：`mod_ui_lvgl_register`、`mod_ibreader_register`、`mod_audio_register`、`mod_weread_register`；
  4. 调用 `cart_host_request_switch(host, "launcher", NULL, 0)`；
  5. 在 LVGL 主任务循环中周期调用 `cart_host_pump(host, 50000, 4000)`，若 `ui_dirty` 则触发 UI 刷新。

- **未来 OLED 桌面终端 / 传感器设备入口**：
  - 保留完全相同的 `cart_host` 内核，只需把 L2 插槽换成 `mod_ui_lvgl(oled_bsp)` + `mod_sensor` + `mod_audio`，即可加载对应 `.cart` 卡带应用。

- **macOS / Linux 模拟器入口**：
  1. 初始化 POSIX HAL 与 LVGL SDL2 窗口；
  2. 注册完全相同的 L2 模块（或通过 `--module ./libmod_foo.so` 动态加载）；
  3. 支持整机多卡带模式（`--launcher`）或单应用独立进程模式（`--app weread`）。

---

## 4. 通用宿主内核设计（`cart_host`）

完整 C11 接口骨架见 [`runtime/include/cart_host.h`](../runtime/include/cart_host.h)。以下逐一给出内核状态机、时序约束与防竞态不变量。

### 4.1 显式卡带生命周期状态机（解决启动顺序与队列占满问题）

`CART_EV_APP_START` 与 `CART_EV_APP_PAUSE` **不再压入普通 FIFO 事件队列**，而是由宿主内核的显式状态机直接合成与驱动，确保：
1. 新卡带**永远先完整处理 `CART_EV_APP_START`（直到返回 `CART_STEP_WAITING`）**，随后才开始消费保留的系统事件或已就绪异步结果；
2. 即使通用 FIFO 队列容量仅为 1 且已被保留系统通知占满，新卡带依然能 100% 收到 `CART_EV_APP_START`；
3. 切卡带卸载旧应用时无条件清除旧执行器的续跑切片状态。

```text
               request_switch / fallback
  ┌──────────────────────────────────────────────────────┐
  ▼                                                      │
[IDLE] ──(有 pending_switch)──> [LOADING] ──(LOAD_READY)─┼─> [STARTING]
  ▲                               │ (LOAD_ERROR)         │       │ (BUDGET_HIT)
  │                               ▼                      │       ▼
  │                         回落 fallback                │  [STARTING_SLICE]
  │                       (fallback 失败 -> HALTED)      │       │ (WAITING)
  │                                                      │       ▼
  └── [PAUSING / PAUSING_SLICE] <──(检测到 pending_switch)─── [RUNNING]
                                                                 │▲ (BUDGET_HIT / WAITING)
                                                                 ▼│
                                                           [RUNNING_SLICE]
```

#### 非阻塞 `cart_host_pump(host, insn_budget, max_time_us)` 执行规则

每拍起始记录 `start_us = now_us()`，计算单拍截止时间 `deadline_us = (max_time_us > 0) ? (start_us + max_time_us) : 0`：

1. **状态分流（单一优先级链）**：
   - **`CART_APP_HALTED`**：兜底 Launcher 自身加载失败或连续故障，不空转，返回 `{ fault_halted = true }` 交由板级 BSP 展示原生恢复界面。
   - **`CART_APP_PAUSING` / `CART_APP_PAUSING_SLICE`**：驱动旧卡带处理合成的 `CART_EV_APP_PAUSE`（传入 `min(insn_budget, remaining_pause_insns)` 与 `min(deadline_us, pause_deadline_us)`）。一旦返回 `WAITING` / `EXITED` / `FAULT`，或耗尽 `pause_budget_insns` / `pause_wall_timeout_ms`，立即执行卸载清理（5.2 节）并转入 `CART_APP_LOADING`。
   - **`CART_APP_LOADING`**：非阻塞调用 `loader.poll_load()`：
     - `CART_LOAD_PENDING`：立即返回 `{ waiting_load = true, needs_more = false }`，绝不阻塞主循环或空转 CPU；后台 I/O Worker 完成后通过 `sys.wake_host_fn()` 唤醒宿主。
     - `CART_LOAD_READY`：调用 `runner.load(image, len)`，若成功则递增 `app_gen++` 并转入 `CART_APP_STARTING`（同步置 `needs_more = true`）；若失败则 `release_load` 并切入兜底回落逻辑。
     - `CART_LOAD_ERROR`：释放加载态并切入兜底回落逻辑（若正在加载的本身就是 `fallback_app_id`，则转入 `CART_APP_HALTED`）。
   - **`CART_APP_STARTING` / `CART_APP_STARTING_SLICE`**：
     - 首次进入 `STARTING` 时，宿主直接从自有 `active_launch_args` 缓冲合成 `CART_EV_APP_START`（绝不占 FIFO 队列），记下 `event_start_us = now_us()` 并调用 `runner.step(..., &start_ev, insn_budget, deadline_us)`；
     - 若返回 `BUDGET_HIT`，转入 `STARTING_SLICE` 并检查事件超时；下一拍传 `ev = NULL` 续跑；
     - 仅当返回 `WAITING` 时才转入 `CART_APP_RUNNING`。
   - **`CART_APP_RUNNING_SLICE`**：
     - 先检查是否有 `pending_switch`？为保证行为确定性，若用户/系统发起了新切换，可直接中止旧切片进入 `PAUSING`（或完成本事件）；否则传 `ev = NULL` 续跑上次被预算打断的事件。
   - **`CART_APP_RUNNING`**：
     - 首先检查是否有 `pending_switch`：若有，转入 `PAUSING`；
     - 其次优先派发 **预留异步槽中 `READY` 的完成事件**（或与普通 FIFO 队列公平轮询，但即使 FIFO 满载也保证已受理异步完成必定送达）；
     - 否则从通用 FIFO 队列弹出队首事件并执行 `runner.step(..., &ev, insn_budget, deadline_us)`。
2. **`needs_more` 精确判定**：
   - 仅当存在**立即可推进的工作**时置 `true`：`pending_switch` 存在、处于 `PAUSING*` / `STARTING*` / `RUNNING_SLICE`、异步完成表有 `READY` 槽，或 FIFO 事件队列非空。处于 `CART_APP_LOADING` 等待后台 I/O 时 `needs_more = false`、`waiting_load = true`。

### 4.2 双预算时间约束与端到端回落时限（SLA）

为了同时保证**单拍不卡 UI** 和 **故障在可控墙钟时间内回落桌面**，内核显式区分三个时间尺度：

| 参数 | 含义 | 推荐默认值 | 约束对象 |
|---|---|---|---|
| `max_time_us`（`pump` 入参） | 单拍墙钟上限，换算为单调时钟 `deadline_us` 传给 `runner.step()` | `4000 us`（4 ms） | 可中断 Runner（RV32IM VM / Mock Runner）每若干条指令及每次 Host 调用前后检查 `now_us() >= deadline_us`，超时即返回 `BUDGET_HIT` |
| `event_wall_timeout_ms` | **单事件墙钟上限**：从某事件首次派发到返回 `WAITING` 的墙钟跨度 | `300 ms` | 无论宿主以 60 Hz（16 ms）还是 30 Hz（33 ms）泵送，墙钟满 `300 ms` 立即判定故障强杀 |
| `event_exec_timeout_ms` | **可选累计执行时间上限**（CPU 时间） | `100 ms`（`0` 禁用） | 与 `event_wall_timeout_ms` 取先触发者，防止高帧率轮询下持续吃满 CPU |
| `pause_wall_timeout_ms` / `pause_budget_insns` | 切卡带前 `CART_EV_APP_PAUSE` 的墙钟与指令双上限 | `30 ms` / `20000` 条 | 防止旧卡带在保存状态阶段拖慢切应用或故障恢复 |

- **端到端故障回落 SLA 拆分（目标 `< 500 ms`）**：
  - 故障触发最坏耗时：`event_wall_timeout_ms (300 ms)` + 单次宿主调度间隔（`≤ 16 ms`）；
  - 卸载清理与句柄回收：`< 5 ms`；
  - 加载 `fallback_app_id`（`"launcher"` 推荐常驻 Flash XIP / RAM 缓存，避免慢 SD 卡 I/O 抖动）并完成首帧 `START`：`< 50 ms`；
  - 总计端到端墙钟恢复时间 `< 380 ms`，为系统调度留足 `> 120 ms` 余量。
- **Phase 0 Native Runner 诚实边界**：进程内直接运行的原生 C 回调无法被外部抢占，因此约定原生 C 卡带必须主动快速返回（重活全部下沉异步 Worker）；**单拍 `deadline_us` 截断、预算耗尽续跑与墙钟超时回落逻辑在 Phase 0 通过可中断的 Mock Runner + 可控模拟时钟全覆盖回归测试**。

### 4.3 异步并发模型：预留完成槽 + 原子所有权移交（解决 TOCTOU 与满队丢包）

内核维护一张独立于通用 FIFO 事件队列的 **异步请求/完成表（`async_table_cap`，默认 16~32 槽）**，彻底消除两类竞态：

#### 1. 预留槽机制（保证已受理请求必有终态）
- Guest 调用 `svc_start(svc_id, op, req) -> out_req_id` 时，宿主**先**在异步表中抢占一个 `FREE` 槽（记录 `req_id`、`app_gen`、`source_svc_id`、`state = INFLIGHT`）。若无空槽，**同步返回 `CART_ERR_BUSY`**，绝不调用 `service->call_async`。
- 若 `service->call_async` 同步返回错误，宿主立刻释放该槽位；调用方约定不再触发 `cart_complete_async`。
- Worker 完成时调用 `cart_complete_async()` 直接写入对应的预留槽（`state = READY`），**完全不经过通用 FIFO 事件队列**，因此哪怕普通事件队列已被按键填满，已受理请求也 100% 送达。
- 若存在 Bug 的 Worker 对同一 `(app_gen, req_id)` 重复调用 `cart_complete_async`，第二次因槽位不再是 `INFLIGHT` 直接被拒绝返回 `CART_ERR_STALE`，确保每个已受理请求在同一代际内**恰好交付一次终态**。

#### 2. 资源所有权移交与原子句柄绑定（根除旧渲染缓冲占用新卡带句柄）
- **铁律**：后台 Worker 线程**严禁**直接调用 `cart_handle_create(..., CART_SCOPE_APP, ...)`；`CART_SCOPE_APP` 句柄仅允许在宿主主循环线程创建。
- Worker 渲染完成（例如 `ibreader` 产出像素缓冲 `cart_surface_desc_t`）后，填写 `cart_async_resource_t { type_id, ptr, dtor, dtor_ctx }`，通过 `cart_complete_async(...)` 将 `ptr` 的所有权**无条件移交给宿主**：

| 场景 | 宿主处理动作 | `dtor(ptr, dtor_ctx)` 调用次数 |
|---|---|---|
| 正常送达：`status == CART_OK` 且 `app_gen` 匹配且句柄表有空位 | 主循环在 `cart_host_pump` 串行核对 `app_gen`、创建 `CART_SCOPE_APP` 句柄并填入 `ev.handle` 交付卡带 | 移交句柄持有，未来 `handle_drop` 或切卡带时调用 **1 次** |
| Worker 完成时已切卡带 / 取消 / 重复调用 | `cart_complete_async` 在释放宿主锁之后立即调用 `dtor`，返回 `CART_ERR_STALE` | **1 次** |
| Worker 完成时传入非 OK 状态或 `payload_len > 64` | 锁外立即调用 `dtor`；若槽位合法且仍属当前代际，以对应错误码（或 `CART_ERR_OVERFLOW`）交付终态（`ev.handle = INVALID`） | **1 次** |
| 已入 `READY` 槽，但主循环交付前发生了切卡带 | 宿主卸载旧卡带时遍历异步表，提取未物化资源并在锁外调用 `dtor` 后回收槽位 | **1 次** |
| 主循环物化时句柄表已满 | 立即调用 `dtor`，以 `CART_ERR_NOMEM`、`ev.handle = INVALID` 交付终态 | **1 次** |

每条路径都严格保证资源释放**恰好一次**、无锁反转、无 TOCTOU 竞态。

### 4.4 事件队列合并规则与跨线程代际过滤

- **四元组 Coalescing 合并键**：当 `ev.coalesce_key != 0` 时，合并匹配条件严格为：
  `(type, source_svc_id, target_app_gen, coalesce_key)`
  因此音频服务（`source_svc_id = 2, key = 1`）与传感器服务（`source_svc_id = 3, key = 1`）永远不会互相覆盖；当 `coalesce_key == 0` 时严格 FIFO，永不合并。
- **跨线程通知归属区分（`target_app_gen`）**：
  - `target_app_gen == CART_APP_GEN_SYSTEM (0)`：系统级通知（如音频切歌、低电量），跨卡带切换保留，并在新卡带完成 `CART_EV_APP_START` 之后投递；
  - `target_app_gen != 0`：应用专属跨线程通知，若投递时 `target_app_gen != current_app_gen`，`cart_post_event` 立即丢弃并返回 `CART_ERR_STALE`；切换卸载旧卡带时，队列中所有非 0 的旧应用事件一并清空。

### 4.5 固定核心原语、启动参数所有权与大载荷读取约定

Host Core 面向执行器固定仅暴露 7 个核心原语（`cart_guest_ops_t`），永不随业务膨胀：

| 原语 | 职责与契约 |
|---|---|
| `svc_bind(name, min_ver) -> svc_id` | 启动时按接口名与主版本探测宿主能力，支持缺模块优雅降级 |
| `svc_call(svc_id, op, req, resp)` | 同步轻调用（提交 UI Patch、查询本地状态、读取元数据） |
| `svc_start(svc_id, op, req) -> req_id` | 预留异步槽并投递后台任务；满槽同步返回 `CART_ERR_BUSY` |
| `handle_drop(h)` | 主动归还宿主大对象句柄（如翻页后释放旧页 Surface 或已读完的 Blob） |
| `blob_read(blob, offset, dst, *io_len, *total)` | 分块安全读取宿主 `CART_TYPE_BLOB` 句柄（支持远超 64 B 的目录/响应载荷） |
| `launch_app(app_id, args, args_len)` | 请求切换前台卡带（接受前深拷贝参数，延迟安全执行） |
| `log_msg(level, msg)` | 诊断日志（受宿主限流） |

#### 延迟启动参数所有权与长度边界（v0.2 明确约定）
- `cart_host_request_switch(host, app_id, args, args_len)` 在**返回调用方之前**，立即校验 `strlen(app_id) < CART_APP_ID_MAX (32)` 与 `args_len <= CART_LAUNCH_ARGS_MAX (64)`，并将 `app_id` 与 `args[0..args_len]` **深拷贝到宿主自有缓冲区**。调用方（或即将被清零的旧沙箱）返回后可立即覆写或释放原缓冲，新卡带在 `CART_EV_APP_START` 中始终读到完整原值。
- 当 `args_len > CART_LAUNCH_ARGS_MAX` 或 `app_id` 超长时，**同步拒绝并返回 `CART_ERR_OVERFLOW`**，不修改当前或待切换状态。
- 对于业务服务返回的大载荷（`> 64 B`，如章节目录、长文本、书架快照），统一封装为 `CART_TYPE_BLOB`（`cart_blob_desc_t`）经 `ev.handle` 交付并置 `CART_EV_FLAG_PAYLOAD_BLOB` 标记，Guest 通过 `blob_read()` 按块拷贝进沙箱并调用 `handle_drop()` 释放（未释放的由切卡带自动回收）。

---

## 5. 多卡带共享引擎与生命周期（ESP32 与 Linux 同构）

### 5.1 ESP32 共享模型与资源预算

在资源受限 MCU（以 ESP32-S31 `470` 为例）上，CartOS 通过「单前台槽位 + 后台常驻服务」实现极致共享：

- **Flash 共享**：`cart_host`、`RV32IM 解释器 (~10–15 KB)`、`LVGL + ui_lvgl`、`mod_audio`、以及板卡所需领域引擎（如 `ibreader + libikb`、`libweread`）在固件中**仅保留一份**；SD 卡新增任意 `.cart` 应用几乎不增 Flash 占用。
- **RAM 零叠加**：同一时刻仅运行 1 个前台卡带，复用同一块固定沙箱内存：

| 内存区域（ESP32-S31 `470` 参考估算） | 归属与生命周期 | 预估占用 | 说明 |
|---|---|---|---|
| **VM 前台卡带沙箱（PSRAM）** | 单槽复用，切卡带 `memset(0)` | `128 – 256 KB` | 仅放状态机、局部栈与小数据；大对象严禁入沙箱 |
| **Host Core（句柄表 + 异步表 + 事件队列）** | 宿主常驻（Internal RAM / PSRAM） | `< 20 KB` | 256 句柄槽 + 16~32 异步槽 + 64 槽事件队列（每槽 92 B） |
| **活跃引擎池（如 `ibreader`）** | `CART_SCOPE_APP`，切离自动释放 | 按当前任务动态分配 | 例：680×1212 `I4` 单页 `~402 KB`；`I1` 约 `~101 KB` |
| **UI 控件树与帧缓冲** | 宿主常驻，切卡带仅清根画布 | 依板卡分辨率而定 | 统一管理局部脏区与显示驱动策略 |
| **后台共享服务（如 `mod_audio`）** | `CART_SCOPE_SYSTEM`，切卡带存活 | `~32 – 64 KB` | 仅在后台播音激活时分配解码与 DMA 缓冲 |

### 5.2 延迟安全切卡带完整时序

```text
卡带或宿主调用 cart_host_request_switch("weread", args, args_len)
   │
   └─> 1. 立即校验长度 (app_id < 32, args_len <= 64)；超限返回 CART_ERR_OVERFLOW
       2. 若已有非故障切换待处理，返回 CART_ERR_BUSY
       3. 深拷贝 app_id 与 args 到宿主 pending_switch 缓冲，返回 CART_OK
          （当前 step 正常返回，绝不在 syscall 栈内自毁沙箱）

后续 cart_host_pump() 按状态机分拍安全推进：
   [Phase A: PAUSING]
   1. 若存在运行中的旧卡带，进入 CART_APP_PAUSING：
      - 合成 CART_EV_APP_PAUSE，在 pause_budget_insns 与 pause_wall_timeout_ms
        双重有界约束内执行；完成后（或超限/故障后）进入清理。
   2. 清理旧卡带（串行执行于宿主主循环线程）：
      a. 依次调用已注册 L2 服务的 on_app_unload(ctx, host, old_app_gen)：
         - ui_lvgl      清空当前页面控件树根节点
         - mod_ibreader 取消 old_app_gen 的在途预载任务
      b. 扫描异步完成表：回收全部 old_app_gen 槽位，对已 READY 但未交付的资源
         在宿主锁外调用 dtor 恰好一次（在途旧 Worker 后续回调会因找不到槽位而自行释放）。
      c. 遍历 Handle Table，强制析构全部 CART_SCOPE_APP 句柄（兜底零泄漏）。
      d. 调用 runner.unload() 清空并重置前台沙箱内存；清除所有旧切片续跑状态。
      e. 清理 FIFO 事件队列中所有 target_app_gen != CART_APP_GEN_SYSTEM 的旧事件
         （仅保留系统级通知）。
      f. 将 pending_switch 的 app_id / args 移交为 active_launch，递增 app_gen++。

   [Phase B: LOADING（非阻塞）]
   3. 调用 loader.begin_load(app_id, load_id)，进入 CART_APP_LOADING。
   4. 每拍通过 loader.poll_load() 探测就绪；未就绪立即让出主循环不卡 UI。
   5. 就绪后调用 runner.load(image, len)，成功则转入 CART_APP_STARTING。
      - 加载或校验失败时释放旧载入并自动回落 fallback_app_id（"launcher"）。

   [Phase C: STARTING -> RUNNING]
   6. 在 CART_APP_STARTING / STARTING_SLICE 驱动合成的 CART_EV_APP_START（携深拷贝的
      launch_args）直至返回 CART_STEP_WAITING；期间不消费 FIFO 保留事件。
   7. 进入 CART_APP_RUNNING，开始正常派发保留的系统通知、新异步完成与后续交互事件。
```

### 5.3 典型场景走查（以首个参考产品为例）

#### 场景 A：微信读书（`weread.cart`）与原生 InkBook（`inkbook.cart`）共享 `ibreader`

- **为何不做双 VM 跨沙箱 IPC**：在 MCU 上并发驻留两个 VM 会倍增沙箱内存并引入复杂 IPC 协议。
- **推荐组合（零跨 VM 开销、统一体验）**：
  1. 宿主固件共享一份 `mod_ibreader`（`reader.v1`）与 `ui_lvgl`（`ui.tree.v1`）；
  2. 在 `apps/sdk/` 抽出一份纯 Guest 静态组件库 `libreader_ui_guest`（封装正文页、翻页手势、`BookSettingsSheet`、目录抽屉、进度跳转）；
  3. `inkbook.cart` = 本地书架/文件浏览 + `libreader_ui_guest`（约 30 KB）；
     `weread.cart` = 扫码登录/云端书架/按章下载/冲突确认 + `libreader_ui_guest`（约 50 KB）；
  4. `launcher.cart` 聚合“最近阅读”，点击后通过 `launch_app("weread", {book_id})` 或 `launch_app("inkbook", {path})` 直达正文页。

#### 场景 B：MP3 后台播放跨卡带存活

1. 用户在 `music.cart` 调用 `audio.v1` 播放本地音频，`mod_audio` 以 `CART_SCOPE_SYSTEM` 启动独立音频解码与 I2S 任务；
2. 用户退回 `launcher.cart` 并切进 `weread.cart` 看书——`music.cart` 弹出且沙箱清零，但 `mod_audio` 持续播放不断音；
3. 若切换瞬间 `mod_audio` 投递了一条系统级切歌通知（`target_app_gen = CART_APP_GEN_SYSTEM`），该通知在队列中保留，并在 `weread.cart` 完成 `CART_EV_APP_START` 初始化后再顺序交付。

### 5.4 Linux 与桌面同构交付

Linux 侧复用完全相同的 Host 与模块代码，支持两种运行模式：
- **整机设备模式**：`cartos-host --launcher`（与 ESP32 行为 1:1 一致，共享单套引擎切换多个 `.cart` 卡带）；
- **单应用进程模式**：`cartos-host --app /path/to/weread.cart`（作为普通桌面/Linux 单应用进程启动，对外隐藏 Launcher）。

---

## 6. 首批核心 Service 契约草案（ABI v0.1）

所有服务通过 `svc_bind` 绑定，消息体采用紧凑定长头 + 二进制编码（避免在 MCU 热路径解析 JSON）。

### 6.1 `ui.tree` (v1) — 通用声明式原生控件树 ABI

采用 **Retained Widget Tree + 增量二进制 Patch**，不每次全量重建（保留滚动位置、焦点与局部脏区）：

- **同步操作（`call_sync`）**：
  - `UI_OP_APPLY_BATCH`：单次调用提交一串紧凑指令：`CREATE(node_id, kind, parent_id)`、`SET_PROP(node_id, prop_id, val)`、`REMOVE(node_id)`、`MOVE(...)`、`COMMIT(refresh_hint)`。
  - `UI_OP_GET_METRICS`：查询逻辑画布宽高、DPI、显示能力标志（单色/灰阶/彩色、触控/实体键、前光、震动马达）。
- **首批最小原语集（12 个高语义控件）**：
  - 容器与结构：`Screen`、`TopBar`、`Column`、`Row`、`BottomSheet`、`ModalCard`
  - 交互与展示：`Text`、`RowBtn`、`SwitchRow`、`PillGroup`、`Image(blob_or_surface_handle)`、`Canvas(surface_handle)`
  - 虚拟化列表：`ListView(item_count, page_size)` —— **严禁一次性创建数百上千个节点**；宿主按当前可见窗口向卡带发 `CART_EV_UI(LIST_REQUEST_RANGE, start, count)` 按需填充可见项。
- **回投事件（`CART_EV_UI`，`target_app_gen = current_app_gen`）**：`CLICK`、`LONG_PRESS`、`TOGGLE_CHANGED`、`PILL_SELECTED`、`SWIPE_PAGE(dir)`、`SHEET_DISMISSED`、`LIST_REQUEST_RANGE`。

### 6.2 `audio` (v1) — 后台共享音频服务（通用系统级服务）

- **作用域**：`CART_SCOPE_SYSTEM`，跨卡带存活。
- **操作**：`PLAY(path_or_url)`、`PAUSE()`、`RESUME()`、`STOP()`、`SEEK(ms)`、`SET_VOLUME(0..100)`、`GET_STATE()`。
- **事件通知（`CART_EV_SERVICE`，`source_svc_id = audio_svc_id`，`target_app_gen = CART_APP_GEN_SYSTEM`）**：状态变更（`PLAYING/PAUSED/ENDED/ERROR`，`coalesce_key = 0`）与播放进度（`AUDIO_PROGRESS`，非零 `coalesce_key` 仅在 `audio_svc_id` 命名空间内覆盖合并，最高 1 Hz 推送）。

### 6.3 `reader` (v1) — 首个领域引擎服务（封装 `ibreader`）

- **作用域**：文档会话 `DocHandle` 与页面 `SurfaceHandle` 均为 `CART_SCOPE_APP`。
- **异步操作（`call_async`）**：`OPEN_BOOK(source_desc)`、`LOAD_CHAPTER(doc, ch_idx)`、`RENDER_PAGE(doc, loc, render_opts)`、`PREFETCH_NEXT(doc)`、`GET_TOC_RANGE(doc, offset, count)`（大目录返回 `CART_TYPE_BLOB` 供 `blob_read()` 读取）。
- **同步操作（`call_sync`）**：`SET_LAYOUT_STYLE(doc, ...)`、`GET_PROGRESS(doc)`、`RESOLVE_OFFSET(doc, ...)`。
- **所有权安全的零拷贝渲染链路**：
  1. `mod_ibreader` 后台 Worker 渲染出像素缓冲与 `cart_surface_desc_t`，**不调用 `cart_handle_create`**；
  2. Worker 将 `{ CART_TYPE_SURFACE, surface_ptr, surface_dtor, pool_ctx }` 作为 `cart_async_resource_t` 传入 `cart_complete_async(host, app_gen, req_id, CART_OK, meta, meta_len, &res)`；
  3. 宿主主循环核对 `app_gen` 后原子创建 `CART_SCOPE_APP` 句柄并在 `CART_EV_ASYNC_DONE.handle` 交付卡带（若已切卡带则自动调用 `surface_dtor` 恰好一次，绝不记到新卡带名下）；
  4. 卡带发 `SET_PROP(canvas, PROP_SURFACE, ev.handle)` 零拷贝上屏，翻页后 `handle_drop(old_surface)` 归还旧页显存。

### 6.4 `weread` (v1) 与通用系统服务的演进

- **Phase 0 ~ Phase 1**：将已通过离线与断电验收的 `libweread` 直接封装为 `mod_weread`（`weread.v1`），保证加解密性能与零重复开发。
- **Phase 2（通用应用生态）**：补齐宿主 `net.v1`（流式 HTTP/TLS）、`fs.v1`（沙箱路径访问）、`kv.v1`（按卡带隔离的键值存储）与 `sensor.v1` 后，OPDS/RSS 书源、桌面仪表盘、时钟工具等均可直接用纯 `.cart` 字节码编写，无需改固件。

---

## 7. 执行载体与 Tiny VM 演进设计

### 7.1 为什么选择极小 RV32IM 解释器（参考 `Free-Ink/dessen` 思路）

| 维度 | RV32IM 软解释器（推荐） | 轻量脚本（Berry / Lua 5.4） | 原生 ELF 插件 |
|---|---|---|---|
| **固件 Flash 开销** | **极小（~10–15 KB）** | 中等（~70–120 KB） | 中等（符号表 + 重定位） |
| **跨架构兼容（S3/S31/ARM/x86）** | **单一 `.cart` 全平台通跑** | 通跑 | **不兼容** |
| **内存隔离与 GC 抖动** | **定长线性沙箱、零 GC** | 存在 GC 停顿与绑定成本 | 无内存保护，易崩主机 |
| **指令级 + 时钟双预算** | **天然精确计数与截止检查** | 需额外 hook 改造 | 几乎无法安全中断 |
| **开发语言** | C11 / Rust / Zig（强类型） | Lua / Berry | C / C++ |

> **关键说明：即便 ESP32-S31 本身就是 RISC-V，仍坚持使用软解释器执行 `.cart`**。原因有三：
> 1. 保证严格沙箱边界（访存检查 + Gas/时钟双预算），彻底隔绝插件越界与死循环；
> 2. 保证 ESP32-S3（Xtensa）、ESP32-S31（RISC-V）、树莓派（ARM）、macOS（Apple Silicon）二进制 100% 一致；
> 3. 控制面每次点击/状态迁移仅执行数千条指令，在 240 MHz MCU 上解释耗时 `< 0.2 ms`，对交互完全无感。

### 7.2 开发体验与长期扩展性

- **近脚本级热重载**：单个 C11 卡带编成 RV32IM `.cart` 通常 `< 0.5 s`；开发期通过 PC 监听源码变更自动增量编译，并经 USB/Wi-Fi 热推到设备触发 `cart_host_request_switch` 重载当前卡带。
- **无头确定性录制回放**：卡带与宿主只经 `cart_event_t` 与二进制 UI Patch 通信，模拟器可在无窗口模式下录制输入序列并断言每步 UI 状态与服务调用，实现毫秒级 CI 回归。
- **可插拔 Runner**：内核只认 `cart_runner_t`；若未来希望支持脚本卡带，只需新增一个 `berry_runner` / `lua_runner` 适配相同的 `cart_guest_ops_t` 即可。

---

## 8. 仓库拓扑、代码边界与分阶段路线图

### 8.1 仓库演进策略

1. **孵化期（Phase 0 ~ Phase 1）：`PseudoPower/cartos` 单仓推进**
   - 在 `abi/` 高频演进期间，将 `abi/`、`runtime/`、`modules/`、`ports/`、`apps/` 放在同一个仓库内协同迭代，单 PR 同步修改 ABI + 宿主 + 模拟器 + 卡带并跑通集成测试。
   - `inkbook`、`ibreader`、`libweread` 保持外部只读依赖，严禁拷贝源码进本仓。
2. **铁律隔离边界（保证未来零痛点拆仓）**
   - `apps/` 下任何代码**禁止** `#include` `runtime/`、`modules/`、`ports/`、`lvgl` 或任何领域引擎私有头文件，仅允许依赖 `abi/` 与 `apps/sdk/`（由 CMake 目标可见性与 CI 规则强制校验）。
3. **拆仓触发条件**
   - **独立 VM 仓（如 `PseudoPower/cartvm`）**：进入 Phase 1 实现极小 RV32IM 解释器时独立建仓，作为通用沙箱组件引入 `runtime/runners/rv32vm/`。
   - **独立应用仓（如 `PseudoPower/cartos-apps`）**：待 `abi/` 冻结至 `v1.0` 且真机稳定运行 SD 卡 `.cart` 后，通过 `git subtree split` 将 `apps/` 拆出并面向社区卡带开发开放。

### 8.2 分阶段实施路线与验收标准

#### Phase 0：微内核宿主 + 最小 ABI 闭环（Native Runner + 可控 Mock Runner）

**交付内容**：
- 实现 `runtime/` 核心（`cart_host.c`、代际句柄表、异步完成预留表、四元组 Coalescing 事件队列、生命周期状态机、`native_runner`、可中断 `mock_runner`）及全离线单元测试（含 ASan/UBSan）。
- 定义 `abi/` 首版契约（`ui_tree.v1`、`audio.v1`、`reader.v1`）及二进制编解码辅助库。
- 实现 `modules/ui_lvgl`、`modules/mod_audio`、`modules/mod_ibreader` 与 `ports/posix_sdl` 模拟器。
- 编写最小闭环 Demo 卡带：`launcher` + `inkbook_reader` + `music`。
- 接入首个真机板卡 `ports/esp32_470`，跑通同一套 Native 闭环。

**Phase 0 必过回归验收清单（纳入 R1 评审全部 6 项用例）**：
- [ ] **R1-P1-1（过期异步资源零泄漏）**：在 A 渲染结束、提交结果前暂停 Worker，切到 B 后再放行 `cart_complete_async`。断言 B 无新增句柄也无完成事件，像素缓冲 `dtor` 恰好调用 1 次（同时覆盖入 `READY` 槽后未交付即切卡带、以及句柄表满两条退路）。
- [ ] **R1-P1-2（启动必先于保留系统通知）**：队列容量设为 1，保留 1 条系统通知后切到 B；B 的 `START` 首拍返回 `BUDGET_HIT`。断言 B 严格依次收到 `CART_EV_APP_START` → `NULL` 续跑 → 原系统通知，`START` 仅出现 1 次，且期间 `needs_more` 始终准确。
- [ ] **R1-P1-3（单拍截止时间、异步慢加载与端到端回落 SLA）**：用可控单调时钟与可中断 `mock_runner` 模拟 16 ms 泵送间隔、4 ms 单拍上限与 50 ms 异步慢加载；断言最长单拍不越界、`event_wall_timeout_ms` 准时触发故障、且在端到端 `< 500 ms` 墙钟内完成 Launcher 启动（同时测试 `fallback_app_id` 故障进入 `fault_halted` 不死循环）。
- [ ] **R1-P2-1（多服务合并隔离与跨线程代际过滤）**：按序投递音频 10、传感器 20、音频 30（键均为 1），消费后保留音频 30 与传感器 20；键为 0 时保留全部 3 条；旧 `target_app_gen` 的应用通知投递被拒并返回 `CART_ERR_STALE`。
- [ ] **R1-P2-2（满队列下异步完成必达且槽位可复用）**：`svc_start` 受理请求后用普通事件填满通用 FIFO，再触发 `cart_complete_async`。断言完成调用成功，排空后终态恰好收到 1 次，重复完成被拒，且异步槽释放可复用；异步槽满时 `svc_start` 同步返回 `CART_ERR_BUSY`。
- [ ] **R1-P2-3（启动参数深拷贝、超长拒绝与 Blob 分块读）**：分别传入 64 B 和 65 B 参数并在返回后立刻覆写原缓冲；64 B 场景下新卡带读到完整原值，65 B 场景下 `cart_host_request_switch` 同步返回 `CART_ERR_OVERFLOW` 且不改变切换状态；另验证 1 KB `CART_TYPE_BLOB` 通过 `blob_read()` 分块读取与自动回收。
- [ ] **架构与真机边界**：`apps/` 零宿主/LVGL/引擎私有依赖；连续切换卡带 100 次后 ESP32 PSRAM 与内部 RAM 无净增长；切入阅读器后后台音频持续播放不卡顿。

#### Phase 1：接入极小 RV32IM VM（真机免刷机多卡带）

**交付内容**：
- 独立起仓实现极小 RV32IM 解释器（访存越界检查、指令 Gas + `deadline_us` 双预算、`ecall` 路由与 `yield` 挂起），接入 `runtime/runners/rv32vm/`。
- 建立 RV32IM `.cart` 构建链（C11 -> `.cart` 镜像，含文件头魔数/ABI 版本/堆上限/CRC32），将 Phase 0 的 `launcher`、`inkbook_reader`、`music` **零业务改动**编为 `.cart`（其中 `launcher.cart` 可内嵌 Flash XIP 以保障零 I/O 回落）。
- 接入 `modules/mod_weread` 与 `apps/weread`，验证 `weread.cart` 与 `inkbook.cart` 共享 `ibreader` 与 `libreader_ui_guest`。
- 提供 PC 端增量编译 + 热推 `.cart` 工具与无头 UI 录制回放测试。

**验收标准**：
- [ ] 同一份 `.cart` 字节码未经重编译，在 macOS 模拟器、ESP32-S31（`470`）与 ESP32-S3（`397`）三端一致运行。
- [ ] 故意注入越界写与 `while (1) {}` 的恶意 `.cart`，在真实调度周期下均于 `< 500 ms` 端到端墙钟内隔离强杀并完成 `launcher.cart` 恢复，不触发整机重启。
- [ ] `weread.cart` 后台同步/下载章节期间，前台呼出排版设置弹窗与翻页零阻塞。

#### Phase 2：通用嵌入式生态扩展与拆仓冻结

**交付内容**：
- 冻结 ABI `v1.0`；补齐通用服务 `net.v1` / `fs.v1` / `kv.v1` / `sensor.v1`，支持纯字节码扩展应用。
- 拓展第二个非墨水屏参考端口（如 OLED/LCD 或树莓派终端）以及 Linux 侧可选 `.so` 模块加载器。
- 将 `apps/` 拆分为独立 `cartos-apps` 仓库并发布卡带 SDK 文档。

---

## 9. 待收敛开放问题

在进入 Phase 0 编码前，以下 4 项实现细节需结合联调进一步拍板：

1. **`CART_EV_APP_PAUSE` 持久化写入策略**：`pause_wall_timeout_ms` 初定 `30 ms`、`pause_budget_insns` 初定 `20,000` 条指令；`kv.v1` 在切卡带路径应先写入宿主内存缓冲并由后台低优先级任务异步刷盘（NVS / SD），避免同步 Flash 擦写击穿 30 ms 上限。
2. **二进制 IDL 代码生成器选型**：`abi/*.api` 倾向手写极简 Python 代码生成器（参考 `Free-Ink/dessen`，零外部工具依赖、生成纯 C11 结构体与打包函数），待在 Phase 0 首份 `ui_tree.api` 落地时定稿。
3. **字体资源归属**：UI 字体与阅读正文字体均占用大量 Flash/PSRAM，建议由宿主维护统一的 `CART_SCOPE_SYSTEM` 字体管理器，按字体 ID 供 UI 后端与领域引擎共享，避免双份加载。
4. **`.cart` 镜像格式与校验**：Phase 1 加载卡带时，文件头需包含魔数（`CART`）、ABI 最低版本、代码/只读数据/最大堆声明与 CRC32 校验，防止损坏镜像进入执行器。
