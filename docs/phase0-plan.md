# CartOS Phase 0 实施计划（Implementation Plan）

> **目标**：在不引入 RV32IM 虚拟机解释器的前提下，先把 **CartOS Core（`libcartos.a`）**、**核心生命周期与异步安全不变量**、**最小服务 ABI v0.1**、**macOS / Linux 双模式原生宿主**以及 **ESP32-S31（`470`）参考真机闭环**全部跑通并建立可重复回归测试体系，为 Phase 1 零业务改动切换 RV32IM VM 奠定可靠基石。
>
> **参考规范**：[架构与详细设计（v0.3）](design.md) · [宿主核心头文件](../core/include/cart_host.h) · [第一轮接口评审](2026-12-31-review-r1.md)

---

## 1. 里程碑拆分策略（Phase 0a → 0b → 0c）

为避免把“微内核正确性”、“ABI 编解码”、“LVGL/SDL 桌面适配”与“ESP32 真机硬件联调”搅成一锅粥，Phase 0 拆为 **4 个严格递进的里程碑**，每个里程碑都可以独立编译、独立回归验收：

| 里程碑 | 阶段名 | 核心产出 | 外部依赖 | 退出门禁 |
|---|---|---|---|---|
| **M1** | **Phase 0a：无头纯内核** | `core/`（`libcartos.a`）+ `mock_runner` + `mock_loader` + 全离线内核测试 | **零外部依赖**（仅标准 C11） | 14 组核心单测全绿（含 R1 全部 6 项回归 + ASan/UBSan + 栈预算） |
| **M2** | **Phase 0b-1：ABI + 静态执行器 + Profile** | `abi/`（`ui.tree/audio/reader` v1）+ `native_runner` + `static_loader` + `profiles/` + 无头测试替身 | 仅标准 C11 + CMake | 无头闭环跑通、依赖边界 CI 门禁生效、多实现/版本不兼容全测通 |
| **M3** | **Phase 0b-2：桌面原生宿主（macOS / Linux）** | `ports/posix_sdl` + `modules/{ui_lvgl,mod_ibreader,mod_audio}` + `hosts/desktop` + 3 个参考卡带 | POSIX、SDL2、LVGL、`ibreader`、`inkbook` | `--launcher` 与 `--app` 双模式验收通过、切卡带音频不断音 |
| **M4** | **Phase 0c：ESP32-S31 (`470`) 真机闭环** | `ports/esp32_470` + `hosts/esp32_470_ref` | ESP-IDF 6.1、`eink_bsp`（外部只读） | 真机连切 100 次 RAM/PSRAM 零净增、I4/I1 零拷贝翻页、后台播音稳定 |

---

## 2. M1（Phase 0a）：无头纯内核 `libcartos.a` 施工图纸

### 2.1 文件规划

```text
cartos/
├── CMakeLists.txt                   # 支持 -DCARTOS_BUILD_CORE_ONLY=ON 零依赖独立构建
├── core/
│   ├── CMakeLists.txt               # 产出静态库 cartos_core (libcartos.a)，仅暴露 core/include
│   ├── include/cart_host.h          # 唯一公开头文件（v0.3）
│   └── src/
│       ├── cart_internal.h          # 内部数据结构、锁原语宏与模块间声明（不对外暴露）
│       ├── cart_handle.c            # 代际句柄表（gen16|slot16，APP/SYSTEM 作用域与批量回收）
│       ├── cart_event.c             # 线程安全环形事件队列 + 四元组 Coalescing + 代际过滤
│       ├── cart_async.c             # 预留异步请求/完成表 + 资源所有权移交与锁外 dtor
│       ├── cart_preflight.c         # 统一 cart_host_check_manifest() + 授权策略检查
│       └── cart_host.c              # 服务注册表、状态机、双预算 pump、延迟切换与两段停机
├── runtime/
│   └── mock/
│       ├── mock_runner.h/.c         # 可控指令步进 + 可控单调时钟推进 + 故障/超时注入
│       └── mock_loader.h/.c         # 可控两段式异步 inspect/body 加载器（支持慢 I/O、TOCTOU、拔卡模拟）
└── tests/
    └── test_core.c                  # 14 组全离线内核回归测试（含可控时钟与多线程压测）
```

### 2.2 内部核心状态与锁纪律（防死锁 / 防 UAF / 防锁反转）

`struct cart_host` 内部严格划分**主线程独占区**与**跨线程共享区**：

