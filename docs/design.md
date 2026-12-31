# InkOS 架构与详细设计（v0.1 Draft）

> **定位**：面向墨水屏设备（ESP32-S31 / ESP32-S3）与 POSIX 平台（树莓派 / Linux / macOS）的**微内核宿主运行时（Slotted Host）**、**声明式原生控件树 ABI** 与**可插拔通用胶水层**。
>
> 本文档定义 InkOS 的分层边界、核心内核机制（`glue_host`）、多应用资源共享与生命周期、首批服务契约草案、Tiny VM 演进路线及分阶段验收标准。

---

## 目录

1. [背景、约束与目标](#1-背景约束与目标)
2. [核心架构原则](#2-核心架构原则)
3. [四层「插槽化微内核宿主」总览](#3-四层插槽化微内核宿主总览)
4. [通用胶水内核设计（`glue_host`）](#4-通用胶水内核设计glue_host)
5. [多 App 共享引擎与生命周期（ESP32 与 Linux 同构）](#5-多-app-共享引擎与生命周期esp32-与-linux-同构)
6. [首批核心 Service 契约草案（ABI v0.1）](#6-首批核心-service-契约草案abi-v01)
7. [执行载体与 Tiny VM 演进设计](#7-执行载体与-tiny-vm-演进设计)
8. [仓库拓扑、代码边界与分阶段路线图](#8-仓库拓扑代码边界与分阶段路线图)
9. [待收敛开放问题](#9-待收敛开放问题)

---

## 1. 背景、约束与目标

### 1.1 现有生态基础

`PseudoPower` 现有五仓已经沉淀出非常干净的底层纯 C11 核心能力：

| 仓库 | 现有核心职责 | InkOS 复用方式 |
|---|---|---|
| `PseudoPower/inkbook` | `.ikb` / `.ikc` 二进制电子书容器（`libikb`）与转换器 | 只读核心依赖，零改动复用 |
| `PseudoPower/ibreader` | 零浮点 CJK 混排、原生 `I1/I4/L8` 软光栅（`< 512 B` 栈预算）、`rd_source_t` / `rd_session_t` | 包装为 L2 原生阅读引擎模块 `mod_ibreader` |
| `PseudoPower/libweread` | 微信读书协议、流式 XHTML 清洗、离线缓存与 `WRP/WRQ` 同步（`wr_hal_t` 注入） | 包装为 L2 协议能力模块 `mod_weread` |
| `PseudoPower/weread-app` | 现有微信读书客户端与 `rd_source_weread` 业务适配 | 保留作对照基线，逐步抽取业务编排迁入 `apps/weread` |
| `PseudoPower/eink-firmware` | 现有板级固件（`470` / `397` / `397-lite`） | 保留作稳定线上版本与 BSP 参考 |

### 1.2 目标硬件与平台画像

| 平台 | 架构 / OS | 关键硬件与资源特征 |
|---|---|---|
| **Metalio E-Ink4-Plus (`470`)** | ESP32-S31（RISC-V） / ESP-IDF 6.1 | 16 MB Flash（单 OTA 槽约 4.375 MiB）、Octal PSRAM @ 200 MHz、4.7" 并口屏 ED047TC2（物理 1216×684 / 竖屏逻辑 680×1212）、EPDiy + TPS65185、FT6336U 触控、冷暖前光、TCA9555 实体键、震动马达、I2S 音频、SDMMC 4-bit |
| **Metalio E-Ink 4 (`397` / `397-lite`)** | ESP32-S3（Xtensa） / ESP-IDF 5.x | 3.97" SPI 墨水屏、资源较 `470` 更紧凑 |
| **Linux 墨水屏 / 树莓派** | ARM64 / ARMv7 / x86_64 Linux | POSIX 文件系统、libcurl、可选 framebuffer / EPD / SDL2；允许单进程整机模式或单应用独立进程模式 |
| **桌面开发模拟器** | macOS / Linux | LVGL SDL2 窗口（1:1 复现 680×1212 逻辑画布）、无头自动化录制回放测试 |

### 1.3 为什么需要 InkOS（解决什么问题）

在传统固件形态下，核心矛盾集中在两点：

1. **变化频率严重错配**：`ibreader`、`libikb`、EPD 驱动、LVGL 墨水屏原语是**低频变化、重性能/强硬件相关**的底座；而界面编排、书架布局、书源交互（微信读书 / 本地 InkBook / OPDS / RSS / 笔记 / 音乐控制）是**高频迭代、容易膨胀**的业务层。两者焊死在固件里，改一行 UI 布局也要全量编译刷机。
2. **原生 ELF 插件的局限**：`eink-firmware` 已有面向 SD 卡的原生 ELF App 机制，但原生机器码存在三大硬伤：
   - **不跨架构**：ESP32-S3（Xtensa）、ESP32-S31（RISC-V）、树莓派（ARM）、macOS（arm64）必须分别编译维护；
   - **无内存沙箱**：插件越界或空指针直接触发整机 Guru Meditation / Watchdog 重启；
   - **紧耦合固件内部符号**：固件一升级、内部结构体或 LVGL 符号变动，历史 ELF 极易失效。

### 1.4 设计目标（Goals）

1. **通用胶水能力**：宿主内核只管服务路由、句柄生命周期、事件队列与预算调度；今天粘 `ibreader` + `ui_lvgl`，未来可无缝粘 `comic` / `pdf` / `audio` 引擎与不同 UI 后端。
2. **视觉与交互统一**：不向插件下放像素画框原语，而是固化一套墨水屏原生控件树 ABI，所有 App 天然继承统一的大热区、震动反馈、黑白/灰阶主题与 EPD 波形策略。
3. **ESP32 多 App 共享重引擎与 VM**：固件只存一份 `ibreader`、`LVGL`、`mp3` 和极小 VM 解释器；多个 App（如 `weread.bin`、`inkbook.bin`、`music.bin`）以轻量字节码放 SD 卡，RAM 按单前台槽复用，切 App 自动防泄漏回收。
4. **绝不卡机**：主循环由宿主掌握，高频物理/媒体流拦截在 Native 层，事件队列支持合并覆盖，VM 执行受指令预算切片约束。
5. **平滑演进**：先通过纯 Native Runner 验证完整 ABI 与多 App 架构（Phase 0），再零业务改动接入极小 RV32IM VM（Phase 1）。

### 1.5 显式非目标（Non-Goals）

- **不在 MCU 上实现原生 `.so` / 动态链接器**：ESP32 上原生驱动、UI 后端、领域引擎全部采用编译期静态链接 + 启动时注册。
- **不在 VM 中执行重计算**：排版、光栅化、图片解码、DEFLATE/AES 加解密、MP3 音频解码、TLS 握手全部留在宿主 Native 侧。
- **不做多窗口或并发多前台 VM**：墨水屏同一时刻只存在一个前台交互 App，避免多 VM 内存叠加与跨沙箱 IPC 复杂度。
- **不向 Guest 暴露底层寄存器、GPIO 或 EPD 波形表**：硬件特性通过 UI 后端与语义提示（Hints）吸收。

---

## 2. 核心架构原则

### 原则 A：逻辑边界（接口契约）与交付形态（静态 / `.so` / 字节码）分离

模块化不等于全拆成 `.so`。系统严格区分两类边界：

| 边界类型 | 跨越的层级 | 粘合机制 | ESP32 交付形态 | Linux / macOS 交付形态 |
|---|---|---|---|---|
| **宿主内部边界** | Host ↔ BSP/HAL、UI 后端、领域引擎、协议库 | C11 vtable + `gh_register_service()` | **编译期静态链接**（单固件、零开销） | 静态链接，或按需通过 `dlopen` 调 `inkos_module_init()` |
| **宿主 ↔ 编排层边界** | Host Core ↔ 外置微应用 | 固定 5~6 个核心原语 + IDL 生成强类型桩 | **运行时动态加载 VM 字节码 `.bin`** | **完全同一份 VM 字节码 `.bin`** |

### 原则 B：控制面（VM）与数据面（零拷贝直通）彻底分离

VM 绝不站在大块数据流（帧缓冲、位图、章节正文流、音频 PCM）的传输路径上：

- **控制面走 VM**：应用状态机、页面路由、语义事件、几十到几百字节的 UI Patch 与服务指令。
- **数据面留宿主**：`ibreader` 光栅化产出的 `I1/I4/L8` 页面缓冲留在宿主 PSRAM，通过带代际校验的整型句柄 `SurfaceHandle` 标识。Guest 把 `SurfaceHandle` 写入 `<Canvas>` 属性，UI 后端凭句柄直接从宿主表取像素指针零拷贝上屏。

### 原则 C：宿主握主循环、管引擎、管硬件；VM 只是被动引擎

`ibreader`、`mp3_engine`、`ui_lvgl` 均注册在 **Host Capability Bus** 上，与 `vm_runner` 平级，而非隶属于某个 VM 实例：

- 宿主可随时绕过 VM 响应系统级事件（物理音量键控音频、低电量系统弹窗、锁屏休眠）；
- 切 App 或强杀失控 VM 时，共享服务（如后台 MP3 播放）不受影响；
- 无论底层是 ESP-IDF FreeRTOS + LVGL 任务还是桌面 SDL2 主循环，均由宿主周期调用非阻塞的 `gh_host_pump()` 驱动执行。

### 原则 D：硬件特性折叠为语义提示

- **通用系统外设**（内存分配器、文件系统、网络/TLS、KV/NVS、时钟、随机数）：沿用 `libweread` 中 `wr_hal_t` 的 C vtable 依赖注入模式，注入给需要的 L2 模块。
- **墨水屏专有外设**（EPDiy 波形 LUT、局部/全局刷新、`EpdContentPolicy`、FT6336U 触控、前光、震动马达）：封装在 `ui_lvgl` 与板级 BSP 之间。控件树 ABI 只传递高层语义（如 `GH_EPD_FAST_MONO` / `GH_EPD_GRAY_QUALITY` / `GH_EPD_FULL_CLEAR`、震动档位），从而在同一份 App 代码下兼容 `470`、`397`、PC 模拟器及未来其他屏幕。

### 原则 E：双模编译（Phase 0 Native → Phase 1 Tiny VM）

Guest 编排代码从第一天起严禁 `#include` 任何宿主/LVGL/引擎私有头文件，只能调用 `abi/` 生成的客户端桩函数。通过可插拔的 `gh_runner_t` 接口：

- **Phase 0**：`native_runner` 直接在同进程执行编译好的 C App，零 VM 调试成本，先打磨 ABI 与真机性能；
- **Phase 1**：同一份 C 源码切换目标架构编成 RV32IM `.bin`，宿主切到 `rv32vm_runner`，上层业务和宿主内核零重写。

---

## 3. 四层「插槽化微内核宿主」总览

```text
┌─────────────────────────────────────────────────────────────────────────────┐
│ L4  外置微应用 / 编排层（Phase 0: Native App / Phase 1: RV32IM .bin on SD）   │
│     - launcher / inkbook_reader / weread / music / 未来 opds, rss, clock     │
│     - 共享 Guest 静态库：apps/sdk（声明式 UI 构建器 + libreader_ui_guest）     │
│     - 仅通过 abi/ 生成接口与宿主交互，零硬件/LVGL/引擎内部依赖                  │
└────────────────────────────────────▲────────────────────────────────────────┘
                                     │ 固定核心原语（svc_bind / svc_call /
                                     │ svc_start / handle_drop / launch_app / yield）
┌────────────────────────────────────▼────────────────────────────────────────┐
│ L3  通用胶水内核（runtime/glue_host：稳定不变的“主板”）                         │
│     - Service Registry  : 按 (name, version) 路由到 L2 原生能力模块            │
│     - Handle Table      : gen16|slot16 代际校验 + APP/SYSTEM 两级生命周期      │
│     - Event Queue       : 线程安全 + Coalescing 合并 + app_gen 防幽灵回调      │
│     - Runner Adapter    : 可插拔执行器（native_runner / rv32vm_runner）        │
│     - Lifecycle Manager : 延迟安全切 App + 指令预算超时兜底回落 Launcher        │
└───────────▲────────────────────────▲────────────────────────▲───────────────┘
            │ gh_register_service()  │ （MCU 静态注册 / Linux 可选 dlopen）
┌───────────┴──────────┐ ┌───────────┴──────────┐ ┌───────────┴───────────────┐
│ L2a  UI 后端模块      │ │ L2b  领域渲染引擎     │ │ L2c  系统与协议服务        │
│  modules/ui_lvgl     │ │  modules/mod_ibreader│ │  modules/mod_audio (MP3)  │
│  实现 "ui.tree" v1   │ │  实现 "reader" v1    │ │  modules/mod_weread       │
│  - Retained 控件树   │ │  - 包装 ibreader     │ │  modules/mod_net / mod_fs │
│  - 虚拟化 ListView   │ │  - 产出 SurfaceHandle│ │  - 全部后台 Worker 异步执行│
│  - EPD 策略与震动     │ │  - 后台分页预载       │ │  - 音频属 SYSTEM 跨 App 存活│
└───────────▲──────────┘ └───────────▲──────────┘ └───────────▲───────────────┘
            │ 依赖注入平台 HAL vtable │                         │
┌───────────┴────────────────────────┴────────────────────────┴───────────────┐
│ L1  平台与板级适配层（ports/）                                                │
│     - ports/esp32_470 : ESP32-S31 BSP、EPDiy、FT6336U、TCA9555、SDMMC、I2S    │
│     - ports/posix_sdl : macOS/Linux POSIX HAL + LVGL SDL2 显示与输入仿真       │
└─────────────────────────────────────────────────────────────────────────────┘
```

### 3.1 装配根（Composition Root）示例

不同平台只有最外层 `main()` 负责硬件初始化与插槽装配，业务与内核代码完全一致：

- **ESP32-S31 (`470`) 固件入口**：
  1. 初始化板级外设（PSRAM 池、SDMMC、Wi-Fi/SNTP、NVS、EPDiy + FT6336U + 马达 + 实体键、I2S 音频）；
  2. 创建 `gh_host_t`（配置 `rv32vm_runner` 或 Phase 0 `native_runner`、SD 卡镜像加载器、`fallback_app_id = "launcher"`）；
  3. 静态注册 L2 服务：`mod_ui_lvgl_register`、`mod_ibreader_register`、`mod_audio_register`、`mod_weread_register`；
  4. 调用 `gh_host_request_switch(host, "launcher", NULL, 0)`；
  5. 在 LVGL 主任务循环中每拍调用 `gh_host_pump(host, 50000, 4000)`，若 `ui_dirty` 则触发 LVGL/EPD 刷新。

- **macOS / Linux 模拟器入口**：
  1. 初始化 POSIX HAL 与 LVGL SDL2 窗口（680×1212）；
  2. 注册完全相同的 `mod_ui_lvgl`、`mod_ibreader`、`mod_weread`（或通过 `--module ./libmod_foo.so` 动态加载）；
  3. 根据启动参数选择整机模式（`--launcher`）或单应用模式（`--app weread`）。

---

## 4. 通用胶水内核设计（`glue_host`）

完整 C11 接口定义见 [`runtime/include/glue_host.h`](../runtime/include/glue_host.h)。以下阐述核心机制与不变量。

### 4.1 宿主主循环、双风格 Guest 与防卡机 4 道防线

#### 非阻塞 `gh_host_pump()` 单拍执行流

```text
gh_host_pump(host, insn_budget, max_time_us):
  1. 检查 pending_switch -> 若存在，安全执行完整 App 切换流程（见 5.2）
  2. 若上一拍处于 GH_STEP_BUDGET_HIT（尚有切片未完成）：
       ev = NULL（续跑上次中断的指令流）
     否则：
       从线程安全队列弹出一条合并后的事件 ev；若队列空则直接返回
  3. 调用 runner.step(ctx, host, &guest_ops, ev, insn_budget)
  4. 根据返回状态分流：
       - GH_STEP_WAITING    : 本事件处理完毕，清零单事件累计耗时
       - GH_STEP_BUDGET_HIT : 累加本事件已用时间；
                              若超 fault_timeout_ms（如 500 ms）-> 判定死循环，强杀并切回 fallback_app_id；
                              否则置 needs_more = true，立即返回让宿主跑 LVGL/喂狗
       - GH_STEP_EXITED     : 正常退出 -> 请求切回 fallback_app_id
       - GH_STEP_FAULT      : 越界/非法指令 -> 记录诊断日志、强杀并切回 fallback_app_id
  5. 返回 { did_work, needs_more, ui_dirty }，宿主按需统一 flush UI
```

#### Guest 侧两种编程模型统一兼容

宿主始终只调 `runner.step()`，但 Guest 开发者可按需选择风格：
- **回调式（Elm / React 风格）**：导出 `app_on_event(ev)`，处理完返回即等价于 `GH_STEP_WAITING`。
- **协程 / `while (true)` 风格**：Guest 写 `while (1) { ev = sys_wait_event(); ... }`，解释器执行到 `sys_wait_event` 时直接把 VM 挂起并返回 `GH_STEP_WAITING`，下一次 `runner.step(..., next_ev, ...)` 将新事件写入 VM 寄存器/缓冲后继续下一条指令。两种风格下宿主主权均不丢失。

#### 防卡机 4 道防线

| 防线 | 解决的问题 | 具体实现 |
|---|---|---|
| **1. 高频流留在 Native** | 触摸 60~120 Hz 坐标、音频 44.1 kHz DMA、网络千级 TCP 包灌爆 VM | LVGL 消化手势与滚动只发语义事件；MP3 在独立 I2S 任务播放；网络在后台 Worker 流式落盘 |
| **2. 队列 Coalescing 合并** | 进度条/下载百分比/播放时间/列表窗口高频更新堆积队列 | `gh_event_t.coalesce_key != 0` 时，同 `(type, coalesce_key)` 新事件直接覆盖队列中未消费旧项；按钮点击与异步完成设 `0` 严格 FIFO |
| **3. 指令预算切片（Gas）** | 插件逻辑重计算或死循环卡死 UI 与触发 ESP32 TWDT | 每次 `step` 严格限制指令数与单拍微秒上限；单事件累计超 `fault_timeout_ms` 直接隔离强杀 |
| **4. 帧末 UI 批处理** | 单次交互触发多步属性变更导致墨水屏反复局部刷新 | VM 内批量写入 Patch 指令，宿主在本拍结束后根据 `ui_dirty` 统一 flush 一次 LVGL/EPD |

### 4.2 非阻塞异步并发模型与防幽灵回调

`Free-Ink/dessen` 默认对耗时 syscall 采取“挂起整个 VM（park）”策略。对于单一工具插件这很直观，但在阅读器中常见并发需求：
- 后台正在执行 `libweread` 进度同步或 `ibreader` 下一章预载；
- 与此同时，用户点击屏幕呼出 `BookSettingsSheet` 调整字号。

若整机被后台请求 `park` 住，前台 UI 就会假死。因此 InkOS 底层采用 **单线程确定性主循环 + 非阻塞 `req_id`**：

1. Guest 调用 `svc_start(svc_id, op, req) -> req_id`，L2 服务立刻把任务投递给宿主后台 Worker（FreeRTOS Task / POSIX 线程池）并返回，**不阻塞 VM**；
2. Guest 可继续响应任意 UI 点击、按键或发起其他异步任务；
3. 后台 Worker 完成后调用 `gh_complete_async(host, app_gen, req_id, status, payload, len)`；
4. **代际校验防幽灵回调**：每次切 App 宿主递增全局 `app_gen`。若旧 App 发起的下载在切到新 App 之后才完成，Host 检测到 `app_gen != current_app_gen`，静默丢弃该回调（必要时触发结果附带句柄的析构），彻底杜绝跨 App 状态串扰。

### 4.3 两级作用域句柄表与零拷贝数据面

- **代际编码**：`gh_handle_t` 为 32 位无符号整数，高 16 位为递增代际号（永不为 0），低 16 位为槽位索引。任何 `gh_handle_get(host, h, expected_type_id)` 同时校验槽位有效、代际匹配、类型匹配，杜绝恶意/Bug 插件伪造句柄或 use-after-free。
- **两级作用域**：
  - `GH_SCOPE_APP`：打开的书籍会话、页面 `SurfaceHandle`、临时封面/Blob、App 定时器。切 App 或崩溃时由宿主遍历槽表**一键强制析构**，保证零 PSRAM 泄漏。
  - `GH_SCOPE_SYSTEM`：后台共享音频引擎、系统字库池、全局网络连接状态。切 App 期间持续存活，所有 App 均可按接口访问。
- **零拷贝 `gh_surface_desc_t`**：像素格式直接对齐 `ibreader` 原生光栅输出（`GH_PIX_I1` / `GH_PIX_I4` / `GH_PIX_L8`，桌面可选 `GH_PIX_RGB565`），携带 `epd_hint`。未来新增漫画或 PDF 引擎时，只需同样产出 `GH_TYPE_SURFACE` 句柄即可直接复用 `ui_lvgl` 的 `<Canvas>` 渲染管线。

### 4.4 5 个固定核心原语 + 分域 `.api` IDL

Host Core 面向执行器固定只提供极简原语（`gh_guest_ops_t`），永不随业务增长而膨胀：

| 原语 | 职责 |
|---|---|
| `svc_bind(name, min_ver) -> svc_id` | 启动时探测宿主能力与主版本，支持缺失能力优雅降级 |
| `svc_call(svc_id, op, req, resp)` | 同步轻调用（提交 UI Patch、查询本地状态、句柄元数据） |
| `svc_start(svc_id, op, req) -> req_id` | 发起非阻塞后台任务，完成后收到 `GH_EV_ASYNC_DONE` |
| `handle_drop(h)` | 主动归还不再使用的宿主大对象句柄（如旧页 Surface） |
| `launch_app(app_id, args)` | 请求宿主切换前台应用（延迟安全执行） |
| `log_msg(level, msg)` | 诊断日志（受宿主限流） |

具体业务协议按领域拆分为独立 IDL 文件（`abi/ui_tree.api`、`abi/reader.api`、`abi/audio.api`、`abi/weread.api`），通过代码生成器同时生成：
- **Host 侧**：二进制编解码与 `gh_service_t` 分发桩；
- **Guest 侧**：强类型 C11（及未来 Rust/Zig）包装函数。新增引擎只需注册新 Service 并新增对应 `.api`，**Host Core 与 VM 解释器一行不改**。

---

## 5. 多 App 共享引擎与生命周期（ESP32 与 Linux 同构）

### 5.1 ESP32 共享模型与资源预算

在 ESP32-S31 (`470`) 上，InkOS 将整机固件运行为单一微内核宿主：

- **Flash 共享**：`Host Core`、`RV32IM 解释器 (~10–15 KB)`、`LVGL + ui_lvgl`、`ibreader + libikb`、`mod_audio`、`libweread` 在固件中**仅编译存留一份**；新增任意数量 App（放 SD 卡 `/apps/*.bin`）几乎不增加 Flash 占用。
- **RAM 零叠加（单前台槽位）**：同一时刻仅运行 1 个前台 App，复用同一块固定沙箱内存，RAM 峰值不随已安装 App 数量增长：

| 内存区域（ESP32-S31 `470` 估算） | 归属与生命周期 | 预估占用 | 说明 |
|---|---|---|---|
| **VM 前台沙箱内存（PSRAM）** | 单槽复用，切 App `memset(0)` | `128 – 256 KB` | 仅存 App 状态机、局部栈与小数据；大对象严禁入沙箱 |
| **Host Core（句柄表 + 事件队列）** | 宿主常驻（Internal RAM / PSRAM） | `< 16 KB` | 256 句柄槽 + 64 槽事件队列（内联 64 B） |
| **`ibreader` 活跃阅读池（PSRAM）** | `GH_SCOPE_APP`，切离阅读 App 自动释放 | 按当前书籍与 1~2 页帧缓冲动态分配 | 680×1212 `I4` 单页约 `~402 KB`；`I1` 约 `~101 KB` |
| **LVGL 控件树与渲染缓冲** | 宿主常驻，切 App 仅清空屏幕根节点 | 沿用现有 `470` 预算 | 统一管理局部脏区与 EPD 帧合成 |
| **`mod_audio` 后台播放缓冲** | `GH_SCOPE_SYSTEM`，切 App 存活 | `~32 – 64 KB` | 仅在播放激活时分配解码与 DMA 缓冲 |

### 5.2 延迟安全切 App 完整时序

为防止 Guest 在 syscall 调用栈内销毁自身运行内存，切 App 严格延迟到下一次 `gh_host_pump()` 顶部执行：

```text
Guest 调用 launch_app("weread", args)
   │
   └─> Host 记录 pending_switch = { "weread", args }，立即返回 GH_OK
       （当前 step 正常返回）

下一次 gh_host_pump() 顶部检测到 pending_switch:
   1. 若当前有运行中的旧 App：
      a. 投递 GH_EV_APP_PAUSE，给旧 App 有界预算（pause_budget_insns，如 20000 条指令）
         把轻量状态（book_id / page / 路由）写入持久化 KV；超时则跳过不阻塞切换。
      b. 依次调用已注册 L2 服务的 on_app_unload(ctx, host, old_app_gen)：
         - ui_lvgl      清空当前页面控件树根节点
         - mod_ibreader 取消 old_app_gen 的在途后台预载任务
      c. 遍历 Handle Table，强制析构全部 GH_SCOPE_APP 句柄（含未主动释放的 Surface/Doc）。
      d. 调用 runner.unload() 清空并重置前台 VM 沙箱内存。
   2. 递增 app_gen++（使所有残留旧异步 Worker 回调自动失效）。
   3. 清空队列中残留的旧 App 事件（保留系统级通知）。
   4. 通过 app_loader 打开新 App 镜像并调用 runner.load()。
      - 若加载失败，自动回落加载 fallback_app_id ("launcher")。
   5. 投递 GH_EV_APP_START（携带 launch_args），下一拍由新 App 接管首帧渲染。
```

### 5.3 典型场景走查

#### 场景 A：微信读书（`weread.bin`）与原生 InkBook（`inkbook.bin`）共享 `ibreader`

- **为何不做双 VM 跨沙箱 IPC**：在 ESP32 上同时驻留 `weread.bin` 和独立 `reader.bin` 会倍增沙箱内存并引入复杂 IPC 协议。
- **推荐方案（零跨 VM 开销、体验 100% 一致）**：
  1. 宿主的 `mod_ibreader`（`reader.v1`）和 `ui_lvgl`（`ui.tree.v1`）为两款 App 共同复用；
  2. 在 `apps/sdk/` 下抽出一份纯 Guest 侧静态组件库 `libreader_ui_guest`（封装正文页、翻页手势、`BookSettingsSheet`、目录抽屉、进度跳转）；
  3. `inkbook.bin` = 本地书架/目录浏览 + `libreader_ui_guest`（约 30 KB）；
     `weread.bin` = 扫码登录/云端书架/按章下载/同步冲突确认 + `libreader_ui_guest`（约 50 KB）；
  4. 桌面 `launcher.bin` 可聚合“最近阅读”，点击后通过 `launch_app("weread", {book_id})` 或 `launch_app("inkbook", {path})` 直达正文页。

#### 场景 B：MP3 后台播放跨 App 存活

1. 用户进入 `music.bin`，调用 `audio.v1` 的 `play("/sdcard/audiobooks/ch01.mp3")`，`mod_audio` 以 `GH_SCOPE_SYSTEM` 启动独立音频解码与 I2S 任务；
2. 用户按 Home 返回 `launcher.bin` 并切入 `weread.bin` 看书——`music.bin` 卸载且 VM 沙箱清零，但 `mod_audio` 持续播放不中断；
3. `weread.bin` 的顶栏状态控件可查询 `audio.v1` 显示正在播放曲目，物理按键或快捷面板可直接暂停/调音量。

### 5.4 Linux 与桌面同构交付

Linux 侧复用完全相同的 Host 与模块代码，支持两种启动模式：
- **整机设备模式**：`inkos-host --launcher`（与 ESP32 行为 1:1 一致，共享单套引擎与 VM 切换多个 `.bin` App）；
- **单应用进程模式**：`inkos-host --app /path/to/weread.bin`（作为普通桌面/Linux 单应用进程运行，对外隐藏 Launcher）。

---

## 6. 首批核心 Service 契约草案（ABI v0.1）

所有服务均通过 `svc_bind` 绑定，请求/响应采用紧凑定长头 + TLV/线性二进制编码（避免在 MCU 上高频解析 JSON）。

### 6.1 `ui.tree` (v1) — 宿主原生控件树 ABI

采用 **Retained Widget Tree + 增量二进制 Patch**，不每次全量重建（保滚动位置、焦点与 LVGL 局部脏区）：

- **同步操作（`call_sync`）**：
  - `UI_OP_BEGIN_PATCH` / `UI_OP_APPLY_BATCH`：单次调用提交一串紧凑指令：`CREATE(node_id, kind, parent_id)`、`SET_PROP(node_id, prop_id, val)`、`REMOVE(node_id)`、`MOVE(...)`、`COMMIT(epd_hint)`。
  - `UI_OP_GET_METRICS`：查询逻辑画布宽高、DPI、能力标志（是否支持 4-bit 灰阶、前光、震动马达）。
- **墨水屏首批最小原语集（12 个高语义控件，自带 84–100 px 大热区与墨水屏翻页规范）**：
  - 容器与结构：`Screen`、`TopBar`、`Column`、`Row`、`BottomSheet`、`ModalCard`
  - 交互与展示：`Text`、`RowBtn`、`SwitchRow`、`PillGroup`、`Image(blob_or_surface_handle)`、`Canvas(surface_handle)`
  - 虚拟化大列表：`ListView(item_count, page_size)` —— **严禁一次性创建数百个书架或上千章目录节点**；列表按当前可见页（墨水屏翻页式，不平滑滚动）向 Guest 发 `GH_EV_UI(LIST_REQUEST_RANGE, start, count)` 按需填充当前页 6~10 行。
- **回投事件（`GH_EV_UI`）**：`CLICK`、`LONG_PRESS`、`TOGGLE_CHANGED`、`PILL_SELECTED`、`SWIPE_PAGE(dir)`、`SHEET_DISMISSED`、`LIST_REQUEST_RANGE`。

### 6.2 `reader` (v1) — 基于 `ibreader` 的阅读引擎服务

- **句柄归属**：文档会话 `DocHandle` 与渲染页面 `SurfaceHandle` 均为 `GH_SCOPE_APP`。
- **典型操作拆分**：
  - **异步（`call_async`）**：`OPEN_BOOK(source_desc)`、`LOAD_CHAPTER(doc, ch_idx)`、`RENDER_PAGE(doc, loc, render_opts) -> SurfaceHandle`、`PREFETCH_NEXT(doc)`、`GET_TOC_RANGE(doc, offset, count)`。
  - **同步（`call_sync`）**：`SET_LAYOUT_STYLE(doc, font_size, line_height, margin, fmt)`、`GET_PROGRESS(doc)`、`RESOLVE_OFFSET(doc, ...)`。
- **与 `ibreader` 的映射**：`mod_ibreader` 内部直接持有 `rd_session_t` 与独立渲染 Worker；翻页渲染完成后将像素缓冲封装为 `GH_TYPE_SURFACE` 句柄并经 `gh_complete_async` 返回给 Guest，Guest 只需一条 `SET_PROP(canvas_node, PROP_SURFACE, surface_handle)` 即可零拷贝上屏，并在切页后 `handle_drop(old_surface)` 归还旧页显存。

### 6.3 `audio` (v1) — 后台共享音频服务

- **句柄/状态归属**：`GH_SCOPE_SYSTEM`，跨 App 存活。
- **操作**：`PLAY(path_or_url)`、`PAUSE()`、`RESUME()`、`STOP()`、`SEEK(ms)`、`SET_VOLUME(0..100)`、`GET_STATE()`。
- **事件通知（`GH_EV_SERVICE`）**：状态切换（`PLAYING/PAUSED/ENDED/ERROR`，`coalesce_key = 0`）与播放进度（`AUDIO_PROGRESS`，`coalesce_key = AUDIO_PROGRESS_KEY` 自动合并覆写，每 1 秒最多推送一次）。

### 6.4 `weread` (v1) 与通用书源的演进策略

- **Phase 0 ~ Phase 1（务实优先）**：将已通过严格离线与断电验收的 `libweread`（含 `WR_WITH_IKB` 与 `WRQ2` 同步状态机）直接封装为 `mod_weread`（`weread.v1`），保证 AES/ZipCrypto/DEFLATE 解密解压性能与零重复开发。
- **Phase 2（开放书源插件）**：补齐宿主 `net.v1`（流式 HTTPS）、`fs.v1`（沙箱路径访问）与 `kv.v1`（按 App 隔离的持久化配置）后，OPDS、RSS、Calibre-Web 等轻协议书源可直接用纯 Guest 字节码实现，无需修改宿主固件。

---

## 7. 执行载体与 Tiny VM 演进设计

### 7.1 为什么选择极小 RV32IM 解释器（参考 `Free-Ink/dessen` 思路）

| 维度 | RV32IM 软解释器（推荐） | 轻量脚本（Berry / Lua 5.4） | 原生 ELF 插件 |
|---|---|---|---|
| **固件 Flash 开销** | **极小（~10–15 KB）** | 中等（~70–120 KB） | 中等（符号表 + 重定位） |
| **跨架构兼容（S3/S31/ARM/x86）** | **单一 `.bin` 全平台通跑** | 通跑 | **不兼容** |
| **内存隔离与 GC 抖动** | **定长线性沙箱、零 GC** | 存在 GC 停顿与跨界绑定成本 | 无内存保护，易崩整机 |
| **指令级防死循环（Gas）** | **天然精确计数** | 需额外 hook 改造 | 几乎无法安全中断 |
| **开发语言** | C11 / Rust / Zig（强类型、复用现有 C 经验） | Lua / Berry | C / C++ |

> **关键说明：即便 ESP32-S31 本身就是 RISC-V，仍坚持使用软解释器执行 Guest**。原因有三：
> 1. 保证严格沙箱边界（访存边界检查与指令 Gas 计费），防止插件越界毁坏宿主内存；
> 2. 保证与 ESP32-S3（Xtensa）、树莓派（ARM）、macOS（Apple Silicon）完全二进制一致；
> 3. 控制面每次点击/翻页仅执行数千条指令，解释执行在 240 MHz MCU 上耗时低于 `0.2 ms`，对墨水屏交互完全无感。

### 7.2 开发体验补齐与未来扩展性

- **编译型热重载体验**：单个 C11 Guest App 编译为 RV32IM `.bin` 通常低于 `0.5 s`；配套开发期脚本监听源码变更，自动编译并通过 USB/Wi-Fi 热推至设备并触发 `gh_host_request_switch` 重载当前 App，兼得编译型强安全与近脚本级迭代速度。
- **无头确定性录制回放**：因为 Guest 与宿主只通过 `gh_event_t` 流和二进制 UI Patch 交互，模拟器可在无窗口模式下录制输入序列、断言每一步生成的 UI 树与 `reader` 调用，在 CI 中毫秒级跑完 UI 回归测试。
- **不与单一 VM 锁死**：所有内核逻辑只认 `gh_runner_t`；若未来需要脚本体验，只需新增一个 `berry_runner` / `lua_runner` 将脚本绑定到相同的 `gh_guest_ops_t` 与二进制 UI Patch 编码器即可。

---

## 8. 仓库拓扑、代码边界与分阶段路线图

### 8.1 仓库演进策略

1. **孵化期（Phase 0 ~ Phase 1）：`PseudoPower/inkos` 单仓推进**
   - 在 `abi/` 高频演进期间，将 `abi/`、`runtime/`、`modules/`、`ports/`、`apps/` 放在同一个仓库内协同迭代，单 PR 同步修改 ABI + 宿主 + 模拟器 + App 并跑通端到端测试。
   - `inkbook`、`ibreader`、`libweread` 保持外部只读依赖，严禁拷贝源码进本仓。
2. **铁律隔离边界（保证未来零痛点拆仓）**
   - `apps/` 下任何代码**禁止** `#include` `runtime/`、`modules/`、`ports/`、`lvgl` 或 `ibreader` 的私有头文件，仅允许依赖 `abi/` 与 `apps/sdk/`（由 CMake 目标可见性与 CI 规则强制校验）。
3. **拆仓触发条件**
   - **独立 VM 仓（如 `PseudoPower/inkvm`）**：进入 Phase 1 实现极小 RV32IM 解释器时独立建仓，作为通用沙箱组件引入 `runtime/runners/rv32vm/`。
   - **独立应用仓（如 `PseudoPower/firmware-apps`）**：待 `abi/` 冻结至 `v1.0` 且真机稳定运行 SD 卡 `.bin` 后，通过 `git subtree split` 将 `apps/` 拆出并面向第三方插件开放。

### 8.2 分阶段实施路线与验收标准

#### Phase 0：微内核宿主 + 最小 ABI 闭环（纯 Native Runner，不上 VM）

**交付内容**：
- 实现 `runtime/` 核心（`glue_host.c`、代际句柄表、Coalescing 事件队列、`native_runner`、延迟 App 切换）及全离线单元测试（含 ASan/UBSan）。
- 定义 `abi/` 首版契约（`ui_tree.v1`、`reader.v1`、`audio.v1`）及二进制编解码辅助库。
- 实现 `modules/ui_lvgl`、`modules/mod_ibreader`、`modules/mod_audio`（桌面先用 Mock/SDL 音频）与 `ports/posix_sdl` 模拟器。
- 编写最小闭环 Demo Apps：`launcher` + `inkbook_reader` + `music`（验证多 App 切换、零拷贝翻页、切 App 后音乐不断音、故意触发超时/泄漏时自动回收与回落 Launcher）。
- 接入 `ports/esp32_470` 在真机跑通同一套 Native 闭环。

**验收标准**：
- [ ] `glue_host` 单测覆盖：代际句柄防 UAF、切 App 自动回收全部 `GH_SCOPE_APP` 句柄（零泄漏）、`app_gen` 丢弃幽灵异步回调、事件 Coalescing 合并、预算超限强杀并回落 Launcher。
- [ ] `apps/` 零宿主/LVGL/引擎私有依赖，桌面 SDL2 模拟器与 `470` 真机跑通 `launcher <-> inkbook_reader <-> music` 自由切换。
- [ ] 连续切换 App 100 次后，ESP32 PSRAM 与内部 RAM 无净增长；音频在切进阅读器后持续播放不卡顿。

#### Phase 1：接入极小 RV32IM VM（真机免刷机多 App）

**交付内容**：
- 独立起仓实现极小 RV32IM 解释器（含访存越界保护、Gas 指令预算计数、`ecall` 路由与 `yield` 挂起），接入 `runtime/runners/rv32vm/`。
- 建立 RV32IM App 构建链（C11 -> `.bin`），将 Phase 0 的 `launcher`、`inkbook_reader`、`music` **零业务改动**编为 `.bin` 放入 SD 卡 `/apps/`。
- 接入 `modules/mod_weread` 与 `apps/weread`，验证 `weread.bin` 与 `inkbook.bin` 共享 `ibreader` 与 `libreader_ui_guest`。
- 提供 PC 端增量编译 + 热推 `.bin` 工具与无头 UI 录制回放测试。

**验收标准**：
- [ ] 同一份 `.bin` 字节码未经重编译，在 macOS 模拟器、ESP32-S31（`470`）与 ESP32-S3（`397`）三端一致运行。
- [ ] 故意注入越界写与 `while (1) {}` 的恶意 `.bin`，宿主均在 `< 500 ms` 内隔离强杀并安全退回 `launcher.bin`，不触发整机重启。
- [ ] `weread.bin` 后台同步/下载章节期间，前台呼出排版设置弹窗与翻页零阻塞。

#### Phase 2：生态扩展与拆仓冻结

**交付内容**：
- 冻结 ABI `v1.0`；按需补充 `net.v1` / `fs.v1` / `kv.v1`，支持纯字节码书源插件（OPDS / RSS 等）。
- 扩展新领域引擎（如漫画/PDF 引擎，复用 `GH_TYPE_SURFACE` 零拷贝上屏）与 Linux 侧可选 `.so` 模块加载器。
- 将 `apps/` 拆分为独立 `firmware-apps` 仓库并发布插件 SDK 文档。

---

## 9. 待收敛开放问题

在进入 Phase 0 编码前，以下 5 项实现细节需结合真机联调进一步拍板：

1. **大事件 Payload 策略**：`gh_event_t` 内联缓冲初定 `64 B`（覆盖绝大多数点击/状态/句柄传递）；当异步完成结果或启动参数超过 `64 B`（如目录切片、长 URL）时，约定统一通过 `GH_TYPE_BLOB` 句柄传递并在 Guest 读取后释放。
2. **`APP_PAUSE` 预算与持久化机制**：切 App 前给旧 App 的 `pause_budget_insns` 初定 `20,000` 条指令；需同步敲定轻量 `kv.v1` 同步写入上限（避免在切 App 路径触发慢 Flash 擦写阻塞主线程）。
3. **二进制编解码工具选型**：`abi/*.api` 倾向手写极简 Python 代码生成器（类似 `Free-Ink/dessen`，零外部工具依赖、生成纯 C11 零拷贝结构体与打包函数），待在 Phase 0 首份 `ui_tree.api` 落地时定稿。
4. **字体资源归属**：LVGL UI 字体与 `ibreader` 正文字体均占用大量 Flash/PSRAM，建议由宿主维护统一的 `GH_SCOPE_SYSTEM` 字体管理器，按字体 ID 供 `ui_lvgl` 与 `mod_ibreader` 共享，避免双份加载。
5. **SD 卡 `.bin` 完整性校验**：Phase 1 加载 SD 卡微应用时，文件头需包含魔数、ABI 最低版本、代码/只读数据/堆上限声明与 CRC32 校验，防止损坏镜像进入执行器。
