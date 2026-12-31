# CartOS 架构与详细设计（v0.1 Draft）

> **定位**：面向 ESP32 与嵌入式 Linux 的**卡带式微内核宿主 OS（Cartridge-style Microkernel Host OS）**——提供与硬件、显示介质、业务领域完全解耦的 C11 宿主内核（`cart_host`）、共享原生能力总线、零拷贝数据面与声明式原生控件树 ABI，使应用以轻量沙箱卡带（`.cart` 字节码）形态在资源受限设备上免刷机运行、共享重引擎且绝不崩主机。
>
> 本文档定义 CartOS 的通用分层架构、核心内核机制（`cart_host`）、多应用资源共享与生命周期、首批服务契约草案（以墨水屏阅读器 + 后台音频作为首个参考产品配置）、Tiny VM 演进路线及分阶段验收标准。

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
4. **确定性防卡机**：主循环由宿主掌握，高频物理/媒体流拦截在 Native 层，事件队列支持合并覆盖，VM 执行受指令预算切片约束。
5. **平滑演进**：先用纯 Native Runner 验证完整 ABI 与多应用骨架（Phase 0），再零业务改动接入极小 RV32IM VM（Phase 1）。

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
| **宿主 ↔ 卡带边界** | Host Core ↔ 外置微应用 | 固定 5~6 个核心原语 + IDL 生成强类型桩 | **运行时动态加载 `.cart` 字节码** | **完全同一份 `.cart` 字节码** |

### 原则 B：控制面（VM）与数据面（零拷贝直通）彻底分离

VM 绝不站在大块数据流（帧缓冲、位图、章节正文、音频 PCM）的传输路径上：
- **控制面走 VM**：应用状态机、页面路由、语义事件、几十到几百字节的 UI Patch 与服务调用指令。
- **数据面留宿主**：渲染引擎产出的位图/帧缓冲留在宿主 RAM/PSRAM，通过带代际校验的整型句柄 `SurfaceHandle` 标识。卡带把 `SurfaceHandle` 写入 `<Canvas>` 属性，UI 后端凭句柄直接从宿主句柄表取像素指针零拷贝上屏。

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
- **Phase 0**：`native_runner` 在同进程直接执行 C 版卡带，零 VM 调试开销，先验证整套内核与 ABI；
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
                                     │ 固定核心原语（svc_bind / svc_call /
                                     │ svc_start / handle_drop / launch_app / yield）
┌────────────────────────────────────▼────────────────────────────────────────┐
│ L3  CartOS 通用宿主内核（runtime/cart_host：显示无关、领域无关的“主板”）       │
│     - Service Registry  : 按 (name, version) 路由到 L2 原生能力模块            │
│     - Handle Table      : gen16|slot16 代际校验 + APP/SYSTEM 两级生命周期      │
│     - Event Queue       : 线程安全 + Coalescing 合并 + app_gen 防幽灵回调      │
│     - Runner Adapter    : 可插拔执行器（native_runner / rv32vm_runner）        │
│     - Cartridge Manager : 延迟安全切卡带 + 指令预算超时兜底回落 Launcher       │
└───────────▲────────────────────────▲────────────────────────▲───────────────┘
            │ cart_register_service()│ （MCU 静态注册 / Linux 可选 dlopen）
┌───────────┴──────────┐ ┌───────────┴──────────┐ ┌───────────┴───────────────┐
│ L2a  UI 后端模块      │ │ L2b  领域渲染/计算引擎│ │ L2c  系统与后台共享服务    │
│  modules/ui_lvgl     │ │  modules/mod_ibreader│ │  modules/mod_audio (MP3)  │
│  实现 "ui.tree" v1   │ │  实现 "reader" v1    │ │  modules/mod_weread       │
│  - Retained 控件树   │ │  - 包装 ibreader     │ │  未来: net/fs/kv/sensor   │
│  - 虚拟化 ListView   │ │  - 产出 SurfaceHandle│ │  - 后台 Worker 异步执行    │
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
  2. 创建 `cart_host_t`（配置 `rv32vm_runner` 或 Phase 0 `native_runner`、SD 卡加载器、`fallback_app_id = "launcher"`）；
  3. 静态注册 L2 服务：`mod_ui_lvgl_register`、`mod_ibreader_register`、`mod_audio_register`、`mod_weread_register`；
  4. 调用 `cart_host_request_switch(host, "launcher", NULL, 0)`；
  5. 在 LVGL 主任务循环中周期调用 `cart_host_pump(host, 50000, 4000)`，若 `ui_dirty` 则触发 UI 刷新。

