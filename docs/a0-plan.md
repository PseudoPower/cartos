# A0 实施与验收 · 桌面卡带混用与《星砂》

A0 承接 [M3](m3-plan.md)，覆盖 [M4 的 S0](m4-plan.md)。桌面宿主支持原生应用与 RV32IMC 文件卡带混用，提供像素上传、定时器和方向键。交互样例是原创下落消除游戏 [《星砂》](../apps/starsand/)。ESP32 固件、MP3 解码、游戏专用服务和真机性能验证留给后续里程碑。

## 1. 评审结论

评审起点为 `cartos` 的 `c663a83`。本地 `cartvm` 为 `fa80abc`，其 `src/`、`include/` 和构建文件与 [固定版本](../cmake/CartosVm.cmake) `216d203` 一致。

| 优先级 | 原计划中的问题 | 实施决定与回归依据 |
|---|---|---|
| P0 | 文件加载器每次轮询只处理 16 KiB。首块读完后内核可能仅返回 `waiting_load`，桌面没有后台 I/O 线程来唤醒下一轮 | `desk_step` 遇到 `needs_more` 或 `waiting_load` 就继续轮询。`test_host` 用三块镜像分别验证成功退出和末块 CRC 失败 |
| P0 | 回放的虚拟时钟仅在 `wait` 等命令中前进。用它限制 VM 的执行时间会让死循环停住回放 | 内核和 VM 共用真实单调时钟。应用定时器、界面和模拟音频保留可注入时钟 |
| P0 | 原预算 192 KiB 只计入控件树与一帧。提交新帧时旧帧仍由控件持有，256 KiB 也容不下两帧的元数据 | 《星砂》声明 264 KiB 宿主额度，覆盖 128 KiB 控件树、两帧各至多 64 KiB、描述符和计时票据。`test_ui_lvgl` 验证保留、替换和退账 |
| P1 | 内核按键合并时覆盖旧事件。如果每次成功入队就重置计数，应用无法知道错过了几个周期 | `arg1` 表示从最近一次 `SET` 起的累计到期次数，饱和至 `INT32_MAX`。满队列时保留原截止时间和计数，重试不重复累加 |
| P1 | v1 镜像没有可选择原生执行器的架构字段。损坏的清单也没有可信 ID | 复用现有加载器的检查，文件恒为 RV32。损坏条目按文件名报错并跳过，不能抢占有效 ID。清单可读但服务缺失的应用仍列出原因 |
| P1 | 目录预检、控制台和运行时原先各自依赖内置表，单文件调试可能误启动同名原生应用 | 目录模式先内置后外部。单文件模式只安装文件加载器和 VM，按清单 ID 启动。`inspect_file` 和 `inspect_builtin` 用同一个音乐应用验证两条路径 |
| P1 | TSan 在 `test_audio` 中发现切歌与释放旧缓冲区并发访问宿主指针 | 工作线程在音频锁内同时取出缓冲区、票据和宿主，解锁后按原归属退账 |

原方案中的游戏样例调整为 `starsand.cart`，保留自绘、定时、键盘、触控、后台音频与 VM 运行的验收目标。样例采用三粒组合、独立重力、同纹连消和连锁计分。

## 2. 构建与运行

桌面构建需要 CMake 3.18 以上、Python 3、C11 编译器和 SDL2。首次配置会获取固定版本的 LVGL、ibreader 和 cartvm。已有源码树可分别通过 `CARTOS_LVGL_DIR`、`CARTOS_IBREADER_DIR` 和 `CARTOS_CARTVM_DIR` 指定。

```sh
cmake -S . -B build-desktop -DCMAKE_BUILD_TYPE=Release -DCARTOS_CHECK_FRAMES=ON
cmake --build build-desktop -j
host=./build-desktop/hosts/desktop/cartos-host
carts=build-desktop/carts
library=build-desktop/tests/desktop/library

"$host" --launcher --library "$library" --carts "$carts"
"$host" --app "$carts/starsand.cart" --size 480x800 --format i1
"$host" --app starsand --carts "$carts" --size 640x480
"$host" inspect "$carts/music.cart"
"$host" inspect music --carts "$carts"
"$host" check "$carts/starsand.cart"
```

- `CARTOS_RISCV_CC` 留空时，[构建脚本](../cmake/CartosCart.cmake) 在 PATH 和常用 ESP 工具目录查找 `riscv32-esp-elf-gcc` 或 `riscv64-unknown-elf-gcc`。显式指定路径可以覆盖探测。Ubuntu 使用 `gcc-riscv64-unknown-elf`。
- 找到工具链时，桌面构建在 `carts/` 生成 `launcher.cart`、`inkbook_reader.cart`、`music.cart`、`starsand.cart`。`CARTOS_RISCV_CC=OFF` 或未找到编译器时跳过卡带编译。`CARTOS_WITH_VM` 独立控制运行能力，桌面默认开启，无头默认关闭。
- 测试构建生成 `book.ikb` 和 30 秒 PCM WAV。用自己的资源时把 `--library` 指向对应目录。音乐点播放后按 H 返回桌面，打开《星砂》即可验证跨应用播放。
- `inspect` 读取镜像头、段表和清单，`check` 增加 ABI、架构、服务及预算检查。完整代码和数据 CRC 在启动时校验。预检失败退出码为 2，加载失败为 3，单应用执行故障为 4。

