# CartOS 在操作系统和应用之间做什么

在桌面宿主里打开音乐，点播放，按 Home 回到桌面，再打开阅读器。音乐应用已经卸载，耳机里却还在播放同一首歌。此时谁在工作？谁给它分配 CPU？音乐界面占用的内存又去了哪里？

**CartOS 是面向嵌入式设备的应用运行平台。** 它复用底层操作系统的线程、内存分配和设备访问能力，在这些能力之上管理应用的执行、资源和生命周期。应用通过统一的二进制接口（ABI）使用宿主服务。

从应用开发者的角度看，CartOS 承担了许多操作系统的职责。它规定应用如何启动、能调用哪些服务、退出时哪些资源会被收回。从产品开发者的角度看，它是一组可以链接进固件或桌面程序的库。

## 音乐应用卸载后，谁在播放

1. **产品宿主**接收 Home 键，向 CartOS 请求切换到 Launcher。产品决定哪个应用是桌面，以及桌面启动失败时怎样恢复。
2. **CartOS Core** 是应用运行核心。它先检查目标的 ABI、执行架构、内存要求与服务依赖。预检通过后，Core 才卸载旧应用，回收它的句柄并通知服务清理界面。如果目标缺少必需的服务，切换会在预检阶段停止，原应用仍在前台。
3. **宿主音频服务**持有播放状态和缓冲区。它使用独立的后台额度，切换前台不会撤销播放。桌面宿主可以安排工作线程继续送出音频，底层 OS 负责调度这些线程。

宿主通过 CartOS 决定**哪些工作可以跨应用存活**，底层 OS 决定**哪些线程此刻能用 CPU**。每个宿主实例同时最多运行一个前台应用，排版、音频和显示仍可并发工作。要在下次打开时恢复进度，应用需要在卸载前保存状态，或把进度交给持久化服务。

[桌面回放脚本](../tests/desktop/replay/tour.txt) 重现了这条路径。[音频测试](../tests/desktop/test_audio.c) 还会在播放期间切换前台 100 次，检查曲目、进度和音频连续性。

## 为什么还需要固件和底层 OS