- **未来 OLED 桌面终端 / 传感器设备入口**：
  - 保留完全相同的 `cart_host` 内核，只需把 L2 插槽换成 `mod_ui_lvgl(oled_bsp)` + `mod_sensor` + `mod_audio`，即可加载专为该设备编写的 `.cart` 卡带应用。

- **macOS / Linux 模拟器入口**：
  1. 初始化 POSIX HAL 与 LVGL SDL2 窗口；
  2. 注册完全相同的 L2 模块（或通过 `--module ./libmod_foo.so` 动态加载）；
  3. 支持整机多卡带模式（`--launcher`）或单应用独立进程模式（`--app weread`）。

---

## 4. 通用宿主内核设计（`cart_host`）

完整 C11 接口骨架见 [`runtime/include/cart_host.h`](../runtime/include/cart_host.h)。以下阐述核心机制与不变量。

### 4.1 宿主主循环、双风格 Guest 与防卡机 4 道防线

#### 非阻塞 `cart_host_pump()` 单拍执行流

```text
cart_host_pump(host, insn_budget, max_time_us):
  1. 检查 pending_switch -> 若存在，在安全点执行完整卡带切换流程（见 5.2）
  2. 若上一拍处于 CART_STEP_BUDGET_HIT（尚有切片未跑完）：
       ev = NULL（续跑上次中断的指令流）
     否则：
       从线程安全队列弹出一条合并后的事件 ev；若队列空则直接返回
  3. 调用 runner.step(ctx, host, &guest_ops, ev, insn_budget)
  4. 根据返回状态分流：
       - CART_STEP_WAITING    : 本事件处理完毕，清零单事件累计耗时
       - CART_STEP_BUDGET_HIT : 累加本事件已用时间；
                                若超 fault_timeout_ms（如 500 ms）-> 判定死循环，强杀并切回 fallback_app_id；
                                否则置 needs_more = true，立即返回让宿主跑 UI/喂狗
       - CART_STEP_EXITED     : 正常退出 -> 请求切回 fallback_app_id
       - CART_STEP_FAULT      : 越界/非法指令 -> 记录诊断日志、强杀并切回 fallback_app_id
  5. 返回 { did_work, needs_more, ui_dirty }，宿主按需统一 flush UI
```

#### Guest 侧两种编程模型统一兼容

宿主始终只调 `runner.step()`，但卡带开发者可自由选择风格：
- **回调式（Elm / 事件驱动风格）**：导出 `app_on_event(ev)`，处理完返回即等价于 `CART_STEP_WAITING`。
- **协程 / `while (true)` 风格**：写 `while (1) { ev = sys_wait_event(); ... }`，解释器执行到 `sys_wait_event` 时主动挂起并返回 `CART_STEP_WAITING`，下一次 `runner.step(..., next_ev, ...)` 将新事件填入 Guest 内存后继续执行。两种风格下宿主主权均不丢失。

#### 防卡机 4 道防线

