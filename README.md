# CartOS

**CartOS 是面向嵌入式设备的应用运行平台。** 它可以嵌入产品固件，也可以随 macOS 或 Linux 原生程序运行。应用通过统一的二进制接口（ABI）调用宿主提供的 UI、排版和音频等服务。只要执行器、服务和资源满足要求，同一份 `.cart` 卡带就能在不同宿主上运行。

**当前处于 Phase 0。** CartOS Core（M1）、ABI 与 Native Runner（M2）、桌面宿主（M3）以及桌面卡带混用（A0）已实现。macOS 和 Linux 上的 `cartos-host` 可在内置原生应用和 RV32IMC 卡带之间切换。示例包括桌面、阅读器、音乐，以及只从文件加载的游戏《星砂》和秒表。见 [A0 实施与验收](docs/a0-plan.md) 和 [卡带 SDK](sdk/cart/README.md)。

M5Stack Cardputer ADV 上的音乐播放器已能在真机运行，其他 ESP32 设备的移植仍在规划中。详见[架构设计](docs/design.md)、[Phase 0 实施计划](docs/phase0-plan.md)和 [M4 与双线合流实施计划](docs/m4-plan.md)。

## 在电脑上试用

需要 CMake 3.18、Python 3、C 编译器和 SDL2（`brew install sdl2` 或 `apt install libsdl2-dev`）。首次配置会下载固定版本的 LVGL（约 100 MB）、`ibreader` 和 `cartvm`。

```sh
cmake -S . -B build-desktop -DCMAKE_BUILD_TYPE=Release
cmake --build build-desktop -j
./build-desktop/hosts/desktop/cartos-host --launcher --library <目录>
```

`<目录>` 里放一本 `.epub` 或 `.ikb`，再放些 MP3 或 PCM 编码的 WAV，可以分文件夹，桌面上的三个入口就都能用。鼠标代替触摸，方向键翻页，Esc 返回，M 呼出菜单，Home 或 H 回桌面。加上 `--keys <文件>` 时有无名 4.7 的按键，可以在设置里改：左、下、右方向键是屏幕下方的三个键，`-` 和 `=` 是音量键，H 是 BOOT。`cartos-host --help` 列出其余选项。EPUB 第一次打开时转换成 `.ikb`，存在 `<目录>/.cartos/books`，原书不变。每本书读到哪里记在 `<目录>/cartos/user`，下次打开接着读。

### 微信读书

需要本机有 `libweread` 的源码（不公开，构建时不会自动下载），系统里要有 curl 和 zlib：

```sh
cmake -S . -B build-desktop -DCARTOS_WEREAD_DIR=<libweread 目录>
cmake --build build-desktop -j
./build-desktop/hosts/desktop/cartos-host --launcher --library <目录> --weread pretend
```

`--weread pretend` 用内存里虚构的账号和几本书，不联网，二维码过几秒自己“扫好”。`--weread <文件>` 连真实的微信读书，用微信扫码登录，登录凭据存在这个文件里，不要提交或分享它。书按章下载到 `<目录>/cartos/weread`，下载过的离线也能看。别人划过的句子下面有细点线，点一下看想法和回复。只读取，不发布想法，也不上传进度。

### 口袋播放器

`cartos-host --player --library <音乐目录>` 按 Cardputer ADV 的条件运行：240 × 135 屏幕、只用按键、点阵字体和小内存配置。屏幕底部的五个按钮对应数字键 `3` 到 `7`，作用随页面变化。方向键移动，回车确认，Esc 返回，Tab 播放或暂停，`-` 和 `=` 调音量，H 回桌面。窗口里亮度和自动关屏只显示数值，特效是灰度的。一首放完自动接下一首，损坏的文件会跳过。

真机固件在 [`hosts/cardputer_adv`](hosts/cardputer_adv)，用 ESP-IDF 6.1 编译和烧录：

```sh
cd hosts/cardputer_adv
idf.py build flash
```

烧录会覆盖原厂固件。想保留的话，先备份，以后可以原样写回：

