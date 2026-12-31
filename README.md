# CartOS

CartOS 采用卡带式应用模型，让同一套应用可以运行在 ESP32、macOS 和 Linux 上。开发者可以把它嵌入产品固件，或用同一套源码构建桌面原生程序。应用通过统一的 ABI 调用宿主提供的排版、音频和 UI 等原生服务。

**当前处于 Phase 0 设计阶段。** 仓库已有[架构设计](docs/design.md)和[宿主接口草案](runtime/include/cart_host.h)。下文的构建产物、命令和目录是设计目标，尚无可运行的宿主或卡带。

## 内核、系统 APP 与固件

**CartOS 是面向嵌入式设备的应用运行平台，CartOS Core 是其中的纯 C11 微内核。** 平台还提供执行器、加载器、服务模块、应用 ABI 和 SDK。底层任务调度和设备驱动由 ESP-IDF / FreeRTOS、macOS 或 Linux 提供。

| 组成 | 负责什么 |
|---|---|
| 内核 `cart_host` | 调度事件，管理前台应用、执行预算、服务注册、异步请求与资源回收。可在无屏、无板卡、无真实 VM 的环境中独立测试 |
| 执行器与服务 | 执行器运行应用。原生服务提供控件树、排版、音频、存储等能力。位图留在宿主内存，应用只传句柄 |
| 系统 APP | Launcher 展示应用列表与最近阅读，Settings 展示设置页。两者与业务应用共用 ABI、前台槽和卸载规则 |
| 产品宿主 | ESP32 固件或桌面原生程序。选择适配器、服务、首个应用和恢复策略，驱动主循环，承载全局系统 UI |
| 板级支持包（BSP） | 在设备上提供屏幕、触摸、按键、供电等硬件操作。固件决定何时休眠、如何升级和恢复 |

**桌面是可替换的 Launcher APP。** 打开阅读器时，宿主卸载 Launcher 并回收它的资源。音频播放、全局音量键、低电量提示等由宿主与系统服务继续处理。整机模式下，普通应用退出后返回桌面。外部桌面失效时可回到内置 Launcher，内置版本也失败时由宿主显示原生恢复界面。

## 同一个平台，两种交付方式

| 目标 | 宿主如何运行 | 规划产物 |
|---|---|---|
| ESP32-S31（Metalio `470`）、ESP32-S3（`397`） | 产品固件用 ESP-IDF 启动硬件，接入 BSP，装配 CartOS 和内置应用 | 可烧录的固件镜像 |
| macOS / Linux（含树莓派） | 宿主直接运行在本机，通过 POSIX 和 SDL2 接入文件系统、窗口与输入，无需 ESP-IDF 或 ESP32 模拟器 | `cartos-host`，macOS 可封装为 `.app` |

宿主按操作系统和 CPU 分别编译。Phase 0 先把原生 C 应用链接进各自宿主。Phase 1 引入 RV32IM 执行器后，满足相同 ABI 和服务要求的平台可以运行同一份 `.cart` 字节码。

### macOS / Linux 原生运行模式

| 模式 | 规划命令 | 启动和退出 |
|---|---|---|
| 整机模式 | `cartos-host --launcher` | 启动桌面，在同一进程中切换卡带。普通应用退出或故障时回到桌面，关闭宿主窗口时结束进程 |
| 单应用模式 | `cartos-host --app /path/to/weread.cart` | 直接启动指定应用，跳过 Launcher。应用退出或窗口关闭时结束进程，加载失败或应用故障时报告错误并退出 |

在 macOS 上，可以把单应用模式的宿主、卡带和资源打包为 `WeRead.app`。两种模式共用内核与应用 ABI。详见[原生宿主的启动与退出](docs/design.md#54-macos-与-linux-原生宿主)。

## 首个参考产品与 PseudoPower 生态

墨水屏阅读器是首个参考产品。产品固件负责集成 CartOS，内核不依赖具体固件仓库。阅读相关库由对应服务按需引入。

| 仓库 | 在参考产品中的角色 |
|---|---|
| [`PseudoPower/eink-firmware`](https://github.com/PseudoPower/eink-firmware) | 现有产品基线与 BSP 参考，未来由其产品入口装配 CartOS，保留板级初始化、分区、OTA 与电源策略 |
| [`PseudoPower/inkbook`](https://github.com/PseudoPower/inkbook) | 以只读依赖提供 `.ikb` / `.ikc` 容器与 `libikb` |
| [`PseudoPower/ibreader`](https://github.com/PseudoPower/ibreader) | 通过 `mod_ibreader` 提供排版与软光栅服务（`reader.v1`） |
| [`PseudoPower/libweread`](https://github.com/PseudoPower/libweread) | 通过 `mod_weread` 提供微信读书协议、缓存与同步（`weread.v1`） |
| [`PseudoPower/weread-app`](https://github.com/PseudoPower/weread-app) | 现有客户端与书源实现，作为功能对照 |

## 规划目录

```text
cartos/
├── docs/           # 架构、评审与阶段验收
├── core/           # 纯 C11 内核，独立构建为 libcartos.a
├── runtime/        # 当前接口草案 include/cart_host.h，规划包含执行器与加载器
├── abi/            # 应用契约、IDL 与生成代码
├── sdk/            # 应用开发工具与共享客户端组件
├── modules/        # UI、阅读、音频等可选原生服务
├── ports/          # ESP32 板级适配、POSIX / SDL2 平台适配
├── hosts/          # ESP32 参考入口与 macOS / Linux 原生程序入口
└── apps/           # Launcher、Settings、阅读器、音乐等参考应用
```

各目录的依赖规则与验收目标见[分阶段路线图](docs/design.md#8-仓库拓扑代码边界与分阶段路线图)。