| 防线 | 解决的问题 | 具体实现 |
|---|---|---|
| **1. 高频流留在 Native** | 触摸 60~120 Hz 坐标、音频 44.1 kHz DMA、网络千级 TCP 包、高频传感器采样灌爆 VM | UI 后端消化手势只发低频语义事件；音频在独立 I2S 任务播放；网络在后台 Worker 流式落盘 |
| **2. 队列 Coalescing 合并** | 进度条/下载百分比/播放时间/传感器数值高频更新堆积队列 | `cart_event_t.coalesce_key != 0` 时，同 `(type, coalesce_key)` 新事件直接覆写队列中未消费旧项；按键与异步完成设 `0` 严格 FIFO |
| **3. 指令预算切片（Gas）** | 卡带逻辑重计算或死循环卡死 UI 与触发看门狗（TWDT） | 每次 `step` 严格限制指令数与单拍微秒上限；单事件累计超 `fault_timeout_ms` 直接隔离强杀 |
| **4. 帧末 UI 批处理** | 单次交互触发多步属性变更导致屏幕反复局部重绘 | 卡带批量写入 Patch 指令，宿主在本拍结束后根据 `ui_dirty` 统一 flush 一次 UI 后端 |

### 4.2 非阻塞异步并发模型与防幽灵回调

相比将整个 VM 挂起等待单个耗时调用（`park`），多任务场景下（例如后台正在同步数据或预载章节，同时前台用户点开设置面板）整机挂起会导致界面假死。因此 CartOS 采用 **单线程确定性主循环 + 非阻塞 `req_id`**：

1. 卡带调用 `svc_start(svc_id, op, req) -> req_id`，L2 服务立即将任务投递给宿主后台 Worker（FreeRTOS Task / POSIX 线程池）并返回，**不阻塞主循环**；
2. 卡带继续正常响应任意前台点击、按键或其他并发请求；
3. 后台 Worker 完成后调用 `cart_complete_async(host, app_gen, req_id, status, payload, len)`；
4. **代际校验防幽灵回调**：每次切换卡带宿主递增全局 `app_gen`。若旧卡带发起的网络/磁盘任务在切到新卡带后才返回，Host 检测到 `app_gen != current_app_gen`，静默丢弃旧回调，彻底杜绝跨应用串扰。

### 4.3 两级作用域句柄表与零拷贝数据面

- **代际编码**：`cart_handle_t` 为 32 位无符号整数（高 16 位非零代际号 `gen16` + 低 16 位槽索引 `slot16`）。`cart_handle_get(host, h, expected_type_id)` 同时校验有效位、代际与类型，杜绝伪造句柄和 use-after-free。
- **两级作用域**：
  - `CART_SCOPE_APP`：归当前前台卡带所有（打开的书籍会话、页面 `SurfaceHandle`、临时 Blob、定时器）。弹出卡带或故障强杀时由宿主遍历槽表**一键强制析构**，保证零内存泄漏。
  - `CART_SCOPE_SYSTEM`：归宿主全局服务所有（后台 MP3 播放态、系统字库池、全局网络连接）。切卡带期间持续存活，所有卡带按能力共享。
- **显示无关零拷贝 `cart_surface_desc_t`**：支持 `I1` / `I4` / `L8` / `RGB565` / `RGBA8888`，并携带显示无关的 `cart_refresh_hint_t`。无论是 `ibreader`、漫画/PDF 引擎、图表引擎还是游戏帧渲染器，只要向宿主注册 `CART_TYPE_SURFACE` 句柄，就能零拷贝挂进任何 UI 后端的 `<Canvas>`。

### 4.4 固定核心原语 + 分域 `.api` IDL

Host Core 面向执行器固定仅暴露极简原语（`cart_guest_ops_t`），永不随业务增长而膨胀：

| 原语 | 职责 |
|---|---|
| `svc_bind(name, min_ver) -> svc_id` | 启动时按接口名与主版本探测宿主能力，支持缺模块优雅降级 |
| `svc_call(svc_id, op, req, resp)` | 同步轻调用（提交 UI Patch、查询本地状态、读取元数据） |
| `svc_start(svc_id, op, req) -> req_id` | 发起非阻塞后台任务，完成后收到 `CART_EV_ASYNC_DONE` |
| `handle_drop(h)` | 主动归还宿主大对象句柄（如翻页后释放旧页 Surface） |
| `launch_app(app_id, args)` | 请求宿主切换前台卡带（延迟安全执行） |
| `log_msg(level, msg)` | 诊断日志（受宿主限流） |