| 子结构 | 线程所有权 | 同步方式 | 关键不变量 |
|---|---|---|---|
| `services[]`（最大 32 槽） | 启动配置 & 主线程读写 | 仅启动与主线程修改 | 允许同 `name` 不同 `version` 共存；拒绝重复 `(name, version)` |
| `handles[]`（默认 256 槽） | **主线程独占创建/读取** | `CART_SCOPE_APP` 严禁跨线程创建 | 槽位代际 `gen` 16 位回绕时跳过 `0`；`reap_app()` 批量提取并调用 `dtor` |
| `event_queue`（默认 64 槽） | 主线程消费 / 多线程 `post` | `sys.lock_fn` 短临界区 | Coalescing 键为 `(type, source_svc_id, target_app_gen, coalesce_key)`；入队前校验 `target_app_gen` 与 `shutting_down` |
| `async_slots[]`（默认 16 槽） | 主线程预留与交付 / Worker 完成 | `sys.lock_fn` 短临界区 | **严禁在持锁期间调用 `resource.dtor()`**；所有过期/取消/失败析构一律先出锁再调用 |
| `lifecycle` & `preflight` | **主线程独占** | 无锁（单线程确定性） | `pending_launch_fail`、`active_launch`、`pending_switch` 各自持有深拷贝缓冲，不占用 FIFO 队列 |
| `app_gen`（32 位单调） | 主线程递增 / 跨线程读 | 递增与读均在 `sys.lock_fn` 内 | 永不为 `0`（`0` 保留给 `CART_APP_GEN_SYSTEM`）；切换卸载完成时清旧代际，加载就绪前递增 |

### 2.3 `cart_host_pump()` 单拍核心逻辑检查点

1. **停机拦截**：若 `shutting_down` 或 `stop_reason != CART_STOP_NONE`，直接返回 `{ stop_reason }`，不执行任何卡带步骤。
2. **并发推进候选预检（不打断前台）**：
   - 若存在 `candidate_pf`：调用 `loader.poll_inspect(candidate_load_id, ...)`。
   - `PENDING`：继续往下正常驱动当前前台（**绝不因等待预检 I/O 而饿死当前前台**）。
   - `ERROR` 或 `cart_host_check_manifest()` 不通过：调用 `loader.release_load(candidate_load_id, NULL)`，写入 `last_preflight_diag`；
     - 若由当前前台发起且前台仍在运行：置 `pending_launch_fail = true`，当前前台继续运行；
     - 若无前台（冷启动）：整机模式回落 `fallback_app_id`（若失败的就是兜底则置 `CART_STOP_FALLBACK_FAILED`）；单应用模式置 `CART_STOP_PREFLIGHT_FAILED`。
   - `READY` 且通过预检：提交 `pending_switch`（连同钉住的 `candidate_load_id` 与深拷贝参数）。
3. **主状态机推进**：按 `PAUSING*` → `LOADING` → `STARTING*` → `RUNNING_SLICE` → `RUNNING` 单一优先级执行。
   - 在 `RUNNING` 中派发顺序：`pending_switch`（转 `PAUSING`） > `pending_launch_fail`（合成 `CART_EV_LAUNCH_FAILED`） > 异步完成表 `READY` 槽（原位物化 `resource` 为 `CART_SCOPE_APP` 句柄，表满则析构并返回 `CART_ERR_NOMEM`） > FIFO 队首事件。
4. **超时与故障判定**：
   - 每次 `step` 后检查 `CART_STEP_FAULT` / `CART_STEP_EXITED`；若返回 `CART_STEP_BUDGET_HIT`，核对 `(now_us() - event_start_us) >= event_wall_timeout_ms * 1000` 及可选累计执行时间 `event_exec_us >= event_exec_timeout_ms * 1000`，任一超限即按故障处理。
   - 清理顺序严格为：`on_app_unload` → 取消在途 `candidate_pf` → 清理异步表（锁外 `dtor`） → 回收全部 `CART_SCOPE_APP` 句柄 → `runner.unload` → 释放当前 `active_load_id` → 清理 FIFO 中非 `CART_APP_GEN_SYSTEM` 事件 → 重置续跑状态。

### 2.4 M1 必过 14 组单元测试（`tests/test_core.c`）