固件是一种交付形式。按 [ESP32 集成方案](design.md#33-esp32-固件与板级适配)，一份镜像可以同时包含 FreeRTOS、板级支持包（BSP）、产品入口、CartOS 和内置应用。产品入口决定任务编排、电源策略、升级与故障恢复，BSP 提供具体硬件操作。桌面上的宿主则是一个普通的 macOS 或 Linux 进程。

这种分工让 CartOS 可以复用两个环境已有的能力。比如，移植到新板卡时，产品可以沿用芯片厂商提供的调度器和分配器，接入自己的屏幕与音频驱动。移植到桌面时，开发者可以用本机线程、文件系统和窗口运行同一套应用，无需模拟整颗芯片。

| 问题 | 底层 OS、平台库与驱动 | CartOS 与宿主服务 |
|---|---|---|
| 调度 | 哪个任务在哪个核上运行？何时抢占或唤醒它？ | 下一次派发什么事件？当前卡带还能执行多久？ |
| 内存 | 哪块内存可分配？是否满足对齐、DMA 或片内存储要求？ | 哪个应用或服务承担这笔占用？额度够吗？何时可以释放？ |
| 显示 | 如何传输像素、驱动面板、选择刷新波形？ | 哪个应用能提交界面？可以显示哪张位图？希望快速刷新还是提高画质？ |

ESP-IDF 提供 [FreeRTOS 调度](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/freertos_idf.html)和[堆内存分配](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/mem_alloc.html)。Core 所需的底层接口只有内存分配与释放、单调时钟、锁和可选的唤醒操作。外设接口由宿主直接交给相应服务，见 [`cart_sys_hal_t`](../core/include/cart_host.h)。

### 调度的边界在执行器

[桌面主循环](../hosts/desktop/desk.c) 调用 `cart_host_pump()`，Core 选择事件并把指令预算和截止时间交给执行器。两种执行器对同一套应用 ABI 提供的保证不同。

- [Native Runner](../runtime/native/native_runner.c) 直接调用受信任的 C 函数。底层 OS 可以抢占这个线程，Core 却必须等回调返回才能继续派发事件。原生回调中的死循环可能使宿主主循环停滞。
- [RV32VM Runner](../runtime/runners/rv32vm/rv32vm_runner.c) 分段执行卡带指令，预算用尽时把控制权交还宿主，之后可以从原处继续。解释器限制 Guest 对内存的访问。进入同步原生服务后，宿主仍需保证服务及时返回。

### 为什么阅读器声明了 24 KiB 内存，还要申请 4 MiB

[阅读器清单](../apps/inkbook_reader/inkbook_reader.json) 声明了三项容易混淆的数字。

| 字段 | 声明值 | 含义 |
|---|---:|---|
| `ram_bytes` | 24 KiB | 以 VM 运行时，卡带可写区的大小，包括栈和数据 |
| `host_memory_min_bytes` | 1 MiB | 原生服务为该应用工作所需的最低额度 |
| `host_memory_preferred_bytes` | 4 MiB | 应用希望获得的服务额度，可用于预渲染等工作 |

应用可以只持有一个页面句柄，实际位图由排版服务创建，再交给 UI 服务读取。获批 4 MiB 表示允许使用的上限，服务按需分配，底层分配仍可能失败。

[资源账本](../core/src/cart_mem.c) 分别记录应用、系统共享资源和后台工作的占用。假如切回桌面时显示端仍在读上一页，旧应用的句柄会失效，但位图必须等到最后一个读取者释放引用才可归还。期间这笔占用仍算在旧应用名下，也会影响新应用可获批的额度。详见[宿主内存需求与授予](design.md#37-宿主内存需求与授予)。

### 驱动的边界在平台适配器

阅读器通过 `reader.v1` 请求排版，把页面句柄交给 `ui.tree.v1`，并在提交界面时给出刷新提示。UI 后端通过 [`cart_panel_t`](../modules/include/cart_panel.h) 输出像素。桌面端把结果送到 SDL2 窗口，规划中的墨水屏适配器则把提示转换为面板支持的刷新策略。应用无需知道屏幕接在哪条总线上。

## 和其他系统怎么比

要比较这五者，先确定谁直接控制硬件，再看谁定义应用可依赖的接口。Linux 和 seL4 适合比较内核职责，Android 和 CrossPoint Reader 则可以比较整套产品怎样组织应用。

| 比较对象 | 谁管理 CPU、内存与设备 | 应用和服务如何组织 |
|---|---|---|
| 传统宏内核系统，以 Linux 为例 | 内核调度线程、管理虚拟内存，多数驱动在内核态 | 用户进程通过系统调用访问资源，桌面与应用框架可独立选择 |
| 微内核系统，以 seL4 为例 | 特权内核提供线程调度、地址空间操作、访问控制和进程间通信（IPC）等机制 | 驱动、文件系统等服务可在彼此隔离的用户态组件中运行 |
| Android | Linux 内核提供调度、内存保护和驱动，硬件抽象层（HAL）衔接设备实现 | 框架和系统服务管理应用组件，应用默认有独立进程和用户身份 |
| CartOS | 宿主 OS 和平台适配器提供线程、分配器与设备访问 | 每个实例一个前台应用，多个原生服务可共享。内置应用与 VM 卡带共用应用 ABI |
| CrossPoint Reader | ESP32 固件使用 FreeRTOS 任务和板级接口 | 阅读流程由内置 Activity 组织，支持 SD 卡插件，部分构建可运行 Dessen 应用 |

### 与 Linux 和 seL4 的分界

Linux 将[调度](https://docs.kernel.org/scheduler/index.html)、[虚拟内存](https://docs.kernel.org/admin-guide/mm/concepts.html)和[设备模型](https://docs.kernel.org/driver-api/driver-model/overview.html)放在内核中。seL4 将许多服务移到用户态，内核仍直接决定[线程调度](https://docs.sel4.systems/Tutorials/threads.html)，并控制[硬件页表操作](https://docs.sel4.systems/Tutorials/mapping.html)。驱动可以在独立的保护域中工作。详见 [seL4 白皮书](https://www.sel4.systems/About/seL4-whitepaper.pdf)。

**CartOS 借鉴了微内核把核心机制与具体服务分开的思路。** `cart_host` 是宿主调用的 C11 库，服务注册只建立接口边界。原生应用、执行器和服务通常共享宿主地址空间，原生模块出错可能影响整个宿主。VM 的访存检查只覆盖解释执行的 Guest，不能把每个原生服务隔离成独立进程。因此本文称 `cart_host` 为**应用运行核心**，把“微内核”用于描述设计借鉴。

### 与 Android 最相似的部分

CartOS 与 Android 最接近的部分是应用框架、运行时和系统服务。下表按用途对应，两边的实现和隔离能力各有差异。

| 用途 | Android | CartOS |
|---|---|---|
| 声明应用需求 | APK、AndroidManifest.xml | `.cart`、Manifest 与服务版本检查 |
| 运行应用代码 | ART、原生代码 | CartVM、受信任的原生入口 |
| 管理生命周期 | 系统管理进程与 Activity 等组件 | Core 管理单个前台实例的加载、事件、退出与回收 |
| 调用系统服务 | 框架 API、Binder IPC | SDK、服务 ABI、宿主回调与异步完成事件 |

Android 的应用隔离依赖 Linux 进程、UID 和 SELinux 等机制，原生应用代码也受其约束。CartOS 的原生入口只对受信任的内置代码开放。独立分发的卡带由解释器约束，原生服务则属于宿主自身的信任范围。参见 [Android 架构](https://source.android.com/docs/core/architecture)、[Binder](https://source.android.com/docs/core/architecture/ipc/binder-overview) 和[应用沙箱](https://source.android.com/docs/security/app-sandbox)。

### 与 CrossPoint Reader 最相似的部分

CrossPoint Reader 是面向电子阅读器的产品固件。[ActivityManager](https://github.com/crosspoint-reader/crosspoint-reader/blob/develop/src/activities/ActivityManager.cpp) 负责首页、阅读、设置等流程。其 `develop` 分支的 [SD 卡插件文档](https://github.com/crosspoint-reader/crosspoint-reader/blob/develop/docs/sd-plugins.md) 区分了设备上的目录配置、浏览器端脚本和可执行应用。启用 Dessen 的构建还可以运行 `app.bin`，支持自定义桌面和内置桌面回退。[DessenAppActivity](https://raw.githubusercontent.com/crosspoint-reader/crosspoint-reader/develop/src/activities/plugins/DessenAppActivity.cpp) 对应用内存和执行指令数都有限制。

**如果去掉阅读功能，产品还能做什么？** CrossPoint 的内置导航和内容处理围绕阅读展开。CartOS 把阅读器做成调用 `reader.v1` 的应用。产品可以选择另一套兼容的排版引擎，也可以完全省去阅读服务，用同一个 Core 做一台音频播放器。

## 这条边界如何影响产品演进

判断一个功能放在哪里，可以看它应该随什么一起更新。

- **随应用更新**。书架交互、账号协议和同步规则属于应用。按 [WeRead 方案 C](design.md#64-weread-与-libweread-的方案-c) 的目标，已有服务足以支持新协议时，只需替换 `weread.cart`。
- **随平台或服务更新**。多个应用共享的排版引擎、音频播放和控件树由宿主提供。应用声明依赖的接口版本，产品决定装配哪些实现。
- **随设备更新**。换屏后的驱动时序、供电控制、休眠策略和固件回滚留在板级支持包与产品固件中。

这也限定了跨设备复用的条件。宿主可以按操作系统和 CPU 分别编译。要让同一份卡带在另一台设备上运行，目标宿主还须支持对应的指令集和 ABI，提供并允许使用必需服务，且有足够的内存额度。桌面用法见 [README](../README.md)，ESP32 真机移植见 [M4 计划](m4-plan.md)。
