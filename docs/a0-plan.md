# A0 实施计划（桌面 `.cart` 运行链闭环与俄罗斯方块卡带）

> **状态**：待实施。基线为 `cartos` `54de109`（M3 完成态 + 工作区在途 `state_bytes == 0` 补丁）与 `cartvm` `fa80abc`（`cmake/CartosVm.cmake` 固定在代码完全一致的 `216d203`）。
>
> **定位与上游关系**：承接 [M3 实施计划](m3-plan.md)，细化并扩展 [M4 与双线合流实施计划](m4-plan.md) 中的 **S0（桌面 `.cart` 混用）**。本文不改动任何 ESP32 真机固件，专注于在 macOS / Linux（含树莓派掌机）的 `cartos-host` 上打通 `.cart`（RV32IMC 字节码）加载、统一应用目录、故障毫秒级隔离，并落地首款可交互游戏卡带 `tetris.cart`（俄罗斯方块）。标有“新定”的内容由本文拍板。

## 1. 开工核查：`cartvm` 就绪度与当前缺口

### 1.1 `cartvm` 与本机环境核查结论

**结论：`cartvm` 解释器与无头 `.cart` 工具链已完全就绪，可直接在 A0 接入桌面宿主。** 2027-01-01 实测基线如下：

| 检查对象 | 配置与命令 | 结果 |
|---|---|---|
| 独立 `cartvm` 仓库（`fa80abc`） | `CARTVM_RISCV_CC=riscv32-esp-elf-gcc` + `CARTVM_SANITIZE=ON`（ASan + UBSan） | `unit`、`random`、`fuzz`、`rvc`、`workload`、`nested`（`cartvm` 编成 RV32IMC 后嵌套解释运行自身）**6/6 全部通过** |
| `cartos` 无头 VM 链路（`build-v2-review`） | `CARTOS_BUILD_HEADLESS=ON` + `CARTOS_WITH_VM=ON` + `riscv32-esp-elf-gcc` | **36/36 全部通过**，含 Native 与 `.cart` 通信字节流逐字节一致校验（`*_same`）、混用回落（`test_cart_mixed`）、镜像模糊测试（`fuzz_cart`）与打包测试（`test_cart_pack`） |
| `cartos` 桌面宿主（`build-desktop`） | macOS arm64，SDL2 + LVGL + `ibreader` | **33/33 全部通过**，`riscv32-esp-elf-gcc` 已就位 |

### 1.2 工作区在途补丁说明

当前 `cartos` 工作区存在一组尚未提交的修补（`abi/include/cart_guest.h`、`sdk/cart/{start.S,libc.c,README.md}`、`tests/headless/apps/app_zero.{h,c}`、`tests/headless/manifests/zero.json`、`tests/headless/test_headless_zero.c`、`tests/headless/{,carts/}CMakeLists.txt`、`tests/headless/test_cart_pack.py`），修正了 `state_bytes == 0` 时 `.cart` 启动汇编 `start.S` 未像 `native_runner` 一样向 `on_event` 传入 `NULL` 的行为偏差。执行 Agent 在 **S1** 先完整跑通该补丁（含 `test_headless_zero_same`）并独立提交，再推进后续步骤。

### 1.3 A0 需补齐的 6 处缺口（G1–G6）