| 编号 | 用例名 | 覆盖契约与来源 |
|---|---|---|
| T01 | `test_handle_gen_type_scope` | 句柄代际防 UAF、类型错配返回 `NULL`、`APP` 回收而 `SYSTEM` 存活 |
| T02 | `test_r1_p1_stale_async_resource` | **R1-P1-1**：A 渲染完成前切到 B，放行后 B 无新增句柄/事件，缓冲 `dtor` 恰好调用 1 次；另覆盖 `READY` 未交付前切换 & 句柄表满两条路径 |
| T03 | `test_r1_p1_start_before_system_event` | **R1-P1-2**：队列容量=1 且存 1 条系统通知，切到 B 且 `START` 首拍 `BUDGET_HIT`；断言严格收到 `START -> NULL -> 系统通知`，`START` 仅 1 次，`needs_more` 全程准确 |
| T04 | `test_r1_p1_deadline_slow_load_sla` | **R1-P1-3**：模拟 16 ms 调度周期、4 ms 单拍上限、50 ms 异步慢加载与死循环卡带；断言单拍不越界、300 ms 墙钟准时强杀、`< 500 ms` 完成 Flash 兜底 Launcher 启动 |
| T05 | `test_r1_p2_multi_service_coalesce` | **R1-P2-1**：音频 10 / 传感器 20 / 音频 30（键均为 1）合并为音频 30 + 传感器 20；键=0 保留全部 3 条；旧 `target_app_gen` 事件投递返回 `CART_ERR_STALE` |
| T06 | `test_r1_p2_async_slot_full_fifo` | **R1-P2-2**：`svc_start` 受理后用普通事件填满 FIFO 再完成，终态恰好送达 1 次，重复完成返回 `CART_ERR_STALE`，槽位复用；槽满时 `svc_start` 同步返 `CART_ERR_BUSY` |
| T07 | `test_r1_p2_launch_args_and_blob_read` | **R1-P2-3**：64 B 参数返回后立即覆写原缓冲仍读到原值；65 B 同步返 `CART_ERR_OVERFLOW`；1 KB `CART_TYPE_BLOB` 经 `blob_read()` 分块读并自动回收 |
| T08 | `test_preflight_keeps_foreground_alive` | 候选卡带缺服务 / 版本不兼容（仅 v2 求 v1） / 授权拒绝 / RAM 或镜像超限 / 架构错配；断言原前台未收 `PAUSE`，句柄/代际/在途请求完整保留，且满 FIFO 下仍收到 `CART_EV_LAUNCH_FAILED` |
| T09 | `test_two_stage_loader_toctou_and_cancel` | Stage 1 预检通过后 Stage 2 模拟拔卡/文件变更返回 `CART_LOAD_ERROR`，触发正确回落；预检期间原应用故障时取消 `candidate_load_id` 无泄漏 |
| T10 | `test_service_version_and_policy_parity` | 同时注册 `reader` v1/v2 时绑定准确；仅注册 v2 时预检与 `svc_bind` 均拒绝 v1（`CART_ERR_VERSION`）；`authorize_svc` 拒绝返回 `CART_ERR_DENIED` |
| T11 | `test_launcher_home_vs_fallback_halt` | 整机模式正常退出回 `home_app_id`，故障直切 `fallback_app_id`；模拟 `fallback_app_id` 自身加载失败/故障，进入 `CART_STOP_FALLBACK_FAILED` 无重试死循环 |
| T12 | `test_single_app_mode_lifecycle` | 单应用模式拒绝 `launch_app`（`CART_ERR_DENIED`）；正常退出返回 `CART_STOP_APP_EXITED`；预检/加载/运行故障分别返回对应 `CART_STOP_*` |
| T13 | `test_pause_budget_and_wall_cap` | 卡带在 `CART_EV_APP_PAUSE` 死循环时，触达 `pause_budget_insns` 或 `pause_wall_timeout_ms` 即强行推进卸载，不卡住切换 |
| T14 | `test_two_phase_shutdown_multithread` | 多线程 Worker 并发 `post_event` + `complete_async` 期间执行 `cart_host_shutdown -> join workers -> cart_host_destroy`，ASan/TSan 零竞态、零泄漏 |

---

## 3. M2（Phase 0b-1）：ABI v0.1、`native_runner`、Profile 与依赖门禁

### 3.1 交付清单