## 3. 模块与契约

### 3.1 应用目录与执行

[POSIX 端口](../ports/posix/cart_posix.c) 在指定目录中非递归扫描非隐藏、扩展名为 `.cart` 的普通文件，排除符号链接，按文件名字节序排序。一次最多接收 64 个候选文件，超出时报告溢出并停止，避免按文件系统遍历顺序截断。媒体目录与卡带目录各有独立根句柄。

[cart_source](../runtime/cart_loader/cart_source.h) 保存内置表和调用方提供的外部槽。扫描与启动共用 `cart_loader_read_manifest` 背后的镜像检查逻辑。读入的清单直接落入空槽，成功后才公开。内置 ID 优先，外部同名时先登记的文件优先。加载器只按 ID 查已注册位置，启动时重新校验。`catalog.v1` 先分页列出可见内置项，再列出外部项。内置清单按 XIP 检查，文件清单按复制加载检查。

[桌面宿主](../hosts/desktop/desk.c) 省略 `--carts` 时保留内置模式。传入含斜线或以 `.cart` 结尾的应用参数时，单独挂载指定文件所在目录并只登记该文件。单文件与 `--carts` 互斥。启用卡带时，RAM 和镜像上限分别为 256 KiB。`desk_foreground` 同时查询两种加载器的已加载槽。

单事件墙钟上限为 5 秒，累计执行时间上限默认为 100 毫秒。Sanitizer 构建放宽到 1000 毫秒。`desk_cfg_t.exec_timeout_ms` 可指定其他值。原生代码只能在返回时判定超时。VM 可在指令片之间被终止，解释器报告故障时宿主输出原因、PC 和地址。桌面模式回落原生 Launcher。

### 3.2 输入与像素上传

保留 `BACK/MENU/SELECT/PREV/NEXT` 的原有编号，追加 `UP/DOWN/LEFT/RIGHT` 为 6 至 9。方向键和 WASD 先交给 `Canvas` 或 `ListView` 翻页，未消费时发送给前台。PageUp、PageDown 仍翻页，空格和回车选择，Esc 返回，M 或 Tab 打开菜单，H 或 Home 回桌面。回放支持 `key up`、`key down`、`key left` 和 `key right`。

[ui.tree v1](../abi/include/cart_ui_v1.h) 的 `CART_UI_OP_SURFACE = 4` 使用小端编码。

| 部分 | 字段及校验 |
|---|---|
| 请求头 8 B | `width:u16 height:u16 stride:u16 fmt:u8 hint:u8`。宽高为正，步幅覆盖一行，像素格式为 I1、I4、L8、RGB565 或 RGBA8888，刷新提示不超过 FULL |
| 像素 | 严格为 `stride × height` 字节，含行尾填充，最多 256 KiB |
| 响应 4 B | `handle:u32`。缺少响应缓冲区返回 INVALID，空间不足在分配前返回 OVERFLOW |

[SDK](../sdk/ui_builder/include/cart_ui.h) 在调用方预留的 8 字节中写头。[共享上传实现](../modules/ui_surface/ui_surface.c) 从应用的 UI 额度预留票据，通过 HAL 分配并复制像素，返回应用作用域的不可变表面。LVGL 与无头后端共用此实现。提交给 Image 或 Canvas 后，控件持有独立引用，应用随即释放句柄。最后一个引用释放时归还内存和票据。分配失败、句柄表满和卸载都执行清理。

### 3.3 定时器

[线格式](../abi/include/cart_timer_v1.h) 和 [mod_timer](../modules/mod_timer/mod_timer.c) 落在现有 `timer` v1 服务内。标准预设服务数量保持不变，桌面完整与精简模式均提供计时服务。

| 操作 | 小端请求 | 语义 |
|---|---|---|
| SET = 1 | `id:u32 period_ms:u32 flags:u32` | ID 非零，周期 1 到 86,400,000 毫秒，标志 0 单次或 1 重复。相同 ID 重设，最多 8 个 |
| CANCEL = 2 | `id:u32` | 0 取消全部。重复取消成功。已入队事件仍可能送达 |
| NOW_MS = 3 | 空 | 返回 `u64` 单调毫秒数 |