```sh
esptool --chip esp32s3 read-flash 0 0x800000 factory.bin
esptool --chip esp32s3 write-flash 0 factory.bin
```

microSD 卡用 exFAT 或 FAT32 格式，分区方案为主引导记录（MBR）。歌放在 `music` 或 `mp3` 文件夹，两者都没有时读整张卡。

要装更多应用，把 `.cart` 文件放进卡上的 `apps` 文件夹，重新开机后就会出现在桌面上，最多 16 个。可以先试 `build-desktop/carts/stopwatch.cart`（编译 `.cart` 需要 RV32 编译器，见 [卡带 SDK](sdk/cart/README.md)）。《星砂》和阅读器需要的内存超过这台设备，点开会说明原因。

英文书可以在生词上方显示中文释义，也可以长按单词查词典。查过的词会自动标为“不认识”，以后总是带释义，在弹窗里点一下可以撤销；像 `in spite of` 这样的词组也能查、能标。标记存在卡上的 `cartos/user/en.ikw`。先用 [InkBook](https://github.com/PseudoPower/inkbook) 的 `ecdict2ikd` 做一个字典，放进卡上的 `cartos/dict` 文件夹。

真机按键：

| 按键 | 作用 |
|---|---|
| `3` 到 `7` | 屏幕底部对应的按钮。播放页依次是列表、上一首、播放或暂停、下一首、切换特效 |
| `;` `.` `,` `/` | 上、下、左、右。播放页左右跳 10 秒 |
| 回车、`` ` `` 或退格 | 确认、返回 |
| 空格或 Tab，`[`，`]` | 播放或暂停，上一首，下一首 |
| `-` `=` | 音量。按住 `Fn` 时调亮度 |
| `G0` | 关屏、亮屏 |
| `h` | 回桌面 |

关屏后音乐照放，音量、播放或暂停、上一首、下一首直接生效，不点亮屏幕。不在音乐应用里时，上一首和下一首只点亮屏幕。其他键只点亮屏幕。自动关屏时间在“设置”里改，所有设置断电后保留。

### 编译和试玩卡带

桌面默认开启 VM。有 RV32 裸机 GCC 时，上面的构建还会在 `build-desktop/carts/` 生成 `launcher.cart`、`inkbook_reader.cart`、`music.cart` 和 `starsand.cart`。Ubuntu 可以安装 `gcc-riscv64-unknown-elf`，也可以使用 ESP-IDF 的 `riscv32-esp-elf-gcc`。CMake 自动查找工具链，`CARTOS_RISCV_CC` 可指定路径或设为 `OFF`。缺少交叉编译器时仍可运行已有卡带。

```sh
host=./build-desktop/hosts/desktop/cartos-host
"$host" --launcher --library build-desktop/tests/desktop/library --carts build-desktop/carts
"$host" --app build-desktop/carts/starsand.cart --size 480x800 --format i1
"$host" inspect build-desktop/carts/music.cart
"$host" check starsand --carts build-desktop/carts
```

测试构建自带上面的图书和 WAV 样本。`--carts` 按文件名字节序扫描最多 64 个普通卡带文件，内置应用优先。直接传文件路径会单独加载该文件，可以用来调试同名卡带。`inspect` 显示清单，`check` 还会核对服务和内存要求。

**《星砂》** 中每组三颗砂粒落地后会各自下沉。上下左右四颗及以上同纹砂粒相连时一起消除，连续消除有额外得分。方向键或 WASD 移动、旋转和软降，空格或回车落底，M 暂停、继续或重开，Esc 退出。打开音乐点播放，按 H 回桌面再进入《星砂》，可以边听边玩。

## CartOS Core、系统 APP 与固件

**CartOS Core（`cart_host`）是宿主调用的纯 C11 应用运行核心。** 它借鉴微内核的设计思路，把事件调度、资源管理等通用机制与具体服务分开。底层 OS 和板级支持包负责线程调度、物理内存分配与设备驱动。每个宿主实例同时最多运行一个前台应用，音频等服务可以跨应用继续工作。

为什么应用卸载后音乐还能播放？参见[架构定位与系统对比](docs/positioning.md)，了解 CartOS 与 Linux、seL4、Android 和 CrossPoint Reader 的分工差异。

| 组成 | 负责什么 |
|---|---|
| CartOS Core | 调度事件，管理前台应用、执行预算、服务注册、异步请求与资源回收。可在无屏、无板卡、无真实 VM 的环境中独立测试 |
| 执行器与服务 | 执行器运行应用。原生服务提供控件树、排版、音频、存储等能力。位图留在宿主内存，应用只传句柄 |
| 系统 APP | Launcher 展示应用列表与最近阅读，Settings 展示设置页。两者与业务应用共用 ABI、前台槽和卸载规则 |
| 产品宿主 | ESP32 固件或桌面原生程序。选择适配器、服务、首个应用和恢复策略，驱动主循环，承载全局系统 UI |
| 板级支持包（BSP） | 在设备上提供屏幕、触摸、按键、供电等硬件操作。固件决定何时休眠、如何升级和恢复 |

**桌面是可替换的 Launcher APP。** 阅读器通过依赖检查后，宿主才卸载 Launcher 并回收它的资源。音频播放、全局音量键、低电量提示等由宿主与系统服务继续处理。整机模式下，普通应用退出后返回桌面。外部桌面失效时可回到内置 Launcher，内置版本也失败时由宿主显示原生恢复界面。

## 系统服务与 APP 私有库

| 代码放在哪里 | 由谁交付 | 例子 |
|---|---|---|
| 标准系统服务 | 平台定义接口，宿主按产品配置提供 | 控件树、文件、键值存储、定时器 |
| 可选原生服务 | 产品选择实现，多个应用共享 | `ibreader` 提供 `reader.v1`，音频引擎提供 `audio.v1` |
| APP 私有库 | 应用维护，随卡带构建和更新 | WeRead 的协议、书架、登录、同步与冲突处理逻辑 |

**WeRead 的长期目标是协议更新只替换 `weread.cart`，无需升级固件。** [方案 C](docs/design.md#64-weread-与-libweread-的方案-c) 将 `libweread` 的协议和业务逻辑编入卡带，宿主通过通用服务完成 HTTP、流式存储、解包和排版。只要现有 ABI 和服务能满足新协议，这些服务和固件都保持不变。早期可选的 `mod_weread` 仍把协议编入宿主，仅用于过渡。

## Profile、Manifest 与运行时依赖

**Profile 决定产品默认编入哪些服务，Manifest 声明应用需要哪些能力。** 参考配置包括 Minimal、Standard、Reader、Audio 和 Desktop。产品可以裁剪模块，应用兼容性以宿主实际注册并允许该应用使用的服务为准。

1. 扫描或安装时，宿主读取 Manifest，检查应用 ABI、执行架构、内存预算和必需服务的版本。
2. 每次启动前重新检查。例如，设备没有 `ibreader`，但另一个引擎提供兼容的 `reader.v1`，WeRead 仍可启动。若没有任何实现，Launcher 提示缺少 `reader.v1`，当前应用继续运行。
3. 运行时通过 `svc_bind()` 绑定服务。缺少可选的前光服务只会隐藏前光控制。设备暂时离线时，已缓存的书仍可阅读。

详见[产品配置](docs/design.md#35-profile-产品配置)、[Manifest 示例与检查规则](docs/design.md#36-manifest-与运行时依赖检查)。

## 同一个平台，两种交付方式

| 目标 | 宿主如何运行 | 规划产物 |
|---|---|---|
| ESP32-S31（Metalio `470`）、ESP32-S3（`397`） | 产品固件用 ESP-IDF 启动硬件，接入 BSP，装配 CartOS 和内置应用 | 可烧录的固件镜像 |
| macOS / Linux（含树莓派） | 宿主直接运行在本机，通过 POSIX 和 SDL2 接入文件系统、窗口与输入，无需 ESP-IDF 或 ESP32 模拟器 | `cartos-host`，macOS 可封装为 `.app` |

宿主按操作系统和 CPU 分别编译。桌面已经支持[混用原生与 VM 应用](docs/design.md#73-原生与-vm-应用混用)，满足相同 ABI 和服务要求的平台可以运行同一份 `.cart` 字节码。

### macOS / Linux 原生运行模式

| 模式 | 命令 | 启动和退出 |
|---|---|---|
| 整机模式 | `cartos-host --launcher` | 启动桌面，在同一进程中切换卡带。普通应用退出或故障时回到桌面，关闭宿主窗口时结束进程 |
| 单应用模式 | `cartos-host --app inkbook_reader` 或 `cartos-host --app ./starsand.cart` | 直接启动指定应用，跳过 Launcher。应用退出或窗口关闭时结束进程，加载失败或应用故障时报告错误并退出 |

在 macOS 上，可以把单应用模式的宿主、卡带和资源打包为 `WeRead.app`。两种模式共用 CartOS Core 与应用 ABI。详见[原生宿主的启动与退出](docs/design.md#54-macos-与-linux-原生宿主)。

## 首个参考产品与 PseudoPower 生态

墨水屏阅读器是首个参考产品。产品固件负责集成 CartOS，Core 不依赖具体固件仓库。阅读引擎和应用私有库分别由宿主与应用引入。

| 仓库 | 在参考产品中的角色 |
|---|---|
| [`PseudoPower/eink-firmware`](https://github.com/PseudoPower/eink-firmware) | 现有产品基线与 BSP 参考，未来由其产品入口装配 CartOS，保留板级初始化、分区、OTA 与电源策略 |
| [`PseudoPower/inkbook`](https://github.com/PseudoPower/inkbook) | 以只读依赖提供 `.ikb` / `.ikc` 容器与 `libikb` |
| [`PseudoPower/ibreader`](https://github.com/PseudoPower/ibreader) | 通过 `mod_ibreader` 提供排版与软光栅服务（`reader.v1`） |
| [`PseudoPower/libweread`](https://github.com/PseudoPower/libweread) | WeRead 的私有依赖。过渡期由 `mod_weread` 封装，长期由卡带携带协议与同步逻辑 |
| [`PseudoPower/weread-app`](https://github.com/PseudoPower/weread-app) | 维护微信读书客户端和书源适配，作为卡带迁移的功能对照 |

**双线并行期按三层推进，先在阶段 B 止血。** `inkbook`、`ibreader`、`libweread` 与 `eink-firmware/components/eink_bsp` 作为共享核心层单向演进，两边同步受益；`eink-firmware` 通过同仓编译期双入口（`LEGACY` 与 `CARTOS` 共用 `eink_bsp` 与解耦后的 `sysmgmt`）合流，先以过渡模块 `mod_weread` 配合 `weread.cart` 追平现网并冻结旧 UI 壳层，再推进到 Phase 2 的方案 C。详细排期与解耦边界见 [M4 与双线合流实施计划](docs/m4-plan.md)。

## 规划目录

```text
cartos/
├── docs/           # 架构、评审与 Phase 0 实施计划
├── core/           # 纯 C11 应用运行核心（含 include/cart_host.h），独立构建为 libcartos.a
├── runtime/        # 执行器（native / rv32vm / mock）与两段式加载器
├── abi/            # 应用契约、IDL 与生成代码
├── sdk/            # 应用开发工具、Guest 协同协程与共享客户端组件
├── modules/        # 标准服务、可选原生服务与过渡模块
├── profiles/       # 产品的默认服务组合与构建配置
├── ports/          # ESP32 板级适配、POSIX / SDL2 平台适配
├── hosts/          # ESP32 参考入口与 macOS / Linux 原生程序入口
└── apps/           # Launcher、Settings、阅读器、音乐等参考应用
```

各目录的依赖规则与验收目标见[分阶段路线图](docs/design.md#8-仓库拓扑代码边界与分阶段路线图)。

## 许可证

本仓库以 [MIT 许可证](LICENSE) 发布。`modules/ui_lvgl/font` 中的像素字体除外，它们沿用各自的许可证，见 [LICENSES](modules/ui_lvgl/font/LICENSES)。