1. **ABI v0.1 契约与紧凑二进制编解码（`abi/`）**：
   - `abi/include/cart_abi_wire.h`：小端定长编解码辅助（零未对齐强转，兼容 RV32IM 与 arm64）。
   - `abi/include/cart_ui_v1.h`：`ui.tree` v1 操作码、12 个最小控件类型 ID、属性枚举、Patch 批量编码器与 `CART_EV_UI` 解码器。
   - `abi/include/cart_audio_v1.h`：`audio` v1 操作码与状态结构体。
   - `abi/include/cart_reader_v1.h`：`reader` v1 操作码、排版样式参数、分页位置与目录分片协议。
   - `abi/include/cart_guest.h`：面向卡带开发者的统一入口（Phase 0 `native_runner` 经线程局部或上下文指针转发到 `cart_guest_ops_t`，Phase 1 改为 RV32IM `ecall` 桩，**卡带源码零改动**）。
2. **`runtime/native/` 与 `runtime/static_loader/`**：
   - `native_runner`：通过 `cart_native_app_entry_t` 注册受信任 C 卡带，支持协同多拍状态机，直接调用 `cart_guest_ops_t`。
   - `static_loader`：从编译期静态应用注册表提供 `cart_manifest_t`（`is_xip = true`）与入口描述符，完全符合两段式 `cart_app_loader_t` 接口。
3. **`profiles/`**：
   - 提供 `Minimal`、`Standard`、`Reader`、`Audio`、`Desktop` 五份构建预设与模块注册辅助函数。
4. **`sdk/`**：
   - `sdk/ui_builder/`：轻量声明式 Patch 组装辅助（自动分配稳定 `node_id`、批量提交）。
   - `sdk/reader_ui/`：`libreader_ui_guest` 骨架（正文 `Canvas`、翻页手势、`BookSettingsSheet`、虚拟化目录抽屉）。
5. **编译期 + CI 边界门禁**：
   - CMake 目标 `cartos_app_sdk` 仅 `PUBLIC` 暴露 `abi/include` 与 `sdk/include`，**绝不链接 `cartos_core`、`lvgl`、`ibreader` 或任何 `modules/`**。
   - 新增脚本 `tools/check_boundaries.sh`：静态扫描 `core/` 仅含标准 C11 头文件、`apps/` 与 `sdk/` 零私有头文件引用，并运行 `cmake -DCARTOS_BUILD_CORE_ONLY=ON` 独立构建校验。

---

## 4. M3（Phase 0b-2）：macOS / Linux 原生宿主与首批真实模块

### 4.1 交付清单

1. **`ports/posix_sdl/`**：
   - POSIX `cart_sys_hal_t`（`clock_gettime(CLOCK_MONOTONIC)` + `pthread_mutex` + `SDL_PushEvent` 唤醒主循环）。
   - LVGL SDL2 显示与输入驱动（默认 `680×1212` 模拟 `470`，命令行可配分辨率与像素格式）。
2. **`modules/ui_lvgl/`（实现 `ui.tree` v1）**：
   - 维护带稳定 `node_id` 的 Retained LVGL 控件表，实现首批 12 个原语。
   - 实现虚拟化 `ListView`（仅构建当前可见页 6~10 行，缺数据时回投 `LIST_REQUEST_RANGE`）。
   - `<Canvas>` 直接通过 `cart_handle_get(host, h, CART_TYPE_SURFACE)` 零拷贝绑定 `lv_image_dsc_t` 并读取 `cart_refresh_hint_t`。
   - `on_app_unload` 销毁当前根 Screen 下全部控件并重置节点表。
3. **`modules/mod_ibreader/`（实现 `reader` v1）**：
   - 以只读 CMake 路径/子模块依赖外部 `PseudoPower/ibreader` 与 `PseudoPower/inkbook`。
   - 独立后台渲染 Worker 线程：渲染出 `I1/I4/L8` 缓冲后封装为 `cart_async_resource_t`，经 `cart_complete_async` 原子移交宿主；`on_app_unload` 取消 `old_app_gen` 的排队任务。
   - 同步提供无头伪渲染替身 `mod_reader_stub` 供 CI 在无 `ibreader` 环境下测试兼容性。
4. **`modules/mod_audio/`（实现 `audio` v1）**：
   - `CART_SCOPE_SYSTEM` 后台音频线程（桌面版采用 SDL 音频或独立模拟解码线程），以非零 `coalesce_key` 按 ≤ 1 Hz 推播放进度，切卡带不断音；支持安全 `stop + join` 供宿主两段停机调用。