主循环在派发后调用 `mod_timer_tick`，将最近期限并入等待时间。已投递事件返回 0，满队列最长 10 毫秒后重试，空闲返回 `UINT32_MAX`。错过多个周期时只投一次，下一次从当前时刻重新计时。`CART_EV_TIMER` 携带服务 ID、应用代际，合并键和 `arg0` 均为计时器 ID，`arg1` 为累计次数，无载荷。首个活动定时器记账 256 B，最后一个取消、单次投递完成或应用卸载时归还。

### 3.4 游戏样例

《星砂》只以文件卡带进入桌面。原生构建用于对照测试。8 × 14 棋盘中每组三颗砂粒围绕一颗中心粒旋转。落地后分开下沉，上下左右相连的同纹砂粒满四颗即可消除。每轮得分为 `25 × 消除数 × 连锁序号 × 等级`。每消除 20 颗升一级，下落周期从 700 毫秒逐级递减 55 毫秒，最低 120 毫秒。

左右移动，上旋转，下软降每格加 1 分，空格或回车落底每格加 2 分。M 暂停、继续或结束后重开，Esc 退出。大屏支持触控，点棋盘可旋转，小屏收起按钮。图案、落点、下一组预览和升级进度条共用一个 Image。首次提交后用 `cart_ui_size` 读取可用区，按宽高及像素预算选择 I4 或 I1，帧缓冲放在 96 KiB 应用 RAM 中。

## 4. 验收

2027-01-01 在 macOS arm64 上使用 AppleClang、ESP RV32 GCC 和本地依赖源码验证。Release 开启栈帧检查，桌面 62/62，无头 VM 43/43，纯内核 4/4，关闭 VM 及交叉编译的桌面 35/35。ASan + UBSan、TSan 各 62/62。头文件、RV32 编译、边界和独立堆检查均通过。

一次 Release 实测从发送故障按键到原生桌面再次显示《星砂》条目，越界写用时 4.2 毫秒，死循环用时 104.1 毫秒。TSan 下整套 `test_acceptance` 耗时约 123 秒，单独为该插桩测试设置 240 秒总时限。测试使用 SDL 模拟驱动与模拟 PCM 输出，真机与物理声卡体验需要另行验证。

| 阶段 | 自动验证 |
|---|---|
| S1 零状态 | `test_headless_zero_same` 比较首次启动、普通事件和 MORE 恢复的空指针行为，`test_cart_pack` 检查打包尺寸 |
| S2 输入与表面 | `test_abi_ui` 逐字节截断，`test_ui_lvgl` 校验像素、分配失败、额度、替换与卸载 |
| S3 定时器 | `test_timer` 覆盖编解码、重设、单次、周期、合并、饱和、队列满、取消与卸载 |
| S4 应用来源 | `test_cart_image`、`test_cart_mixed`、`test_posix` 覆盖 CRC、未知强制字段、重名、分页预检和文件类型 |
| S5 宿主与命令行 | `test_host`、`inspect_file`、`inspect_builtin`、`check_file`、`replay_music_cart` 覆盖单文件、分块读取和退出码 |
| S6 游戏 | `test_starsand_rules` 验证连锁、升级、旋转和重开。`test_headless_starsand_same` 对比原生和 VM 通信字节。`replay_starsand` 和 `replay_starsand_font` 验证输入、自动下落、暂停、后台无断流和退出 |
| S7 桌面混用 | `test_window` 走 SDL 模拟驱动。`test_acceptance` 在播放中切换 50 轮，比较三池及分配数，另用真实工作线程测越界写和死循环，非插桩构建要求各在 500 毫秒内回到桌面。Linux CI 安装交叉编译器并检查游戏回放已注册 |

```sh
./tools/check_headers.sh
./tools/check_boundaries.sh
cmake -S . -B build-core -DCARTOS_BUILD_CORE_ONLY=ON -DCMAKE_BUILD_TYPE=Release -DCARTOS_CHECK_FRAMES=ON
cmake -S . -B build-headless -DCARTOS_BUILD_HEADLESS=ON -DCARTOS_WITH_VM=ON \
  -DCMAKE_BUILD_TYPE=Release -DCARTOS_CHECK_FRAMES=ON
cmake -S . -B build-asan -DCARTOS_SANITIZER=address-undefined
cmake -S . -B build-tsan -DCARTOS_SANITIZER=thread
for dir in build-core build-headless build-desktop build-asan build-tsan; do
    cmake --build "$dir" -j && ctest --test-dir "$dir" -j4 --no-tests=error --output-on-failure || exit 1
done
```

执行以上命令前先完成第 2 节的桌面配置。`check_headers.sh` 可通过 `RISCV_CC` 指向裸机 GCC，通过 `CARTVM_DIR` 指向解释器源码，同时检查 RV32 代码生成和 VM 执行器。核对 `ctest -N` 中有 `test_headless_starsand_same` 与 `replay_starsand`，避免缺少工具链时误判已覆盖 VM。