具体能力按领域拆分为独立 IDL 文件（`abi/ui_tree.api`、`abi/audio.api`、`abi/reader.api` 等），通过代码生成器同步输出 Host 侧派发桩与 Guest 侧强类型包装函数。新增硬件引擎或协议时，**`cart_host` 与 VM 解释器一行不改**。

---

## 5. 多卡带共享引擎与生命周期（ESP32 与 Linux 同构）

### 5.1 ESP32 共享模型与资源预算

在资源受限 MCU（以 ESP32-S31 `470` 为例）上，CartOS 通过「单前台槽位 + 后台常驻服务」实现极致共享：

- **Flash 共享**：`cart_host`、`RV32IM 解释器 (~10–15 KB)`、`LVGL + ui_lvgl`、`mod_audio`、以及板卡所需领域引擎（如 `ibreader + libikb`、`libweread`）在固件中**仅保留一份**；SD 卡新增任意 `.cart` 应用几乎不增 Flash 占用。
- **RAM 零叠加**：同一时刻仅运行 1 个前台卡带，复用同一块固定沙箱内存：

| 内存区域（ESP32-S31 `470` 参考估算） | 归属与生命周期 | 预估占用 | 说明 |
|---|---|---|---|
| **VM 前台卡带沙箱（PSRAM）** | 单槽复用，切卡带 `memset(0)` | `128 – 256 KB` | 仅放状态机、局部栈与小数据；大对象严禁入沙箱 |
| **Host Core（句柄表 + 事件队列）** | 宿主常驻（Internal RAM / PSRAM） | `< 16 KB` | 256 句柄槽 + 64 槽事件队列（内联 64 B） |
| **活跃引擎池（如 `ibreader`）** | `CART_SCOPE_APP`，切离自动释放 | 按当前任务动态分配 | 例：680×1212 `I4` 单页 `~402 KB`；`I1` 约 `~101 KB` |
| **UI 控件树与帧缓冲** | 宿主常驻，切卡带仅清根画布 | 依板卡分辨率而定 | 统一管理局部脏区与显示驱动策略 |
| **后台共享服务（如 `mod_audio`）** | `CART_SCOPE_SYSTEM`，切卡带存活 | `~32 – 64 KB` | 仅在后台播音激活时分配解码与 DMA 缓冲 |

### 5.2 延迟安全切卡带完整时序

为避免 Guest 在 syscall 调用栈内自毁运行内存，切换严格延迟到下一次 `cart_host_pump()` 顶部执行：