5. **`hosts/desktop/`（`cartos-host`）**：
   - 完整支持 `--launcher`（整机模式）、`--app <id>`（单应用模式，校验拒绝跨应用切换与准确退出码）、`--headless-replay <script>`（无头确定性录制回放）以及诊断命令 `services` / `inspect` / `check`。
6. **首批 3 个参考卡带（`apps/`）**：
   - `apps/launcher/`：展示应用目录、预检不兼容提示（消费 `CART_EV_LAUNCH_FAILED`）与最近阅读跳转。
   - `apps/inkbook_reader/`：基于 `libreader_ui_guest` 打开本地 `.ikb` 电子书，验证零拷贝翻页、目录分页与排版设置。
   - `apps/music/`：控制 `audio.v1` 播放/暂停/进度展示，退出或切进阅读器后验证音乐持续播放。

---

## 5. M4（Phase 0c）：ESP32-S31 (`470`) 参考真机闭环

### 5.1 交付清单与边界守卫

1. **`ports/esp32_470/`**：
   - ESP-IDF 6.1 组件配置（`idf_component.yml`），实现基于 `heap_caps_malloc(MALLOC_CAP_SPIRAM)`、`esp_timer_get_time()`、FreeRTOS Mutex 与任务通知唤醒的 `cart_sys_hal_t`。
   - 适配 `eink_bsp` 显示（EPDiy + `EpdContentPolicy` 将 `cart_refresh_hint_t` 映射为 A2/DU、GC16/GL16、全刷）、FT6336U 触控、TCA9555 实体键、震动马达与 I2S 音频。
   - **严格保持单向依赖**：`hosts/esp32_470_ref`（及未来 `eink-firmware` 产品入口）依赖 `CartOS` 和 `eink_bsp`，`core/` 与通用 `modules/` 绝不反向引用板级头文件。
2. **真机稳定性验收**：
   - 在 `470` 上跑通 `launcher <-> inkbook_reader <-> music` 闭环；
   - 编写自动化压力脚本连续切换卡带 **100 次**，分别记录每次切换前后 `MALLOC_CAP_INTERNAL` 与 `MALLOC_CAP_SPIRAM` 空闲字节与最大连续块，确认无泄漏、无碎片劣化；
   - 模拟 `fallback_app_id` 加载失败，确认宿主进入 `CART_STOP_FALLBACK_FAILED` 并正确拉起板级原生恢复界面。

---

## 6. 统一构建与 CI 检查标准

每个 PR / 提交在本地与 CI 均须通过以下门禁：

```sh
# 1. 纯内核零依赖独立构建 + ASan/UBSan + 严格警告与栈上限
cmake -S . -B build-core -DCARTOS_BUILD_CORE_ONLY=ON -DCARTOS_SANITIZE=ON
cmake --build build-core -j
ctest --test-dir build-core --output-on-failure

# 2. 跨标准与跨目标头文件检查（C11 / C++11 / C++17 / RV32IM freestanding C11）
./tools/check_headers.sh

# 3. 编译边界检查（core/ 零外部依赖，apps/ 零宿主/LVGL/引擎私有头文件）
./tools/check_boundaries.sh

# 4. 桌面双模式与无头回归测试（M3 起启用）
cmake -S . -B build-desktop -DCARTOS_SANITIZE=ON
cmake --build build-desktop -j
ctest --test-dir build-desktop --output-on-failure
```

编译警告基线：`-std=c11 -Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion -Wframe-larger-than=512`（对齐 `ibreader` 与 `libweread` 的嵌入式栈纪律）。

---

## 7. 明确留待 Phase 1 处理的事项（防 Phase 0 范围蔓延）

以下工作**刻意不塞入 Phase 0**，但接口已在 v0.3 预留妥当：
- RV32IM 解释器实现（独立建仓 `PseudoPower/cartvm`）与 `.cart` 二进制打包格式最终编码；
- `weread` 客户端迁移至方案 C（`crypto.v1` + `archive.v1` + Guest 协同协程）；
- SD 卡热推开发工具与外部可替换 SD 卡 Launcher；
- Linux `.so` 动态模块加载器与非墨水屏板卡（OLED/LCD）参考端口。

Phase 0 结束的标志是：**M1–M4 全部验收项通过，且 `apps/` 中 3 款参考卡带在不改动任何业务逻辑源码的情况下，只等待 Phase 1 换上 RV32IM 工具链即可编译为 `.cart` 字节码运行。**
