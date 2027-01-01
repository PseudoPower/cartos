# CartOS Phase 0 实施计划（Implementation Plan）

> **目标**：在不引入 RV32IM 虚拟机解释器的前提下，先把 **CartOS Core（`libcartos.a`）**、**核心生命周期与异步安全不变量**、**最小服务 ABI v0.1**、**macOS / Linux 双模式原生宿主**以及 **ESP32-S31（`470`）参考真机闭环**全部跑通并建立可重复回归测试体系，为 Phase 1 零业务改动切换 RV32IM VM 奠定可靠基石。
>
> **参考规范**：[架构与详细设计（v0.6）](design.md) · [宿主核心头文件](../core/include/cart_host.h) · [R1](2026-12-31-review-r1.md) · [R2](2026-12-31-review-r2.md)

**当前可运行**的 [头文件与规则检查](../tools/check_headers.sh) 覆盖结构布局、预算模型、加载引用、时限、首项诊断和失败通知、普通事件轮转、Surface 边界及[资源账本](../tests/test_memory.c)。内核本身只用 C11，原生并发测试用 pthread 实现 HAL 锁。T01–T17 与 [T18–T25](#61-资源账户回归) 是各里程碑的验收要求。M1 的内核与 T00–T14、T18–T21、T25 已实现。M2 的 T15、T22 和 T16 的 M2 部分也已实现。M3 的桌面宿主、真实服务、T23 和 T16 的其余部分已实现，见 [M3 实施计划](m3-plan.md)。真机集成（M4）与现网双入口切流计划见 [M4 与双线合流实施计划](m4-plan.md)。

---

## 1. 里程碑拆分策略（Phase 0a → 0b → 0c）

Phase 0 分成 **4 个递进的里程碑**，分别验证 CartOS Core 的行为、ABI 编解码、LVGL/SDL 桌面适配和 ESP32 真机集成。每个里程碑都可以独立编译和回归验收。

| 里程碑 | 阶段名 | 核心产出 | 外部依赖 | 退出门禁 |
|---|---|---|---|---|
| **M1** | **Phase 0a：无头纯内核** | `core/`（`libcartos.a`）+ `mock_runner` + `mock_loader` + 全离线内核测试 | **零外部依赖**（仅标准 C11） | T01–T14 和 T18–T21 通过（含 R1、R2、独立 ASan/UBSan 与 TSan 构建、栈及 Core 分配预算） |
| **M2** | **Phase 0b-1：ABI + 静态执行器 + Profile** | `abi/`（`ui.tree/audio/reader/catalog` v1）+ `native_runner` + `static_loader` + `profiles/` + 无头测试替身 | 仅标准 C11 + CMake | T15、T22 无头闭环，含版本、配额和依赖边界检查 |
| **M3** | **Phase 0b-2：桌面原生宿主（macOS / Linux）** | `ports/posix_sdl` + `modules/{ui_lvgl,mod_ibreader,mod_audio}` + `hosts/desktop` + 3 个参考卡带 | POSIX、SDL2、LVGL、`ibreader`、`inkbook` | `--launcher` 与 `--app` 双模式及 T16、T23 通过，切卡带音频不断音 |
| **M4** | **Phase 0c：ESP32-S31 (`470`) 真机闭环** | `ports/esp32_470` + `hosts/esp32_470_ref` | ESP-IDF 6.1、`eink_bsp`（外部只读） | T17、T24 通过，连切 100 次 RAM/PSRAM 零净增、I4/I1 零拷贝翻页、后台播音稳定 |

---

## 2. M1（Phase 0a）：无头纯内核 `libcartos.a` 施工图纸

### 2.1 文件规划

```text
cartos/
├── CMakeLists.txt                   # include(CTest)；BUILD_TESTING=OFF 时只构建 cartos_core
├── core/
│   ├── CMakeLists.txt               # 产出静态库 cartos_core (libcartos.a)，仅暴露 core/include
│   ├── include/cart_host.h          # 唯一公开头文件（v0.6）
│   └── src/
│       ├── cart_rules.h             # 已有私有规则，主循环复用加载引用、计时、诊断与派发逻辑
│       ├── cart_mem_internal.h      # 已有定容账本与生命周期内部接口
│       ├── cart_mem.c               # 已有静态授予计算、账户激活、票据与统计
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
├── tools/check_headers.sh           # M1 负责维护，当前可独立运行
└── tests/
    ├── test_contracts.c             # ABI 与 ILP32 容量模型
    ├── test_rules.c                 # 不依赖完整内核的规则回归
    ├── test_memory.c                # 已有独立账本与并发预留回归
    └── test_core.c                  # 14 组全离线内核回归测试（含可控时钟与多线程压测）
```

### 2.2 内部核心状态与锁纪律（防死锁 / 防 UAF / 防锁反转）

`struct cart_host` 内部严格划分**主线程独占区**与**跨线程共享区**：

| 子结构 | 线程所有权 | 同步方式 | 关键不变量 |
|---|---|---|---|
| `services[]`（最大 32 槽） | 主线程装配后只读 | 启动 Worker 前冻结 | ID 从 1 开始，按 id - 1 索引。借用描述符、策略和上下文到 destroy 返回，允许同 `name` 不同 `version` 共存；拒绝重复 `(name, version)` |
| `handles[]`（默认 256 槽） | **主线程独占创建/读取** | `CART_SCOPE_APP` 严禁跨线程创建 | 槽位代际 `gen` 16 位回绕时跳过 `0`；`reap_app()` 批量提取并调用 `dtor`。归还时的代际、作用域校验与摘除在同一 `sys.lock_fn` 临界区内完成，`dtor` 在锁外调用 |
| `event_queue`（默认 64 槽） | 主线程消费 / 多线程 `post` | `sys.lock_fn` 短临界区 | Coalescing 键为 `(type, source_svc_id, target_app_gen, coalesce_key)`；入队前只放行 `UI`、`SERVICE`、`KEY`、`TIMER`，再校验 `target_app_gen` 与 `shutting_down` |
| `async_slots[]`（默认 16 槽） | 主线程预留与交付 / Worker 完成 | `sys.lock_fn` 短临界区 | **严禁在持锁期间调用 `resource.dtor()`**；所有过期/取消/失败析构一律先出锁再调用 |
| `lifecycle` & `preflight` | **主线程独占** | 无锁（单线程确定性） | 单候选共用宿主的 888 B 清单缓冲，ID 和参数按值保存。失败快照独立于 FIFO，加载引用只移动 |
| `app_gen`（32 位单调） | 主线程递增 / 跨线程读 | 递增与读均在 `sys.lock_fn` 内 | 永不为 `0`（`0` 保留给 `CART_APP_GEN_SYSTEM`）；先标记旧代际不再接收事件，`runner.load` 成功且账户准入后递增并激活，不回绕 |
| `cart_mem_ledger_t` | 主线程激活和关闭，服务线程预留、提交、归还 | 与代际共用 `sys.lock_fn` | 64 个槽，RV32 共 1,616 B。仅 `_locked` 函数由持锁调用方使用，公开票据 API 内部加锁。锁外分配和析构 |

### 2.3 `cart_host_pump()` 单拍核心逻辑检查点

1. **先检查停机，再轮询一次候选。** `begin_inspect` 成功才持有非零 ID。`poll_inspect` 只向宿主复用的清单缓冲写入。`PENDING` 不阻塞前台。用独立的请求 ID、清单与 `is_xip` 调用 `cart_host_check_manifest`。通过后将加载引用移入 `pending_switch`。失败归还候选，保存首项快照。发起应用的 `pending_launch_fail` 派发前拒绝新请求（`CART_ERR_BUSY`），拷出原事件后才清槽。冷启动按模式回落或结束。
2. **每拍最多一次 step。** 复用 `cart_rules.h`。在派发、续跑前以及每次返回后检查事件墙钟和累计执行时间。先计最后一拍再解释返回值，包括 `WAITING`、`EXITED`。单拍耗尽只让出。普通事件在最后一次单拍检查通过后才出槽，未通过则留在原处并置 `needs_more`。传入最早非零截止时间。暂停按独立墙钟和剩余指令授权处理，墙钟从 `PAUSE` 首次 step 起算，`BUDGET_HIT` 扣除整次授权。详见设计 §4.2。
3. **优先完成原事件。** 已切片的 `START`、普通事件或 `PAUSE` 均传 `NULL` 续跑。`RUNNING` 边界先处理待切换，再派发失败事件，最后按上次普通派发轮转 FIFO 与 READY，完成槽按游标循环取。新应用首次 `START` 完成前禁止普通派发。
4. **唯一持有者与回落。** 按设计 §5.2 从 `candidate_pf → pending_switch → loading → active` 移交。进入暂停前退出、故障或停机须撤销所有非活跃目标。正常退出走 home，故障走 fallback，停机无后继。进入暂停后即使超限或故障也继续原切换，停机除外。未拿到正文时归还 NULL，拿到后归还原指针，成功装载的镜像先 unload。
5. **先封闭旧代际再卸载。** `on_app_unload` 解绑 UI、撤销排队任务并请求在途任务停止。清通知和旧切片、摘下异步资源并锁外析构、回收 APP 句柄、卸载和归还镜像、过滤旧 FIFO。输入引用存活到实际读完。停机由产品入口在 destroy 前完成生产者的 join。
6. **量化内存。** M1 用实际私有类型替换 `tests/test_contracts.c` 的规划槽模型。记录 HAL 分配净额、峰值及各表高水位，RV32 默认配置下 Core 自有 RAM 目标 ≤ 20 KiB。建核失败逐点注入，确保已分配内存全部回滚。完成初始化后禁止按事件、预检或切换临时扩表。

#### M1 账本接入

- 在 `cart_host` 内原位清零一份 `cart_mem_ledger_t`，引用宿主的配置副本和 32 项服务指针表。实现 `cart_host_memory`，将已有 [cart_mem.c](../core/src/cart_mem.c) 链入 Core。注册时保留 Profile 赋予的服务限制，启动工作线程后不能修改策略。
- 按设计 §3.6 的结构校验和诊断顺序接入 `cart_mem_plan`。资源字段非法时提前结束，额度不足在 RAM 和镜像检查之后报告。复用 `cart_report_issue` 保留首项并遍历全部问题。预检不写账本。候选通过时将 `resources` 的 8 B 值随加载引用一起移交，禁止持有清单临时指针。
- `runner.load` 成功后，在发布新代际的同一临界区执行 `cart_mem_activate_locked`。授予成功才发 `START(arg0 = grant_bytes)`，payload 不变。若旧代际占用使最低额度暂不可用，锁外 unload 和归还镜像，按加载失败回落或结束，不向已退出的前台发失败事件。
- 服务入口按值接收账户。异步路径先占完成槽，再由服务为输入副本、临时空间及输出分别预留，成功后才能入队。任一步失败都要退还此前取得的票据、引用和完成槽。旧代际关闭时同锁执行 `cart_mem_retire_locked`，停机传 true 并阻止各池继续预留。仅在最后一个引用释放底层对象时退账。
- M1 验收同时包括下表和 §6.1 的 T18–T21。记录 `cart_mem_snapshot` 及 HAL 的物理分配统计，分别核对预留峰值和实际占用。

### 2.4 M1 必过 14 组单元测试（`tests/test_core.c`）

| 编号 | 用例名 | 覆盖契约与来源 |
|---|---|---|
| T00 | `test_t00_create_oom_and_zero_runtime_alloc` | 建核失败回滚、非法配置与初始化后零运行期分配。**R3-7** 首次 HAL 分配前拒绝无法用 `size_t` 表示的句柄、事件和异步表字节数（`cap > SIZE_MAX / sizeof(slot)`）。64 位宿主用辅助函数按 32 位上限核对边界。**R3-6** `supported_abi_ver` 为 0、没有执行器、执行器只填了部分函数或占用 0 号项时创建失败 |
| T01 | `test_handle_gen_type_scope` | 句柄代际防 UAF、类型错配返回 `NULL`、`APP` 回收而 `SYSTEM` 存活。**R3-4** Guest 归还 `SYSTEM` 句柄返回 `CART_ERR_DENIED`，归还被拒、切换应用、最终 destroy 后析构计数依次为 0、0、1，`APP` 句柄仍可归还 |
| T02 | `test_r1_p1_stale_async_resource` | **R1-P1-1**：A 渲染完成前切到 B，放行后 B 无新增句柄/事件，缓冲 `dtor` 恰好调用 1 次；另覆盖 `READY` 未交付前切换 & 句柄表满两条路径。**R2-3** 在 Worker 取到文档后设屏障，覆写请求原文，再分别关书、卸载。旧 ID 立即失效，Worker 仍读原值，最后引用释放才析构一次。同步入队失败与排队取消也要归还副本和引用，同代际取消仍须收到一次取消终态 |
| T03 | `test_r1_p1_start_before_system_event` | **R1-P1-2**：队列容量=1 且存 1 条系统通知，切到 B 且 `START` 首拍 `BUDGET_HIT`；断言严格收到 `START -> NULL -> 系统通知`，`START` 仅 1 次，`needs_more` 全程准确。**R3-5** 向空、半满和全满队列投递 `START`、`PAUSE`、`ASYNC_DONE`、`LAUNCH_FAILED` 以及未定义的类型值（0、9、65535）均返回 `CART_ERR_INVALID`，队列内容、唤醒次数和 Runner 日志不变（同时覆盖 T06 的完成通道），四种普通类型照常送达 |
| T04 | `test_r1_p1_deadline_slow_load_sla` | **R1-P1-3**：模拟 16 ms 调度周期、4 ms 单拍上限、50 ms 异步慢加载与死循环卡带；断言单拍不越界、墙钟达到 300 ms 后首次检查即强杀、`< 500 ms` 完成 Flash 兜底 Launcher 启动。**R2-2** 关闭执行时限隔离墙钟，299→301 ms 返回 WAITING 或 EXITED 均故障，288 ms 让出后 304 ms 不再调用 step。另测累计执行恰达 100 ms 与跨 32 位时间戳。**R3-1** 单拍上限 4,000 µs，时钟依次读到 0、3,999、4,000 µs，KEY 当拍不派发但 `needs_more`，后续恰好交付一次，事件墙钟从实际派发起算，4,001 µs 作对照。未派发时切换则丢弃旧代际事件、保留系统事件，停机不再派发 |
| T05 | `test_r1_p2_multi_service_coalesce` | **R1-P2-1**：音频 10 / 传感器 20 / 音频 30（键均为 1）合并为音频 30 + 传感器 20；键=0 保留全部 3 条；旧 `target_app_gen` 事件投递返回 `CART_ERR_STALE` |
| T06 | `test_r1_p2_async_slot_full_fifo` | **R1-P2-2**：`svc_start` 受理后用普通事件填满 FIFO 再完成，终态恰好送达 1 次，重复完成返回 `CART_ERR_STALE`，槽位复用；槽满时 `svc_start` 同步返 `CART_ERR_BUSY`。**R2-6** FIFO 和 READY 持续补充 128 次普通派发，断言严格交替。低编号槽立即复用，最后一个 READY 槽仍在 `2 × cap` 次内送达，续跑不改变轮次。**R3-1** 同一时钟边界下 ASYNC_DONE 恰好交付一次且不失去轮次，单槽的句柄表和异步表在同代际可复用。未派发时切换或停机，资源恰好析构一次 |
| T07 | `test_r1_p2_launch_args_and_blob_read` | **R1-P2-3**：64 B 参数返回后立即覆写原缓冲仍读到原值；65 B 同步返 `CART_ERR_OVERFLOW`；1 KB `CART_TYPE_BLOB` 经 `blob_read()` 分块读并自动回收 |
| T08 | `test_preflight_keeps_foreground_alive` | 候选卡带缺服务 / 版本不兼容（仅 v2 求 v1） / 授权拒绝 / RAM 或镜像超限 / 架构错配；断言原前台未收 `PAUSE`，句柄/代际/在途请求完整保留，且满 FIFO 下仍收到 `CART_EV_LAUNCH_FAILED`。**R2-5/7** 请求 B 读到 C，A 续跑时再请求 C 必须 BUSY，B 的 ID、非法清单原因及 64 B 快照不被覆盖。交付后再受理 C，若也失败则收到独立诊断。**R3-1** 同一时钟边界下 LAUNCH_FAILED 恰好交付一次，交付前新请求保持 BUSY |
| T09 | `test_two_stage_loader_toctou_and_cancel` | Stage 1 预检通过后 Stage 2 模拟拔卡/文件变更返回 `CART_LOAD_ERROR`，触发正确回落；预检期间原应用故障时取消 `candidate_load_id` 无泄漏。**R2-1** begin_inspect 同步失败不释放，正文未交付取消只释放 NULL，runner.load 失败释放原 buf，成功则先 unload 后归还。每个成功 inspect 恰好释放一次，迟到 I/O 不得提交结果。**R3-3** 整机冷启动时 `cart_host_start` 遇到同步 begin_inspect 失败后加载 fallback，未取得的 load_id 不调用 release |
| T10 | `test_service_version_and_policy_parity` | 同时注册 `reader` v1/v2 时绑定准确；仅注册 v2 时预检与 `svc_bind` 均拒绝 v1（`CART_ERR_VERSION`）；`authorize_svc` 拒绝返回 `CART_ERR_DENIED`。**R2-7** 用 RV32IM Mock Runner，按目标身份遍历 Audio 对设计 §3.6 样例的 reader、archive、crypto 三项必需缺失及可选 frontlight，首项为 reader。仅缺可选项通过。清单非法终止遍历。非 XIP 镜像上限为 0 或刚好等于大小通过，超 1 B 拒绝，XIP 携带非零大小非法。**R3-6** Native 清单的 `image_bytes` 非 0 或未标记 XIP 时均拒绝 |
| T11 | `test_launcher_home_vs_fallback_halt` | 整机模式正常退出回 `home_app_id`，故障直切 `fallback_app_id`；模拟 `fallback_app_id` 自身加载失败/故障，进入 `CART_STOP_FALLBACK_FAILED` 无重试死循环。**R2-1** A 在 RUNNING_SLICE 等待时 B 预检通过，再分别注入 A 故障、退出、shutdown，B 仅一次 `release_load(id, NULL)` 且无正文请求。分别断言后继为 fallback、home、无，B、home 和 fallback 的 ID 各异 |
| T12 | `test_single_app_mode_lifecycle` | 单应用模式拒绝 `launch_app`（`CART_ERR_DENIED`）；正常退出返回 `CART_STOP_APP_EXITED`；预检/加载/运行故障分别返回对应 `CART_STOP_*`。**R3-3** 冷启动时同步 begin_inspect 失败后停止为 `CART_STOP_PREFLIGHT_FAILED`，未取得的 load_id 不调用 release |
| T13 | `test_pause_budget_and_wall_cap` | 卡带在 `CART_EV_APP_PAUSE` 死循环时，触达 `pause_budget_insns` 或 `pause_wall_timeout_ms` 即强行推进卸载，不卡住切换。**R2-2** `max_time_us = 0` 时仍传暂停绝对时限。总量 20,000、每拍 8,000 时授权 8,000/8,000/4,000。暂停最后一拍过期、故障和正常退出均继续 B，不转 fallback。**R3-2** 两拍间隔 16、30、33 ms 时 PAUSE 首次派发恰好一次，首次截止为派发时刻加 30 ms，续跑不延长。单拍截止推迟首次调用时墙钟不起算。墙钟上限为 0 时只受指令限制，指令总量为 0 时不派发 PAUSE |
| T14 | `test_two_phase_shutdown_multithread` | 多线程 Worker 并发 `post_event` + `complete_async` 期间执行 `cart_host_shutdown -> join workers -> cart_host_destroy`，分别检查内存错误和竞态，断言资源计数归零。**R2-3** 在 Worker 持有文档、加载器持有 I/O 时停机。原请求可覆写，旧句柄已失效，放行后输入和迟到输出各回收一次，全部生产者退出后才 destroy。**R3-8** destroy 在 SYSTEM 析构后核对三个池：任一池仍有预留或提交量时返回 `CART_ERR_BUSY`，不释放内核内存，宿主保持有效；清偿后再次调用返回 `CART_OK` 并全部释放 |

---

## 3. M2（Phase 0b-1）：ABI v0.1、`native_runner`、Profile 与依赖门禁

> 实施步骤、待定决策与验收细节见 [M2 实施计划](m2-plan.md)。

### 3.1 交付清单

1. **ABI v0.1 契约与紧凑二进制编解码（`abi/`）**：
   - `abi/include/cart_abi_wire.h`：小端定长编解码辅助（零未对齐强转，兼容 RV32IM 与 arm64）。
   - `abi/include/cart_ui_v1.h`：`ui.tree` v1 操作码、12 个基础控件和 ListView 的类型 ID、属性枚举、Patch 批量编码器与 `CART_EV_UI` 解码器。
   - `abi/include/cart_audio_v1.h`：`audio` v1 操作码与状态结构体。
   - `abi/include/cart_reader_v1.h`：`reader` v1 操作码、排版样式参数、分页位置与目录分片协议。
   - `abi/include/cart_catalog_v1.h` 和只读 `modules/mod_catalog`，实现设计 §6.5 的 `LIST(offset, limit)`，配套 Launcher 客户端桩。
   - 按设计 §6.1 固定 Surface 契约。`cart_surface_valid` 校验行距、容量与引用回调，I1 高位在前、I4 偶数 x 在高半字节，零表示黑。M2 提供带填充和边界哨兵的像素夹具，M3 复用。
   - `catalog.v1` 返回静态授予值与降级标记。SDK 从 START 的 `arg0` 读取实际额度并保留原 payload，支持 `CART_ERR_QUOTA`，不暴露账本、账户 ID 或原生票据。
   - `abi/include/cart_guest.h`：面向卡带开发者的统一入口（Phase 0 `native_runner` 经线程局部或上下文指针转发到 `cart_guest_ops_t`，Phase 1 改为 RV32IM `ecall` 桩，**卡带源码零改动**）。
2. **`runtime/native/` 与 `runtime/static_loader/`**：
   - `native_runner`：通过 `cart_app_entry_t` 注册受信任 C 卡带，支持协同多拍状态机，直接调用 `cart_guest_ops_t`。
   - `static_loader`：从与目录服务共用的静态应用表（注册 ID、展示名、清单、入口）提供 `cart_manifest_t`（`is_xip = true`）与入口描述符，完全符合两段式 `cart_app_loader_t` 接口。
3. **`profiles/`**：
   - 提供 `Minimal`、`Standard`、`Reader`、`Audio`、`Desktop` 五份构建预设与模块注册辅助函数。采用参考 Launcher 时额外注册 `catalog.v1`，无头 CI 用测试替身覆盖后续阶段服务。
   - 每份配置显式生成 `cart_mem_profile_t` 和各注册项的 `cart_mem_policy_t`。新池与子限额为 0 表示禁用该项，服务子限额要完全服从 APP 总额时填 `UINT32_MAX`。移植旧配置时逐服务核对。静态 Manifest 生成器按设计 §3.7 解析字节数，缺失补 0，拒绝非法数值与矛盾声明。
4. **`sdk/`**：
   - `sdk/ui_builder/`：轻量声明式 Patch 组装辅助（自动分配稳定 `node_id`、批量提交）。
   - `sdk/reader_ui/`：`libreader_ui_guest` 骨架（正文 `Canvas`、翻页手势）。`BookSettingsSheet` 和虚拟化目录抽屉随 M3 的真实后端实现。
5. **编译期 + CI 边界门禁**：
   - CMake 目标 `cartos_app_sdk` 仅 `PUBLIC` 暴露 `abi/include` 与 `sdk/include`，**绝不链接 `cartos_core`、`lvgl`、`ibreader` 或任何 `modules/`**。
   - 新增脚本 `tools/check_boundaries.sh`：静态扫描 `core/` 仅含标准 C11 头文件、`apps/` 与 `sdk/` 零私有头文件引用，并运行 `cmake -DCARTOS_BUILD_CORE_ONLY=ON` 独立构建校验。

---

### 3.2 M2 无头集成验收

| 编号 | 用例名 | 覆盖契约与来源 |
|---|---|---|
| T15 | `test_headless_catalog_switch` | **R2-8/9** 无 SDL/LVGL，链接实际 Native Runner、静态加载器、服务桩和同一份 Launcher 客户端。分页列出两条以上记录，检查边界、缓冲不足、展示名和顺序。修改静态表后重启，移除 reader 或仅保留 v2，验证首项原因和禁用状态。分别改变 Launcher 与目标授权，确认按目标判定。强制启动仍失败且保留前台。换回 v1 后成功切入再返回。客户端只含公开 ABI/SDK |

## 4. M3（Phase 0b-2）：macOS / Linux 原生宿主与首批真实模块

### 4.1 交付清单

1. **`ports/posix_sdl/`**：
   - POSIX `cart_sys_hal_t`（`clock_gettime(CLOCK_MONOTONIC)` + `pthread_mutex` + `SDL_PushEvent` 唤醒主循环）。
   - LVGL SDL2 显示与输入驱动（默认 `680×1212` 模拟 `470`，命令行可配分辨率与像素格式）。
2. **`modules/ui_lvgl/`（实现 `ui.tree` v1）**：
   - 维护带稳定 `node_id` 的 Retained LVGL 控件表，实现首批 12 个基础控件。
   - 实现虚拟化 `ListView`（仅构建当前可见页 6~10 行，缺数据时回投 `LIST_REQUEST_RANGE`）。
   - `Canvas` 校验 Surface 并持有独立引用，I1/I4 使用无调色板的专用直绘路径，读取 `cart_refresh_hint_t`。禁止把裸像素直接作为标准索引图像。换页和卸载先解绑，最后一次绘制或异步读取结束才释放。
   - 控件树使用按 APP 归账的有界内存池。来自 reader 的页面只保留引用，独立 UI 图片另计。共享字体使用有容量上限和淘汰策略的 SYSTEM 池。
   - `on_app_unload` 销毁当前根 Screen 下全部控件并重置节点表。
3. **`modules/mod_ibreader/`（实现 `reader` v1）**：
   - 以只读 CMake 路径/子模块依赖外部 `PseudoPower/ibreader` 与 `PseudoPower/inkbook`。
   - 独立后台渲染 Worker 线程：渲染出 `I1/I4/L8` 缓冲后封装为 `cart_async_resource_t`，经 `cart_complete_async` 原子移交宿主；入队前复制参数并持有文档，`on_app_unload` 取消排队任务，运行中的任务自行归还输入，卸载不阻塞。
   - 为文档、排版和像素接入分配器适配或整块预留的专属池，按实际 stride 与对齐核算。票据跟随结果直到最后一次显示读取。额度不足优先取消预取，保留当前页。
   - 同步提供无头伪渲染替身 `mod_reader_stub` 供 CI 在无 `ibreader` 环境下测试兼容性。
4. **`modules/mod_audio/`（实现 `audio` v1）**：
   - `CART_SCOPE_SYSTEM` 后台音频线程（桌面版采用 SDL 音频或独立模拟解码线程），以非零 `coalesce_key` 按 ≤ 1 Hz 推播放进度，切卡带不断音；支持安全 `stop + join` 供宿主两段停机调用。
   - 仅跨应用播放链路允许申请 BACKGROUND 额度，音乐 APP 的 UI、封面和临时数据仍归 APP。停止播放或停机后归还后台票据。
5. **`hosts/desktop/`（`cartos-host`）**：
   - 完整支持 `--launcher`（整机模式）、`--app <id>`（单应用模式，校验拒绝跨应用切换与准确退出码）、`--headless-replay <script>`（无头确定性录制回放）以及诊断命令 `services` / `inspect` / `check`。
6. **首批 3 个参考卡带（`apps/`）**：
   - `apps/launcher/`：通过 `catalog.v1` 显示可用状态与原因，消费 `CART_EV_LAUNCH_FAILED` 处理启动复查失败。最近阅读只验收固定样例跳转。
   - `apps/inkbook_reader/`：基于 `libreader_ui_guest` 打开本地 `.ikb` 电子书，验证零拷贝翻页、目录分页与排版设置。
   - `apps/music/`：控制 `audio.v1` 播放/暂停/进度展示，退出或切进阅读器后验证音乐持续播放。

---

### 4.2 M3 像素与引用验收

| 编号 | 用例名 | 覆盖契约与来源 |
|---|---|---|
| T16 | `test_canvas_raw_rows_and_lifetime` | **R2-4** M2 用 I1 宽 9、I4 宽 3、stride 均为 3 的两行原始字节 `0F A5 CC / F0 5A DD`。I1 期望 `000011111 / 111100000`，I4 期望 `0,F,A / F,0,5`。M3 对照实际绘制的每个像素，填充和无效尾位不入画。延迟最后一次显示读取，切页、drop、卸载后旧页仍可读，完成后仅回收一次。另测拒绝短 stride、短缓冲和单边引用回调 |

## 5. M4（Phase 0c）：ESP32-S31 (`470`) 参考真机闭环

> 实施步骤、芯片级端口 `ports/esp32/`（通过 `eink_bsp` 能力查询同时覆盖 `470` 与 `397`）、与 `eink-firmware` 的同仓双入口接线及阶段 B 切流安排见 [M4 与双线合流实施计划](m4-plan.md)。与本节不同处以该计划为准：端口目录为 `ports/esp32/`；墨水屏部分在 `ports/esp32_eink/`；电子书的音频先使用无声输出端，470 在 S4b 接上喇叭，真机出声在 Cardputer ADV 上以 MP3 播放器验收（T27）；待机与唤醒由新增的 T26 覆盖。

### 5.1 交付清单与边界守卫

1. **`ports/esp32_470/`**：
   - ESP-IDF 6.1 组件配置（`idf_component.yml`）。按设计 §5.1 区分片内与 PSRAM 分配，使用 `esp_timer_get_time()`、FreeRTOS Mutex 与任务通知唤醒实现 `cart_sys_hal_t`。
   - 按内部 SRAM 与 PSRAM 分开校验固定基线、各动态池、Guest 槽和恢复预留。恢复内存先分配并与普通池隔离，静态授予不依赖瞬时堆余量。
   - 适配 `eink_bsp` 显示（EPDiy + `EpdContentPolicy` 将 `cart_refresh_hint_t` 映射为 A2/DU、GC16/GL16、全刷）、FT6336U 触控、TCA9555 实体键、震动马达与 I2S 音频。
   - **严格保持单向依赖**：`hosts/esp32_470_ref`（及未来 `eink-firmware` 产品入口）依赖 `CartOS` 和 `eink_bsp`，`core/` 与通用 `modules/` 绝不反向引用板级头文件。
2. **真机稳定性验收**：
   - 在 `470` 上跑通 `launcher <-> inkbook_reader <-> music` 闭环；
   - 编写自动化压力脚本连续切换卡带 **100 次**，分别记录每次切换前后 `MALLOC_CAP_INTERNAL` 与 `MALLOC_CAP_SPIRAM` 空闲字节与最大连续块，确认无泄漏、无碎片劣化；
   - 模拟 `fallback_app_id` 加载失败，确认宿主进入 `CART_STOP_FALLBACK_FAILED` 并正确拉起板级原生恢复界面。

---

### 5.2 M4 内存与回退验收

| 编号 | 用例名 | 覆盖契约与来源 |
|---|---|---|
| T17 | `test_470_memory_high_water` | **R2-4 与设计 §5.1** 在发布配置记录链接映射、分阶段堆快照、峰值和栈余量。开启音频连续翻页并跨应用快速切换，延迟旧任务与显示释放。最多两页、一个渲染任务，池满背压，无整页 L8/ARGB8888 中转。分别注入页面与装载分配失败，保住当前页或按阶段回落，恢复路径仍可用 |

- 在板级初始化后、建核后、装服务后、Launcher、开书、翻页峰值、后台播音和回到同一预热桌面时分别采样。每个阶段记录内部 RAM 与 PSRAM 的空闲、历史最低空闲、最大连续块、各任务栈余量及各池峰值。历史最低值只表示截至当时的峰值，阶段归因依靠分配跟踪。相交的 capability 统计不相加。
- 保存 `LV_BIN_DECODER_RAM_LOAD` 配置和实际分配轨迹。核对阅读 Surface 到 Canvas 共用像素地址，单列驱动与 LVGL 绘制区。100 次切换后等在途引用归零，同状态下各模块存活分配无净增，最大连续块无持续下降。

## 6. 统一构建与 CI 检查标准

### 6.1 资源账户回归

| 编号 | 里程碑与用例 | 验收条件 |
|---|---|---|
| T18 | M1 `test_profile` | WeRead 最低 1.5 MiB、期望 3 MiB。cap 为 1 MiB 时检查原因码及 expected/actual，1.5 MiB 通过并降级，6 MiB 仍只授予 3 MiB。覆盖单应用上限、总池上限、零值和期望低于最低值。预检不扣账 |
| T19 | M1 `test_accounting`、`test_capacity_and_overflow` | 分别击中单服务和跨服务总额。检查恰好满额、超 1 B、部分提交、超额提交、回滚、重复提交或归还、旧票据与复用槽、整数上界及 64 槽耗尽。物理分配失败与额度拒绝返回不同错误，完成槽可复用 |
| T20 | M1 `test_concurrent_reservation` | 8 个线程向 100 B 额度各申请 40 B，全部结束前不退账。恰好 2 个成功，峰值 80 B。再在宿主的入队前后注入失败，检查引用、票据和完成槽全部归还，TSan 无竞争 |
| T21 | M1 `test_draining`、`test_independent_pools` | 100 B 池中 A 预留 60 B、提交 10 B 后退场。B 最低 31 B 时 BUSY 且不发 START，最低 30 B 时授予 30 B。A 不能新增预留，迟到提交与归还不影响 B。拒绝越权使用 SYSTEM/BACKGROUND。停机后各池只能清偿，join 和析构后零占用 |
| T22 | M2 无头 Profile 与 Manifest | 同一清单走目录、CLI 检查逻辑和启动，静态结果一致，低于最低额度时保留前台。校验缺省字段、负数、非整数、越界与降级。向 START 传 64 B 参数，验证原值完整且 arg0 为实际授予值。卸载后准入失败按 T09/T12 回落，不能持久禁用目标 |
| T23 | M3 共享资源 | 扩展 `test_shared_surface` 到实际 reader、UI 与显示回调。共享页面只记原 APP 一次，最后一次读取后退账。共享字体、后台音频切换后保留，私有缓存和工作区释放。模拟第三方分配失败，禁止绕过额度回退普通堆 |
| T24 | M4 低内存恢复 | 联合 T17 连切 100 次，核对账本、模块池与物理堆分配记录，旧代际不累积。分别耗尽 APP 字节、票据和连续空间，检验取消预取、保留当前页与失败回落。内置 Launcher 无法启动时，验证独立预留的原生恢复界面仍可运行 |
| T25 | M1 `test_t25_mixed_runners` | 同一宿主装两个模拟执行器。原生桌面与 RV32IM 应用互相切换，`PAUSE`、`START` 和卸载各归其主。VM 应用退出回桌面，故障或加载失败回原生 fallback。自称 `native` 的复制镜像不触及任何执行器。未装 VM 的宿主报告架构不符及双方编号 |

### 6.2 构建与检查

以下命令按里程碑启用。当前头文件检查和 M1 命令可直接运行。M1 负责维护该脚本并交付 Core 构建、线程测试和 CMake 选项。M2 再交付边界脚本与独立无头集成目标。测试目标由 CTest 注册，空测试集视为失败。`-DBUILD_TESTING=OFF` 只构建 `cartos_core`，且不查找 Threads。`CARTOS_BUILD_CORE_ONLY` 仍表示只构建零依赖内核；M1 测试是否加入由 `BUILD_TESTING` 决定。

```sh
set -eu
# 当前可用，CI 设置 RISCV_CC 为 ESP GCC 路径。本机无交叉 GCC 时可用 Clang 做 RV32 语法和布局检查
./tools/check_headers.sh

# M1，未插桩的优化构建，单独执行栈帧检查
cmake -S . -B build-core -DCARTOS_BUILD_CORE_ONLY=ON -DCMAKE_BUILD_TYPE=Release -DCARTOS_CHECK_FRAMES=ON
cmake --build build-core -j
ctest --test-dir build-core --no-tests=error --output-on-failure

# M1，ASan + UBSan 与 TSan 各用独立构建目录，两个构建都包含 T14、T18–T21
for san in address-undefined thread; do
    cmake -S . -B "build-$san" -DCARTOS_BUILD_CORE_ONLY=ON -DCARTOS_SANITIZER="$san"
    cmake --build "build-$san" -j
    ctest --test-dir "build-$san" --no-tests=error --output-on-failure
done

# M2，无 SDL/LVGL 环境，T15、T22 与 T16 的原始行夹具
./tools/check_boundaries.sh
cmake -S . -B build-headless -DCARTOS_BUILD_HEADLESS=ON
cmake --build build-headless -j
ctest --test-dir build-headless --no-tests=error --output-on-failure

# M3，两个原生启动模式与 T16、T23 真实模块。M4 另提交 T17、T24 真机记录
cmake -S . -B build-desktop -DCARTOS_SANITIZER=address-undefined
cmake --build build-desktop -j
ctest --test-dir build-desktop --no-tests=error --output-on-failure
```

C11 警告基线为 `-Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion`。未插桩的优化构建另加 `-Wframe-larger-than=512`。Release 测试必须保留断言。ESP GCC 补充 `-fstack-usage`，核查预检缓冲未上栈。

---

## 7. Phase 1 与 Phase 2 的分工

- **Phase 1** 实现 RV32IM 解释器与 `.cart` 打包、SD 热推和可替换 Launcher。WeRead 仍使用可选 `mod_weread` 与 `weread.v1`，只验证 Guest 协程等待、取消与副栈峰值。
- **Phase 2** 补齐 `http.v1`、`fs.v1`、`kv.v1`、`timer.v1`、`archive.v1`、`crypto.v1` 和通用阅读内容源句柄。按设计 §6.4 迁移私有协议，替换 `on_dl_body` 累积 `raw_body` 以及下游整章读取。通过大于沙箱的章节与固定固件只换卡带两项回归后，才算完成方案 C。Linux 动态模块与其他显示端口也留在本阶段。

Phase 0 结束的标志是：**M1–M4 全部验收项通过，且 `apps/` 中 3 款参考卡带在不改动任何业务逻辑源码的情况下，只等待 Phase 1 换上 RV32IM 工具链即可编译为 `.cart` 字节码运行。**