```text
卡带调用 launch_app("weread", args)
   │
   └─> Host 记录 pending_switch = { "weread", args }，立即返回 CART_OK
       （当前 step 正常返回）

下一次 cart_host_pump() 顶部检测到 pending_switch:
   1. 若存在旧前台卡带：
      a. 投递 CART_EV_APP_PAUSE，分配有界预算（pause_budget_insns，如 20000 条指令）
         保存轻量状态到持久化 KV；超时则跳过不阻塞切换。
      b. 依次调用已注册 L2 服务的 on_app_unload(ctx, host, old_app_gen)：
         - ui_lvgl      清空当前页面控件树根节点
         - mod_ibreader 取消 old_app_gen 的在途预载任务
      c. 遍历 Handle Table，强制析构全部 CART_SCOPE_APP 句柄（兜底零泄漏）。
      d. 调用 runner.unload() 清空并重置前台沙箱内存。
   2. 递增 app_gen++（令所有残留旧异步 Worker 回调自动失效）。
   3. 清理队列中旧卡带专属事件（保留系统级通知）。
   4. 通过 app_loader 打开新卡带镜像并调用 runner.load()。
      - 加载失败时自动回落加载 fallback_app_id ("launcher")。
   5. 投递 CART_EV_APP_START（携带 launch_args），下一拍由新卡带接管首帧渲染。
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
3. `weread.cart` 顶栏状态组件可直接查询 `audio.v1` 显示曲目，物理按键或快捷面板直接暂停/切歌/调音量。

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
- **回投事件（`CART_EV_UI`）**：`CLICK`、`LONG_PRESS`、`TOGGLE_CHANGED`、`PILL_SELECTED`、`SWIPE_PAGE(dir)`、`SHEET_DISMISSED`、`LIST_REQUEST_RANGE`。

### 6.2 `audio` (v1) — 后台共享音频服务（通用系统级服务）

- **作用域**：`CART_SCOPE_SYSTEM`，跨卡带存活。
- **操作**：`PLAY(path_or_url)`、`PAUSE()`、`RESUME()`、`STOP()`、`SEEK(ms)`、`SET_VOLUME(0..100)`、`GET_STATE()`。
- **事件通知（`CART_EV_SERVICE`）**：状态变更（`PLAYING/PAUSED/ENDED/ERROR`，`coalesce_key = 0`）与播放进度（`AUDIO_PROGRESS`，非零 `coalesce_key` 自动覆盖合并，最高 1 Hz 推送）。

### 6.3 `reader` (v1) — 首个领域引擎服务（封装 `ibreader`）

- **作用域**：文档会话 `DocHandle` 与页面 `SurfaceHandle` 均为 `CART_SCOPE_APP`。
- **异步操作（`call_async`）**：`OPEN_BOOK(source_desc)`、`LOAD_CHAPTER(doc, ch_idx)`、`RENDER_PAGE(doc, loc, render_opts) -> SurfaceHandle`、`PREFETCH_NEXT(doc)`、`GET_TOC_RANGE(doc, offset, count)`。
- **同步操作（`call_sync`）**：`SET_LAYOUT_STYLE(doc, ...)`、`GET_PROGRESS(doc)`、`RESOLVE_OFFSET(doc, ...)`。
- **零拷贝链路**：`mod_ibreader` 在后台 Worker 渲染完成后把像素缓冲封装为 `CART_TYPE_SURFACE` 句柄经 `cart_complete_async` 返回，卡带只需一条 `SET_PROP(canvas, PROP_SURFACE, surface_handle)` 上屏，翻页后 `handle_drop(old_surface)` 归还旧页缓冲。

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
| **指令级防死循环（Gas）** | **天然精确计数** | 需额外 hook 改造 | 几乎无法安全中断 |
| **开发语言** | C11 / Rust / Zig（强类型） | Lua / Berry | C / C++ |

> **关键说明：即便 ESP32-S31 本身就是 RISC-V，仍坚持使用软解释器执行 `.cart`**。原因有三：
> 1. 保证严格沙箱边界（访存检查 + Gas 指令计费），彻底隔绝插件越界与死循环；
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

#### Phase 0：微内核宿主 + 最小 ABI 闭环（纯 Native Runner，不上 VM）

**交付内容**：
- 实现 `runtime/` 核心（`cart_host.c`、代际句柄表、Coalescing 事件队列、`native_runner`、延迟卡带切换）及全离线单元测试（含 ASan/UBSan）。
- 定义 `abi/` 首版契约（`ui_tree.v1`、`audio.v1`、`reader.v1`）及二进制编解码辅助库。
- 实现 `modules/ui_lvgl`、`modules/mod_audio`、`modules/mod_ibreader` 与 `ports/posix_sdl` 模拟器。
- 编写最小闭环 Demo 卡带：`launcher` + `inkbook_reader` + `music`。
- 接入首个真机板卡 `ports/esp32_470`，跑通同一套 Native 闭环。

**验收标准**：
- [ ] `cart_host` 单测覆盖：代际句柄防 UAF、切卡带一键回收全部 `CART_SCOPE_APP` 句柄（零泄漏）、`app_gen` 丢弃幽灵异步回调、事件 Coalescing 合并、预算超限强杀并回落 Launcher。
- [ ] `apps/` 零宿主/LVGL/引擎私有依赖；桌面 SDL2 模拟器与 `470` 真机跑通 `launcher <-> inkbook_reader <-> music` 自由切换。
- [ ] 连续切换卡带 100 次后，ESP32 PSRAM 与内部 RAM 无净增长；切入阅读器后后台音频持续播放不卡顿。

#### Phase 1：接入极小 RV32IM VM（真机免刷机多卡带）

**交付内容**：
- 独立起仓实现极小 RV32IM 解释器（访存越界检查、Gas 计数、`ecall` 路由与 `yield` 挂起），接入 `runtime/runners/rv32vm/`。
- 建立 RV32IM `.cart` 构建链（C11 -> `.cart` 镜像，含文件头魔数/ABI 版本/堆上限/CRC32），将 Phase 0 的 `launcher`、`inkbook_reader`、`music` **零业务改动**编为 `.cart` 放进 SD 卡 `/apps/`。
- 接入 `modules/mod_weread` 与 `apps/weread`，验证 `weread.cart` 与 `inkbook.cart` 共享 `ibreader` 与 `libreader_ui_guest`。
- 提供 PC 端增量编译 + 热推 `.cart` 工具与无头 UI 录制回放测试。

**验收标准**：
- [ ] 同一份 `.cart` 字节码未经重编译，在 macOS 模拟器、ESP32-S31（`470`）与 ESP32-S3（`397`）三端一致运行。
- [ ] 故意注入越界写与 `while (1) {}` 的恶意 `.cart`，宿主均在 `< 500 ms` 内隔离强杀并安全退回 `launcher.cart`，不触发整机重启。
- [ ] `weread.cart` 后台同步/下载章节期间，前台呼出排版设置弹窗与翻页零阻塞。

#### Phase 2：通用嵌入式生态扩展与拆仓冻结

**交付内容**：
- 冻结 ABI `v1.0`；补齐通用服务 `net.v1` / `fs.v1` / `kv.v1` / `sensor.v1`，支持纯字节码扩展应用。
- 拓展第二个非墨水屏参考端口（如 OLED/LCD 或树莓派终端）以及 Linux 侧可选 `.so` 模块加载器。
- 将 `apps/` 拆分为独立 `cartos-apps` 仓库并发布卡带 SDK 文档。

---

## 9. 待收敛开放问题

在进入 Phase 0 编码前，以下 5 项实现细节需结合真机联调进一步拍板：

1. **大事件 Payload 策略**：`cart_event_t` 内联缓冲初定 `64 B`（覆盖绝大多数点击/状态/句柄传递）；当异步结果或启动参数超过 `64 B` 时，约定统一通过 `CART_TYPE_BLOB` 句柄传递并在 Guest 读取后释放。
2. **`CART_EV_APP_PAUSE` 预算与持久化机制**：切卡带前给旧卡带的 `pause_budget_insns` 初定 `20,000` 条指令；需敲定 `kv.v1` 写入策略，避免在切换路径触发慢 Flash 擦写阻塞主线程。
3. **二进制 IDL 代码生成器选型**：`abi/*.api` 倾向手写极简 Python 代码生成器（参考 `Free-Ink/dessen`，零外部工具依赖、生成纯 C11 结构体与打包函数），待在 Phase 0 首份 `ui_tree.api` 落地时定稿。
4. **字体资源归属**：UI 字体与阅读正文字体均占用大量 Flash/PSRAM，建议由宿主维护统一的 `CART_SCOPE_SYSTEM` 字体管理器，按字体 ID 供 UI 后端与领域引擎共享，避免双份加载。
5. **`.cart` 镜像格式与校验**：Phase 1 加载 SD 卡卡带时，文件头需包含魔数（如 `CART`）、ABI 最低版本、代码/只读数据/最大堆声明与 CRC32 校验，防止损坏镜像进入执行器。
