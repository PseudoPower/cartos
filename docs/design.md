# CartOS 架构与详细设计（v0.6 Draft）

**CartOS 是面向嵌入式设备的应用运行平台。** 它运行在现有操作系统之上，向应用提供统一的生命周期、资源管理和服务接口。产品固件和桌面程序可以复用同一套 CartOS Core 与应用 ABI，按需装配执行器和原生服务。

本文约定 Core、系统服务、APP 私有库与产品宿主的边界，说明如何检查卡带依赖、切换应用并恢复故障。设计取舍及与 Linux、seL4、Android、CrossPoint Reader 的比较见[架构定位与系统对比](positioning.md)。

当前处于 [Phase 0](phase0-plan.md)。macOS 和 Linux 桌面宿主已支持[原生应用与 VM 卡带混用](a0-plan.md)，ESP32 真机移植见 [M4 计划](m4-plan.md)。

> **v0.6** 允许原生应用与 `.cart` 在同一宿主内混用（§7.3）。`cart_host_cfg_t` 按架构登记多个执行器，Core 依据清单选择。原生入口只认内置应用表，源清单不再填写架构和镜像大小。宿主 C 接口需要重新编译，Guest ABI 不变。
>
> **v0.5** 增加资源账户、宿主内存配额和实际授予值。Manifest 声明需求，Profile 决定上限，服务为每次分配保留原始账户。宿主 C 接口需要重新编译，Guest 仍使用原有 7 个原语。
>
> **v0.4** 采纳 [R2 评审](2026-12-31-review-r2.md)，补齐镜像、任务和页面的所有权，统一截止时间、派发顺序、预检诊断和 Launcher 目录契约。§5.1 给出 ESP32 内存预算的计算口径。宿主 C 接口有变更，Guest 的 7 个原语保持不变。
>
> **v0.3 修订说明**：将 Core 的公开头文件迁至 [`core/include/cart_host.h`](../core/include/cart_host.h) 与 `core/` 独立构建边界对齐；在头文件中正式补齐 `cart_manifest_t`（拆分 `ram_bytes` 与 `image_bytes`）、统一预检函数 `cart_host_check_manifest()`、两段式同句柄加载器（消除 PREFLIGHT/LOADING 之间的 TOCTOU）、`cart_host_mode_t` / `home_app_id` / `cart_stop_reason_t`、`authorize_svc` 授权钩子、`CART_EV_LAUNCH_FAILED`、`svc_bind` 精确 `major_ver` 形参以及两段式安全停机 `cart_host_shutdown()`；并在 §6.4 明确方案 C 的通用 `crypto.v1` 与 Guest 内部协同协程迁移路径。
>
> **v0.2 修订记录**：已吸收 [第一轮宿主接口评审（2026-12-31-review-r1）](2026-12-31-review-r1.md) 的全部 6 项 P1/P2 意见。

---

## 目录