| # | 现状缺口 | 影响 | 处置 |
|---|---|---|---|
| **G1** | `hosts/desktop/desk.c` 只挂了 `cart_native_runner` 与 `cart_static_loader` | `cartos-host` 无法扫描、预检、启动或切换磁盘上的 `.cart` 文件 | §4.4、S5 |
| **G2** | `mod_catalog` 与 `cart_registry_check` 只认静态原生表且固定按 `is_xip = true` 调 `cart_host_check_manifest` | 非 XIP 文件型 `.cart` 因 `image_bytes > 0` 被误判为清单非法，桌面无法展示外部卡带（[设计 §7.3](design.md#73-原生与-vm-应用混用)） | D4、§4.4、S4 |
| **G3** | 桌面宿主未启用 `event_exec_timeout_ms`，`event_wall_timeout_ms` 为 5,000 ms | `while(1)` 的坏 `.cart` 要等 5 秒才被停掉，不满足 `< 500 ms` 回落门禁（[M4 计划 G6](m4-plan.md#23-审核发现的缺口)） | D5、S5、S7 |
| **G4** | `ui.tree` v1 的 `Image`/`Canvas` 虽能画 `CART_TYPE_SURFACE` 句柄，但卡带无法自己创建像素表面；若用 `Row`/`Text` 节点拼 `10 × 20` 棋盘会超过 `CART_UI_LVGL_NODES`（160）上限 | 纯卡带游戏（如俄罗斯方块）无法在不修改微内核的前提下绘制自绘画面 | D1、§4.2、S2 |
| **G5** | `STANDARD_SERVICES` 已声明 `timer` v1（16 KiB 额度），`cart_event.c` 也已允许 `CART_EV_TIMER` 合并投递，但尚无 `cart_timer_v1.h` 与 `mod_timer` 实现 | 卡带没有周期定时下落节拍与单调时间读取接口 | D2、§4.3、S3 |
| **G6** | `cart_key_t` 仅有 `BACK/MENU/SELECT/PREV/NEXT` 5 键，`window.c` 把左/上全映成 `PREV`、右/下/空格全映成 `NEXT` | 游戏无法区分左移、右移、旋转、软降与硬降 | D3、§4.1、S2 |

---

## 2. 目标与范围

完成后，在 macOS 或 Linux 上可以这样使用：

1. **一次构建即产出可用卡带**：`cmake -S . -B build-desktop && cmake --build build-desktop -j` 自动发现本机 RV32 交叉编译器，在 `build-desktop/carts/` 下产出 `launcher.cart`、`inkbook_reader.cart`、`music.cart` 和 `tetris.cart`。
2. **原生与 `.cart` 同台混用**：
   ```sh
   ./build-desktop/hosts/desktop/cartos-host --launcher \
     --library build-desktop/tests/desktop/library \
     --carts build-desktop/carts
   ```
   内置原生应用与扫描到的 `tetris.cart` 同列桌面。先点进音乐播放，按 `H` 回桌面再点开**俄罗斯方块**：**后台音乐不断流，前台在 `cartvm` 沙箱内流畅运行俄罗斯方块**（键盘方向键 / `WASD` + 空格，或鼠标点按底部按钮均可游玩）。
3. **单文件直启与诊断**：`cartos-host --app build-desktop/carts/tetris.cart`（以及 `inspect` / `check` 传入 `.cart` 路径）无需依赖桌面或内置表直接运行或诊断指定 `.cart` 文件，包括与内置应用同名的 `music.cart`。
4. **毫秒级恶意卡带隔离**：将越界访存或 `while(1)` 的恶意 `.cart` 放进卡带目录，启动并触发故障后 `< 500 ms` 内被 `cartvm` / 内核强杀并自动回落原生桌面，宿主零泄漏且后台音乐不中断。

**不在 A0 内**

| 项目 | 去向 |
|---|---|
| MP3 压缩解码、曲目列表与 Cardputer ADV 播放器 | 见 [M4 计划 P1–P3](m4-plan.md#45-cardputer-adv-播放器)，A0 保持 `mod_audio` 现有 WAV 播放 |
| 面向 60 FPS 动作游戏与合成器混音的 `game.v1` | 后续掌机游戏专项；A0 俄罗斯方块直接走通用 `ui.tree` v1 + `timer` v1，墨水屏与彩屏通跑 |
| ESP32 真机端口与 `eink-firmware` 合流 | [M4 与双线合流实施计划](m4-plan.md) S1–S7 |

---

## 3. 关键取舍（新定）

| # | 问题 | 做法 | 理由 |
|---|---|---|---|
| **D1** | 卡带怎么自绘像素棋盘 | 不改 `profiles/cart_profile.c` 的预设服务表（保持 `test_headless_profile.c` 对 5 个预设服务数量 `{0, 4, 9, 6, 10}` 的断言），在既有 **`ui.tree` v1** 新增第 4 个同步操作 **`CART_UI_OP_SURFACE = 4`**，提交 8 字节头 + 原始像素生成引用计数的 `CART_TYPE_SURFACE`（`CART_SCOPE_APP`）句柄 | 保持 `cart_surface_desc_t` 不可变契约（兼容未来墨水屏异步刷新），直接复用 `uil_surface.c` 逐行灰度解码；内存记在 `ui.tree` 既有的 512 KiB 应用额度内，不走 `lv_malloc`，不挤占 128 KiB 控件树票据 |
| **D2** | `timer` v1 服务如何驱动 | 新增 `abi/include/cart_timer_v1.h` 与 `modules/mod_timer/`，接入 `STANDARD_SERVICES` 已声明的 `{"timer", 1, ...}`。**不起工作线程**，由主线程 `desk_step()` 调 `mod_timer_tick()` 推进并把最近到期时间并入主循环等待 | 零锁竞争，同时无缝驱动 SDL2 窗口事件循环与无头回放虚拟时钟 `replay_now`（脚本 `wait 1000` 即可确定性推进游戏下落）。未设置定时器的应用零额度预留，不破坏 `test_acceptance` 既有内存断言 |
| **D3** | 方向键如何与阅读翻页共存 | `cart_key_t` 保留 `1..5` 不变，追加 `CART_KEY_UP = 6`、`CART_KEY_DOWN = 7`、`CART_KEY_LEFT = 8`、`CART_KEY_RIGHT = 9`。`window.c` 把方向键 / `WASD` 映为四方向键、`PageUp/PageDown` 映为 `PREV/NEXT`、`Return/Space` 映为 `SELECT`。`desk_key()` 对 `PREV/LEFT/UP` 先试 `cart_ui_lvgl_turn(ui, -1)`，对 `NEXT/RIGHT/DOWN` 先试 `cart_ui_lvgl_turn(ui, 1)` | 阅读器（含 `Canvas`）和桌面列表（含 `ListView`）仍可用方向键翻页；俄罗斯方块用 `CART_UI_IMAGE` 显示棋盘，页面没有 `Canvas` 或 `ListView`，`cart_ui_lvgl_turn` 返回 `false`，四方向键原封不动送达应用 |
| **D4** | 统一应用来源放在哪一层 | 内存目录与加载查询实现在 `runtime/cart_loader/cart_source.{h,c}`，仅依赖 `cart_registry.h`、`cart_loader.h`、`cart_file.h`，**禁止包含 `<stdio.h>` 或 `<dirent.h>`**；目录枚举 `*.cart` 与文件名字典序排序留在 `ports/posix/` | `tools/check_headers.sh` 会用 `riscv32-esp-elf-gcc -ffreestanding` 编译 `runtime/*/*.c`，引入 POSIX 头文件会直接失败；在扫描端按字典序排序可消除 macOS APFS 与 Linux ext4 `readdir` 顺序不一致 |
| **D5** | `--carts`、`--app <path.cart>` 与执行超时 | 新增可选 `--carts <目录>`（省略时不扫外部目录，隔离 M3 既有测试）。`--app`、`inspect`、`check` 若收到含 `/` 或以 `.cart` 结尾的参数，按单文件加载其真实清单 ID，且**不挂载内置同名应用**，允许直接运行 `music.cart` 等同名文件。桌面维持 `event_wall_timeout_ms = 5000`（防止 CI 首次光栅化中文字体误超时），启用 `event_exec_timeout_ms`（Release 默认 `100 ms`，Sanitizer 构建默认放宽至 `1000 ms`，支持 `desk_cfg_t.exec_timeout_ms` 覆盖） | 单文件调试直观且不与内置重名冲突；wall/exec 双上限分离了系统字体首次光栅化耗时与卡带死循环 |
| **D6** | RV32 编译器探测与卡带输出目录 | `cmake/CartosCart.cmake` 在 `CARTOS_RISCV_CC` 为空时通过 `find_program` 自动搜索 `PATH`、`~/.espressif/tools/riscv32-esp-elf/*/*/bin`、`~/esp/*/tools/riscv32-esp-elf/*/*/bin` 下的 `riscv32-esp-elf-gcc` 与 `riscv64-unknown-elf-gcc`（传 `-DCARTOS_RISCV_CC=OFF` 可显式关闭，未找到则跳过 `.cart` 目标）。`cartos_add_cart` 新增可选 `OUTPUT_DIR` / `OUTPUT_NAME`（保留原默认行为以兼容 `tests/headless/carts`），`apps/CMakeLists.txt` 将四款应用输出到 `${CMAKE_BINARY_DIR}/carts/<id>.cart`。`tetris` 不加入 `hosts/common/ref_apps.c` 内置表 | 开箱即编出 `.cart`；`tetris` 仅通过 `tetris.cart` 进入桌面，真实验证外部 VM 卡带链路 |

---

## 4. 契约与模块详细设计

### 4.1 方向键契约与桌面输入路由

1. **`abi/include/cart_abi_types.h`**：
   ```c
   typedef enum {
       CART_KEY_BACK = 1, CART_KEY_MENU = 2, CART_KEY_SELECT = 3, CART_KEY_PREV = 4, CART_KEY_NEXT = 5,
       CART_KEY_UP = 6, CART_KEY_DOWN = 7, CART_KEY_LEFT = 8, CART_KEY_RIGHT = 9
   } cart_key_t;
   ```
2. **`hosts/desktop/window.c`**（`key_of`）：
   - `SDLK_ESCAPE` / `SDLK_BACKSPACE` → `CART_KEY_BACK`
   - `SDLK_m` / `SDLK_TAB` → `CART_KEY_MENU`
   - `SDLK_RETURN` / `SDLK_KP_ENTER` / `SDLK_SPACE` → `CART_KEY_SELECT`
   - `SDLK_PAGEUP` → `CART_KEY_PREV`；`SDLK_PAGEDOWN` → `CART_KEY_NEXT`
   - `SDLK_UP` / `SDLK_w` → `CART_KEY_UP`；`SDLK_DOWN` / `SDLK_s` → `CART_KEY_DOWN`
   - `SDLK_LEFT` / `SDLK_a` → `CART_KEY_LEFT`；`SDLK_RIGHT` / `SDLK_d` → `CART_KEY_RIGHT`
   - `SDLK_h` / `SDLK_HOME` → `DESK_KEY_HOME`
3. **`hosts/desktop/desk.c`**（`desk_key`）：
   - `(key == CART_KEY_PREV || key == CART_KEY_LEFT || key == CART_KEY_UP)` 先试 `cart_ui_lvgl_turn(d->ui, -1)`；
   - `(key == CART_KEY_NEXT || key == CART_KEY_RIGHT || key == CART_KEY_DOWN)` 先试 `cart_ui_lvgl_turn(d->ui, 1)`；
   - 返回 `false` 时投递 `CART_EV_KEY` 给前台卡带。
4. **`hosts/desktop/replay.c`**：按键表扩充 `"up"`、`"down"`、`"left"`、`"right"`。

### 4.2 `ui.tree` v1 的 `CART_UI_OP_SURFACE`（新定）

1. **线格式与编解码（`abi/include/cart_ui_v1.h`）**：
   - `enum { CART_UI_OP_APPLY_BATCH = 1, CART_UI_OP_GET_METRICS = 2, CART_UI_OP_GET_SIZE = 3, CART_UI_OP_SURFACE = 4 };`
   - 常量：`CART_UI_SURFACE_HEAD_SIZE = 8u`、`CART_UI_SURFACE_RESP_SIZE = 4u`、`CART_UI_SURFACE_MAX_BYTES = 256u * 1024u`。
   - 请求（小端）：`width:u16  height:u16  stride:u16  fmt:u8  hint:u8`（8 B）+ `pixel_bytes`（`(size_t)stride * height`）原始像素字节。
   - 响应（小端）：`handle:u32`（4 B，`CART_TYPE_SURFACE` 的 `CART_SCOPE_APP` 句柄）。
   - 提供内联 `cart_ui_surface_head_encode` 与 `cart_ui_surface_decode`：
     - `!resp || !resp_io_len` 返回 `CART_ERR_INVALID`；`*resp_io_len < 4u` 在任何分配之前返回 `CART_ERR_OVERFLOW`。
     - `width == 0 || height == 0 || hint > CART_REFRESH_FULL`、未知 `fmt`（支持 `CART_PIX_I1`..`CART_PIX_RGBA8888`）、`stride < min_row_bytes(width, fmt)`，或 `req_len != 8u + (size_t)stride * height`（使用宽整数防乘法溢出）返回 `CART_ERR_INVALID`。
     - `pixel_bytes > CART_UI_SURFACE_MAX_BYTES` 返回 `CART_ERR_QUOTA`。
2. **`modules/ui_lvgl/` 所有权与记账**：
   - 定义引用计数表面 `uil_owned_surface_t`（含 `cart_surface_desc_t desc`、`cart_sys_hal_t sys`、`cart_mem_ledger_t *ledger`、`cart_mem_ticket_t ticket`、`atomic_uint refs` 与柔性数组 `uint8_t pixels[]`）。
   - 创建路径：向 `cart_host_memory(host)` 以调用方 `account`（`CART_MEM_APP`）预留 `sizeof(uil_owned_surface_t) + pixel_bytes` → 调 `ui->cfg.sys.alloc_fn` 分配并拷贝像素 → `cart_mem_commit`。失败时释放票据并返回 `CART_ERR_NOMEM`/`CART_ERR_QUOTA`，**绝不调用 `lv_malloc`**。
   - `refs` 初始为 `1`（代表应用持有的句柄）；`desc.retain` 原子 `+1`；`desc.release` 原子 `-1`，归零时调 `sys.free_fn` 并 `cart_mem_release(ledger, ticket)`。
   - 调 `cart_handle_create(host, CART_TYPE_SURFACE, CART_SCOPE_APP, &obj->desc, owned_surface_dtor, obj)`，其中 `dtor` 调 `desc.release(&obj->desc)`；句柄表满返回 `CART_HANDLE_INVALID` 时立刻调 `desc.release` 归还内存与票据并返回 `CART_ERR_BUSY`。
   - 应用将句柄设给 `CART_UI_IMAGE`/`CART_UI_CANVAS` 并 `COMMIT` 后，LVGL 树中的 `set_surface` 调用 `retain`，之后应用可立刻 `cart_handle_drop(h)`；替换新图或应用卸载 `clear(ui)` 时 `set_surface(n, NULL)` 自动释放旧帧并退账。
3. **`tests/headless/stub_ui.c`**：同步实现 `CART_UI_OP_SURFACE`（按相同校验、内存记账和引用计数句柄创建返回），使无头测试和 `*_same` 轨迹比对支持自绘表面。
4. **`sdk/ui_builder/`**：新增 `cart_err_t cart_ui_surface(const cart_ui_t *ui, uint8_t *buf_with_head, size_t buf_cap, uint16_t width, uint16_t height, uint16_t stride, cart_pixel_fmt_t fmt, cart_refresh_hint_t hint, cart_handle_t *out_handle);`。调用方把 8 B 头预留和像素区一起放在 `state_t` 中，传入 `buf_with_head`，函数原地填入 8 B 头部并调 `cart_svc_call`，零二次拷贝且栈帧极小。

### 4.3 标准定时器服务 `timer.v1`（新定）

1. **`abi/include/cart_timer_v1.h`**（仅包含 `cart_abi_wire.h`，独立过 `check_headers.sh`）：
   - `#define CART_TIMER_SERVICE "timer"`、`#define CART_TIMER_VERSION 1u`
   - `#define CART_TIMER_MAX_SLOTS 8u`、`#define CART_TIMER_MAX_MS 86400000u`、`#define CART_TIMER_FLAG_REPEAT 1u`
   - 操作码与线格式（小端）：
     - `CART_TIMER_OP_SET = 1`：请求 `timer_id:u32  period_ms:u32  flags:u32`（12 B），无响应。`timer_id == 0`、`period_ms == 0`、`period_ms > CART_TIMER_MAX_MS` 或 `(flags & ~CART_TIMER_FLAG_REPEAT) != 0` 返回 `CART_ERR_INVALID`。同 `timer_id` 已存在则原地更新周期与标志并重置 `due_us = now_us + (uint64_t)period_ms * 1000u`；新增超出 `CART_TIMER_MAX_SLOTS` 返回 `CART_ERR_QUOTA`。
     - `CART_TIMER_OP_CANCEL = 2`：请求 `timer_id:u32`（4 B，`0` 取消当前应用全部定时器；非 0 不存在时幂等返回 `CART_OK`），无响应。
     - `CART_TIMER_OP_NOW_MS = 3`：空请求（0 B），响应 `now_ms:u64`（8 B，`sys.now_us / 1000u`）。
   - 到期事件（`CART_EV_TIMER`）：
     - `source_svc_id = svc_id`、`target_app_gen = app_gen`、`coalesce_key = timer_id`、`arg0 = timer_id`、`arg1 = (int32_t)fired_count`（累计到期次数，饱和至 `INT32_MAX`）、`payload_len = 0`。
     - 提供内联 `cart_timer_set_encode`/`decode`、`cart_timer_cancel_encode`/`decode`、`cart_timer_now_encode`/`decode` 及 `cart_timer_event_decode`。
2. **`modules/mod_timer/{mod_timer.h,mod_timer.c}`**：
   - 仅依赖标准 C11 头文件与 `cart_host.h`/`cart_timer_v1.h`，不使用静态全局可写变量与 C 堆（经 `cfg->sys` 分配状态）。
   - 记账：`MOD_TIMER_APP_BYTES = 256u`。应用无活动定时器时不持票据；从 0 变为 `>= 1` 个活动定时器时按调用方 `account` 预留并提交 `MOD_TIMER_APP_BYTES`；全部定时器取消、单次定时器全部触发完毕或 `on_app_unload` 时释放该票据。
   - `uint32_t mod_timer_tick(mod_timer_t *t)`：在主循环调用。若定时器到达 `now_us >= due_us`，累计触发次数并调 `cart_post_event`：
     - 成功投递后清零待投计数，单次定时器释放槽位（若已无活动定时器则退还票据），周期定时器按 `due_us += period_us` 推进（若落后超过一个周期则对齐到 `now_us + period_us` 防追赶风暴）。
     - 若队列满返回 `CART_ERR_OVERFLOW`，保留 `pending_count` 与原代际，下次 `tick` 继续重试，并返回不大于 `10u` ms 的等待时间。
     - 其余情况返回距最近一个活动定时器到期的毫秒数（向上取整，至少 `1u` 或到点 `0u`），无活动定时器返回 `UINT32_MAX`。
3. **桌面集成（`hosts/desktop/desk.{h,c}`）**：
   - `DESK_SERVICES` 扩为 `4u`；`desk_t` 新增 `mod_timer_t *timer`。
   - `create_modules()` 初始化 `mod_timer`（时钟源复用 `DESK_SYS_HOST` 以接入回放虚拟时钟 `replay_now`）。
   - `create_host()` 将 `mod_timer_service(d->timer)` 传入 `cart_profile_assemble`（无论 `small` 模式还是完整模式都注册 `timer` v1，与 `cart_profile_reader` / `cart_profile_desktop` 均一致）。
   - `desk_step()` 在 `cart_host_pump` 之前（或之后立即）调用 `mod_timer_tick(d->timer)`，并将其返回等待毫秒数纳入 `desk_step()` 最终返回的最小值；若到点触发投递新事件使 `now_wait == 0u`，则立即返回 `0u` 让主循环派发。

### 4.4 统一应用来源与桌面 `.cart` 装配

1. **`runtime/cart_loader/cart_source.{h,c}`**（静态链接入 `cartos_cart_loader`，严禁 POSIX 头文件）：
   ```c
   typedef struct {
       char            id[CART_APP_ID_MAX];
       char            name[CART_APP_NAME_MAX];
       cart_manifest_t manifest;
       cart_location_t location;
       char            uri_buf[CART_SOURCE_URI_MAX];
       bool            is_xip;
       bool            listed;
       cart_err_t      load_err; /* CART_OK 表示可读且头/Manifest有效 */
   } cart_ext_app_t;
   ```
   - `cart_source_init(src, builtin, ext_buf, ext_cap)`：保存静态原生表与外部槽位。
   - `cart_source_add_file(src, files, uri, listed)`：打开 `uri`，读头部与 Manifest TLV：
     - 校验 `cart_image_parse(..., isa_flags, &info)` 与 Manifest CRC + `cart_image_manifest(..., copied = true, ...)`；
     - 强制要求 `manifest.arch == CART_ARCH_RV32IM`（文件载荷中出现 `CART_ARCH_NATIVE` 直接返回 `CART_ERR_INVALID`）；
     - 若 `manifest.id` 与 `builtin` 或已登记外部项重名，拒绝覆盖并返回 `CART_ERR_BUSY`（保证内置应用及先行项优先）；
     - 使用临时单对象缓冲，避免在栈上放 `cart_manifest_t`（888 B）。
   - `cart_source_check(host, src, id, out_first, visit, visit_ctx, out_grant_bytes)`：内置项以 `is_xip = true` 调 `cart_host_check_manifest`，外部项以记录的 `is_xip`（文件为 `false`）调用，损坏项按 `CART_PF_LOAD_ERROR` 报告并同步 `out_first`。
   - `cart_source_find_location(ctx, app_id, out)`：作为 `cart_loader_cfg_t.find` 回调，仅在已登记且 `load_err == CART_OK` 的外部项中精确比对 `app_id`，返回其 `uri_buf` 或 `mapped`，绝不直接拼接 `app_id`。
2. **`modules/mod_catalog/{mod_catalog.h,mod_catalog.c}`**：
   - 保持 `cart_mod_catalog_service(const cart_registry_t *reg)` 不变；新增 `cart_mod_catalog_source_service(const cart_source_t *src)`。
   - `LIST(offset, limit)` 先顺序输出 `builtin` 中 `listed == true` 的项，再顺序输出 `ext` 中 `listed == true` 且不与内置重名的项，每项统一调 `cart_source_check` 计算诊断与授予额度。
3. **`ports/posix/{cart_posix.h,cart_posix.c}`**：
   - 新增 `cart_posix_scan_carts(const char *directory, char (*out_names)[CART_POSIX_NAME_MAX], size_t cap, size_t *out_count)`：用 `opendir`/`readdir` + `openat`/`fstatat(..., AT_SYMLINK_NOFOLLOW)` 仅收集非隐藏、常规文件且扩展名为 `.cart` 的条目，调用 `qsort` 按 ASCII 字典序排列后返回。
4. **`hosts/desktop/` 接入双执行器与命令行**：
   - `desk_cfg_t` 新增 `const char *carts_dir;`、`const char *single_cart;`、`uint32_t exec_timeout_ms;`。
   - `desk.c`（在 `#if CARTOS_WITH_VM` 下）：
     - 若 `single_cart` 非空：只加载该单一文件（`listed = true`），且当 `home == NULL` 时即使内置表有同名条目也可直接运行该 `.cart`；
     - 否则若 `carts_dir` 非空：初始化 `cart_posix_files_init(&d->cart_files, carts_dir)`，调 `cart_posix_scan_carts` 逐个 `cart_source_add_file`；
     - 初始化 `cart_rv32vm_runner_init(&d->vm_runner, &vm_sys)` 与 `cart_loader_init(&d->cart_loader, ...)`，通过 `cart_loader_pair_init(&d->loader_pair, &static_iface, &cart_iface)` 组合（`static_loader` 在前），注册 `runners[CART_ARCH_RV32IM]`；
     - `cfg.max_app_ram_bytes = KIB(256)`、`cfg.max_app_image_bytes = KIB(256)`；
     - `cfg.event_exec_timeout_ms`：取 `c->exec_timeout_ms`（为 0 时默认在非 Sanitizer 下取 `100u`，在 ASan/TSan 下取 `1000u`）；
     - `desk_foreground(d)` 同时扫描 `d->loader.slots` 与 `d->cart_loader.slots` 的已加载槽，从已解析的 `manifest.id` 返回前台应用 ID；
     - 当 `d->vm_runner.fault.what != NULL` 时打印一次详细故障（`what`, `pc`, `addr`）到 `stderr` 后清零，便于诊断。
   - `host_main.c` 命令行：
     - 支持 `--carts DIR`、`--app <ID|path.cart>`、`inspect <ID|path.cart>`、`check <ID|path.cart>`。
     - 判定参数为文件路径（含 `/` 或以 `.cart` 结尾）时：拆分目录与文件名（若无 `/` 则目录为 `"."`），检查文件可读性，按单文件路径模式构造只含该文件的空白注册表（`home = NULL`），并取出其真实 `manifest.id` 供 `inspect` / `check` / `desk_start` 使用；文件不存在或格式损坏时，`inspect` / `check` 报原因并返回 `EXIT_PREFLIGHT`（2），`--app` 对应返回 `EXIT_LOAD`（3）或 `EXIT_PREFLIGHT`（2）。

### 4.5 俄罗斯方块卡带 `apps/tetris/`

1. **`apps/tetris/tetris.json`**：
   ```json
   {
     "id": "tetris",
     "name": "俄罗斯方块",
     "runtime": { "abi": 1, "ram_bytes": 98304 },
     "resources": { "host_memory_min_bytes": 196608, "host_memory_preferred_bytes": 262144 },
     "requires": { "ui.tree": 1, "timer": 1 }
   }
   ```
   - `ram_bytes` 设为 `98304`（96 KiB）：容纳 8 KiB 栈 + 96 B 事件区 + `state_t`（含 8 B 头 + 最大 64 KiB `I4` 像素区及棋盘状态）。
   - `host_memory_min_bytes = 196608`（192 KiB）：容纳 128 KiB LVGL 控件树 + 游戏渲染 `Surface`（在 `standard`、`audio`、`reader`、`desktop` 全部非 Minimal Profile 上均可通过预检）。
2. **`apps/tetris/tetris.c`**（遵循全部边界约束）：
   - **零可写全局变量**：所有状态放入 `state_t`；仅引用 `cart_guest.h`、`cart_ui_v1.h`、`cart_timer_v1.h`、`cart_ui.h`、`cart_text.h` 与 `<stdbool.h>` / `<stddef.h>` / `<stdint.h>` / `<string.h>`。
   - **自适应屏幕布局**：
     - 顶部 `CART_UI_TOP_BAR`（`"俄罗斯方块"`）+ 状态文本 `CART_UI_TEXT`（居中，格式 `"分数 0  消行 0  等级 1"`，暂停时后缀 `" · 已暂停"`，游戏结束时后缀 `" · 游戏结束"`）；
     - 中部弹性列容器（`WEIGHT = 1, ALIGN = 1` 居中）放置 `CART_UI_IMAGE`；
     - 当屏幕逻辑高度 `>= 360` 时，底部加一行 5 个 `CART_UI_ROW_BTN`（`"左移"`、`"旋转"`、`"右移"`、`"下落"`、`"落底"`）；小屏（如 `240×135`）自动省去按钮栏，留给键盘操作。
     - 首次 `COMMIT(CART_REFRESH_FULL)` 后调用 `cart_ui_size()` 读取中部容器实际宽高，按以下公式计算单格边长 `cell`：
       `cell = min((avail_w - 6) / 16, (avail_h - 4) / 20)`，同时确保每行字节数 `stride = (16 * cell + 7) / 2` 与 `img_h = 20 * cell + 4` 满足 `(size_t)stride * img_h <= 65536`（保底 `cell >= 4`）。
   - **双格式兼容像素渲染（`CART_PIX_I4`）**：
     - 左侧 `10 × 20` 井区（含浅灰网格点、幽灵落点轮廓框、已锁定方块与当前方块），右侧 `6 × cell` 侧栏画 4×4 `NEXT` 下一个方块预览框；
     - 7 种方块（`I, O, T, S, Z, J, L`）设计高对比深色外框 + 7 种不同内部灰阶与几何花纹（实心、空心框、中心点、十字、条纹等），兼顾 `--format i4`（16 级灰阶）与 `--format i1`（单色墨水屏）。
   - **核心逻辑与交互**：
     - xorshift32 + 7-bag 洗牌器（初始种子取 `CART_TIMER_OP_NOW_MS`，若返回 0 则兜底非零常数，保证无头回放可复现）；
     - 旋转带基础踢墙偏移 `{0, -1, +1, -2, +2}`；
     - 消 1/2/3/4 行加 `100 / 300 / 500 / 800 * level` 分；每满 10 行升 1 级，并按 `period = max(120, 700 - (level - 1) * 55)` 重设周期定时器（`timer_id = 1`）；
     - 操作映射：左/右移（`LEFT`/`RIGHT` 或 `"左移"`/`"右移"`）、顺时针旋转（`UP`、`"旋转"` 或点按棋盘 `IMAGE`）、软降 +1 分（`DOWN` 或 `"下落"`）、硬降直落锁定并每格 +2 分（`SELECT` 或 `"落底"`）、暂停/继续或游戏结束后重开（`MENU`）、退出回桌面（`BACK` 返回 `CART_APP_EXIT`）。
   - **帧提交纪律**：每次重绘调用 `cart_ui_surface()` 生成新 `CART_TYPE_SURFACE` 句柄 → `cart_ui_set(IMAGE, CART_UI_PROP_SURFACE, h)` + `cart_ui_commit(..., CART_REFRESH_FAST)` → 立即 `cart_handle_drop(h)`。
3. **CMake 构建（`cmake/CartosCart.cmake` & `apps/CMakeLists.txt`）**：
   - `cartos_add_cart` 支持可选 `OUTPUT_DIR` 和 `OUTPUT_NAME`（默认仍输出到 `${CMAKE_CURRENT_BINARY_DIR}/${name}.cart` 不影响无头测试）。
   - `apps/CMakeLists.txt` 无条件构建 `app_tetris`（供 `check_boundaries.sh` 与无头测试用，不加入 `hosts/common/ref_apps.c`），并在 `CARTOS_RISCV_CC` 存在时以 `OUTPUT_DIR ${CMAKE_BINARY_DIR}/carts` 和 `OUTPUT_NAME <id>` 产出 `launcher.cart`、`inkbook_reader.cart`、`music.cart`、`tetris.cart`。

---

## 5. 实施步骤

每步独立编译、测试并提交到 `main`：

| 步骤 | 交付内容 | 验证与完成标准 |
|---|---|---|
| **S1 收敛在途 `state_bytes == 0` 补丁** | 核验并提交当前工作区 `start.S` / `app_zero` 补丁 | `build-headless`（含 `CARTOS_WITH_VM=ON` 与 `test_headless_zero_same`）、`build-desktop`、`check_headers.sh`、`check_boundaries.sh` 全绿后单独提交 |
| **S2 方向键与 `CART_UI_OP_SURFACE`** | 扩展 `cart_key_t` 与桌面键盘映射；在 `cart_ui_v1.h`、`ui_lvgl`、`stub_ui.c`、`sdk/ui_builder` 实现 `CART_UI_OP_SURFACE` 与引用计数记账 | `test_abi_ui`（编解码与逐字节截断用例）与 `test_ui_lvgl`（Surface 创建、替换释放、额度满退账、卸载零泄漏）通过；既有回放与接受测试零退化 |
| **S3 标准定时器 `timer.v1`** | 新增 `abi/include/cart_timer_v1.h` 与 `modules/mod_timer/`，接入 `desk.{h,c}`、`check_headers.sh` 与 `no_heap_of_their_own` | 新增 `tests/desktop/test_timer.c` 验证单次/周期、重置、`coalesce_key` 合并、队列满重试、卸载退账及空载零配额；`test_acceptance` 现有内存断言不变 |
| **S4 统一应用来源与编译器自动发现** | 新增 `cart_source.{h,c}`、`cart_mod_catalog_source_service`、`cart_posix_scan_carts`；更新 `CartosCart.cmake` 自动发现工具链及 `OUTPUT_DIR`/`OUTPUT_NAME` | `check_headers.sh`（含 RV32 `-ffreestanding`）与 `check_boundaries.sh` 通过；新增无头用例验证同名内置防顶替、文件内伪造 `native` 被拒、非 XIP 清单预检与目录展示一致 |
| **S5 `cartos-host` 接入 `.cart` 与双执行器** | 升级 `desk.{h,c}` 与 `host_main.c`（`rv32vm_runner`、`cart_loader_pair_t`、`desk_foreground` 双源查询、`--carts`、`--app/inspect/check <file.cart>`、`event_exec_timeout_ms`） | 构建产出 `build-desktop/carts/*.cart`；`cartos-host inspect/check/--app .../music.cart` 返回正确诊断与退出码；`test_window` 与所有回放脚本全绿 |
| **S6 俄罗斯方块卡带 `apps/tetris/`** | 新增 `tetris.json`、`tetris.c`、桌面无头回放脚本 `tests/desktop/replay/tetris.txt` 与无头双形态测试 | `app_tetris` 通过 `check_boundaries.sh` 与无头 `*_same`；`replay_tetris` 在关闭字库与启用字库下验证移动、旋转、硬降、定时下落画面变化、边放音乐边玩不断流、退出回桌面 |
| **S7 桌面混用验收与 CI 加固** | 扩充 `tests/desktop/test_acceptance.c`（内置原生 ↔ `.cart` 混用切换 50 次零泄漏、越界写与 `while(1)` 在 Release `< 500 ms` 隔离回落桌面）；更新 `.github/workflows/ci.yml` 的 `desktop` 任务安装 `gcc-riscv64-unknown-elf` 并更新 `README.md` | 本机 Release（`-DCARTOS_CHECK_FRAMES=ON`）、ASan/UBSan、TSan、Core-only、`check_headers.sh`、`check_boundaries.sh` 全绿 |

依赖关系：

```text
S1 ──┬──▶ S2 ──┬──▶ S5 ──▶ S6 ──▶ S7
     ├──▶ S3 ──┤
     └──▶ S4 ──┘
```

---

## 6. 退出门禁与验证命令

### 6.1 退出门禁

- [ ] **S1–S4**：`state_bytes == 0` 补丁收敛；`CART_UI_OP_SURFACE` 与 `timer.v1` 均有线格式截断、额度记账与卸载退账自动化测试。
- [ ] **S5**：`cartos-host` 支持 `--carts <DIR>` 与 `--app / inspect / check <file.cart>`；同名内置应用不被覆盖，单文件路径可直跑同名 `.cart`。
- [ ] **S6**：`tetris.cart` 在 `cartvm` 下正常游玩（键盘与触控点击操作、7 种方块灰阶/单色可辨、定时器自动下落与加速、后台音频不断流），且 `replay_tetris` 与无头 `*_same` 全过。
- [ ] **S7**：恶意越界 / `while(1)` `.cart` 在 Release 桌面宿主下 `< 500 ms` 隔离回落桌面；混合切换 50 次后三池与分配计数无净增；CI 的 `desktop` 任务实跑 `.cart` 用例。
- [ ] **边界与构建卫生**：`check_headers.sh`、`check_boundaries.sh`、`no_heap_of_their_own`、`build-core`、`build-headless`（VM ON）、`build-desktop`（Release + ASan/UBSan + TSan）全绿。

### 6.2 验证命令

```sh
# 1. 头文件、栈帧、边界与纯内核检查
./tools/check_headers.sh
./tools/check_boundaries.sh
cmake -S . -B build-core -DCARTOS_BUILD_CORE_ONLY=ON -DCMAKE_BUILD_TYPE=Release -DCARTOS_CHECK_FRAMES=ON
cmake --build build-core -j && ctest --test-dir build-core --no-tests=error --output-on-failure

# 2. 无头 + RV32IM VM 全量（含 *_same 双形态一致性）
cmake -S . -B build-headless -DCARTOS_BUILD_HEADLESS=ON -DCARTOS_WITH_VM=ON \
  -DCMAKE_BUILD_TYPE=Release -DCARTOS_CHECK_FRAMES=ON
cmake --build build-headless -j && ctest --test-dir build-headless --no-tests=error --output-on-failure

# 3. 桌面宿主（Release + 栈帧检查，自动探测 RV32 GCC 编出 build-desktop/carts/*.cart）
cmake -S . -B build-desktop -DCMAKE_BUILD_TYPE=Release -DCARTOS_CHECK_FRAMES=ON
cmake --build build-desktop -j && ctest --test-dir build-desktop -j4 --no-tests=error --output-on-failure

# 4. Sanitizer 复核（ASan+UBSan 与 TSan 分别跑）
cmake -S . -B build-asan -DCARTOS_SANITIZER=address-undefined
cmake --build build-asan -j && ctest --test-dir build-asan -j4 --no-tests=error --output-on-failure
cmake -S . -B build-tsan -DCARTOS_SANITIZER=thread
cmake --build build-tsan -j && ctest --test-dir build-tsan -j4 --no-tests=error --output-on-failure

# 5. macOS 本机交互试玩（470 灰阶 / Sticky 单色 / GPi Case 2W 掌机尺寸）
./build-desktop/hosts/desktop/cartos-host --launcher --library build-desktop/tests/desktop/library --carts build-desktop/carts
./build-desktop/hosts/desktop/cartos-host --app build-desktop/carts/tetris.cart --size 480x800 --format i1
./build-desktop/hosts/desktop/cartos-host --launcher --library build-desktop/tests/desktop/library --carts build-desktop/carts --size 640x480
```

---

## 7. 风险与避坑（执行提示）

1. **严禁破坏 `check_headers.sh` 的 RV32 `-ffreestanding` 检查**：`runtime/*/*.c` 与 `modules/mod_timer/*.c` 不得包含 `<stdio.h>`、`<stdlib.h>` 或 `<dirent.h>`；新增 `modules/mod_timer/*.c` 后同步加入 `tools/check_headers.sh` 的 RV32 编译循环与 `tests/desktop/CMakeLists.txt` 的 `no_heap_of_their_own` 列表。
2. **严守 `-Wframe-larger-than=512`**：`cart_manifest_t`（888 B）、`cart_ui_surface()` 像素缓冲、Tetris 棋盘渲染缓冲一律放进 `state_t` 或宿主结构体，禁止在函数栈上开大数组。
3. **不要修改 `profiles/cart_profile.c` 的 5 个预设服务数量**：`test_headless_profile.c` 硬断言 `counts[] = {0, 4, 9, 6, 10}`；复用既有的 `ui.tree` v1 与 `timer` v1 即可完全兼容。
4. **保住 `test_acceptance.c` 的 `total(&m.active) == UI_BYTES` 断言**：`mod_timer` 在应用未实际创建任何定时器前绝不预留 `CART_MEM_APP` 票据；`desk.c` 的 `small` 模式（对应 `cart_profile_reader`）需要一同注册 `mod_timer`，但不得注册 `mod_audio`。
5. **`CART_UI_OP_SURFACE` 不走 `lv_malloc`**：LVGL 控件树有独立的 `128 KiB` 估算上限（`CART_UI_LVGL_APP_BYTES`），像素表面必须通过 `ui->cfg.sys.alloc_fn` + 独立 `cart_mem_ticket_t` 记入 `ui.tree` 的 `512 KiB` 应用额度，并用原子引用计数衔接句柄 `dtor` 与 `set_surface` 的 `retain/release`。
6. **`desk_foreground()` 必须查双加载器**：接入 `cart_loader_pair_t` 后，若 `desk_foreground()` 只遍历 `d->loader`，前台运行 `.cart` 时会返回 `""`，导致按 `Home` 键与 `replay` 的 `app tetris` 断言失效。
7. **跨平台扫描顺序与 Sanitizer 超时抖动**：`cart_posix_scan_carts` 必须先排序文件名再登记；`event_exec_timeout_ms` 在 ASan/TSan 编译宏下应默认放宽（如 `1000 ms`），`< 500 ms` 墙钟强杀硬断言只在非 Sanitizer 构建下执行。
