# CartOS 架构与详细设计（v0.3 Draft）

CartOS 为 ESP32、macOS 和 Linux 提供统一的应用运行环境。开发者将 CartOS 链接进 ESP32 产品固件，或将它与桌面入口一起构建成本机可执行程序。两者复用同一套纯 C11 内核和应用 ABI，并按需选择原生服务。

本文约定内核、系统服务、APP 私有库与产品宿主的边界，说明如何检查卡带依赖、切换应用并恢复故障。当前处于 Phase 0 设计阶段，具体落地里程碑与施工图纸见 [Phase 0 实施计划](phase0-plan.md)。

> **v0.3 修订说明**：将公开内核头文件迁至 [`core/include/cart_host.h`](../core/include/cart_host.h) 与 `core/` 独立构建边界对齐；在头文件中正式补齐 `cart_manifest_t`（拆分 `ram_bytes` 与 `image_bytes`）、统一预检函数 `cart_host_check_manifest()`、两段式同句柄加载器（消除 PREFLIGHT/LOADING 之间的 TOCTOU）、`cart_host_mode_t` / `home_app_id` / `cart_stop_reason_t`、`authorize_svc` 授权钩子、`CART_EV_LAUNCH_FAILED`、`svc_bind` 精确 `major_ver` 形参以及两段式安全停机 `cart_host_shutdown()`；并在 §6.4 明确方案 C 的通用 `crypto.v1` 与 Guest 内部协同协程迁移路径。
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
4. [通用宿主内核设计（`cart_host`）](#4-通用宿主内核设计cart_host)
5. [共享资源与宿主生命周期](#5-共享资源与宿主生命周期)
   - [macOS 与 Linux 原生宿主](#54-macos-与-linux-原生宿主)
6. [首批核心 Service 契约草案（ABI v0.1）](#6-首批核心-service-契约草案abi-v01)
   - [WeRead 与 libweread 的方案 C](#64-weread-与-libweread-的方案-c)
7. [执行载体与 Tiny VM 演进设计](#7-执行载体与-tiny-vm-演进设计)
8. [仓库拓扑、代码边界与分阶段路线图](#8-仓库拓扑代码边界与分阶段路线图)
9. [待收敛开放问题](#9-待收敛开放问题)

---

## 1. 定位、目标与首个参考产品画像

### 1.1 什么是 CartOS

- **CartOS Core（`cart_host`）** 是可独立编译的纯 C11 微内核。它负责应用生命周期、事件调度、能力总线、句柄与异步资源管理、执行预算和故障状态转换。
- **CartOS 平台** 在内核之外提供应用 ABI、SDK、加载器、可插拔执行器及原生服务。宿主可以只选所需模块，例如无屏音频设备可以省去 UI 和阅读服务。
- **产品宿主（Host）** 是组装这些组件并驱动主循环的程序。ESP32 上由产品固件承担，macOS 和 Linux 上由原生进程承担。它选择可用能力、初始应用和退出策略。
- **卡带（Guest）** 通过 ABI 调用宿主。Launcher、Settings 和普通业务应用都遵守这条边界。Phase 0 将受信任的 C 应用编入宿主，Phase 1 由 VM 加载可独立分发的 `.cart` 字节码。

同一套内核可用于阅读器、掌机、音频播放器或嵌入式 Linux 终端。产品可以启动桌面，也可以直接启动指定应用。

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
| **未来通用嵌入式板卡** | ESP32-S3/S31/P4 / ARM Linux | SPI/RGB LCD、OLED、旋钮/实体键、传感器、音频设备（复用同一 `cart_host` 内核，仅换 L1 BSP 与 L2 模块） |
| **原生桌面宿主** | macOS / Linux | POSIX 平台适配与 LVGL / SDL2 窗口。支持整机与单应用两种运行模式，也可用于无头回放测试 |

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
6. **业务协议随卡带独立更新**。只要现有服务满足要求，微信读书协议变化时只需发布新版 `weread.cart`。

### 1.5 显式非目标（Non-Goals）

- **不替代底层 RTOS / Linux 内核**：不自行实现进程调度、TCP/IP 协议栈或底层驱动框架，直接站在 ESP-IDF / POSIX 之上。
- **不在 MCU 上实现原生 `.so` 动态链接器**：ESP32 上原生驱动、UI 后端、领域引擎全部编译期静态链接 + 启动时注册。
- **不在 VM 中跑重计算**：排版、软光栅、图片解码、压缩/加解密、音频解码、TLS 握手全部留在宿主 Native 侧。
- **每个宿主实例只运行一个前台应用**。桌面系统可以并行启动多个独立进程，各自持有内核实例与服务。

---

## 2. 核心架构原则

### 原则 A：逻辑边界（接口契约）与交付形态（静态 / `.so` / 字节码）分离

模块化依赖稳定的 C 接口契约，而不等价于把一切拆成 `.so`：

| 边界类型 | 跨越的层级 | 粘合机制 | ESP32 交付形态 | Linux / macOS 交付形态 |
|---|---|---|---|---|
| **宿主内部边界** | Host ↔ BSP/HAL、UI 后端、领域引擎、后台服务 | C11 vtable + `cart_register_service()` | **编译期静态链接**（单固件、零开销） | 静态链接，或按需通过 `dlopen` 调 `cartos_module_init()` |
| **宿主 ↔ 卡带边界** | Host Core ↔ 外置微应用 | 固定 7 个核心原语 + IDL 生成强类型桩 | Phase 1 起运行时加载 `.cart` 字节码 | ABI 和所需服务兼容时复用同一份 `.cart` |

首版卡带不携带按 CPU 架构分发的原生扩展。桌面宿主可以自行装配受信任的原生服务，应用通过同一套 ABI 使用它们。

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
- **显示与交互专有外设**（如 EPDiy 波形 LUT、局部/全局刷新、`EpdContentPolicy`、OLED 省电、震动马达）：封装在 UI 后端与板级 BSP 之间。内核只传递显示无关的 `cart_refresh_hint_t`（`AUTO / FAST / QUALITY / FULL`），由具体显示后端翻译为对应硬件行为。

### 原则 E：双模编译（Phase 0 Native → Phase 1 Tiny VM）

卡带源码可链接面向 Guest 构建的私有库。应用与私有库都通过 `abi/` 生成的客户端桩和 `sdk/` 访问宿主。两阶段通过 `cart_runner_t` 切换应用的执行方式。
- **Phase 0**：`native_runner` 在同进程直接执行 C 版卡带验证业务闭环，配合可中断的 `mock_runner` 验证预算耗尽与超时恢复；
- **Phase 1**：同一份 C 源码切换目标编成 RV32IM `.cart`，宿主切到 `rv32vm_runner`，业务代码与宿主内核零重写。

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

图中箭头表示调用关系。产品入口创建内核实例、注入平台接口并注册服务。L3 只依赖抽象接口，具体执行器、服务和板级代码由产品在构建或启动时选择。

### 3.1 纯内核与宿主装配

| 组件 | 职责 | 如何接入 |
|---|---|---|
| `core/` | 管理状态机、代际句柄、事件队列、异步槽、预算和服务注册表 | 编译为独立的 `libcartos.a`。通过 `cart_sys_hal_t` 取得内存、单调时钟、锁和可选唤醒函数 |
| `runtime/` | 解析应用 ID、加载镜像并运行应用 | 宿主提供 `cart_app_loader_t` 与 `cart_runner_t`。静态应用表、文件路径和 RV32IM 指令解释均在内核外 |
| `modules/` | 承载 UI 控件树、排版、音频、网络等能力，按需维护跨应用状态 | 通过 `cart_register_service()` 注册。服务直接取得所需平台接口，帧缓冲和音频流留在宿主 |
| `ports/` | 把具体 OS、窗口、文件和外设操作适配为内核或模块所需的接口 | ESP32 端对接 ESP-IDF 与 BSP，桌面端对接 POSIX 与 SDL2 |
| 产品入口 | 创建和销毁宿主，选择模块、首个应用、恢复策略，驱动 `cart_host_pump()` | 由 `hosts/` 中的参考程序或外部产品固件实现 |

独立测试内核时，无头程序只需提供最小系统 HAL 和模拟的执行器、加载器。测试无需 ESP-IDF、BSP、SDL2、LVGL、业务引擎或真实 VM。内核可以传递 `Surface` 句柄和刷新提示，像素绘制、刷新时机与设备波形由 UI 服务和平台适配器处理。

### 3.2 系统 APP 与原生系统 UI

**桌面由可替换的 Launcher APP 实现。** Launcher 和 Settings 都是系统 APP。二者与普通卡带共用前台槽、事件模型、应用 ABI 和资源回收规则。宿主按产品策略授予必要能力。预装到 Flash 或命名为 `launcher` 本身不授予额外权限。

| 使用场景 | 前台 APP | 跨应用保留的宿主职责 |
|---|---|---|
| 桌面 | Launcher 展示应用图标、布局、壁纸和最近阅读，通过 `launch_app` 请求切换 | 应用管理服务维护可用应用目录，处理安装和移除。加载器把应用 ID 解析为镜像 |
| 设置 | Settings 展示网络、音量、前光和休眠选项 | 系统服务校验请求、保存偏好，调用平台接口执行操作 |
| 全局交互 | 当前应用处理页面内的点击、翻页等语义事件 | 宿主处理 Home、全局音量键、低电量提示、快捷面板与锁屏。原生系统 UI 无需占用第二个前台槽 |
| 故障 | 故障应用无法再负责绘制或导航 | 内核清理应用资源并报告状态，宿主选择回到桌面、显示恢复界面或结束进程 |

在整机模式下，从桌面打开阅读器会卸载 Launcher 并回收其 `CART_SCOPE_APP` 资源。返回桌面时重新启动 Launcher，由它从服务读取需要恢复的状态。播放任务归音频服务所有，切换不打断播放。产品也可以跳过桌面，直接启动唯一的应用。

### 3.3 ESP32 固件与板级适配

`eink-firmware` 是现有产品基线。目标依赖方向为 **产品固件 → CartOS** 和 **产品固件 → `eink_bsp`**。CartOS 的通用代码不反向引用 `eink-firmware/main/`、板型宏或驱动头文件。仓库内的 ESP32 参考入口用于验证集成方式，量产镜像仍由产品固件构建和发布。

- **BSP 提供硬件操作**，包括引脚与供电、屏幕、触摸、按键、前光、存储和芯片睡眠。BSP 无需识别应用、菜单或恢复页面。
- **产品固件决定设备行为**，负责启动、分区、OTA、任务编排、资源预算和电源策略。例如，固件依据空闲时间决定何时休眠，BSP 执行芯片睡眠操作。
- **CartOS 提供应用运行环境**。以调节前光为例，Settings 调用服务，服务处理亮度值并调用平台接口，板级驱动输出 PWM。内核只负责路由调用。

以 ESP32-S31 `470` 为例，规划的固件启动顺序如下。

1. `app_main()` 初始化存储、内存池、显示、输入与音频等板级资源。
2. 注入系统 HAL、Runner 和非阻塞加载器，配置内置桌面的 `fallback_app_id`，调用 `cart_host_create()`。
3. 按 Profile 选择并注册服务，对首个应用和内置恢复桌面检查依赖，通过 `cart_host_request_switch()` 请求启动。
4. FreeRTOS UI 任务调用 `cart_host_pump(host, 50000, 4000)`，根据 `ui_dirty` 刷新，根据 `stop_reason == CART_STOP_FALLBACK_FAILED` 进入原生恢复流程。

**正常返回和故障恢复可以使用不同的桌面。** 整机固件在 Flash 中保留内置 Launcher。Phase 1 支持从 SD 卡加载替代桌面，两者使用不同的应用 ID。

- 开机、按 Home 或普通应用正常退出时，宿主启动产品选定的桌面。
- 若目标依赖预检失败，保留仍在运行的前台应用。冷启动失败、卸载后加载失败或运行故障时，宿主通过 `fallback_app_id` 直接选择 Flash 内置的 `launcher.cart`，避免再次打开损坏的外部文件。
- 内置桌面也无法运行时，宿主停止重试，由原生系统 UI 提供恢复入口。恢复界面不依赖任何卡带或外置存储。

### 3.4 系统服务与 APP 私有库

依据谁定义行为、谁需要独立升级来划分职责。即使一个库暂时静态链接进 ESP32 固件，也可能仍由某个 APP 维护。

| 边界 | 判断标准 | 交付与依赖 |
|---|---|---|
| Core | 不含特定设备、显示或业务语义的运行机制 | 独立构建，只提供生命周期、资源、事件、服务注册与调用等机制 |
| 标准系统服务 | 跨领域的基础能力，由平台维护通用契约 | Standard 配置提供 `ui.tree`、`fs`、`kv`、`timer`。更小的产品可以裁剪 |
| 可选系统服务 | 按产品选用的网络、媒体、阅读或设备能力 | 产品选择原生模块。不同阅读引擎可实现 `reader.v1`，音乐播放器可省略整个阅读服务 |
| APP 私有库 | 由应用决定业务规则、数据格式和更新节奏 | 与 APP 一起构建。Phase 0 链接进原生应用目标，Phase 1 起可编入卡带字节码。过渡期使用的原生服务须显式声明 |

**编译依赖和运行时依赖分别管理。** 构建系统解析库、头文件和链接关系。例如，`mod_ibreader` 链接 `ibreader` 和 `libikb`，宿主负责让其内部依赖就绪。只有模块初始化成功且能履行契约，才注册 `reader.v1`。APP 对阅读引擎的依赖只写 `reader.v1`，无需指定库名或引擎版本。私有库经 ABI 调用的服务也要计入 APP 的 Manifest。

### 3.5 Profile 产品配置

Profile 是宿主的构建预设，位于规划中的 `profiles/`。产品选择一个预设，增减模块或替换实现，再生成原生链接目标和启动注册表。以下服务名省略了 `.v1` 后缀。

| Profile | 默认组成 | 示例用途 |
|---|---|---|
| Minimal | Core、最小 HAL、加载器与执行器。Phase 0 使用 Native Runner，卡带版使用 VM | 无屏设备、内核测试 |
| Standard | Minimal 加 `ui.tree`、`fs`、`kv`、`timer` | 通用交互设备 |
| Reader | Standard 加 `reader`、`image`、`http`、`archive`、`crypto` | 本地阅读与在线书源 |
| Audio | Standard 加 `audio`、`http` | 音乐播放器 |
| Desktop | Reader 和 Audio 的并集 | macOS / Linux 完整参考宿主 |

`fs` 限制应用可访问的路径，`kv` 按应用隔离键值存储。`http` 提供流式 HTTP(S) 访问，`archive` 提供通用归档读取与解包，`crypto` 提供无业务语义的通用流式加解密与哈希（如 AES-128-CBC、PKWARE ZipCrypto、SHA-256/HMAC，避免在 VM 软解释器里直接解密数 MiB 数据流）。前光等硬件服务由产品按实际能力另行添加。`weread.v1` 不属于任何标准预设。Profile 与 `--launcher`、`--app` 这两种启动模式互相独立。

构建时校验模块的原生依赖和内置应用的要求，尤其要保证内置 Launcher 可在没有 SD 卡时启动。启动后以**实际注册且对目标 APP 可用的服务**为准。即使选择了 Reader 预设，阅读引擎也可能被裁掉或初始化失败。反过来，Audio 产品添加兼容服务后也可以运行阅读应用。

### 3.6 Manifest 与运行时依赖检查

每个应用都携带一份可在执行应用代码前读取的 Manifest。Phase 0 由构建工具生成静态描述符，Phase 1 将同样的字段写入 `.cart` 元数据区。下例用 JSON 展示方案 C 的目标清单，版本与内存值仅作示例。

```json
{
  "id": "weread",
  "name": "微信读书",
  "version": "1.2.0",
  "runtime": { "abi": 1, "arch": "rv32im", "ram_bytes": 262144, "image_bytes": 131072 },
  "requires": {
    "ui.tree": 1, "reader": 1, "http": 1, "fs": 1,
    "kv": 1, "timer": 1, "archive": 1, "crypto": 1
  },
  "optional": { "audio": 1, "frontlight": 1 }
}
```

- `id` 是用于加载的稳定应用标识，含结尾 NUL 不超过 `CART_APP_ID_MAX` 字节。`version` 是应用发布版本，与应用 ABI 和服务版本分别管理。
- `runtime.abi` 必须在宿主支持的应用 ABI 列表中。`arch` 标识执行器目标，`rv32im` 指 Guest 指令集，Phase 0 静态应用使用 `native`。
- **内存预算显式拆分为两笔账**：`ram_bytes` 表示可写运行内存预算（`data + bss + stack + heap`），`image_bytes` 表示非 XIP 场景下加载到 PSRAM 的只读镜像体量（`text + rodata`；Flash XIP 或 Phase 0 原生静态应用可填 `0`）。按切换后可复用的单前台槽上限检查，无需同时为两款应用分配沙箱，从而在 PSRAM 紧凑的 ESP32-S3 上也能准确避免 OOM 误判。
- `requires` 和 `optional` 按服务名声明协议主版本，二者不得重叠。`"reader": 1` 表示需要精确的 v1 契约。只有 v2 实现时，须显式注册 v1 兼容适配器才能满足请求。Manifest 不授予权限，宿主仍通过 `authorize_svc` 策略钩子按应用身份执行访问控制。

| 时机 | 检查与结果 |
|---|---|
| 安装或扫描 | 检查清单格式、ABI、执行器、内存与服务。Launcher 可展示缺失项并禁用不兼容的入口，缓存结果仅用于展示 |
| 启动前 | 无论从 Launcher、`launch_app`、`--app` 还是热重载进入，都按目标镜像与最新注册表复查。必需项不满足时拒绝本次启动，保留仍在运行的应用 |
| 运行时 | `svc_bind` 使用与预检相同的版本和访问规则，返回本次运行的服务 ID。缺少可选服务只关闭相应功能。已绑定的服务仍可能返回运行错误，例如网络断开时可转用本地缓存 |

若运行时无法绑定必需服务，应用应停止依赖该服务的操作并报告错误。对 WeRead 来说，缺少 `http.v1` 会阻止启动，暂时离线则允许打开本地书架。

预检逻辑统一收口在内核只读函数 `cart_host_check_manifest(host, manifest, is_xip, &diag)`，由扫描、启动前 `PREFLIGHT`、`cartos check` 和冷启动共用。内核只操作结构化的 `cart_manifest_t`，不解析 JSON 或 `.cart` 二进制文件，也不理解 Profile 名称或 WeRead 业务。诊断结构 `cart_preflight_diag_t` 至少包括应用 ID、失败项、要求值、实际值和原因，区分缺失、版本不兼容、访问被拒和内存不足。可选项单列，避免把降级误报成启动失败。

规划的 `cartos inspect weread.cart` 展示清单，`cartos services` 列出目标宿主已注册的服务和版本，`cartos check weread.cart` 与启动预检共用检查规则。例如 Audio 默认配置可报告缺少 `reader.v1` 和 `archive.v1`。未提供 `frontlight.v1` 仅影响前光控件。

---

## 4. 通用宿主内核设计（`cart_host`）

当前 v0.3 纯 C11 接口定义见 [`core/include/cart_host.h`](../core/include/cart_host.h)。下文给出状态机、预算约束、异步所有权、两段式加载与宿主退出策略。

### 4.1 显式卡带生命周期状态机（解决启动顺序与队列占满问题）

以下状态图以整机模式为例。`fallback_app_id` 由宿主配置，内核不硬编码桌面名称。单应用模式共用加载、启动、运行和清理流程，退出与故障按 [5.4 节](#54-macos-与-linux-原生宿主)结束进程。

`CART_EV_APP_START` 与 `CART_EV_APP_PAUSE` **不再压入普通 FIFO 事件队列**，而是由宿主内核的显式状态机直接合成与驱动，确保：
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

每拍起始记录 `start_us = now_us()`，计算单拍截止时间 `deadline_us = (max_time_us > 0) ? (start_us + max_time_us) : 0`。

在状态分流前，宿主推进候选请求。若还在等待清单或磁盘 I/O，后台工作完成后唤醒主循环。原应用仍可消费事件和完成当前切片。原应用已退出、发生故障或宿主关闭时，取消其未提交的请求，忽略迟到的预检结果。

1. **状态分流（单一优先级链）**：
   - **`CART_APP_HALTED` / `CART_STOP_*`**：整机模式下兜底应用加载失败或连续故障时停止自动重试，返回 `stop_reason = CART_STOP_FALLBACK_FAILED`，由产品宿主展示原生恢复界面；单应用模式下正常退出、预检失败、加载失败或故障分别报告 `CART_STOP_APP_EXITED` / `CART_STOP_PREFLIGHT_FAILED` / `CART_STOP_LOAD_FAILED` / `CART_STOP_APP_FAULT`。
   - **`CART_APP_PAUSING` / `CART_APP_PAUSING_SLICE`**：驱动旧卡带处理合成的 `CART_EV_APP_PAUSE`（传入 `min(insn_budget, remaining_pause_insns)` 与 `min(deadline_us, pause_deadline_us)`）。一旦返回 `WAITING` / `EXITED` / `FAULT`，或耗尽 `pause_budget_insns` / `pause_wall_timeout_ms`，立即执行卸载清理（5.2 节）并转入 `CART_APP_LOADING`。
   - **`CART_APP_LOADING`**：基于预检阶段钉住的同一 `load_id`，非阻塞调用 `loader.poll_load_body()`：
     - `CART_LOAD_PENDING`：立即返回 `{ waiting_load = true, needs_more = false }`，绝不阻塞主循环或空转 CPU；后台 I/O Worker 完成后通过 `sys.wake_host_fn()` 唤醒宿主。
     - `CART_LOAD_READY`：调用 `runner.load(image, len)`，若成功则递增 `app_gen++` 并转入 `CART_APP_STARTING`（同步置 `needs_more = true`）；若失败则 `release_load` 并按当前模式处理加载失败。
     - `CART_LOAD_ERROR`：释放加载态。整机模式尝试加载兜底应用（`fallback_app_id`），若失败的就是兜底应用则转入 `CART_STOP_FALLBACK_FAILED`。单应用模式报告 `CART_STOP_LOAD_FAILED`。
   - **`CART_APP_STARTING` / `CART_APP_STARTING_SLICE`**：
     - 首次进入 `STARTING` 时，宿主直接从自有 `active_launch_args` 缓冲合成 `CART_EV_APP_START`（绝不占 FIFO 队列），记下 `event_start_us = now_us()` 并调用 `runner.step(..., &start_ev, insn_budget, deadline_us)`；
     - 若返回 `BUDGET_HIT`，转入 `STARTING_SLICE` 并检查事件超时；下一拍传 `ev = NULL` 续跑；
     - 仅当返回 `WAITING` 时才转入 `CART_APP_RUNNING`。
   - **`CART_APP_RUNNING_SLICE`**：
     - 传 `ev = NULL` 续跑被预算打断的事件。即使预检已通过，也等本事件返回 `WAITING` 后再进入切换。超时或故障按恢复策略处理。
   - **`CART_APP_RUNNING`**：
     - 首先检查是否有已通过预检的 `pending_switch`：若有，在安全点转入 `PAUSING`。
     - 其次检查专用的单槽 `pending_launch_fail`：若上次由本卡带发起的异步预检失败，直接合成 `CART_EV_LAUNCH_FAILED`（携带精确 64 字节 `cart_launch_fail_payload_t`）交付给仍在运行的调用方，**即使通用 FIFO 队列已满也绝不丢失失败诊断**。
     - 再次优先派发 **预留异步槽中 `READY` 的完成事件**（或与普通 FIFO 队列公平轮询，但即使 FIFO 满载也保证已受理异步完成必定送达）；
     - 否则从通用 FIFO 队列弹出队首事件并执行 `runner.step(..., &ev, insn_budget, deadline_us)`。
2. **退出与故障按宿主策略处理。** 在启动或运行中，若 Runner 返回 `CART_STEP_EXITED`、`CART_STEP_FAULT` 或宿主判定事件超时时，内核结束本次运行，清理旧应用资源并按 `cart_host_mode_t` 决策。已退出或故障的应用不再接收 `PAUSE`。整机模式下正常退出切向 `home_app_id`（失败再退回 `fallback_app_id`），故障直接切向 `fallback_app_id`；单应用模式通过 `cart_pump_result_t.stop_reason` 报告准确原因并交由进程入口退出。
3. **`needs_more` 精确判定**：
   - 预检有结果、存在 `pending_launch_fail`、切换已提交、切片可续跑、异步槽 `READY` 或 FIFO 队列非空时置 `true`。仅等待预检 I/O 不触发空转，也不能阻止旧应用处理就绪事件。处于 `CART_APP_LOADING` 等待镜像正文 I/O 时返回 `needs_more = false`、`waiting_load = true`。

### 4.2 双预算时间约束与端到端回落时限（SLA）

单拍与单事件预算适用于两种运行模式。整机模式还规定从事件开始到内置桌面恢复的端到端时限。

| 参数 | 含义 | 推荐默认值 | 约束对象 |
|---|---|---|---|
| `max_time_us`（`pump` 入参） | 单拍墙钟上限，换算为单调时钟 `deadline_us` 传给 `runner.step()` | `4000 us`（4 ms） | 可中断 Runner（RV32IM VM / Mock Runner）每若干条指令及每次 Host 调用前后检查 `now_us() >= deadline_us`，超时即返回 `BUDGET_HIT` |
| `event_wall_timeout_ms` | **单事件墙钟上限**：从某事件首次派发到返回 `WAITING` 的墙钟跨度 | `300 ms` | 无论宿主以 60 Hz（16 ms）还是 30 Hz（33 ms）泵送，墙钟满 `300 ms` 立即判定故障强杀 |
| `event_exec_timeout_ms` | **可选累计执行时间上限**（CPU 时间） | `100 ms`（`0` 禁用） | 与 `event_wall_timeout_ms` 取先触发者，防止高帧率轮询下持续吃满 CPU |
| `pause_wall_timeout_ms` / `pause_budget_insns` | 切卡带前 `CART_EV_APP_PAUSE` 的墙钟与指令双上限 | `30 ms` / `20000` 条 | 防止旧卡带在保存状态阶段拖慢切应用或故障恢复 |

- **整机模式端到端故障回落 SLA 拆分（目标 `< 500 ms`）**：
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
| `svc_bind(name, major_ver) -> svc_id` | 按服务名、精确主版本与 `authorize_svc` 策略绑定；分别区分 `CART_ERR_NOT_FOUND`、`CART_ERR_VERSION` 与 `CART_ERR_DENIED` |
| `svc_call(svc_id, op, req, resp)` | 同步轻调用（提交 UI Patch、查询本地状态、读取元数据） |
| `svc_start(svc_id, op, req) -> req_id` | 预留异步槽并投递后台任务；满槽同步返回 `CART_ERR_BUSY` |
| `handle_drop(h)` | 主动归还宿主大对象句柄（如翻页后释放旧页 Surface 或已读完的 Blob） |
| `blob_read(blob, offset, dst, *io_len, *total)` | 分块安全读取宿主 `CART_TYPE_BLOB` 句柄（支持远超 64 B 的目录/响应载荷） |
| `launch_app(app_id, args, args_len)` | 请求启动候选卡带。返回 `CART_OK` 表示已受理，预检通过后才切换前台 |
| `log_msg(level, msg)` | 诊断日志（受宿主限流） |

#### 延迟启动参数所有权与长度边界（v0.2 明确约定）
- `cart_host_request_switch(host, app_id, args, args_len)` 在**返回调用方之前**，立即校验 `strlen(app_id) < CART_APP_ID_MAX (32)` 与 `args_len <= CART_LAUNCH_ARGS_MAX (64)`，并将 `app_id` 与 `args[0..args_len]` **深拷贝到宿主自有缓冲区**。调用方（或即将被清零的旧沙箱）返回后可立即覆写或释放原缓冲，新卡带在 `CART_EV_APP_START` 中始终读到完整原值。
- 当 `args_len > CART_LAUNCH_ARGS_MAX` 或 `app_id` 超长时，**同步拒绝并返回 `CART_ERR_OVERFLOW`**，不修改当前或待切换状态。
- 对于业务服务返回的大载荷（`> 64 B`，如章节目录、长文本、书架快照），统一封装为 `CART_TYPE_BLOB`（`cart_blob_desc_t`）经 `ev.handle` 交付并置 `CART_EV_FLAG_PAYLOAD_BLOB` 标记，Guest 通过 `blob_read()` 按块拷贝进沙箱并调用 `handle_drop()` 释放（未释放的由切卡带自动回收）。

---

## 5. 共享资源与宿主生命周期

### 5.1 ESP32 共享模型与资源预算

在资源受限 MCU（以 ESP32-S31 `470` 为例）上，CartOS 通过「单前台槽位 + 后台常驻服务」实现极致共享：

- **Flash 共享**：`cart_host`、`RV32IM 解释器 (~10–15 KB)`、`LVGL + ui_lvgl`、`mod_audio`、以及板卡所需领域引擎（如 `ibreader + libikb`）在固件中**仅保留一份**；私有库随卡带存放。只有选择过渡模块的固件才链接原生 `libweread`。
- **RAM 零叠加**：同一时刻仅运行 1 个前台卡带，复用同一块固定沙箱内存：

| 内存区域（ESP32-S31 `470` 参考估算） | 归属与生命周期 | 预估占用 | 说明 |
|---|---|---|---|
| **VM 前台卡带沙箱（PSRAM）** | 单槽复用，切卡带 `memset(0)` | `128 – 256 KiB` | 仅放状态机、局部栈与小数据；大对象严禁入沙箱 |
| **Host Core（句柄表 + 异步表 + 事件队列）** | 宿主常驻（Internal RAM / PSRAM） | `< 20 KB` | 256 句柄槽 + 16~32 异步槽 + 64 槽事件队列（每槽 92 B） |
| **活跃引擎池（如 `ibreader`）** | `CART_SCOPE_APP`，切离自动释放 | 按当前任务动态分配 | 例：680×1212 `I4` 单页 `~402 KB`；`I1` 约 `~101 KB` |
| **UI 控件树与帧缓冲** | 宿主常驻，切卡带仅清根画布 | 依板卡分辨率而定 | 统一管理局部脏区与显示驱动策略 |
| **后台共享服务（如 `mod_audio`）** | `CART_SCOPE_SYSTEM`，切卡带存活 | `~32 – 64 KB` | 仅在后台播音激活时分配解码与 DMA 缓冲 |

### 5.2 延迟安全切卡带完整时序

```text
卡带调用 launch_app("weread", args, args_len)
   或宿主调用 cart_host_request_switch(host, "weread", args, args_len)
   │
   └─> 1. 立即校验长度 (app_id < 32, args_len <= 64)，超限返回 CART_ERR_OVERFLOW
       2. 已有候选请求或已提交的普通切换时，返回 CART_ERR_BUSY
       3. 深拷贝 app_id 与 args 到候选请求，返回 CART_OK，当前 step 正常返回

   [PREFLIGHT: 保留当前前台，按 §3.6 检查目标]
   1. 分配唯一 load_id，调用 loader.begin_inspect(app_id, load_id) 非阻塞读取静态描述符或
      镜像头 + Manifest，同时由加载器钉住打开的文件引用或版本指纹。
   2. loader.poll_inspect 返回 READY 后，主循环调用 cart_host_check_manifest() 校验
      ABI、执行架构、ram_bytes/image_bytes 及目标应用有权使用的精确主版本服务。
      - 不通过时调用 loader.release_load(load_id, NULL) 释放候选资源，并经专用单槽
        向仍在运行的请求方合成 CART_EV_LAUNCH_FAILED（不发 PAUSE，不变更 app_gen，
        不清理 UI、句柄、异步请求或事件队列）。
   3. 预检通过后将同一 load_id 连同候选参数提交为 pending_switch。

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
      d. 调用 runner.unload() 清空并重置前台沙箱内存；清除所有旧切片续跑状态与旧 launch_fail 槽。
      e. 停止接收旧代际通知，清理 FIFO 中的旧应用事件。加载期间只保留系统通知。
      f. 将 pending_switch 的 app_id / args / load_id 移交为 active_launch。

   [Phase B: LOADING（基于同一钉住 load_id 的非阻塞正文加载）]
   3. 对已通过预检的同一 load_id 调用 loader.begin_load_body(load_id)，进入 CART_APP_LOADING。
   4. 每拍通过 loader.poll_load_body() 探测就绪并核验正文与 Stage 1 指纹/CRC32 一致；未就绪立即让出主循环。
   5. 就绪后调用 runner.load(image, len)，成功后递增一次 app_gen，转入 CART_APP_STARTING。
      - 加载、一致指纹校验或 runner.load 失败时释放 load_id，按 §4.1 和 §5.4 的模式规则处理。

   [Phase C: STARTING -> RUNNING]
   6. 在 CART_APP_STARTING / STARTING_SLICE 驱动合成的 CART_EV_APP_START（携深拷贝的
      launch_args）直至返回 CART_STEP_WAITING；期间不消费 FIFO 保留事件。
   7. 进入 CART_APP_RUNNING，开始正常派发保留的系统通知、新异步完成与后续交互事件。
```

**受理和启动成功是两个时间点。** 异步预检失败时，宿主经 `CART_EV_LAUNCH_FAILED`（及 `cart_host_last_preflight_diag()`）向仍在运行的请求方报告结构化失败项，Launcher 据此展示具体原因；宿主直接发起的请求由入口查询诊断；单应用模式失败时返回 `CART_STOP_PREFLIGHT_FAILED` 并以非零状态退出。

v0.3 的两段式 `cart_app_loader_t`（`begin_inspect`/`poll_inspect` → `begin_load_body`/`poll_load_body` → `release_load`）通过同一个 `load_id` 钉住文件句柄或版本指纹，既避免了 PREFLIGHT 与 LOADING 双次打开 SD 卡文件，也消除了清单与正文之间的 TOCTOU；若提交后文件被替换或拔卡，Stage 2 校验失败并按加载失败规则安全回落。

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

**宿主的编译目标与应用的执行方式相互独立。** Phase 0 的 `native_runner` 运行编入程序的 C 应用，可按 ID 启动，例如 `cartos-host --app inkbook_reader`。Phase 1 的宿主仍是原生程序，由 `rv32vm_runner` 解释 `.cart`。目标平台通过 §3.6 的兼容性检查后，即可运行同一份卡带文件。

以下命令约定同一程序的两种启动方式，尚待实现。

| 行为 | 整机模式 | 单应用模式 |
|---|---|---|
| 命令 | `cartos-host --launcher` | `cartos-host --app /path/to/weread.cart` |
| 首次启动 | 启动配置的 Launcher，展示应用目录 | 由宿主将指定路径映射到应用 ID，直接启动该应用。无需安装或加载 Launcher |
| 应用切换 | 同一进程内先卸载旧应用，再启动新应用。系统服务继续运行 | 仅运行指定应用。请求切换到其他应用时返回 `CART_ERR_DENIED` |
| 正常退出 | 普通应用退出或用户按 Home 时重新启动选定桌面，宿主继续运行 | 应用退出后清理服务并以成功状态结束进程 |
| 依赖预检失败 | 保留正在运行的应用并显示原因。冷启动无前台时尝试内置桌面 | 报告不兼容项并以非零状态退出 |
| 卸载后加载失败或应用故障 | 回到内置桌面。内置桌面也失败时停止重试，由宿主显示恢复界面 | 报告失败原因，清理后以非零状态退出，不尝试回到桌面 |
| 关闭宿主窗口 | 结束整个宿主进程，不触发回桌面 | 等同于用户退出应用，正常结束进程 |

两种模式在结束进程前都要停止接收新工作，卸载前台应用，停止后台服务并等待相关 Worker 退出，再销毁宿主和平台资源。`CART_SCOPE_SYSTEM` 只跨越同一宿主内的应用切换，不能跨进程退出存活。

**单应用模式可直接打包发行。** 例如，macOS 的 `WeRead.app` 将原生宿主放入 `Contents/MacOS/`，将 `weread.cart`、字体等资源放入 `Contents/Resources/`，双击时按单应用模式启动。Linux 可将同一份卡带与本机编译的 `cartos-host` 一起分发。

**两段式安全停机与模式退出策略（v0.3 已在接口层落地）**：[`core/include/cart_host.h`](../core/include/cart_host.h) 通过 `cart_host_mode_t`（`LAUNCHER` / `SINGLE_APP`）、`home_app_id` 与 `fallback_app_id` 分离，以及 `cart_pump_result_t.stop_reason`（`cart_stop_reason_t`），让宿主明确区分正常退出（`CART_STOP_APP_EXITED`）、预检失败、加载失败、运行故障和兜底失败。进程退出时遵循两段式停机：`cart_host_shutdown(host)` 先卸载前台卡带并拦截新工作 → 产品宿主停止并 join 所有 L2 后台 Worker 线程 → `cart_host_destroy(host)` 释放 `CART_SCOPE_SYSTEM` 句柄与内核内存，彻底杜绝多线程停机 UAF。上述策略属于宿主接口，卡带侧继续使用同一 ABI。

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

### 6.3 `reader` (v1) — 可选阅读服务（参考实现为 `ibreader`）

- **作用域**：文档会话 `DocHandle` 与页面 `SurfaceHandle` 均为 `CART_SCOPE_APP`。
- **异步操作（`call_async`）**：`OPEN_BOOK(source_desc)`、`LOAD_CHAPTER(doc, ch_idx)`、`RENDER_PAGE(doc, loc, render_opts)`、`PREFETCH_NEXT(doc)`、`GET_TOC_RANGE(doc, offset, count)`（大目录返回 `CART_TYPE_BLOB` 供 `blob_read()` 读取）。
- **同步操作（`call_sync`）**：`SET_LAYOUT_STYLE(doc, ...)`、`GET_PROGRESS(doc)`、`RESOLVE_OFFSET(doc, ...)`。
- **所有权安全的零拷贝渲染链路**：
  1. `mod_ibreader` 后台 Worker 渲染出像素缓冲与 `cart_surface_desc_t`，**不调用 `cart_handle_create`**；
  2. Worker 将 `{ CART_TYPE_SURFACE, surface_ptr, surface_dtor, pool_ctx }` 作为 `cart_async_resource_t` 传入 `cart_complete_async(host, app_gen, req_id, CART_OK, meta, meta_len, &res)`；
  3. 宿主主循环核对 `app_gen` 后原子创建 `CART_SCOPE_APP` 句柄并在 `CART_EV_ASYNC_DONE.handle` 交付卡带（若已切卡带则自动调用 `surface_dtor` 恰好一次，绝不记到新卡带名下）；
  4. 卡带发 `SET_PROP(canvas, PROP_SURFACE, ev.handle)` 零拷贝上屏，翻页后 `handle_drop(old_surface)` 归还旧页显存。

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
2. **大数据流与加解密留宿主管线**：卡带决定请求参数、版本、缓存键、密钥与重试策略。HTTP 服务将响应流式写入宿主临时文件或句柄，通用 `crypto.v1`（AES-128-CBC / ZipCrypto / SHA-256）与 `archive.v1`（DEFLATE / TAR / ZIP）按句柄在宿主侧完成流式解密与解包，绝不将 2–4 MiB 章节压缩包复制进 VM 软解释器。流式 XHTML 清洗等纯文本状态机在 VM 内按 4–8 KiB 块消费并切片执行。
3. 把 `rd_source_weread` 中的书源映射和补章决策留给 APP。宿主的通用内容源适配器接受文件或 Blob 句柄，阅读引擎负责排版并返回页面 Surface。切换时依照 §4.3 回收未交付结果。
4. 对照当前原生实现验证登录、在线书架、离线阅读和进度同步，分别实测 `ram_bytes`（可写数据+栈+堆）与 `image_bytes`（代码与只读段）及单拍耗时，避免把整章 4 MiB 响应误算入 128–256 KiB 沙箱。

迁移是否完成，以[方案 C 的验收标准](#方案-c-的验收标准)中固定固件、只替换卡带的测试为准。

---

## 7. 执行载体与 Tiny VM 演进设计

### 7.1 为什么选择极小 RV32IM 解释器（参考 `Free-Ink/dessen` 思路）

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
> 3. 控制面每次点击/状态迁移仅执行数千条指令，在 240 MHz MCU 上解释耗时 `< 0.2 ms`，对交互完全无感。

### 7.2 开发体验与长期扩展性

- **近脚本级热重载**：单个 C11 卡带编成 RV32IM `.cart` 通常 `< 0.5 s`；开发期通过 PC 监听源码变更自动增量编译，并经 USB/Wi-Fi 热推到设备触发 `cart_host_request_switch` 重载当前卡带。
- **无头确定性录制回放**：卡带与宿主只经 `cart_event_t` 与二进制 UI Patch 通信，原生宿主可在无窗口模式下录制输入序列并断言每步 UI 状态与服务调用，实现毫秒级 CI 回归。
- **可插拔 Runner**：内核只认 `cart_runner_t`；若未来希望支持脚本卡带，只需新增一个 `berry_runner` / `lua_runner` 适配相同的 `cart_guest_ops_t` 即可。

---

## 8. 仓库拓扑、代码边界与分阶段路线图

### 8.1 仓库演进策略

1. **孵化期（Phase 0 ~ Phase 1）：`PseudoPower/cartos` 单仓推进**
   - 将 `core/`、`runtime/`、`abi/`、`sdk/`、`modules/`、`profiles/`、`ports/`、`hosts/` 和 `apps/` 放在同一仓库内协同迭代。核心公开接口位于 `core/include/cart_host.h`。
   - `inkbook`、`ibreader`、`libweread` 保持外部只读依赖，严禁拷贝源码进本仓。
2. **编译依赖边界**（通过构建目标与 CI 验证）
   - `core/` 仅依赖标准 C11 与公开接口。单独构建内核时不链接具体 Runner、Loader、UI、平台 SDK 或业务库。
   - `modules/` 使用注入的平台接口。具体系统和硬件依赖留在 `ports/`，产品装配与策略留在 `hosts/` 或产品固件中。
   - `apps/` 下的系统 APP 和业务 APP 可以链接面向 Guest 的私有库。它们及其传递依赖都只能通过 `abi/` 和 `sdk/` 客户端访问宿主。不得直接链接宿主原生库，也不得引用内核、执行器、原生模块、LVGL、平台或驱动的私有头文件。
3. **拆仓触发条件**
   - **独立 VM 仓（如 `PseudoPower/cartvm`）**：进入 Phase 1 实现极小 RV32IM 解释器时独立建仓，作为通用沙箱组件引入 `runtime/runners/rv32vm/`。
   - **独立应用仓（如 `PseudoPower/cartos-apps`）**：待 `abi/` 冻结至 `v1.0` 且真机稳定运行 SD 卡 `.cart` 后，通过 `git subtree split` 将 `apps/` 拆出并面向社区卡带开发开放。

### 8.2 分阶段实施路线与验收标准

#### Phase 0：微内核宿主 + 最小 ABI 闭环（Native Runner + 可控 Mock Runner）

> 详细分里程碑实施图纸（**Phase 0a 无头内核 → Phase 0b 桌面闭环 → Phase 0c `470` 真机闭环**）、内部数据结构、锁纪律与全部测试用例清单见 [Phase 0 实施计划](phase0-plan.md)。

**交付内容**：
- 在 `core/` 实现内核、代际句柄表、异步完成预留表、事件队列和生命周期状态机。在 `runtime/` 提供 `native_runner`、可中断 `mock_runner` 和静态应用加载器。配套离线单元测试（含 ASan/UBSan）。
- 定义 `abi/` 首版契约（`ui.tree.v1`、`audio.v1`、`reader.v1`）及二进制编解码辅助库。
- 定义 Profile 预设和静态应用 Manifest，建立扫描、启动和绑定共用的依赖检查规则。未实现的服务用测试替身覆盖兼容性场景，产品只能注册已就绪的实现。
- 实现 `modules/ui_lvgl`、`modules/mod_audio`、`modules/mod_ibreader` 和 `ports/posix_sdl`。补齐宿主退出与故障策略，在 macOS 和 Linux 构建支持两种运行模式的原生入口。
- 编写最小闭环 Demo 卡带：`launcher` + `inkbook_reader` + `music`。
- 接入首个真机板卡 `ports/esp32_470`，跑通同一套 Native 闭环。

**Phase 0 必过回归验收清单（纳入 R1 评审全部 6 项用例）**：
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

**交付内容**：
- 独立起仓实现极小 RV32IM 解释器（访存越界检查、指令 Gas + `deadline_us` 双预算、`ecall` 路由与 `yield` 挂起），接入 `runtime/runners/rv32vm/`。
- 建立 RV32IM `.cart` 构建链（C11 -> `.cart` 镜像，含镜像头、Manifest、段信息和 CRC32），将 Phase 0 的 `launcher`、`inkbook_reader`、`music` **零业务改动**编为 `.cart`（其中 `launcher.cart` 可内嵌 Flash XIP 以保障零 I/O 回落）。
- 用可选的 `modules/mod_weread` 运行过渡版 `apps/weread`，清单显式要求 `weread.v1`。验证 `weread.cart` 与 `inkbook.cart` 共享阅读服务。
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
- 补齐 `http.v1`、`fs.v1`、`kv.v1`、`timer.v1`、`archive.v1` 与通用阅读内容源接口，按 §6.4 迁移 `libweread` 的私有逻辑。保留 `sensor.v1` 等可选扩展，验证后冻结 ABI `v1.0`。
- 拓展第二个非墨水屏参考端口（如 OLED/LCD 或树莓派终端）以及 Linux 侧可选 `.so` 模块加载器。
- 将 `apps/` 拆分为独立 `cartos-apps` 仓库并发布卡带 SDK 文档。

#### 方案 C 的验收标准

- [ ] 构建不含 `mod_weread` 或原生 `libweread` 的 Reader 固件。检查链接产物与注册表，确认宿主没有 `weread.v1`。卡带的必需服务全部由通用模块提供。
- [ ] 固定同一份 ESP32 固件，使用模拟服务改变协议路径或字段。先确认旧卡带无法适配，再只替换 `weread.cart`，验证登录、书架、下载、离线重开和进度同步恢复。前后固件镜像校验值必须一致。
- [ ] 使用大于沙箱容量的章节验证流式传递。记录 VM 峰值内存、宿主缓冲和单拍耗时，确保不超出清单及宿主预算。

---

## 9. 待收敛开放问题

在进入 Phase 0 编码前，以下 4 项实现细节需结合联调进一步拍板：

1. **`CART_EV_APP_PAUSE` 持久化写入策略**：`pause_wall_timeout_ms` 初定 `30 ms`、`pause_budget_insns` 初定 `20,000` 条指令；`kv.v1` 在切卡带路径应先写入宿主内存缓冲并由后台低优先级任务异步刷盘（NVS / SD），避免同步 Flash 擦写击穿 30 ms 上限。
2. **二进制 IDL 代码生成器选型**：`abi/*.api` 倾向手写极简 Python 代码生成器（参考 `Free-Ink/dessen`，零外部工具依赖、生成纯 C11 结构体与打包函数），待在 Phase 0 首份 `ui_tree.api` 落地时定稿。
3. **字体资源归属**：UI 字体与阅读正文字体均占用大量 Flash/PSRAM，建议由宿主维护统一的 `CART_SCOPE_SYSTEM` 字体管理器，按字体 ID 供 UI 后端与领域引擎共享，避免双份加载。
4. **`.cart` 镜像编码与校验**仍需确定文件头（魔数 `CART`）、Manifest 与各段的偏移、长度、编码和 CRC32 覆盖范围。打包器与加载器应核对内存声明和实际段布局，拒绝相互矛盾的镜像。