1. [定位、目标与首个参考产品画像](#1-定位目标与首个参考产品画像)
2. [核心架构原则](#2-核心架构原则)
3. [架构分层与产品边界](#3-架构分层与产品边界)
   - [系统 APP 与原生系统 UI](#32-系统-app-与原生系统-ui)
   - [ESP32 固件与板级适配](#33-esp32-固件与板级适配)
   - [系统服务与 APP 私有库](#34-系统服务与-app-私有库)
   - [Profile 产品配置](#35-profile-产品配置)
   - [Manifest 与运行时依赖检查](#36-manifest-与运行时依赖检查)
   - [宿主内存需求与授予](#37-宿主内存需求与授予)
4. [应用运行核心设计（`cart_host`）](#4-应用运行核心设计cart_host)
   - [资源账户与内存归账](#46-资源账户与内存归账)
5. [共享资源与宿主生命周期](#5-共享资源与宿主生命周期)
   - [ESP32 共享模型与资源预算](#51-esp32-共享模型与资源预算)
   - [macOS 与 Linux 原生宿主](#54-macos-与-linux-原生宿主)
6. [首批核心 Service 契约草案（ABI v0.1）](#6-首批核心-service-契约草案abi-v01)
   - [WeRead 与 libweread 的方案 C](#64-weread-与-libweread-的方案-c)
   - [应用目录](#65-catalog-v1-只读应用目录)
   - [按键](#66-按键)
7. [执行载体与 Tiny VM 演进设计](#7-执行载体与-tiny-vm-演进设计)
   - [原生与 VM 应用混用](#73-原生与-vm-应用混用)
8. [仓库拓扑、代码边界与分阶段路线图](#8-仓库拓扑代码边界与分阶段路线图)
9. [待收敛开放问题](#9-待收敛开放问题)

---

## 1. 定位、目标与首个参考产品画像

### 1.1 什么是 CartOS

- **CartOS Core（`cart_host`）** 是宿主调用的纯 C11 应用运行核心，可独立编译为 `libcartos.a`。它管理应用生命周期、事件派发、执行预算、服务注册、资源配额、句柄、异步请求和故障状态转换。
- **CartOS 平台** 包含 Core、应用 ABI、SDK、加载器、可插拔执行器及原生服务。无屏音频设备可以省去 UI 和阅读服务。
- **产品宿主（Host）** 组装这些组件并驱动主循环，选择可用能力、初始应用和退出策略。ESP32 上由产品固件承担，macOS 和 Linux 上由原生进程承担。
- **应用（Guest）** 通过 ABI 调用宿主。Launcher、Settings 和普通业务应用都遵守这条边界。受信任的 C 应用可以编入宿主，独立分发的 `.cart` 由 VM 执行。两种形态可以共存，每个宿主实例同时最多执行一个前台应用（§7.3）。

**CartOS 借鉴了微内核的设计思路，把通用机制与具体服务分开。** Core 管理事件和资源，可替换的原生服务提供 UI、排版和音频等能力。底层操作系统内核调度线程，平台分配器提供实际内存，设备驱动通过平台适配器接入服务。Core 只在宿主调用 `cart_host_pump()` 时推进应用执行。

**服务接口本身不提供内存隔离。** 原生服务通过 C 接口注册，通常与 Core 共享地址空间。服务调用不要求跨进程通信，注册服务也不会建立独立的保护域。VM 可以限制卡带访存和指令执行，原生回调仍需主动返回。原生模块故障可能影响整个宿主。

### 1.2 首个官方参考硬件与生态底座

CartOS 的首个落地验证目标直接对接 `PseudoPower` 现有五仓沉淀的硬件与纯 C11 核心库：

| 仓库 / 硬件 | 现有核心职责 | 在 CartOS 首个参考配置中的角色 |
|---|---|---|
| `PseudoPower/inkbook` | `.ikb` / `.ikc` 二进制电子书容器（`libikb`） | 外部只读核心依赖 |
| `PseudoPower/ibreader` | 零浮点 CJK 混排、原生 `I1/I4/L8` 软光栅（`< 512 B` 栈预算） | 封装为 L2 模块 `mod_ibreader`（`reader.v1`） |
| `PseudoPower/libweread` | 微信读书协议、流式清洗、离线缓存与 `WRP/WRQ` 同步（`wr_hal_t`） | WeRead 私有依赖。早期可用 `mod_weread` 过渡，长期将协议与策略编入卡带（§6.4） |
| `PseudoPower/weread-app` | 现有微信读书客户端与 `rd_source_weread` | 保留书源适配的业务归属，作为迁移和验收基线 |
| `PseudoPower/eink-firmware` | 现有板级固件（`470` / `397` / `397-lite`） | 保留现有产品基线，后续由固件入口集成 CartOS 并接入 `eink_bsp` |

**首批目标运行平台**：

| 平台 | 架构 / OS | 关键硬件与资源特征 |
|---|---|---|
| **Metalio E-Ink4-Plus (`470`)** | ESP32-S31（RISC-V） / ESP-IDF 6.1 | 16 MB Flash（单 OTA 槽约 4.375 MiB）、Octal PSRAM @ 200 MHz、4.7" 并口屏 ED047TC2（物理 1216×684 / 竖屏逻辑 680×1212）、EPDiy + TPS65185、FT6336U 触控、冷暖前光、TCA9555 实体键、震动马达、I2S 音频、SDMMC 4-bit |
| **Metalio E-Ink 4 (`397` / `397-lite`)** | ESP32-S3（Xtensa） / ESP-IDF 5.x | 3.97" SPI 墨水屏、资源较 `470` 更紧凑 |
| **未来通用嵌入式板卡** | ESP32-S3/S31/P4 / ARM Linux | SPI/RGB LCD、OLED、旋钮/实体键、传感器、音频设备（复用同一套 CartOS Core，仅换 L1 BSP 与 L2 模块） |
| **原生桌面宿主** | macOS / Linux | POSIX 平台适配与 LVGL / SDL2 窗口。支持整机与单应用两种运行模式，也可用于无头回放测试 |

### 1.3 为什么不继续走“原生 ELF 插件”路线

`eink-firmware` 已有面向 SD 卡的原生 ELF App 机制，但原生机器码路线存在三个根本限制：
1. **不跨芯片架构**：ESP32-S3（Xtensa）、ESP32-S31（RISC-V）、树莓派（ARM）、macOS（arm64）必须分别编译与分发；
2. **无内存沙箱与超时隔离**：插件野指针或死循环直接带崩整机（Guru Meditation / Task Watchdog 重启）；
3. **紧耦合固件内部符号**：固件升级或 LVGL 内部变更容易导致旧 ELF 二进制失效。

这里放弃的是**从外部加载原生机器码**。随宿主一起编译、只调用应用 ABI 的内置原生应用仍受支持，见 §7.3。

### 1.4 设计目标（Goals）

1. **应用运行核心可复用**。`cart_host` 不依赖显示设备和业务引擎。阅读器、掌机、音频播放器和嵌入式 Linux 终端可按需装配服务与 UI 后端。
2. **统一视觉与设备质感**：不向卡带下放像素级画框原语，而是由宿主提供原生控件树 ABI，让所有卡带天然共享一致的交互手感、主题、触控热区、震动与显示刷新策略。
3. **MCU 多应用共享重引擎与 VM**：固件只存一份 `LVGL`、`ibreader`、`mp3` 与 Tiny VM 解释器；多款应用（如 `weread.cart`、`inkbook.cart`、`music.cart`）以极小字节码放 SD 卡，RAM 按单前台槽位复用，切应用零泄漏。
4. **确定性防卡机**：主循环由宿主掌握，高频物理/媒体流拦截在 Native 层，事件队列支持合并覆盖，可中断执行器受指令预算与单调时钟截止时间双重约束，慢速镜像加载移出主循环。
5. **执行器可替换**。原生与 VM 应用共用 ABI，模拟执行器用于验证预算和故障恢复。切换执行器无需改写应用业务逻辑。
6. **业务协议随卡带独立更新**。只要现有服务满足要求，微信读书协议变化时只需发布新版 `weread.cart`。

### 1.5 显式非目标（Non-Goals）

- **不替代底层操作系统**。任务调度、物理内存管理、TCP/IP 协议栈与驱动框架由底层系统提供。Core 管理应用事件、执行预算与服务资源归属。
- **不在 MCU 上实现原生 `.so` 动态链接器**：ESP32 上原生驱动、UI 后端、领域引擎全部编译期静态链接 + 启动时注册。
- **不在 VM 中跑重计算**：排版、软光栅、图片解码、压缩/加解密、音频解码、TLS 握手全部留在宿主 Native 侧。
- **每个宿主实例只运行一个前台应用**。桌面系统可以并行启动多个独立进程，各自持有 Core 实例与服务。

---

## 2. 核心架构原则

### 原则 A：逻辑边界（接口契约）与交付形态（静态 / `.so` / 字节码）分离

模块化依赖稳定的 C 接口契约，而不等价于把一切拆成 `.so`：

| 边界类型 | 跨越的层级 | 粘合机制 | ESP32 交付形态 | Linux / macOS 交付形态 |
|---|---|---|---|---|
| **宿主内部边界** | Host ↔ BSP/HAL、UI 后端、领域引擎、后台服务 | C11 vtable + `cart_register_service()` | **编译期静态链接**（单固件、零开销） | 静态链接，或按需通过 `dlopen` 调 `cartos_module_init()` |
| **宿主 ↔ 卡带边界** | Host Core ↔ 外置微应用 | 固定 7 个核心原语 + IDL 生成强类型桩 | Phase 1 起运行时加载 `.cart` 字节码 | ABI 和所需服务兼容时复用同一份 `.cart` |

`.cart` 不携带按 CPU 架构分发的原生扩展。桌面宿主可以自行装配受信任的原生服务，应用通过同一套 ABI 使用它们。

### 原则 B：控制面（VM）与数据面（零拷贝直通）彻底分离

帧缓冲、位图、整章正文和音频 PCM 在宿主服务之间直接传递。
- **VM 处理控制逻辑**，包括应用协议、状态机、页面路由、语义事件、UI Patch 与服务调用。
- **宿主管理大块数据**，用 `SurfaceHandle` 标识位图和帧缓冲。下载内容通过流或文件句柄交给原生服务，较大的只读元数据可用 `CART_TYPE_BLOB` 和 `blob_read()` 分块读取。

### 原则 C：宿主驱动主循环和执行器

所有 L2 引擎（`ui_lvgl`、`mod_ibreader`、`mod_audio`、未来传感器/BLE/游戏引擎）均注册在 **Host Capability Bus** 上，与 `cart_runner_t` 平级，而非隶属于某个 VM 实例：
- 宿主可绕过卡带直接响应系统级事件（物理音量键控音频、低电量弹窗、锁屏休眠）；
- 弹出旧卡带或强杀失控 VM 时，系统级后台服务（如 MP3 播放）不受影响；
- 无论底层是 ESP-IDF FreeRTOS 任务还是桌面 SDL2 主循环，均由宿主周期调用非阻塞的 `cart_host_pump()` 驱动。

### 原则 D：硬件特性折叠为语义提示

- **通用系统外设**（内存池、文件系统、网络/TLS、KV/NVS、时钟、随机数）：采用 C vtable 依赖注入，注入对应 L2 模块。
- **显示与交互专有外设**（如 EPDiy 波形 LUT、局部/全局刷新、`EpdContentPolicy`、OLED 省电、震动马达）：封装在 UI 后端与板级 BSP 之间。应用通过 ABI 传递与面板型号无关的 `cart_refresh_hint_t`（`AUTO / FAST / QUALITY / FULL`），由具体显示后端翻译为对应硬件行为。

### 原则 E：原生与 VM 双模编译

卡带源码可链接面向 Guest 构建的私有库。应用与私有库都通过 `abi/` 生成的客户端桩和 `sdk/` 访问宿主。执行方式由 `cart_runner_t` 决定，同一宿主可以同时装配两种执行器。
- **原生应用**通过 `native_runner` 在宿主内直接执行 C 回调。
- **VM 卡带**可由同一份 C 源码编译成 RV32IM 或 RV32IMC `.cart`，由 `rv32vm_runner` 解释执行。是否保留 `native_runner` 由产品决定。

---

## 3. 架构分层与产品边界

```text
L4  APP 与私有库             Launcher、Settings、阅读器、音乐及各自业务逻辑
            │ 应用 ABI（生成的客户端桩）
            ▼
L3  CartOS Core              事件、服务注册、句柄、异步槽、生命周期与预算
            ├── Runner / Loader 接口 ───▶ 宿主注入的执行器与加载器
            │ 服务调用
            ▼
L2  可选原生服务              UI、排版、音频、应用管理等
            │ 平台接口
            ▼
L1  平台适配                  ESP-IDF + eink_bsp 或 POSIX + SDL2
```

图中箭头表示调用关系。产品入口创建 Core 实例、注入平台接口并注册服务。L3 只依赖抽象接口，具体执行器、服务和板级代码由产品在构建或启动时选择。

### 3.1 CartOS Core 与宿主装配

| 组件 | 职责 | 如何接入 |
|---|---|---|
| `core/` | 管理状态机、代际句柄、事件队列、异步槽、预算和服务注册表 | 编译为独立的 `libcartos.a`。通过 `cart_sys_hal_t` 取得内存、单调时钟、锁和可选唤醒函数 |
| `runtime/` | 解析应用 ID、加载镜像并运行应用 | 宿主提供一个 `cart_app_loader_t`，并为每种要支持的架构提供一个 `cart_runner_t`。静态应用表、文件路径和 RV32IM 指令解释均在 Core 外 |
| `modules/` | 承载 UI 控件树、排版、音频、网络等能力，按需维护跨应用状态 | 通过 `cart_register_service()` 注册。服务直接取得所需平台接口，帧缓冲和音频流留在宿主 |
| `ports/` | 把具体 OS、窗口、文件和外设操作适配为 Core 或模块所需的接口 | ESP32 端对接 ESP-IDF 与 BSP，桌面端对接 POSIX 与 SDL2 |
| 产品入口 | 创建和销毁宿主，选择模块、首个应用、恢复策略，驱动 `cart_host_pump()` | 由 `hosts/` 中的参考程序或外部产品固件实现 |

独立测试 Core 时，无头程序只需提供最小系统 HAL 和模拟的执行器、加载器。测试无需 ESP-IDF、BSP、SDL2、LVGL、业务引擎或真实 VM。Core 可以传递 `Surface` 句柄和刷新提示，像素绘制、刷新时机与设备波形由 UI 服务和平台适配器处理。

### 3.2 系统 APP 与原生系统 UI

**桌面由可替换的 Launcher APP 实现。** Launcher 和 Settings 都是系统 APP。二者与普通卡带共用前台槽、事件模型、应用 ABI 和资源回收规则。宿主按产品策略授予必要能力。预装到 Flash 或命名为 `launcher` 本身不授予额外权限。

| 使用场景 | 前台 APP | 跨应用保留的宿主职责 |
|---|---|---|
| 桌面 | Launcher 展示应用图标、布局、壁纸和最近阅读，通过 `launch_app` 请求切换 | 应用管理服务通过 §6.5 的 `catalog.v1` 提供只读应用目录。加载器把应用 ID 解析为镜像 |
| 设置 | Settings 展示网络、音量、前光和休眠选项 | 系统服务校验请求、保存偏好，调用平台接口执行操作 |
| 全局交互 | 当前应用处理页面内的点击、翻页等语义事件 | 宿主处理 Home、全局音量键、低电量提示、快捷面板与锁屏。哪个键有哪个作用见 §6.6。原生系统 UI 无需占用第二个前台槽 |
| 故障 | 故障应用无法再负责绘制或导航 | Core 清理应用资源并报告状态，宿主选择回到桌面、显示恢复界面或结束进程 |

在整机模式下，从桌面打开阅读器会卸载 Launcher 并回收其 `CART_SCOPE_APP` 资源。返回桌面时重新启动 Launcher，由它从服务读取需要恢复的状态。播放任务归音频服务所有，切换不打断播放。产品也可以跳过桌面，直接启动唯一的应用。

### 3.3 ESP32 固件与板级适配

`eink-firmware` 是现有产品基线。目标依赖方向为 **产品固件 → CartOS** 和 **产品固件 → `eink_bsp`**。CartOS 的通用代码不反向引用 `eink-firmware/main/`、板型宏或驱动头文件。仓库内的 ESP32 参考入口用于验证集成方式，量产镜像仍由产品固件构建和发布。

- **BSP 提供硬件操作**，包括引脚与供电、屏幕、触摸、按键、前光、存储和芯片睡眠。BSP 无需识别应用、菜单或恢复页面。
- **产品固件决定设备行为**，负责启动、分区、OTA、任务编排、资源预算和电源策略。例如，固件依据空闲时间决定何时休眠，BSP 执行芯片睡眠操作。
- **CartOS 提供应用运行环境**。以调节前光为例，Settings 调用服务，服务处理亮度值并调用平台接口，板级驱动输出 PWM。Core 负责将调用转给已绑定的服务。

以 ESP32-S31 `470` 为例，规划的固件启动顺序如下。

1. `app_main()` 初始化存储、内存池、显示、输入与音频等板级资源。
2. 注入系统 HAL、各架构的 Runner 和非阻塞加载器，配置内置桌面的 `fallback_app_id`，调用 `cart_host_create()`。
3. 按 Profile 选择并注册服务，对首个应用和内置恢复桌面检查依赖，通过 `cart_host_start()` 请求启动。`cart_host_start` 拥有未被受理的首次请求：若 `begin_inspect` 同步拒绝，整机模式尝试内置 `fallback_app_id` 一次，单应用模式以 `CART_STOP_PREFLIGHT_FAILED` 停止。`cart_host_request_switch()` 仍同步返回该错误，调用方可重试；后续切换的同步拒绝不会自动回落。
4. FreeRTOS UI 任务调用 `cart_host_pump(host, 50000, 4000)`，根据 `ui_dirty` 刷新，根据 `stop_reason == CART_STOP_FALLBACK_FAILED` 进入原生恢复流程。

**正常返回和故障恢复可以使用不同的桌面。** 整机固件在 Flash 中保留内置 Launcher。Phase 1 支持从 SD 卡加载替代桌面，两者使用不同的应用 ID。

- 开机、按 Home 或普通应用正常退出时，宿主启动产品选定的桌面。
- 若目标依赖预检失败，保留仍在运行的前台应用。冷启动失败、卸载后加载失败或运行故障时，宿主通过 `fallback_app_id` 直接选择 Flash 内置的 `launcher.cart`，避免再次打开损坏的外部文件。冷启动时若首次 `begin_inspect` 同步失败，由 `cart_host_start` 接手：整机尝试内置桌面一次，单应用报告 `CART_STOP_PREFLIGHT_FAILED`。
- 装有 VM 的产品建议把兜底桌面做成内嵌 Flash 的 `.cart`。它崩溃时由 VM 拦下并转入原生恢复界面，原生桌面崩溃则可能让整机反复重启。
- 内置桌面也无法运行时，宿主停止重试，由原生系统 UI 提供恢复入口。恢复界面不依赖任何卡带或外置存储。

**双线合流与切流路径**：为避免现网演进与下一代平台产生全栈双写，`inkbook`、`ibreader`、`libweread` 与 `components/eink_bsp` 作为共享底座保持单向演进；`eink-firmware` 通过同仓编译期双入口（`LEGACY` 与 `CARTOS` 共用 `eink_bsp` 和解耦后的 `sysmgmt`）寄生合流，并先以阶段 B（宿主静态编入 `mod_weread` 配合 `weread.cart`）抢先追平现网并冻结旧 UI 壳层，再推进至 Phase 2 的方案 C。具体解耦清单与实施步骤见 [M4 与双线合流实施计划](m4-plan.md)。

### 3.4 系统服务与 APP 私有库

依据谁定义行为、谁需要独立升级来划分职责。即使一个库暂时静态链接进 ESP32 固件，也可能仍由某个 APP 维护。

| 边界 | 判断标准 | 交付与依赖 |
|---|---|---|
| Core | 不含特定设备、显示或业务语义的运行机制 | 独立构建，只提供生命周期、资源、事件、服务注册与调用等机制 |
| 标准系统服务 | 跨领域的基础能力，由平台维护通用契约 | Standard 配置提供 `ui.tree`、`fs`、`kv`、`timer`。更小的产品可以裁剪 |
| 可选系统服务 | 按产品选用的网络、媒体、阅读或设备能力 | 产品选择原生模块。不同阅读引擎可实现 `reader.v1`，音乐播放器可省略整个阅读服务 |
| APP 私有库 | 由应用决定业务规则、数据格式和更新节奏 | 随 APP 一起构建，链接进原生应用目标或编入卡带字节码。过渡期使用的原生服务须显式声明 |

**编译依赖和运行时依赖分别管理。** 构建系统解析库、头文件和链接关系。例如，`mod_ibreader` 链接 `ibreader` 和 `libikb`，宿主负责让其内部依赖就绪。只有模块初始化成功且能履行契约，才注册 `reader.v1`。APP 对阅读引擎的依赖只写 `reader.v1`，无需指定库名或引擎版本。私有库经 ABI 调用的服务也要计入 APP 的 Manifest。

### 3.5 Profile 产品配置

Profile 是宿主的构建预设，位于 `profiles/`。产品选择一个预设，增减模块或替换实现，再生成原生链接目标和启动注册表。以下服务名省略了 `.v1` 后缀。

| Profile | 默认组成 | 示例用途 |
|---|---|---|
| Minimal | Core、最小 HAL、加载器与至少一个执行器。Native Runner 与 VM 按产品需要选装 | 无屏设备、Core 测试 |
| Standard | Minimal 加 `ui.tree`、`fs`、`kv`、`timer` | 通用交互设备 |
| Reader | Standard 加 `reader`、`image`、`http`、`archive`、`crypto` | 本地阅读与在线书源 |
| Audio | Standard 加 `audio`、`http` | 音乐播放器 |
| Desktop | Reader 和 Audio 的并集 | macOS / Linux 完整参考宿主 |

`fs` 限制应用可访问的路径，`kv` 按应用隔离键值存储。`http` 提供流式 HTTP(S) 访问，`archive` 提供通用归档读取与解包，`crypto` 提供无业务语义的通用流式加解密与哈希（如 AES-128-CBC、PKWARE ZipCrypto、SHA-256/HMAC，避免在 VM 软解释器里直接解密数 MiB 数据流）。前光等硬件服务由产品按实际能力另行添加。`weread.v1` 不属于任何标准预设。Profile 与 `--launcher`、`--app` 这两种启动模式互相独立。

使用参考 Launcher 的产品额外装配 `catalog.v1`，并让 Launcher 在自己的清单中声明它。无桌面的单应用产品可省略目录服务。预设描述目标组合，Phase 0 只注册本阶段已就绪的服务。

构建时校验模块的原生依赖和内置应用的要求，尤其要保证内置 Launcher 可在没有 SD 卡时启动。启动后以**实际注册且对目标 APP 可用的服务**为准。即使选择了 Reader 预设，阅读引擎也可能被裁掉或初始化失败。反过来，Audio 产品添加兼容服务后也可以运行阅读应用。

产品还要把资源策略编入 `cart_host_cfg_t.memory`，并给每个注册的 `cart_service_t.memory` 配置单应用上限和共享、后台记账权限。两者在启动时固定。相同服务组合可以配不同的资源额度。实际生效的策略随宿主提供，卡带不能提交自己的 Profile。选用某个预设本身不承诺可用字节数。

### 3.6 Manifest 与运行时依赖检查

每个应用都携带一份可在执行应用代码前读取的 Manifest。开发者维护一份 JSON 源清单。构建内置原生应用时，工具根据清单生成静态描述符。打包 VM 卡带时，工具将同样的字段写入 `.cart` 元数据区。下例展示方案 C 的目标清单，版本与内存值仅作示例。

```json
{
  "id": "weread",
  "name": "微信读书",
  "version": "1.2.0",
  "runtime": { "abi": 1, "ram_bytes": 262144 },
  "resources": {
    "host_memory_min_bytes": 1572864,
    "host_memory_preferred_bytes": 3145728
  },
  "requires": {
    "ui.tree": 1, "reader": 1, "http": 1, "fs": 1,
    "kv": 1, "timer": 1, "archive": 1, "crypto": 1
  },
  "optional": { "audio": 1, "frontlight": 1 }
}
```

- `icon`（可选）是与 JSON 放在一起的 PNG 文件名，96 × 96，单色，白底黑字。工具把它转成 16 级灰度共 4,608 B：原生应用编成 `<符号>_icon` 数组，`.cart` 写进类型为 4 的 `ICON` 段，启动应用时不读。小屏设备取它缩小一半的版本。没有图标时桌面显示名称的第一个字。格式见 [`cart_icon.h`](../modules/include/cart_icon.h)。
- `scenes`（可选）声明按键在应用的某些页面里有另外的作用，见 §6.6。最多 4 个场景，每个场景最多 8 个自己的动作：`{"id": "reading", "name": "阅读", "actions": [{"id": 64, "name": "目录"}]}`。动作编号在 64–127 之间。原生应用编成 `<符号>_scenes`；`.cart` 为每个场景写一条类型 `0x8009` 的清单记录，格式版本不变，旧文件照常加载，旧宿主跳过不认识的记录。一条记录损坏时只丢掉这个场景。
- `id` 是用于加载的稳定应用标识，含结尾 NUL 不超过 `CART_APP_ID_MAX` 字节。`version` 是应用发布版本，与应用 ABI 和服务版本分别管理。
- `runtime.abi` 必须在宿主支持的应用 ABI 列表中。`arch` 标识执行器目标，`rv32im` 指 Guest 指令集，编入宿主的应用使用 `native`。
- **`arch` 和 `image_bytes` 属于某次构建，不写进 JSON**，写了会被当作未知字段拒绝。生成器从必填的 `--arch` 和可选的 `--image-bytes` 取值，写入最终清单。CMake 函数 `cartos_add_manifests` 固定生成 `native`。`.cart` 的这两项由加载器根据文件得出。上例的 `.cart` 构建假定为 131,072 B。
- `ram_bytes` 包含可写段、BSS、全部 Guest 栈和堆。`image_bytes` 是复制到 RAM 的只读代码和常量大小。XIP 必须为 0，需复制的镜像必须大于 0。Native 代码从不复制，只有加载器报告 `is_xip` 且该值为 0 时清单才合法。`max_app_ram_bytes` 和 `max_app_image_bytes` 分别限制这两项，配置值 0 均表示不限，等于上限可通过。只允许 XIP 的产品由加载器单独限制。预检按切换后可复用的单槽预算检查，实际装载还要核对段布局和可分配空间（§5.1）。
- `resources` 单独声明 APP 通过宿主服务占用的内存，包含同时存活的请求、文档、UI 和页面。它不重复计算 `ram_bytes` 或 `image_bytes`。缺失的字段按 0 处理，具体含义见 §3.7。
- `requires` 和 `optional` 按服务名声明协议主版本，二者不得重叠。`"reader": 1` 表示需要精确的 v1 契约。只有 v2 实现时，须显式注册 v1 兼容适配器才能满足请求。Manifest 不授予权限，宿主仍通过 `authorize_svc` 策略钩子按应用身份执行访问控制。

| 时机 | 检查与结果 |
|---|---|
| 安装或扫描 | 检查清单格式、ABI、执行器、内存与服务。Launcher 可展示缺失项并禁用不兼容的入口，缓存结果仅用于展示 |
| 启动前 | 无论从 Launcher、`launch_app`、`--app` 还是热重载进入，都按目标镜像与最新注册表复查。必需项不满足时拒绝本次启动，保留仍在运行的应用 |
| 运行时 | `svc_bind` 使用与预检相同的版本和访问规则，返回本次运行的服务 ID。缺少可选服务只关闭相应功能。已绑定的服务仍可能返回运行错误，例如网络断开时可转用本地缓存 |

若运行时无法绑定必需服务，应用应停止依赖该服务的操作并报告错误。对 WeRead 来说，缺少 `http.v1` 会阻止启动，暂时离线则允许打开本地书架。

统一入口为 `cart_host_check_manifest(host, expected_app_id, manifest, is_xip, &first, visit, ctx, &grant_bytes)`。扫描和启动按目录或请求中的 ID 核对清单。CLI 对已注册文件用目录 ID，独立文件可通过 `--expect-id` 指定。没有外部 ID 时只能校验声明自身的格式，须注明未核对外部身份。Core 只接收结构化清单。加载器将解析和 I/O 失败归为 `CART_PF_LOAD_ERROR`，保留 `io_err`。

1. 先检查字段边界、NUL 终止、计数、重复或重叠依赖、镜像布局、资源字段范围与次序及 ID。格式非法或 ID 不符时只报告 `CART_PF_MANIFEST_INVALID`，不再扫描数组或调用授权策略。诊断的 `app_id` 始终用预期 ID，未用字段及字符串尾部清零。
2. 合法清单依次检查 ABI、架构（是否装有对应执行器）、RAM、镜像、宿主内存、按声明顺序排列的必需项和可选项。用**目标应用**身份检查服务是否存在、精确主版本及授权，顺序和 `svc_bind` 相同。架构不符时 `expected` 报清单架构，`actual` 报宿主可运行的最小架构编号。服务多版本均不匹配时 `actual` 报最高已注册主版本，缺失填 0。
3. `visit(ctx, diag, optional)` 可为 `NULL`。提供时同步遍历每个问题，指针只在回调内有效，不重入宿主。`first` 只记录首个阻塞项，没有阻塞项时为 `CART_PF_OK` 并返回 `CART_OK`。非法清单返回 `CART_ERR_INVALID`，ABI 或服务版本不符返回 `CART_ERR_VERSION`，架构不符返回 `CART_ERR_INVALID`，可写区或镜像超限返回 `CART_ERR_NOMEM`，宿主服务配额不足返回 `CART_ERR_QUOTA`，缺失或拒绝分别返回 `CART_ERR_NOT_FOUND`、`CART_ERR_DENIED`。
4. 目录和 CLI 检查不修改启动诊断。只有实际启动检查写 `last_preflight_diag`。失败事件以 `arg0/arg1` 携带原因和 I/O 错误，`payload` 复制首项的 `expected/actual/app_id/detail_name` 共 64 B，不携带指针。

`out_grant_bytes` 可省略。预检成功时输出 §3.7 的静态授予值，任一阻塞项导致失败时输出 0。可选项和低于期望值的降级不改变返回码。

例如上面的清单在同 ABI、同架构且内存足够的 Audio 默认配置中，`cartos check` 应依次报告必需的 `reader.v1`、`archive.v1`、`crypto.v1` 缺失，另列可选的 `frontlight.v1`。单独缺前光仍可启动。

### 3.7 宿主内存需求与授予

`host_memory_min_bytes` 表示维持基本功能所需的最低额度。`host_memory_preferred_bytes` 表示启用预渲染等功能时希望获得的额度。两者为无符号 32 位字节数，解析时拒绝负数、小数和越界值。最低值 0 表示不要求最低额度，期望值 0 表示使用产品允许的上限。非零期望值小于最低值时，按 `CART_PF_MANIFEST_INVALID` 处理。旧清单缺失整个 `resources` 时相当于两项均为 0，仍受产品上限约束。

| 产品配置 | 限制范围 |
|---|---|
| `max_app_host_bytes` | 单个前台代际可使用的 APP 服务内存总量 |
| `app_pool_bytes` | 所有 APP 代际的合计，包括切换后尚未归还的旧任务和显示读取 |
| `system_pool_bytes` | 共享缓存等可动态增长的系统资源 |
| `background_pool_bytes` | 经产品批准跨 APP 存活的后台资源 |
| 服务 `max_app_bytes` | 每个 `(app_gen, svc_id)` 的 APP 子上限。`UINT32_MAX` 表示不额外收紧，所有版本的使用仍计入 APP 合计 |
| 服务 `allow_system / allow_background` | 允许该原生服务为特定的共享或后台工作记账，默认关闭 |

**上述任一字节上限为 0 时，该项没有额度。**旧字段 `max_app_ram_bytes` 和 `max_app_image_bytes` 保留 0 表示不限的既有语义。产品升级到 v0.5 时须显式配置用到的池与服务。各服务上限可以相加超过 APP 总额，每笔分配同时受两者限制。

**扫描与预检**只检查产品策略，不按当下堆余量判断兼容性。取 `cap = min(max_app_host_bytes, app_pool_bytes)`。若 `host_memory_min_bytes > cap`，返回 `CART_PF_HOST_MEMORY_EXCEEDED`，`expected` 填最低值，`actual` 填 cap，保留旧前台。否则静态授予值为 `min(cap, host_memory_preferred_bytes)`，期望为 0 时取 cap。目录与 CLI 可用此值提示降级，检查过程不扣额度。

**激活**时旧前台已经卸载。宿主在同一把锁内取得 `available = app_pool_bytes - 旧代际已预留 - 旧代际已提交`，再取 `grant = min(静态授予值, available)`。低于最低值时返回 `CART_ERR_BUSY`，不发布新代际，不派发 START，按卸载后加载失败处理。宿主不得把这个暂时状态缓存成永久不兼容。成功后该代际的 grant 固定，旧任务稍后归还额度也不自动放大它。

`CART_EV_APP_START.arg0` 以字节告知 Guest 实际授予值，原有启动参数仍放在 payload。Guest 可据此减少预取或缓存。额度只约束允许占用的总量，实际分配仍可能受服务上限、槽位、分区、连续空间和对齐影响。清单没有为各服务承诺最低份额。

以 §3.6 的 WeRead 为例，假设没有旧代际占用，且其他依赖全部满足。

| 产品 cap | 预检与启动结果 |
|---|---|
| 1 MiB | 拒绝，最低 1.5 MiB，当前上限 1 MiB |
| 1.5 MiB | 启动并降级，按需绘制、关闭预取 |
| 3 MiB 或 6 MiB | 授予 3 MiB，满足期望 |

若 `reader`、`ui.tree`、`http`、`archive` 的单应用上限分别为 2 MiB、512 KiB、512 KiB、256 KiB，四项共 3.25 MiB，但同时使用最多 3 MiB。加上 256 KiB 可写区与 128 KiB 非 XIP 镜像，这个 APP 的三项预算合计为 **3.375 MiB**。其中已包含为它分配的页面。共享字体、后台音频和物理显示缓冲另计。

---

## 4. 应用运行核心设计（`cart_host`）

当前 v0.6 纯 C11 接口定义见 [`core/include/cart_host.h`](../core/include/cart_host.h)。下文给出状态机、预算约束、异步所有权、两段式加载与宿主退出策略。

### 4.1 显式卡带生命周期状态机（解决启动顺序与队列占满问题）

以下状态图以整机模式为例。`fallback_app_id` 由宿主配置，Core 不硬编码桌面名称。单应用模式共用加载、启动、运行和清理流程，退出与故障按 [5.4 节](#54-macos-与-linux-原生宿主)结束进程。

Core 的状态机直接生成并派发 `CART_EV_APP_START` 与 `CART_EV_APP_PAUSE`。这两类事件**不占用普通 FIFO 事件队列**，派发时遵循以下规则。
1. 新卡带**永远先完整处理 `CART_EV_APP_START`（直到返回 `CART_STEP_WAITING`）**，随后才开始消费保留的系统事件或已就绪异步结果；
2. 即使通用 FIFO 队列容量仅为 1 且已被保留系统通知占满，新卡带依然能 100% 收到 `CART_EV_APP_START`；
3. 切卡带卸载旧应用时无条件清除旧执行器的续跑切片状态。

**预检先于暂停。** 宿主对候选应用执行非阻塞预检（PREFLIGHT），同时继续驱动现有前台应用。预检是切换请求的一个步骤，不能用它替换旧应用的运行状态。只有预检通过，宿主才能提交 `pending_switch`。

```text
IDLE 或 RUNNING  ── 请求启动 ──▶ PREFLIGHT
  ├─ 不通过且原应用仍在运行 ──▶ 保留原应用，报告不兼容原因
  ├─ 不通过且无前台 ──────────▶ 整机尝试内置桌面，单应用报告错误退出
  └─ 通过 ──▶ pending_switch
                 ├─ 有前台 ──▶ PAUSING / PAUSING_SLICE ──▶ 清理旧应用
                 └─ 无前台 ──▶ 跳过暂停和清理
                                   │
                                   ▼
            LOADING ──▶ STARTING / STARTING_SLICE ──▶ RUNNING / RUNNING_SLICE
```

故障回落也要检查内置应用的依赖。内置桌面再次失败时直接进入 `HALTED`，不递归尝试。单应用模式没有桌面回落路径。

#### 非阻塞 `cart_host_pump(host, insn_budget, max_time_us)` 执行规则

每拍最多调用一次 `runner.step`。先检查停机，再轮询一次候选预检。候选 I/O 未完成时继续处理前台。预检只移动目标的持有权，不抢占正在执行的事件。

1. `STARTING_SLICE` 和 `RUNNING_SLICE` 中的未完成事件先按 §4.2 续跑，传 `ev = NULL`。`START` 只派发一次，直至 `WAITING` 才进入 `RUNNING`。进入 `PAUSING` 前若旧应用退出、故障或超时，撤销候选和已通过预检的待切换目标，再按退出策略处理（§5.2）。
2. 就绪边界先处理 `pending_switch`。有前台时进入 `PAUSING`，无前台时直接 `LOADING`。`PAUSE` 完成、退出、故障或超限均卸载旧应用并继续原切换。正文加载成功后按 §3.7 原子激活账户和新的非零 `app_gen`，再派发 `START`。
3. 其次派发 `pending_launch_fail`。受理请求时深拷贝 ID 与参数。宿主直接发起的请求由入口读取 `cart_host_last_preflight_diag`，不向无关 APP 派发失败。已有候选、待切换、正在暂停或加载、失败通知尚未派发时，新的普通请求同步返回 `CART_ERR_BUSY`。失败槽保存发起代际及诊断快照，派发时先复制到该代际的事件再腾空槽。原代际已结束则直接丢弃。单应用模式在首次启动后优先返回 `CART_ERR_DENIED`。
4. 普通派发在 FIFO 队首与 `READY` 之间轮转。双方都有任务时选择与上次实际派发相反的一方，初始同到先取 FIFO。仅一方有任务就取该方。每次选中完成槽后从下一槽开始循环扫描。持续竞争时每两次普通派发各至少一次，一个持续就绪的槽最多等 `2 × async_table_cap` 次普通派发。续跑、生命周期和等待 I/O 不算普通派发。
5. `needs_more` 只反映可立即推进的工作，包括可续跑切片、待派发通知和可推进的生命周期转换。仅等待预检或正文 I/O 时返回 `waiting_load = true, needs_more = false`，由加载器唤醒。加载期间保留的系统事件须等 `START` 完成，不能触发空转。停止后只返回 `stop_reason`。

### 4.2 双预算时间约束与端到端回落时限（SLA）

单拍与单事件预算适用于两种运行模式。整机模式还规定从事件开始到内置桌面恢复的端到端时限。

| 参数 | 含义 | 推荐默认值 | 约束对象 |
|---|---|---|---|
| `max_time_us`（`pump` 入参） | 单拍墙钟上限，换算为单调时钟 `deadline_us` 传给 `runner.step()` | `4000 us`（4 ms） | 可中断 Runner（RV32IM VM / Mock Runner）每若干条指令及每次 Host 调用前后检查 `now_us() >= deadline_us`，到期即返回 `BUDGET_HIT`（截止时间为 0 时跳过） |
| `event_wall_timeout_ms` | **单事件墙钟上限**：从某事件首次派发到返回 `WAITING` 的墙钟跨度 | `300 ms` | 计入拍间等待，到期后最晚在下次调度检查时判故障 |
| `event_exec_timeout_ms` | 累计 `step` 内经过的时间，排除拍间等待 | `100 ms`（`0` 禁用） | 与 `event_wall_timeout_ms` 取先触发者，防止高帧率轮询下持续吃满 CPU |
| `pause_wall_timeout_ms` / `pause_budget_insns` | 切卡带前 `CART_EV_APP_PAUSE` 的墙钟（从首次派发起算）与指令双上限 | `30 ms` / `20000` 条 | 防止旧卡带在保存状态阶段拖慢切应用或故障恢复 |

**截止时间与优先级**

- 全部时间使用单调 `uint64_t` 微秒。先扩宽再乘 1000，加法饱和。单拍从进入 pump 起算，事件从首次派发起算，续跑不重置。零时间限制只禁用该项。每次调用前取单拍截止、事件墙钟截止、`now + 剩余执行时间` 中最早的**非零**值，全禁用才传 0。
- 调用前与每次返回后都检查，返回时先累加 `after - before`。事件墙钟或累计执行时间达到上限（`>=`）优先于 `WAITING`、`EXITED` 和 `BUDGET_HIT`，按故障处理。单拍耗尽只限制本拍继续执行。调用前已到单拍截止时不启动新切片，返回 `BUDGET_HIT` 时保留原事件，未触及事件上限的 `WAITING` 正常完成。以 300 ms 上限为例，299 ms 进入、301 ms 返回 `WAITING` 仍故障。288 ms 让出、304 ms 才调度时禁止再调用 `step`。
- **单拍到期不得丢失尚未派发的事件。** FIFO 事件、`READY` 完成和启动失败通知都在最后一次单拍检查通过后才离开原槽，随即调用 `step`。检查未通过时事件留在原处，返回 `needs_more = true`，由后续单拍以原事件（非 `NULL`）首次派发，事件时限从那时起算。等待期间仍按排队事件处理：可被同键事件合并，不推进轮转次序，失败通知继续使新启动请求返回 `BUSY`。遇到切换或停机时，旧代际的事件清除、未物化的资源析构一次，系统事件在切换后保留。
- `PAUSE` 使用独立的墙钟和总指令预算，替代普通事件的墙钟与累计执行限制。**墙钟从首次实际调用 `PAUSE` 的 `step` 起算**，进入 `PAUSING` 和等待下一拍都不计入，单拍截止使首次调用推迟时也不起算。后续切片沿用首次算出的截止时间。`pause_wall_timeout_ms = 0` 只关闭墙钟限制。单拍时间为 0 仍执行暂停时限。每次最多授予 `min(insn_budget, remaining_pause_insns)`，可中断执行器返回 `BUDGET_HIT` 时保守扣除整次授权量，即使因时间让出也不补回。指令总量为 0 直接卸载。原生回调仍须主动让出。

- **整机模式端到端故障回落 SLA 拆分（目标 `< 500 ms`）**：
  - 故障触发最坏耗时：`event_wall_timeout_ms (300 ms)` + 单次宿主调度间隔（`≤ 16 ms`）；
  - 卸载清理与句柄回收：`< 5 ms`；
  - 加载 `fallback_app_id`（`"launcher"` 推荐常驻 Flash XIP / RAM 缓存，避免慢 SD 卡 I/O 抖动）并完成首帧 `START`：`< 50 ms`；
  - 总计端到端墙钟恢复时间 `< 380 ms`，为系统调度留足 `> 120 ms` 余量。
- **Native Runner 的执行边界**。底层 OS 可以抢占执行回调的线程。Core 只能在原生 C 回调返回后判定超时，无法在调用途中强制收回控制权。耗时工作应交给异步 Worker。Phase 0 通过可中断的 Mock Runner 和可控模拟时钟验证单拍截止、预算耗尽续跑与墙钟超时回落。

### 4.3 异步并发模型：预留完成槽 + 原子所有权移交（解决 TOCTOU 与满队丢包）

Core 维护一张独立于通用 FIFO 事件队列的 **异步请求/完成表（`async_table_cap`，默认 16 槽）**。

#### 1. 预留槽机制（保证已受理请求必有终态）
- Guest 调用 `svc_start(svc_id, op, req) -> out_req_id` 时，宿主**先**在异步表中抢占一个 `FREE` 槽（记录 `req_id`、`app_gen`、`source_svc_id`、`state = INFLIGHT`）。若无空槽，**同步返回 `CART_ERR_BUSY`**，绝不调用 `service->call_async`。
- 若 `service->call_async` 同步返回错误，宿主立刻释放该槽位；调用方约定不再触发 `cart_complete_async`。
- Worker 完成时调用 `cart_complete_async()` 直接写入对应的预留槽（`state = READY`），**完全不经过通用 FIFO 事件队列**，因此即使 FIFO 已满，仍活跃代际也能按 §4.1 收到终态。
- 若存在 Bug 的 Worker 对同一 `(app_gen, req_id)` 重复调用 `cart_complete_async`，第二次因槽位不再是 `INFLIGHT` 直接被拒绝返回 `CART_ERR_STALE`，确保每个已受理请求在同一代际内**恰好交付一次终态**。

#### 2. 输入在投递前取得独立所有权

`req` 只借用到 `call_async` 返回。宿主将 APP 账户按值传给同步和异步服务，`call_async` 从 `account.app_gen` 取得请求代际。服务先校验参数与句柄，按 §4.6 为副本、临时空间和输出预留额度，再复制或解码请求，取得输入引用或不可变快照，最后入队。Worker 不得持有 Guest 指针，也不通过旧 ID 查询句柄表。共享文档的读写由模块串行化，布局参数按请求快照保存。

同步失败撤销全部副本、引用与预留，不产生完成通知，宿主还须归还异步槽。关书或卸载立即让句柄失效，其析构只放掉句柄自己的引用。取消排队任务释放其输入，执行中的任务协作停止，在最后一次读取后释放引用。若仅关书且原代际仍活跃，已受理的取消请求也须完成一次，返回 `CART_ERR_STALE` 终态并归还输出。最后一个持有者负责回收底层对象。主循环不等待 Worker。旧任务仍占用原账户和全局 APP 池，不能因异步槽已回收而重复分配。停机顺序见 §5.4。

#### 3. 资源所有权移交与原子句柄绑定（根除旧渲染缓冲占用新卡带句柄）
- **铁律**：后台 Worker 线程**严禁**直接调用 `cart_handle_create(..., CART_SCOPE_APP, ...)`；`CART_SCOPE_APP` 句柄仅允许在宿主主循环线程创建。
- Worker 渲染完成（例如 `ibreader` 产出像素缓冲 `cart_surface_desc_t`）后，填写 `cart_async_resource_t { type_id, ptr, dtor, dtor_ctx }`，通过 `cart_complete_async(...)` 将 `ptr` 的所有权**无条件移交给宿主**：

| 场景 | 宿主处理动作 | `dtor(ptr, dtor_ctx)` 调用次数 |
|---|---|---|
| 正常送达：`status == CART_OK` 且 `app_gen` 匹配且句柄表有空位 | 主循环在 `cart_host_pump` 串行核对 `app_gen`、创建 `CART_SCOPE_APP` 句柄并填入 `ev.handle` 交付卡带 | 移交句柄持有，未来 `handle_drop` 或切卡带时调用 **1 次** |
| Worker 完成时已切卡带 / 取消 / 重复调用 | `cart_complete_async` 在释放宿主锁之后立即调用 `dtor`，返回 `CART_ERR_STALE` | **1 次** |
| Worker 完成时传入非 OK 状态或 `payload_len > 64` | 锁外立即调用 `dtor`；若槽位合法且仍属当前代际，以对应错误码（或 `CART_ERR_OVERFLOW`）交付终态（`ev.handle = INVALID`） | **1 次** |
| 已入 `READY` 槽，但主循环交付前发生了切卡带 | 宿主卸载旧卡带时遍历异步表，提取未物化资源并在锁外调用 `dtor` 后回收槽位 | **1 次** |
| 主循环物化时句柄表已满 | 立即调用 `dtor`，以 `CART_ERR_NOMEM`、`ev.handle = INVALID` 交付终态 | **1 次** |

每条路径只归还一次移交的引用。析构回调须能在完成线程或主线程执行，且不得阻塞主循环。

### 4.4 事件队列合并规则与跨线程代际过滤

- **四元组 Coalescing 合并键**：当 `ev.coalesce_key != 0` 时，合并匹配条件严格为：
  `(type, source_svc_id, target_app_gen, coalesce_key)`
  因此音频服务（`source_svc_id = 2, key = 1`）与传感器服务（`source_svc_id = 3, key = 1`）永远不会互相覆盖；当 `coalesce_key == 0` 时严格 FIFO，永不合并。
- **跨线程通知归属区分（`target_app_gen`）**：
  - `target_app_gen == CART_APP_GEN_SYSTEM (0)`：系统级通知（如音频切歌、低电量），跨卡带切换保留，并在新卡带完成 `CART_EV_APP_START` 之后投递；
  - `target_app_gen != 0`：应用专属跨线程通知，若投递时没有活跃代际或 `target_app_gen != current_app_gen`，`cart_post_event` 立即丢弃并返回 `CART_ERR_STALE`；切换卸载旧卡带时，队列中所有非 0 的旧应用事件一并清空。
- **普通队列只收普通事件**：`cart_post_event` 只接受 `CART_EV_UI`、`CART_EV_SERVICE`、`CART_EV_KEY`、`CART_EV_TIMER`。`CART_EV_APP_START`、`CART_EV_APP_PAUSE`、`CART_EV_ASYNC_DONE`、`CART_EV_LAUNCH_FAILED` 只能由宿主合成。投递这些类型或未定义的类型值，都先于其他检查返回 `CART_ERR_INVALID`，不改队列，也不唤醒主循环。以后新增的类型默认拒绝，确认属于普通事件后再加入允许列表。异步结果一律走 `cart_complete_async`。

### 4.5 固定核心原语、启动参数所有权与大载荷读取约定

Host Core 面向执行器固定仅暴露 7 个核心原语（`cart_guest_ops_t`），永不随业务膨胀：

| 原语 | 职责与契约 |
|---|---|
| `svc_bind(name, major_ver) -> svc_id` | 按服务名、精确主版本与 `authorize_svc` 策略绑定；分别区分 `CART_ERR_NOT_FOUND`、`CART_ERR_VERSION` 与 `CART_ERR_DENIED` |
| `svc_call(svc_id, op, req, resp)` | 同步轻调用（提交 UI Patch、查询本地状态、读取元数据） |
| `svc_start(svc_id, op, req) -> req_id` | 预留异步槽并投递后台任务；满槽同步返回 `CART_ERR_BUSY` |
| `handle_drop(h)` | 主动归还 `CART_SCOPE_APP` 句柄（如翻页后释放旧页 Surface 或已读完的 Blob）。`CART_SCOPE_SYSTEM` 句柄返回 `CART_ERR_DENIED`，对象不析构且句柄仍有效，只能由宿主或所属服务释放。需要共享时，服务为 APP 另建持有独立引用的句柄。过期句柄仍返回 `CART_ERR_NOT_FOUND` |
| `blob_read(blob, offset, dst, *io_len, *total)` | 分块安全读取宿主 `CART_TYPE_BLOB` 句柄（支持远超 64 B 的目录/响应载荷） |
| `launch_app(app_id, args, args_len)` | 请求启动候选卡带。返回 `CART_OK` 表示已受理，预检通过后才切换前台 |
| `log_msg(level, msg)` | 诊断日志（受宿主限流） |

#### 延迟启动参数所有权与长度边界（v0.2 明确约定）
- `cart_host_request_switch(host, app_id, args, args_len)` 在**返回调用方之前**，立即校验 `strlen(app_id) < CART_APP_ID_MAX (32)` 与 `args_len <= CART_LAUNCH_ARGS_MAX (64)`，并将 `app_id` 与 `args[0..args_len]` **深拷贝到宿主自有缓冲区**。调用方（或即将被清零的旧沙箱）返回后可立即覆写或释放原缓冲，新卡带在 `CART_EV_APP_START` 中始终读到完整原值。
- 当 `args_len > CART_LAUNCH_ARGS_MAX` 或 `app_id` 超长时，**同步拒绝并返回 `CART_ERR_OVERFLOW`**，不修改当前或待切换状态。
- 对于业务服务返回的大载荷（`> 64 B`，如章节目录、长文本、书架快照），统一封装为 `CART_TYPE_BLOB`（`cart_blob_desc_t`）经 `ev.handle` 交付并置 `CART_EV_FLAG_PAYLOAD_BLOB` 标记，Guest 通过 `blob_read()` 按块拷贝进沙箱并调用 `handle_drop()` 释放（未释放的由切卡带自动回收）。

### 4.6 资源账户与内存归账

**服务持有和释放对象，受益的账户承担成本。** 例如，WeRead 的 256 KiB 沙箱只接收句柄。阅读引擎为它生成一张 402 KiB 的页面，宿主按该页实际分配的容量记到 WeRead 的 APP 账户和 `reader` 子限额。UI 再持有一个引用时不重复扣费。只有底层存储真正归还后才能退账。

| 对象 | 负责释放 | 归账规则 |
|---|---|---|
| 文档、DOM、排版、整页 Surface | reader | 原 APP 代际，含预取和在途结果 |
| 控件树、私有图片、请求副本、HTTP 和解包缓冲 | 相应的 UI、网络或归档服务 | 原 APP 代际，服务间转交保留原始账户与票据 |
| 多个应用实际共享的字体缓存 | 字体管理服务 | SYSTEM 池，限制容量和淘汰策略 |
| 后台音频解码与播放缓冲 | 音频服务 | 仅产品批准的持续播放使用 BACKGROUND 池，音乐 APP 的列表与封面仍归 APP |
| Core 表、驱动帧缓冲、恢复界面保留区 | 产品、Core 和 BSP | 在装配时单独计入固定基线，不再向动态池扣一遍 |

宿主调用 `call_sync` 和 `call_async` 时传入 `cart_mem_account_t { app_gen, svc_id, pool }`。APP 使用当前已激活的非零代际和实际服务 ID。委托执行时传递原账户，Worker 不能在完成时查询当前前台来决定费用。只有受信任的服务代码能为产品允许的系统或后台操作构造代际为 0 的对应账户。Guest 无法指定账户、票据或池。不得因 APP 配额不足改记 SYSTEM。句柄作用域决定何时撤销访问权，不能据此转账。

**每份存储只有一张票据**。服务通过 `cart_host_memory(host)` 获取账本，调用下列接口。账本只做准入和统计，实际内存仍由服务与平台分配。

1. `cart_mem_reserve` 在物理分配或异步入队前按最坏情况预留。APP 的 `reserved + committed + 本次申请` 同时受当前 grant、对应服务上限和全代际 APP 池约束。SYSTEM 和 BACKGROUND 各用自己的池。检查与扣账在同一 HAL 锁内完成，禁止调用方已持锁时重入。硬上限不足返回 `CART_ERR_QUOTA`，票据表满返回 `CART_ERR_BUSY`。失败不改账、不写输出。
2. 在锁外分配，按实际持有容量调用 `cart_mem_commit`。提交值须为正且不超过预留量，差额立即归还。越界返回 `CART_ERR_OVERFLOW` 并保留原票据供回滚。实际分配失败返回 `CART_ERR_NOMEM`。输入、临时空间和结果分别留票，预估不出上限时改用有界分块或固定池。
3. `cart_mem_release` 用于取消预留或在最终释放物理存储后退账。入队失败、取消和迟到结果都必须走到该步骤。旧票据重复提交或释放返回 `CART_ERR_STALE`，不影响复用槽。票据由对象持有，`handle_drop`、取消异步槽和释放底层存储可能发生在不同时间。
4. 第三方库通过 allocator 适配或有界内存池接入。专属池按整块容量记一次，内部子分配不再收费。扩容时先为新块预留，再交还旧块，计入搬迁峰值。不得用未计量的普通堆作后备。Phase 0 原生 C 和服务属于可信代码，配额依赖分配路径接入，无法自动拦截任意 `malloc`。

**撤销前台时在锁内关闭账户**，新预留返回 `CART_ERR_STALE`。只清空活跃视图，旧票据保留原代际及池占用直到清偿。已在进行的分配可完成提交或回滚，不能借旧票发起新工作。旧结果仍按 §4.3 丢弃。新一代使用不同的 `app_gen`，同一宿主内禁止回绕复用代际或票据。停机时关闭全部池的新预留，join、清缓存和析构仍能退账，销毁前所有池的预留及提交量均须归零。

`cart_mem_snapshot` 一次读取活跃代际、grant 和三个池的预留、提交及峰值。峰值是同一时刻两者之和的最大值。活跃视图是 APP 池的子集。将两者当前的已预留量、已提交量分别相减可得到旧代际占用，历史峰值不能相减。账本的 64 个槽由三类池共用，票据耗尽时即使字节额度充足也会拒绝请求。小对象按专属内存池统一记账，避免每个节点各占一槽。

Phase 0 的账户先限制字节数。句柄、异步槽和页面数量仍有独立上限。后续可按同一代际约束 UI 节点数和打开的文件数。CPU 继续使用 §4.2 的执行预算。

---

## 5. 共享资源与宿主生命周期

### 5.1 ESP32 共享模型与资源预算

**单前台只限制应用执行实例数。** 固件、后台服务、当前显示页、正在生成的下一页和上个应用尚未结束的任务会同时占用内存。按实际分配、存放位置和生命周期分账，不能只看 `ram_bytes`。

| 归属 | 放置建议 | 生命周期与约束 |
|---|---|---|
| 固件、原生服务、原生 APP 的代码与只读资源 | Flash，按链接映射核对 | 链接一份共享引擎。所有静态链接 APP 的可写全局量都可能常驻，避免为每款 APP 在 BSS 中放大数组 |
| ESP-IDF、FreeRTOS、板级驱动 | 内部 SRAM 优先留给受限分配、任务栈、热数据和需片内的 DMA 缓冲 | 单列静态段及动态占用，驱动帧缓冲可按板级能力放 PSRAM。内部 RAM 和 PSRAM 分别看余量与最大连续块 |
| Core | 启动时定容，热状态优先片内，表可由产品分配到 PSRAM | 表、资源账本、配置与预检缓冲常驻，派发、切换和诊断不临时扩表。服务描述符由注册方持有到 destroy 返回 |
| 前台 APP | 单个可复用工作区，较大数据优先 PSRAM | Phase 0 Native 按启动申请、卸载归还，栈与宿主调用线程共享，无 VM 强制隔离。Phase 1 才有 Guest 可写槽和非 XIP 镜像槽，换代清零可写区。解释器状态另计 |
| 系统服务 | 按需分配，限制模块池容量 | 字体、书籍、页面和网络缓冲优先 PSRAM。UI 根随前台销毁，音频与设备状态可跨应用。任务副本和未归还引用也计入池上限 |

#### Core 常驻预算

以下是 RV32 ILP32 的**容量模型**。公开结构与[记账模块](../core/src/cart_mem.c)的尺寸由 [编译期回归](../tests/test_contracts.c) 检查，其余内部槽位按规划字段估算，待 M1 用实际结构和 HAL 分配统计替换。目标为默认配置下 Core 自有 RAM 不超过 20 KiB，独立统计堆分配器开销、平台、任务栈、执行器和服务。

| 项目 | 依据 | 字节 |
|---|---|---:|
| 句柄表 | 256 × 20，含对象、析构函数和上下文指针、代际等 | 5,120 |
| FIFO | 64 × `sizeof(cart_event_t)`，含行内载荷 | 5,888 |
| 异步表 | 16 × 100，含 64 B 载荷、16 B 资源描述符和 4 B 待交付句柄 | 1,600 |
| 服务表 | 32 个借用指针 | 128 |
| 预检 | 单候选复用一个 `cart_manifest_t`，禁止在 pump 栈上创建副本 | 888 |
| 资源账本 | 64 × 24 B 票据记录，加 80 B 统计、配置引用与控制字段 | 1,616 |
| 控制状态预留 | 配置、计数器、启动参数、诊断、续跑和当前事件等，待验证 | 2,048 |
| **合计** | **16.88 KiB**，不含句柄指向的对象 | **17,288** |

若小内存产品把句柄、FIFO 和异步槽改为 64、16、8，同一模型约 8.04 KiB（仍保留 64 张内存票据）。先采集峰值槽数和拒绝次数，再调整 Profile。缩减队列仍须满足生命周期独立派发和异步终态保证。

#### 470 阅读器的翻页峰值

- 按逻辑正文区 680 × 1212、紧密行距计算，I1 每行 85 B，单页 103,020 B（100.6 KiB）。I4 每行 340 B，单页 412,080 B（402.4 KiB）。旧页未读完时生成新页，两张 I4 共 804.8 KiB。实分配以 `stride × height` 加对齐、描述符等为准。
- 以参考固件 [EPDiy 的帧缓冲分配](https://github.com/PseudoPower/eink-firmware/blob/65bbac3b50d2d86e6af5a1ef86ad00614bf61649/components/eink_bsp/drivers/display/epdiy/highlevel.c#L32-L52) 为例，[物理面板](https://github.com/PseudoPower/eink-firmware/blob/65bbac3b50d2d86e6af5a1ef86ad00614bf61649/components/eink_bsp/drivers/display/epdiy/displays.c#L78-L81) 1216 × 684，两个 4 bpp 帧和一份 8 bpp 差分共 `1216 × 684 × 2 = 1,663,488 B`（1.59 MiB PSRAM）。这笔常驻成本属于驱动。与阅读页独立分配时相加，复用同一块的只算一次。
- 在上述驱动、两张独立 I4 和默认 Core 下，三项小计约 **2.39 MiB**。Phase 1 再放入 §3.6 示例的 256 KiB 可写槽（含协程栈）与 128 KiB 复制镜像，合计约 **2.76 MiB**。XIP 省去镜像副本。这里没有计入其他系统开销、原生 APP 状态、LVGL 绘制区、字体、书籍解析、音频、Wi-Fi/TLS 等，不能当作整机实测值。

#### 先约束峰值，再按实测优化

1. 470 首版计划最多两个整页 Surface、一个在途渲染。旧代际任务和显示仍持有的页也占配额。池满时丢弃预取意图、返回 `CART_ERR_BUSY` 或延后渲染，保留当前页，禁止额外分配第三页。优先局部绘制，避免整页 L8（804.8 KiB）或 ARGB8888（3.14 MiB）中转。
2. 在宿主装配时先扣除固定基线、Guest 与镜像槽、各动态池以及分配器余量。按内部 RAM 与 PSRAM 的实际用途分别核对，不能仅相加两个堆。为恢复路径独立预留不可被普通池借用的物理内存。内置 Launcher 仍走正常配额检查，若连它也不能启动，板级原生恢复界面须能在动态池和票据全部耗尽时工作。若启用 VM，按可同时容纳的可写区和只读镜像配置上限，能预留时一次预留并复用。预检通过仍须处理实际分配失败。切换前失败保留前台，卸载后失败走加载回落。下载和解包走有界分块（§6.4）。
3. M1 记录 Core 分配和各表高水位。M4 分别记录启动、创建 Core、注册服务、桌面、开书、翻页、后台音频、切换后静置时的两类堆和栈峰值。比较同一预热状态，保留旧任务未结束时的瞬时峰值。验收步骤见 [Phase 0 计划](phase0-plan.md)。

### 5.2 延迟安全切卡带完整时序

一次成功的 `begin_inspect` 建立一次释放义务。下表每行向下一行**移动**同一个 `load_id`，移动后立即清空来源。旧前台 A 的 `active` 和候选 B 是两个不同 ID。`begin_inspect` 同步失败由加载器自行清理，宿主只报告错误，不调用 `release_load`。

| 唯一持有者 | 成功推进 | 失败、取消或停机 |
|---|---|---|
| `candidate_pf` | `poll_inspect` 用宿主的复用缓冲读清单，通过 §3.6 后移入 `pending_switch` | 未通过则 `release_load(id, NULL)`。仍有前台时保留其 UI、句柄和代际，按 §4.1 报告失败 |
| `pending_switch` | 等原事件完成，必要时驱动 `PAUSE`。卸载 A 后移入 `loading` | **进入 PAUSE 前** A 退出或故障，以及任何时刻停机，均 `release_load(id, NULL)`，禁止开始 B 正文 |
| `loading` | 只调用一次 `begin_load_body`，轮询并核对同一文件或版本指纹和正文。`READY` 后借到 `buf`，`runner.load` 成功且账户激活通过后移入 `active` | 正文尚未交付时传 `NULL` 释放。已借到缓冲后即使 `runner.load` 失败也要原样传 `buf` 释放。Runner 加载失败自行回滚。若已加载但激活额度不足，先 `runner.unload` 再归还原 buf，按加载失败回落 |
| `active` | 新代际先完成 `START(args)`，之后处理常规事件 | 退出、故障、切换或停机时，先 `runner.unload` 再 `release_load(id, buf)` |

卸载时**先在锁内关闭旧代际的投递、完成与资源账户**，再锁外通知各模块 `on_app_unload`。撤销不再需要的候选或待切换目标，保留已进入暂停的正常切换目标。清除旧失败通知和续跑状态，摘下旧异步槽并在锁外释放未交付结果，回收 APP 句柄，卸载 Runner 并归还旧镜像，过滤旧代际 FIFO，保留系统通知。加载器取消操作不阻塞 pump，后台自行释放迟到结果，不保存轮询输出指针，在旧 I/O 结束前不得复用 ID。

**整机模式**下，正常退出走 `home_app_id`，故障或超时直接走 `fallback_app_id`。冷启动或卸载后加载失败也走 fallback，兜底本身失败或故障即 `CART_STOP_FALLBACK_FAILED`。这些启动都要重新预检。已进入 `PAUSE` 按 §4.1 继续原目标。停机优先于所有路径，取消所有非活跃和活跃加载，不再启动新应用。单应用模式按 §5.4 报告原因。

### 5.3 典型场景走查（以首个参考产品为例）

#### 场景 A：微信读书（`weread.cart`）与原生 InkBook（`inkbook.cart`）共享 `ibreader`

- **为何不做双 VM 跨沙箱 IPC**：在 MCU 上并发驻留两个 VM 会倍增沙箱内存并引入复杂 IPC 协议。
- **推荐组合（零跨 VM 开销、统一体验）**：
  1. 宿主固件共享一份 `mod_ibreader`（`reader.v1`）与 `ui_lvgl`（`ui.tree.v1`）；
  2. 在 `sdk/` 抽出一份纯 Guest 静态组件库 `libreader_ui_guest`（封装正文页、翻页手势、`BookSettingsSheet`、目录抽屉、进度跳转）；
  3. `inkbook.cart` 携带本地书架、文件浏览和共享 UI 组件。`weread.cart` 在方案 C 下还携带协议、同步策略与书源适配的私有逻辑。两者都通过 `reader.v1` 排版，卡带体积分别实测。
  4. `launcher.cart` 聚合“最近阅读”，点击后通过 `launch_app("weread", {book_id})` 或 `launch_app("inkbook", {path})` 直达正文页。

#### 场景 B：MP3 后台播放跨卡带存活

1. 用户在 `music.cart` 调用 `audio.v1` 播放本地音频，`mod_audio` 以 `CART_SCOPE_SYSTEM` 启动独立音频解码与 I2S 任务；
2. 用户退回 `launcher.cart` 并切进 `weread.cart` 看书——`music.cart` 弹出且沙箱清零，但 `mod_audio` 持续播放不断音；
3. 若切换瞬间 `mod_audio` 投递了一条系统级切歌通知（`target_app_gen = CART_APP_GEN_SYSTEM`），该通知在队列中保留，并在 `weread.cart` 完成 `CART_EV_APP_START` 初始化后再顺序交付。

### 5.4 macOS 与 Linux 原生宿主

宿主按目标系统与 CPU 编译为本机可执行程序。桌面入口使用 POSIX 文件与时钟接口、SDL2 窗口和输入适配，注册选定的 L2 模块，在本机事件循环中驱动 `cart_host_pump()`。此路径不需要 ESP-IDF、ESP32 固件镜像或芯片模拟器。开发时可以模拟设备的分辨率与输入，也可以直接发布为桌面产品。

**宿主的编译目标与应用的执行方式相互独立。** 桌面宿主是原生程序，`native_runner` 运行编入程序的 C 应用，`rv32vm_runner` 解释 `.cart`。启用 VM 后，`--carts` 指定扫描目录，`--app` 可按应用 ID 或文件路径启动。按路径启动时只登记指定文件，不能同时使用 `--carts`。见 [A0 实施与验收](a0-plan.md#31-应用目录与执行)。

| 行为 | 整机模式 | 单应用模式 |
|---|---|---|
| 命令 | `cartos-host --launcher` | `cartos-host --app inkbook_reader` 或 `cartos-host --app ./starsand.cart` |
| 首次启动 | 启动配置的 Launcher，展示应用目录 | 直接启动指定应用，无需加载 Launcher |
| 应用切换 | 同一进程内先卸载旧应用，再启动新应用。系统服务继续运行 | 仅运行指定应用。请求切换到其他应用时返回 `CART_ERR_DENIED` |
| 正常退出 | 普通应用退出或用户按 Home 时重新启动选定桌面，宿主继续运行 | 应用退出后清理服务并以成功状态结束进程 |
| 依赖预检失败 | 保留正在运行的应用并显示原因。冷启动无前台时尝试内置桌面 | 报告不兼容项并以非零状态退出 |
| 卸载后加载失败或应用故障 | 回到内置桌面。内置桌面也失败时停止重试，由宿主显示恢复界面 | 报告失败原因，清理后以非零状态退出，不尝试回到桌面 |
| 关闭宿主窗口 | 结束整个宿主进程，不触发回桌面 | 等同于用户退出应用，正常结束进程 |

`CART_SCOPE_SYSTEM` 只跨越同一宿主内的应用切换，不能跨进程退出存活。

**单应用模式可直接打包发行。** 例如，macOS 的 `WeRead.app` 将原生宿主放入 `Contents/MacOS/`，将 `weread.cart`、字体等资源放入 `Contents/Resources/`，双击时按单应用模式启动。Linux 可将同一份卡带与本机编译的 `cartos-host` 一起分发。

单应用模式按实际结果返回 `CART_STOP_APP_EXITED`、`CART_STOP_PREFLIGHT_FAILED`、`CART_STOP_LOAD_FAILED` 或 `CART_STOP_APP_FAULT`。整机模式按 §5.2 决定恢复路径。

**安全停机**分为 Core 停止受理和最终销毁两步。主线程在两拍之间调用 `cart_host_shutdown`，先封闭新请求并按 §5.2 清理。宿主仍存活，迟到的完成只能归还资源。产品停止并 join 所有生产者，包括加载器、服务 Worker、UI 和显示回调，确认最后一次读和锁外析构结束。最后 `cart_host_destroy` 回收 SYSTEM 句柄，核对 §4.6 的存活票据为零后释放账本和 Core 占用的内存。任一池的预留或提交量不为零时保留 Core 的全部内存，宿主保持有效，`cart_host_destroy` 返回 `CART_ERR_BUSY`，迟到的退账不会访问已释放的账本。清偿剩余票据后可再次调用 destroy 完成释放，全部释放后返回 `CART_OK`。模块上下文与 HAL 保留到 destroy 完成释放。

---

## 6. 首批核心 Service 契约草案（ABI v0.1）

所有服务通过 `svc_bind` 绑定，消息体采用紧凑定长头 + 二进制编码（避免在 MCU 热路径解析 JSON）。

### 6.1 `ui.tree` (v1) — 通用声明式原生控件树 ABI

采用 **Retained Widget Tree + 增量二进制 Patch**，不每次全量重建（保留滚动位置、焦点与局部脏区）：

- **同步操作（`call_sync`）**：
  - `UI_OP_APPLY_BATCH`：单次调用提交一串紧凑指令：`CREATE(node_id, kind, parent_id)`、`SET_PROP(node_id, prop_id, val)`、`REMOVE(node_id)`、`MOVE(...)`、`COMMIT(refresh_hint)`。
  - `UI_OP_GET_METRICS`：查询逻辑画布宽高、DPI、显示能力标志（单色/灰阶/彩色、触控/实体键、前光、震动马达）。
  - `UI_OP_GET_SIZE`：查询已提交节点的布局后逻辑像素宽高（供 `Canvas` 等按实际可用绘制区向渲染引擎请求页面）。
  - `CART_UI_OP_SURFACE` 提交 8 字节描述头与原始像素，返回不可变表面句柄。应用可在 `Image` 或 `Canvas` 绑定提交后释放句柄。内存与生命周期见 [A0](a0-plan.md)。
- **首批最小原语集（12 个基础控件与虚拟化列表）**：
  - 容器与结构：`Screen`、`TopBar`、`Column`、`Row`、`BottomSheet`、`ModalCard`
  - 交互与展示：`Text`、`RowBtn`、`SwitchRow`、`PillGroup`、`Image(blob_or_surface_handle)`、`Canvas(surface_handle)`
  - 虚拟化列表：`ListView(item_count, page_size)` —— **严禁一次性创建数百上千个节点**；宿主按当前可见窗口向卡带发 `CART_EV_UI(LIST_REQUEST_RANGE, start, count)` 按需填充可见项。
- **口袋设备增补**：`KeyBar`（屏幕下沿最多五个按钮，对应其下方的实体键，可代表某个 `CART_KEY_*`）、`StepRow`（左右调节的一行，回投 `STEP`）、`Visual`（宿主绘制的声音画面，能力位 `CART_UI_CAP_VISUAL`）。
- **上边栏与全屏**：宿主可在所有应用之上保留一条上边栏（能力位 `CART_UI_CAP_STATUS_BAR`），内容由宿主提供，Core 不知道它。应用用 Screen 的 `FULL_SCREEN` 属性声明始终保留、默认全屏或可选全屏，用 `OP_FULL_SCREEN` 转达用户的选择，宿主按应用记住。`GET_METRICS` 返回去掉上边栏后的尺寸；尺寸变化时宿主重排控件并发 `RESIZED`，自己作画的应用据此重画。弹出菜单时上边栏只覆盖画面，不改变尺寸。
- **残影清理**：墨水屏的宿主提供能力位 `CART_UI_CAP_SLOW`，应用据此少画自己会变的内容，例如音乐每 30 秒更新一次进度。清理时屏幕会闪，时机由 Screen 的 `CLEAR_EVERY` 声明：默认由系统决定，攒够张数后等用户下一次操作才清；也可以指定每几张清一次，或只在应用提交 `QUALITY`、`FULL` 时清。无论怎样声明，连续 120 张没有清理时系统会清一次。
- **场景**：Screen 的 `SCENE` 属性是当前场景的标识，空文字表示没有。盖着弹层或提示时按没有场景处理。原来的 `PAGE_KEYS` 仍可提交，但不再起作用。
- **按键尺寸**：触屏设备上能按的控件至少高 9 毫米，按面板 dpi 换算，紧凑屏幕除外；按下时反色。
- **图标桌面**：`ListView` 的 `STYLE` 设为 1 时，其中的 `RowBtn` 画成图标加名称，每行几个由宿主按屏幕决定，超出一屏时分页并画圆点。属性 `ICON` 是应用 ID，图标由宿主查找，应用不接触像素。
- **回投事件（`CART_EV_UI`，`target_app_gen = current_app_gen`）**：`CLICK`、`LONG_PRESS`、`TOGGLE_CHANGED`、`PILL_SELECTED`、`SWIPE_PAGE(dir)`、`SHEET_DISMISSED`、`LIST_REQUEST_RANGE`。

#### Canvas 的原始像素契约

`cart_surface_desc_t` 的 `pixels` 指向首行首个像素字节，前面没有可供消费者读取的调色板。宽高必须为正，`stride` 按字节计，至少 `ceil(width × bpp / 8)`，`pixel_bytes` 至少 `stride × height`。以足够宽的类型校验再取行。I1 从最高位开始，0 黑、1 白。I4 偶数 x 在高半字节，0 黑、15 白。每行只画 width 个像素，忽略尾部未用位和填充字节。

470 采用专用直绘路径，按行读取原始像素，必要时在目标绘制区转换。标准 LVGL 索引图像要求 I1/I4 前置 8/64 B 调色板，禁止把裸 `pixels` 直接赋给 `lv_image_dsc_t.data` 或向前倒推指针。若另选标准后端，须在分配时明确提供带头存储和基址，核对 `LV_BIN_DECODER_RAM_LOAD`，不得将整页展开为 ARGB8888。

UI 在主线程校验句柄和布局后，绑定前 `retain(surface)`。替换或卸载时先解绑并清缓存，在所有绘制、异步显示或 DMA 读完该对象后 `release(surface)`。两回调共同保护描述符和像素，只有静态常量可同时为空。这里的零拷贝指引擎到 Canvas 共享同一页，驱动刷新缓冲独立计费。

### 6.2 `audio` (v1) — 后台共享音频服务（通用系统级服务）

- **作用域**：`CART_SCOPE_SYSTEM`，跨卡带存活。
- **操作**：`PLAY(path_or_url)`、`PAUSE()`、`RESUME()`、`STOP()`、`SEEK(ms)`、`SET_VOLUME(0..100)`、`GET_STATE()`。
- **事件通知（`CART_EV_SERVICE`，`source_svc_id = audio_svc_id`，`target_app_gen = CART_APP_GEN_SYSTEM`）**：状态变更（`PLAYING/PAUSED/ENDED/ERROR`，`coalesce_key = 0`）与播放进度（`AUDIO_PROGRESS`，非零 `coalesce_key` 仅在 `audio_svc_id` 命名空间内覆盖合并，最高 1 Hz 推送）。

### 6.3 `reader` (v1) — 可选阅读服务（参考实现为 `ibreader`）

- **作用域**：文档会话 `DocHandle` 与页面 `SurfaceHandle` 均为 `CART_SCOPE_APP`。
- **异步操作（`call_async`）**：`OPEN_BOOK(source_desc)`、`LOAD_CHAPTER(doc, ch_idx)`、`RENDER_PAGE(doc, loc, render_opts)`、`PREFETCH_NEXT(doc)`、`GET_TOC_RANGE(doc, offset, count)`（大目录返回 `CART_TYPE_BLOB` 供 `blob_read()` 读取）。
- **同步操作（`call_sync`）**：`SET_LAYOUT_STYLE(doc, ...)`、`GET_PROGRESS(doc)`、`RESOLVE_OFFSET(doc, ...)`。
- **所有权安全的零拷贝渲染链路**：
  1. `mod_ibreader` 后台 Worker 渲染出像素缓冲与 `cart_surface_desc_t`，**不调用 `cart_handle_create`**；
  2. Worker 将 `{ CART_TYPE_SURFACE, surface_ptr, surface_dtor, pool_ctx }` 作为 `cart_async_resource_t` 传入 `cart_complete_async(host, app_gen, req_id, CART_OK, meta, meta_len, &res)`；
  3. 宿主主循环核对 `app_gen` 后原子创建 `CART_SCOPE_APP` 句柄并在 `CART_EV_ASYNC_DONE.handle` 交付卡带（若已切卡带则自动调用 `surface_dtor` 恰好一次，绝不记到新卡带名下）；
  4. 卡带发 `SET_PROP(canvas, PROP_SURFACE, ev.handle)` 零拷贝上屏，翻页后 `handle_drop(old_surface)` 放弃 APP 引用，最后一次显示读取结束后才可复用旧页。

### 6.4 WeRead 与 libweread 的方案 C

**长期目标是协议更新只替换 `weread.cart`，无需升级固件。** 例如，接口路径或响应字段变化时，只更新卡带中的请求与解析逻辑。若新协议确实需要设备尚未提供的原生能力或不兼容的 ABI，才需要评估宿主升级。

| 职责 | 过渡版 | 方案 C 目标 |
|---|---|---|
| 微信读书协议、登录与续期、书架和目录、同步冲突、缓存策略 | 宿主选择 `mod_weread` 并链接现有 `libweread`，卡带声明必需的 `weread.v1` | 由 WeRead 维护，随 `weread.cart` 编译和发布。卡带无需绑定 `weread.v1` |
| 文件、网络、加解密与大数据处理 | 由原生库与相应平台适配层执行 | 通过 `http.v1`、`fs.v1`、`kv.v1`、`archive.v1`、`crypto.v1` 等通用服务处理。服务不硬编码微信读书的 URL、字段名、账户或章节规则 |
| 阅读体验与渲染 | WeRead 维护书源适配，宿主提供阅读引擎 | 卡带映射书目、章节和进度，`reader.v1` 以通用内容源句柄完成排版、光栅化和页面缓存 |

过渡版卡带只要还调用 `mod_weread` 就必须在清单中保留 `"weread": 1`。该模块中的协议逻辑变化时，ESP32 仍需更新固件。迁移后的新卡带按 §3.6 声明通用服务，旧卡带仍按各自清单检查兼容性。

#### 从下载一章到显示一页

1. **同步业务流低成本迁入异步卡带**：提取 `libweread` 中可移植的协议与业务代码，沿用 `wr_hal_t` 的职责分离方式。由于现有 `libweread`（扫码长轮询、两段式书架拉取、回读确认同步）采用同步阻塞回调风格，Guest 侧不必把数千行已验收代码全部手写成回调状态机——推荐在 `sdk/` 提供极薄的 **Guest 内部协同协程**（RV32IM 下保存 `sp/ra/s0-s11` 约百行代码，给网络协程划 8–16 KiB 副栈），将 `wr_hal_t.http_request` 包装为 `co_await_async(svc_start(HTTP))` 并 `yield` 回 Guest 的 UI 主协程；对宿主而言依然是 100% 单线程非阻塞事件循环，前台翻页与弹窗零阻塞。

   协程只改变等待方式。现有 `wr_chapter.c` 的 `on_dl_body` 会持续追加到 `raw_body`，调用方再读取整章。迁移要同时改写回调与下游消费者，移除整章累积，副栈计入 `ram_bytes`。
2. **大数据流与加解密留宿主管线**：卡带决定请求参数、版本、缓存键、密钥与重试策略。HTTP 服务将响应流式写入宿主临时文件或句柄，通用 `crypto.v1`（AES-128-CBC / ZipCrypto / SHA-256）与 `archive.v1`（DEFLATE / TAR / ZIP）按句柄在宿主侧完成流式解密与解包，绝不将 2–4 MiB 章节压缩包复制进 VM 软解释器。流式 XHTML 清洗等纯文本状态机在 VM 内按 4–8 KiB 块消费并切片执行。
3. 把 `rd_source_weread` 中的书源映射和补章决策留给 APP。宿主的通用内容源适配器接受文件或 Blob 句柄，阅读引擎负责排版并返回页面 Surface。切换时依照 §4.3 回收未交付结果。
4. 对照当前原生实现验证登录、在线书架、离线阅读和进度同步，分别实测 `ram_bytes`（可写数据+栈+堆）与 `image_bytes`（代码与只读段）及单拍耗时，避免把整章 4 MiB 响应误算入 128–256 KiB 沙箱。

迁移是否完成，以[方案 C 的验收标准](#方案-c-的验收标准)中固定固件、只替换卡带的测试为准。

### 6.5 `catalog` (v1) 只读应用目录

参考 Launcher 通过公开 `svc_bind("catalog", 1)` 和同步 `LIST(offset, limit)` 读取分页条目。M2 静态目录与加载器共用一份只读注册表，条目含独立的注册 ID、UTF-8 展示名、清单和入口。服务只返回允许展示的应用。按注册顺序逐项用目标 ID 做 §3.6 检查，不用 Launcher 的权限替代目标授权。

桌面宿主使用 §7.3 的统一应用来源。目录先列可见的内置应用，再列扫描到的文件卡带。`LIST` 的格式和 Launcher 代码不随执行器变化。

响应按调用方容量与 limit 截断，返回 `next_offset`、结束标志和各项的 ID、展示名、首个阻塞诊断、可选问题数、静态授予字节数及降级标记。单条都放不下时返回 `CART_ERR_OVERFLOW`。不暴露指针或整份清单。Launcher 对不可用项展示原因，实际启动仍复查。M3 的最近阅读只做固定样例跳转，历史记录和安装管理另行设计。

### 6.6 按键

设备的键各不相同，应用只认动作，中间由 [`mod_keys`](../modules/mod_keys/mod_keys.h) 翻译。它不依赖界面，没有屏幕的设备也能用。

| 层 | 内容 |
|---|---|
| 板级 | 一张常量表：每个键的编号、名称、位置、能否长按、是否固定，以及默认作用。运行时只报告某键按下、松开 |
| 系统 | `mod_keys` 区分短按与长按，查出动作。回桌面、音量、前光由宿主执行，其余以 `CART_EV_KEY` 发给应用；上一页、下一页先交给界面里能翻页的列表或画布 |
| 应用 | 在清单里声明场景和场景自己的动作，在 Screen 上说明现在是哪个场景 |

**查找顺序**：用户为这个场景设的，用户设的通用作用，设备为这个场景给的默认，设备的通用默认。菜单、弹层或提示打开时没有场景。多个应用可以声明同一个场景，共用一套设置，例如阅读和微信读书的 `reading`。

**动作编号**只有一份，只追加：1–9 是 `cart_key_t`；64–127 由场景自己定义，其中阅读的 64–67 与九宫格共用编号，效果相同；128 起是系统动作，见 [`cart_scene.h`](../abi/include/cart_scene.h)。

**短按与长按**：长按另有作用的键，松手时才算短按；其他键按下就动作。音量、前光和方向在按住时连续动作。短按与长按是同一个这类动作时，按下立即开始，不用等。按下时的场景决定这一次的作用，中途换了页面也不变。

**改键**：宿主开放时提供系统服务 `keys`（v1），设置里的“按键”页通过它读写，只授权给设置；两个阅读应用也能绑定，只用来决定菜单里要不要放入口。每个场景的有效作用必须至少留有一个返回键和一个回桌面键，会破坏它的修改被拒绝，并说明是哪个场景。固定的键也算在内。设置存放在设备上，带版本号和校验，损坏时全部退回默认；键或动作已不存在的那一条不起作用。

**震动**：有作用的键按下时震一下，长按生效时再震一下，按住连续动作时不再震。何时震由 `mod_keys` 决定，宿主按设置 `CART_SETTING_HAPTIC`（关、弱、中、强，默认中）查表，平台只负责按给定的强度和时长驱动马达，应用不参与。各档的值在 [`paper_keys.c`](../hosts/common/paper_keys.c) 的 `paper_buzz`。在设置里换档时按新档震一下。没有马达的设备没有这一项。

**返回**依次关闭弹层或菜单、退出书回到列表、回上级目录、回桌面。桌面上没有作用。

桌面宿主用 `--keys <文件>` 模拟无名 4.7 的键，改过的作用存在这个文件里。

---

## 7. 执行载体与 Tiny VM 演进设计

### 7.1 为什么选择极小 RV32IM 解释器（参考 `Free-Ink/dessen` 思路）

VM 的内存布局、调用接口、`.cart` 格式和工具链见 [cartvm 设计](https://github.com/PseudoPower/cartvm/blob/main/docs/2026-12-31-cartvm-design.md)。

| 维度 | RV32IM 软解释器（推荐） | 轻量脚本（Berry / Lua 5.4） | 原生 ELF 插件 |
|---|---|---|---|
| **固件 Flash 开销** | **极小（~10–15 KB）** | 中等（~70–120 KB） | 中等（符号表 + 重定位） |
| **跨架构兼容（S3/S31/ARM/x86）** | 兼容宿主复用同一份 `.cart` | 通跑 | **不兼容** |
| **内存隔离与 GC 抖动** | **定长线性沙箱、零 GC** | 存在 GC 停顿与绑定成本 | 无内存保护，易崩主机 |
| **指令级 + 时钟双预算** | **天然精确计数与截止检查** | 需额外 hook 改造 | 几乎无法安全中断 |
| **开发语言** | C11 / Rust / Zig（强类型） | Lua / Berry | C / C++ |

> **关键说明：即便 ESP32-S31 本身就是 RISC-V，仍坚持使用软解释器执行 `.cart`**。原因有三：
> 1. 保证严格沙箱边界（访存检查 + Gas/时钟双预算），彻底隔绝插件越界与死循环；
> 2. 让 ESP32-S3、ESP32-S31、树莓派和 macOS 复用同一份卡带字节码，各平台分别构建原生宿主；
> 3. 控制面每次点击/状态迁移仅执行数千条指令。按 ESP32-S31（320 MHz）每秒解释约 400–700 万条粗估，耗时约 1 ms，对交互无感。该估算来自指令计数，未经真机测量，也未计入 PSRAM 和 Flash 延迟。
>
> 大段协议解析不属于这种情况：100 ms 约合 40–70 万条指令，大响应必须拆成多个事件处理。

### 7.2 开发体验与长期扩展性

- **近脚本级热重载**：单个 C11 卡带编成 RV32IM `.cart` 通常 `< 0.5 s`；开发期通过 PC 监听源码变更自动增量编译，并经 USB/Wi-Fi 热推到设备触发 `cart_host_request_switch` 重载当前卡带。
- **无头确定性录制回放**：卡带与宿主只经 `cart_event_t` 与二进制 UI Patch 通信，原生宿主可在无窗口模式下录制输入序列并断言每步 UI 状态与服务调用，实现毫秒级 CI 回归。
- **执行器可插拔**。Core 通过 `cart_runner_t` 驱动执行器。将来要支持脚本卡带，可新增 `berry_runner` 或 `lua_runner`，适配同一套 `cart_guest_ops_t`，并分配新的 `cart_arch_t` 编号。

### 7.3 原生与 VM 应用混用

同一份应用源码可以编成两种形态，同一宿主可以在两种形态的应用之间切换。例如，桌面宿主可从原生 Launcher 启动 `starsand.cart`。切换时前台实例被替换，音频等原生服务可以继续运行。无头测试会核对两种形态与宿主交换的数据。`.cart` 的构建和装配方法见 [`sdk/cart/README.md`](../sdk/cart/README.md)。

| | 内置原生应用 | `.cart` |
|---|---|---|
| 交付 | 静态链接进固件或桌面程序，随宿主升级 | 独立文件，可单独更新 |
| 隔离 | **没有**。越界写会破坏宿主，服务授权只是约定 | VM 检查每次访存 |
| 失控处理 | 无法中途打断，返回后才能发现超时 | 受指令预算和截止时间约束 |
| 适用 | 产品自有的受信任应用，或不想携带 VM 的单应用产品 | 第三方应用，以及需要独立更新的应用 |

**选择执行器。** `cart_host_cfg_t.runners` 以 `cart_arch_t` 为下标，未使用的项清零。创建 Core 实例时要求至少装有一个执行器，拒绝只填了部分函数的项和非空的 0 号项。预检按清单的 `arch` 查找执行器，缺失时报告 `CART_PF_ARCH_MISMATCH`。通过后 Core 记下架构，从 `load`、`step` 到 `unload` 始终使用同一个执行器。切换时，旧应用的 `PAUSE` 和卸载走旧执行器，新应用走新执行器。仍然只有一个前台应用。

**原生代码只能来自内置应用表。** 原生“镜像”其实是应用入口的地址，把文件内容当作入口等于执行任意代码。共有三道检查：

1. 读取文件或分区的加载器必须在 inspect 阶段拒绝 `native` 清单。
2. 预检拒绝未标记 `is_xip` 的 `native` 清单。从 SD 卡复制到内存的镜像在卸载前台之前就会被拦下。
3. `native_runner` 初始化时取得内置应用表，`load` 只接受表中某个入口的原始地址，不读取其他地址的内容。即使前两道遗漏，也不会跳转到外部数据。

内置应用表只放原生应用，装配时拒绝 `arch` 不是 `native` 的记录，避免把 C 入口交给 VM。内嵌 Flash 的 `.cart` 由 `runtime/cart_loader/` 原地执行。

**加载器仍只有一个。** 混用产品用 `cart_loader_pair_t` 把静态加载器和文件加载器合成一个。它先问第一个，答复“未找到”时才问第二个。把内置应用表放在第一个，外部文件就无法顶替任何内置应用，包括 `fallback_app_id`。

**目录与加载器共用同一个应用来源。** [`cart_source_t`](../runtime/cart_loader/cart_source.h) 合并内置应用表和已扫描的 `.cart`，按上述优先级为每个 ID 只保留一条记录，供 `catalog.v1`、启动前检查和组合加载器查询。

- 文件卡带记录保存清单、展示名、文件位置和可见性，不含原生入口。
- `cart_source_check` 对内置应用按原地执行（XIP）检查，对文件卡带按复制加载检查。
- 扫描在目录服务之外完成。`LIST` 是同步调用，只读已缓存的记录，不访问文件。
- 卡带增删后，记录可能过期。启动时仍由加载器重新读取清单并预检，目录结果只用于展示。

---

## 8. 仓库拓扑、代码边界与分阶段路线图

### 8.1 仓库演进策略

1. **孵化期（Phase 0 ~ Phase 1）：`PseudoPower/cartos` 单仓推进**
   - 将 `core/`、`runtime/`、`abi/`、`sdk/`、`modules/`、`profiles/`、`ports/`、`hosts/` 和 `apps/` 放在同一仓库内协同迭代。核心公开接口位于 `core/include/cart_host.h`。
   - `inkbook`、`ibreader`、`libweread` 保持外部只读依赖，严禁拷贝源码进本仓。
2. **编译依赖边界**（通过构建目标与 CI 验证）
   - `core/` 仅依赖标准 C11 与公开接口。单独构建 Core 时不链接具体 Runner、Loader、UI、平台 SDK 或业务库。
   - `modules/` 使用注入的平台接口。具体系统和硬件依赖留在 `ports/`，产品装配与策略留在 `hosts/` 或产品固件中。
   - `apps/` 下的系统 APP 和业务 APP 可以链接面向 Guest 的私有库。它们及其传递依赖都只能通过 `abi/` 和 `sdk/` 客户端访问宿主。不得直接链接宿主原生库，也不得引用 Core、执行器、原生模块、LVGL、平台或驱动的私有头文件。
3. **拆仓触发条件**
   - **独立 VM 仓 [`PseudoPower/cartvm`](https://github.com/PseudoPower/cartvm)**：RV32IM 解释器，见其[设计](https://github.com/PseudoPower/cartvm/blob/main/docs/2026-12-31-cartvm-design.md)。CMake 按固定提交下载，适配层在 `runtime/runners/rv32vm/`。
   - **独立应用仓（如 `PseudoPower/cartos-apps`）**：待 `abi/` 冻结至 `v1.0` 且真机稳定运行 SD 卡 `.cart` 后，通过 `git subtree split` 将 `apps/` 拆出并面向社区卡带开发开放。

### 8.2 分阶段实施路线与验收标准

#### Phase 0：CartOS Core 与最小应用 ABI（Native Runner + 可控 Mock Runner）

> 详细分里程碑实施图纸（**Phase 0a 无头 Core → Phase 0b 桌面闭环 → Phase 0c `470` 真机闭环**）、内部数据结构、锁纪律与全部测试用例清单见 [Phase 0 实施计划](phase0-plan.md)。

**交付内容**：
- 在 `core/` 实现代际句柄表、异步完成预留表、事件队列和生命周期状态机。在 `runtime/` 提供 `native_runner`、可中断 `mock_runner` 和静态应用加载器。配套离线单元测试，分开运行 ASan/UBSan 和 TSan。
- 定义 `abi/` 首版契约（`ui.tree.v1`、`audio.v1`、`reader.v1`、`catalog.v1`）及二进制编解码辅助库。
- 定义 Profile 预设和静态应用 Manifest，建立扫描、启动和绑定共用的依赖检查规则。未实现的服务用测试替身覆盖兼容性场景，产品只能注册已就绪的实现。
- 实现 `modules/ui_lvgl`、`modules/mod_audio`、`modules/mod_ibreader`、`modules/mod_catalog` 和 `ports/posix_sdl`。补齐宿主退出与故障策略，在 macOS 和 Linux 构建支持两种运行模式的原生入口。
- 编写最小闭环 Demo 卡带：`launcher` + `inkbook_reader` + `music`。
- 接入首个真机板卡 `ports/esp32_470`，跑通同一套 Native 闭环。

**Phase 0 必过回归验收清单**

- [ ] 按 [资源回归](phase0-plan.md#61-资源账户回归) 执行 T18–T24，验证静态预检、激活降级、并发准入、旧代际清偿、共享与后台资源以及低内存恢复。
- [ ] 按 [Phase 0 计划](phase0-plan.md) 执行 R2 扩展项。T02/T14 验证任务输入与停机，T04/T13 验证最后一拍和零时限，T06 验证公平性，T08/T10 验证诊断与通知，T09/T11 验证镜像归属，T15–T17 验证目录、像素和内存峰值。
- [ ] **R1-P1-1（过期异步资源零泄漏）**：在 A 渲染结束、提交结果前暂停 Worker，切到 B 后再放行 `cart_complete_async`。断言 B 无新增句柄也无完成事件，像素缓冲 `dtor` 恰好调用 1 次（同时覆盖入 `READY` 槽后未交付即切卡带、以及句柄表满两条退路）。
- [ ] **R1-P1-2（启动必先于保留系统通知）**：队列容量设为 1，保留 1 条系统通知后切到 B；B 的 `START` 首拍返回 `BUDGET_HIT`。断言 B 严格依次收到 `CART_EV_APP_START` → `NULL` 续跑 → 原系统通知，`START` 仅出现 1 次，且期间 `needs_more` 始终准确。
- [ ] **R1-P1-3（单拍截止时间、异步慢加载与端到端回落 SLA）**：用可控单调时钟与可中断 `mock_runner` 模拟 16 ms 泵送间隔、4 ms 单拍上限与 50 ms 异步慢加载；断言最长单拍不越界、`event_wall_timeout_ms` 准时触发故障、且在端到端 `< 500 ms` 墙钟内完成 Launcher 启动（同时测试 `fallback_app_id` 故障进入 `CART_STOP_FALLBACK_FAILED` 不死循环）。
- [ ] **R1-P2-1（多服务合并隔离与跨线程代际过滤）**：按序投递音频 10、传感器 20、音频 30（键均为 1），消费后保留音频 30 与传感器 20；键为 0 时保留全部 3 条；旧 `target_app_gen` 的应用通知投递被拒并返回 `CART_ERR_STALE`。
- [ ] **R1-P2-2（满队列下异步完成必达且槽位可复用）**：`svc_start` 受理请求后用普通事件填满通用 FIFO，再触发 `cart_complete_async`。断言完成调用成功，排空后终态恰好收到 1 次，重复完成被拒，且异步槽释放可复用；异步槽满时 `svc_start` 同步返回 `CART_ERR_BUSY`。
- [ ] **R1-P2-3（启动参数深拷贝、超长拒绝与 Blob 分块读）**：分别传入 64 B 和 65 B 参数并在返回后立刻覆写原缓冲；64 B 场景下新卡带读到完整原值，65 B 场景下 `cart_host_request_switch` 同步返回 `CART_ERR_OVERFLOW` 且不改变切换状态；另验证 1 KB `CART_TYPE_BLOB` 通过 `blob_read()` 分块读取与自动回收。
- [ ] 让应用在扫描时通过，再分别模拟启动时服务缺失、主版本不兼容、访问被拒、内存不足或执行器不匹配。验证诊断准确，旧应用未收到 `PAUSE`，代际、句柄及在途请求均保留。
- [ ] 使用不同实现提供同一 `reader.v1`，预检和 `svc_bind` 都通过。只提供 v2 时两者都拒绝 v1 请求。缺少可选前光只隐藏对应控件。
- [ ] 在没有 ESP-IDF、BSP、SDL2、LVGL、VM 和业务库的环境中独立构建 `libcartos.a`，用模拟执行器与加载器完成无头生命周期测试。
- [ ] 在 macOS 和 Linux 上用 `--launcher` 验证桌面 → 阅读器 → 桌面的卸载与重启，关闭窗口后进程结束。
- [ ] 在不包含 Launcher 的原生宿主中用 `--app` 启动指定应用，验证跨应用切换被拒绝，正常退出或关闭窗口时返回成功，加载失败或模拟故障时返回非零状态。
- [ ] **架构与真机边界**：`apps/` 零宿主/LVGL/引擎私有依赖；连续切换卡带 100 次后 ESP32 PSRAM 与内部 RAM 无净增长；切入阅读器后后台音频持续播放不卡顿。

#### Phase 1：接入极小 RV32IM VM（真机免刷机多卡带）

桌面 [A0](a0-plan.md) 已完成解释器接入、卡带打包与加载、统一应用来源、`cartos-host check` 和参考卡带。ESP32 真机验证、热推工具和 WeRead 迁移仍待完成。

**交付内容**：
- 独立起仓实现极小 RV32IM 解释器（访存越界检查、指令 Gas + `deadline_us` 双预算、`ecall` 路由与 `yield` 挂起），接入 `runtime/runners/rv32vm/`。
- 建立 RV32IM `.cart` 构建链（C11 -> `.cart` 镜像，含镜像头、Manifest、段信息和 CRC32），将 Phase 0 的 `launcher`、`inkbook_reader`、`music` **零业务改动**编为 `.cart`（其中 `launcher.cart` 可内嵌 Flash XIP 以保障零 I/O 回落）。
- 用可选的 `modules/mod_weread` 运行过渡版 `apps/weread`，清单显式要求 `weread.v1`。验证 `weread.cart` 与 `inkbook.cart` 共享阅读服务。仅以小型异步请求验证 Guest 协程、栈峰值和取消机制，完整协议迁移放到 Phase 2。
- 将 Manifest 打包进镜像，接入非阻塞预检和诊断工具。
- 提供 PC 端增量编译 + 热推 `.cart` 工具与无头 UI 录制回放测试。

**验收标准**：
- [ ] 在 ABI 和所需服务兼容的 macOS、Linux 原生宿主及 ESP32-S31（`470`）、ESP32-S3（`397`）固件上运行同一份 `.cart`。桌面端验证从 Launcher 和 `--app` 文件路径启动同一应用。
- [ ] 同一宿主配置与注册状态下，扫描、启动预检及 `cartos check` 对同一镜像给出一致结果。启动过渡版 WeRead 前移除 `weread.v1`，Launcher 应报告缺失项，`--app` 应返回非零状态。
- [ ] 模拟外部桌面损坏或 SD 卡不可用，验证固件直接回到 Flash 内置 Launcher。再模拟内置桌面加载失败，验证宿主进入原生恢复界面且无重试循环。
- [ ] 在整机模式下，故意注入越界写与 `while (1) {}` 的恶意 `.cart`，在真实调度周期下均于 `< 500 ms` 端到端墙钟内隔离强杀并完成 `launcher.cart` 恢复，不触发整机重启。
- [ ] `weread.cart` 后台同步/下载章节期间，前台呼出排版设置弹窗与翻页零阻塞。

#### Phase 2：通用嵌入式生态扩展与拆仓冻结

**交付内容**：
- 补齐 `http.v1`、`fs.v1`、`kv.v1`、`timer.v1`、`archive.v1`、`crypto.v1` 与基于句柄的通用阅读内容源接口，按 §6.4 迁移 `libweread` 的私有逻辑。保留 `sensor.v1` 等可选扩展，验证后冻结 ABI `v1.0`。
- 拓展第二个非墨水屏参考端口（如 OLED/LCD 或树莓派终端）以及 Linux 侧可选 `.so` 模块加载器。
- 将 `apps/` 拆分为独立 `cartos-apps` 仓库并发布卡带 SDK 文档。

#### 方案 C 的验收标准

- [ ] 构建不含 `mod_weread` 或原生 `libweread` 的 Reader 固件。检查链接产物与注册表，确认宿主没有 `weread.v1`。卡带的必需服务全部由通用模块提供。
- [ ] 固定同一份 ESP32 固件，使用模拟服务改变协议路径或字段。先确认旧卡带无法适配，再只替换 `weread.cart`，验证登录、书架、下载、离线重开和进度同步恢复。前后固件镜像校验值必须一致。
- [ ] 使用大于沙箱容量的章节验证流式传递。记录 VM 峰值内存、APP 服务池与系统池峰值、宿主缓冲和单拍耗时，确保不超出清单及宿主预算。

---

## 9. 待收敛开放问题

4 项初始开放问题中，第 2–4 项已在 M2、M3 与 `cartvm` 落地阶段收敛，第 1 项留待 M4 / Phase 2 持久化联调定稿：

1. **`CART_EV_APP_PAUSE` 持久化写入策略**：`pause_wall_timeout_ms` 初定 `30 ms`、`pause_budget_insns` 初定 `20,000` 条指令；`kv.v1` 在切卡带路径应先写入宿主内存缓冲并由后台低优先级任务异步刷盘（NVS / SD），避免同步 Flash 擦写击穿 30 ms 上限。
2. **二进制 IDL 代码生成器选型** `[已收敛]`：M2 已选定手写纯 C 小端定长游标编解码（[cart_abi_wire.h](../abi/include/cart_abi_wire.h)），配逐字节截断与黄金字节样例测试；待 Phase 2 服务数量增长后再按同一组字节样例评估代码生成器。
3. **字体资源归属** `[已收敛]`：M3 已落地系统级共享字体模块 `modules/mod_font`（[cart_font.h](../modules/mod_font/cart_font.h)），以 `CART_SCOPE_SYSTEM` 统一记账并由 `ui_lvgl` 与 `mod_ibreader` 共用字体文件与字形缓存。
4. **`.cart` 镜像编码与校验** `[已收敛]`：`cartvm`（[设计文档](https://github.com/PseudoPower/cartvm/blob/main/docs/2026-12-31-cartvm-design.md)）与 [`sdk/cart/README.md`](../sdk/cart/README.md) 已确定 `CART` 文件头、只读段/可写段布局、TLV Manifest 与 CRC32 校验格式，由 [cart_pack.py](../tools/cart_pack.py) 与 `runtime/cart_loader/` 双向校验。
