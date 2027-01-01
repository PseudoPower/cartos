# M4 与双线合流实施计划（ESP32 同仓双入口、现网解耦与阶段 B 切流）

> **状态**：待实施。基线为 CartOS M3 完成态（`4b5f2b1`）、`cartvm` V2（`fa80abc`）、`eink-firmware` v0.1.0 后主干（`9a305ac`）。
>
> **上游文档**：[架构设计](design.md)（§3.3、§6.4、§7.3、§8）与 [Phase 0 实施计划 §5](phase0-plan.md#5-m4phase-0cesp32-s31-470-参考真机闭环) 规定契约与验收指标；[M3 实施计划](m3-plan.md) 与 [构建和运行 `.cart`](../sdk/cart/README.md) 提供桌面模块与字节码底座。本文规定现网与下一代双线并行期怎么管、按什么顺序解耦与接线、怎样算切流完成。标有“新定”的内容由本文拍板。

## 1. 双线管理总纲与三步止血路线

**现状基线**：`cartos` 已完成 M1（纯内核）、M2（ABI / Native Runner / Profile）、M3（`cartos-host` 桌面宿主、`mod_font`、`ui_lvgl`、`mod_ibreader`、`mod_audio`、三款参考应用），以及 `cartvm` RV32IMC 解释器和 `.cart` 打包/加载链（尚未接入 `cartos-host` 与真机）。现网 `eink-firmware` 已完成 `components/eink_bsp`（v1.0 纯 C11 零反向依赖契约）及 `main/` 板型宏清零，微信读书已运行在 `ibreader` + `weread-app` 之上。

双线并行的主要风险不是开发慢，而是**业务双写**和**追赶移动靶**。管理策略是将“两条产品线”按**三层代码边界**拆开治理，用“阶段 B 切流”把止血点前置。

### 1.1 三层代码治理

| 层级 | 对应仓库与模块 | 管理策略 |
|---|---|---|
| **1. 共享核心资产层**<br>*(写一次，两代通吃)* | `inkbook`、`ibreader`、`libweread`、`eink-firmware/components/eink_bsp` | **主力投入区**。现网的排版与目录/锚点修复只进 `ibreader`，微信读书协议/同步/离线修复只进 `libweread`（保持纯 C + `wr_hal_t`，不混入 FreeRTOS/LVGL），硬件波形、触控、休眠与功耗调优只改 `components/eink_bsp`。上下游采用**单向固定 Commit（Pin Commit）**消费，严禁拷贝源码。 |
| **2. 现网壳层（Gen 1）**<br>*(受控迭代，架构封顶)* | `eink-firmware/main/{boards,ui,business/reader}`、`weread-app` 中的 `ibr_provider_t` 视图绑定 | 仅交付线上修复与直接影响留存的轻量体验。**立即冻结**旧 SD 卡原生 ELF 插件体系扩张；新增业务状态须写成纯 C 逻辑下沉，现网 LVGL 页面只做薄视图绑定。每次给现网新增交互能力，须同步做“反向契约检查”，确认 `ui.tree.v1` / `reader.v1` 可表达。 |
| **3. 下一代平台层（Gen 2）**<br>*(契约先行，寄生合流)* | `cartos`、`cartvm` | 不另起新固件仓重做分区、OTA 与电源管理；先在桌面 `cartos-host` 闭环 `.cart` 混用，再通过同仓双入口寄生进 `eink-firmware`。达到阶段 B 切流线前，不背现网细碎 UI 排期。 |

### 1.2 三阶段切流分水岭

1. **阶段 A（M4：桌面 `.cart` 混用 + 真机双入口底座探底，S0–S4）**：桌面 `cartos-host` 接通 `.cart` 与统一应用来源；`eink-firmware` 增加 `CONFIG_EINK_RUNTIME_CARTOS` 双入口构建（`470-cartos`、`397-cartos`），在真机跑通 `launcher` / `inkbook_reader` / `music`（原生 + `.cart`），完成 T17 / T24 内存水位、待机唤醒与 `cartvm` 真机测速。
2. **阶段 B（Phase 1 止血点：`mod_weread` + `weread.cart` 追平切流，S5–S7）**：**不等方案 C 完成**，宿主先静态编入过渡模块 `mod_weread`（直接复用现网稳定的原生 `libweread`），将微信读书控制面与 UI 迁入 `weread.cart`。一旦 `470` / `397` 核心阅读、同步、离线缓存和待机体验追平现网，**现网旧 UI 壳层与旧 C++ 本地阅读栈即刻转入仅修严重 Bug（Maintenance Only）**，终结双线分裂。
3. **阶段 C（Phase 2 方案 C：协议彻底入卡带，不在本计划内）**：战线统一后，再补齐 `http.v1` / `fs.v1` / `kv.v1` / `timer.v1` / `archive.v1` / `crypto.v1` 与 Guest 协同协程，重构 `libweread` 编入 `weread.cart`，移除宿主 `mod_weread`，实现微信读书改协议只换卡带不刷固件。

---

## 2. 现网未解耦清单与分期处置（审计基线）

对当前 `eink-firmware`（`9a305ac`）、`libweread` 与 `weread-app` 代码及依赖门禁的核查结果显示，全仓尚有 10 处未解耦点，其中只有部分阻塞 M4 与阶段 B，其余刻意延后至阶段 C，避免扰动现网稳定性。

### 2.1 `eink-firmware` 未解耦项

| 序号 | 位置与现状 | 阻塞阶段 | 处置方案 |
|---:|---|---|---|
| 1 | **`main/business/weread/{weread_service,weread_reading,weread_library}.{h,cc}`**：约 3000+ 行旧版 C++ WeRead 死代码，`main/CMakeLists.txt` 已不编译，`weread_service.*` 全仓零引用；其余两文件仅被未纳入自动门禁的旧主机脚本 `tools/firmware/test_weread.{py,cc}` 引用 | 清理噪音 | **S1 直接连同 `tools/firmware/test_weread.{py,cc}` 删除**，并在 `TODO.md` 与 `docs/weread-470.md` 标明退役。 |
| 2 | **`main/boards/*`**（`tools/checks/dependency_boundaries.json` 中的 `board_assembly` 例外）：`wifi_board.cc`、`metalio_*_board.cc`、`frontlight.cc` 等反向引用 `main/ui/*`、`sysmgmt/power/*`、`infra/storage/settings.h` | 阻塞 `CARTOS` 复用意图 | **不强拆现网旧 `main/boards/`**；`CARTOS` 模式彻底绕开 `main/boards/`，直接消费零反向依赖的 `components/eink_bsp`（v1.0 纯 C11 契约）。 |
| 3 | **`main/sysmgmt/*`**（`dependency_boundaries.json` 中的 `system_presentation` 例外）：`application.cc`、`power_lifecycle.cc`、`power_policy*.cc`、`firmware_update.cc` 直接调用现网 `ui/`（`UiInitializeApplications`、`UiPauseStandbyApplications`、`LVAdapterDisplay::ShowPoweredOffScreen`、`TtfConvertCancel`、`ui_dispatch.h`） | **阻塞 M4 双入口** | **S1 抽出 `RuntimeLifecycleHooks` 回调表**，将 `system_presentation` 例外清零，让 `LEGACY` 与 `CARTOS` 共用同一套 `PowerPolicy`、LP 待机排空、`SdAccessTransaction` 与 OTA。 |
| 4 | **`main/ui/apps/weread/weread_screen.cc`**（`WraBackendHttpRequest`）：UI 文件直接操纵 `PowerNeedHold`、`Board::EnsureNetworkReady`、`WifiStation`，并用 `strncmp` 硬编码匹配 `/book/chapterdownload`、`/book/chapterInfos`、`/login`、`/wxticket` 决定是否从 AppIdle LP 唤醒 Wi-Fi | 阻塞 `CARTOS` 网络策略复用 | **S5 下沉为 `ports/esp32` / `infra/network` 的通用传输能力**：按调用方的交互优先级标志（前台交互 vs 后台同步）自动持 `PowerNeedHold(PowerNeed::ForegroundNetwork)` 唤醒 `WifiRadio`，严禁匹配任何业务 URL。 |
| 5 | **`main/ui/apps/weread/ibr_pal_font_esp32.cc`**：字体 PAL 错放在应用 UI 目录，反向引用 `ui/apps/book/book_font_runtime.h`、`book_reader_prefs.h`、`fontpack_lvgl.h` 并硬编码 `kRetainedIbrUiLiterals` | M4 不应沿用 | **M4 不复用该文件**；`CARTOS` 模式直接使用 `cartos/modules/mod_font`（内置 `stb_truetype`），以 `esp_partition_mmap` 零拷贝读取 Flash 字体分区（或单槽 10 MiB `user_font` 分区），与现网 `fontpack_lvgl` / FreeType 解耦。 |
| 6 | **`main/CMakeLists.txt` 全局 `--wrap` 与 LVGL 编译冲突**：现网依赖 `lvgl__lvgl`（`LV_STDLIB_CLIB`）+ `-Wl,--wrap=lv_malloc_core` + I1 源补丁；CartOS `modules/ui_lvgl` 要求 `LV_USE_STDLIB_MALLOC=LV_STDLIB_CUSTOM`（由 `uil_mem.c` 定义 `lv_malloc_core` 并精确分摊 APP/SYSTEM 额度）且固定 8 位灰度输出 | **阻塞 M4 编译与额度** | **S3 通过 `CONFIG_EINK_RUNTIME_CARTOS` 与独立构建目标（`470-cartos`、`397-cartos`）在编译期彻底隔离**：`CARTOS` 目标不编译现网 `main/ui/*`、`main/boards/*`、`main/business/reader/*`，不加 `--wrap=lv_malloc_core` 与 LVGL I1 补丁；保留 FatFS 与 NVS 的 `--wrap` 以维持待机排空和 `Flash -> I2C -> NVS` 锁序。 |

### 2.2 `libweread` 与 `weread-app` 未解耦项

| 序号 | 位置与现状 | 阻塞阶段 | 处置方案 |
|---:|---|---|---|
| 1 | **`weread-app/src/weread_provider.c`**（7941 行）：混入 FreeRTOS/pthread 锁、全局静态可变单例（`g_http_backend`、`g_platform_hooks`、`g_initial_client`），且书架、批量缓存、冲突状态机与 `ibr_provider_t` UI 树强绑定 | 影响阶段 B 写 `weread.cart` | **S5–S6 先把无 UI 业务编排收拢在宿主 `mod_weread`（提供 `weread.v1`）**，卡带 `apps/weread` 只用 `ui.tree.v1` + `reader.v1` + `weread.v1` 写视图与交互状态机；同时停止在 `weread-app` 内继续新增全局静态单例。 |
| 2 | **`libweread/src/{storage,ikc}/*`**（`wr_cache.c`、`wr_store.c`、`wr_sync.c`、`wr_ikc.c`）：绕过 `wr_hal_t` 直接调用 `fopen` / `stat` / `lstat` / `rename` / `remove` / `opendir` | 阶段 B 不阻塞；**阻塞阶段 C** | **阶段 B 暂不改动**（依赖固件 FatFS `--wrap` 与 `SdAccessTransaction` 保护）；留待 Phase 2（方案 C）抽为 VFS 回调对接 `fs.v1`。 |
| 3 | **`libweread/src/utils/{wr_crypto.c,wr_archive.c}`**：`#ifdef ESP_PLATFORM` 直接分支 `psa`/`mbedtls` 与 `miniz`/`zlib` | 阶段 B 不阻塞；**阻塞阶段 C** | **阶段 B 不动**；留待 Phase 2（方案 C）抽为可注入算子对接 `crypto.v1` / `archive.v1`。 |
| 4 | **`libweread/src/download/wr_chapter.c`**：`on_dl_body` 将整章压缩包累积进 `raw_body`（上限 4 MiB） | 阶段 B 不阻塞；**阻塞阶段 C** | **阶段 B 宿主 PSRAM 可承受，不动**；留待 Phase 2（方案 C）改为宿主句柄流式落盘解包，避免击穿 `.cart` 128–256 KiB 沙箱。 |

---

## 3. 关键取舍（新定）

| # | 问题 | 做法 | 理由 |
|---|---|---|---|
| **D1** | 固件仓库形态 | 不新建 `cartos-firmware`；在 `eink-firmware` 内增设 `CONFIG_EINK_RUNTIME_CARTOS` 与 `470-cartos` / `397-cartos` 构建配置，默认构建仍为 `LEGACY` | 复用同一份 Bootloader、分区表、OTA 升级链、Wi-Fi/NVS 与 `components/eink_bsp`；内测设备可通过普通 OTA 双向切换，硬件修复零双写。 |
| **D2** | CartOS ESP32 端口粒度 | 新增芯片级端口 `ports/esp32/`（取代原先按板命名的 `ports/esp32_470/`），只依赖 ESP-IDF 6.1 与 `eink_bsp` v1.0 公开头文件（`bsp_*.h`）；`cartos` 仓内保留极简 `hosts/esp32_ref/` 校验独立装配 | 运行期通过 `bsp_board_get_profile()`、`bsp_has_cap()` 与 `bsp_display_caps_t` 自动适配 `470`（ESP32-S31 并口 4bpp）和 `397`（ESP32-S3 SPI 1bpp），避免每加一块板子复制一套端口代码。 |
| **D3** | 显示像素路径 | `ui_lvgl` 保持 8 位灰度渲染到条带缓冲；`ports/esp32` 在 `cart_panel_t.flush()` 内按 `bsp_display_caps_t.native_format` 逐条带转换为 `I4`/`L8`（`470`）或 `I1`（`397`），映射 `cart_refresh_hint_t` 后异步提交 `bsp_display_ops_t.submit()` | 刷屏期间持 CPU 调频锁，零整屏 RGB/L8 中转帧（满足 T17），且复用了 `eink_bsp` 已验证的局部/全刷与灰度极性转换。 |
| **D4** | 字体加载与归账 | `ports/esp32` 用 `esp_partition_mmap` 将 Flash 字体分区映射为只读指针传入 `cart_font_create()`，字形缓存按 `cart_font_footprint()` 一次性向 `CART_SCOPE_SYSTEM` 记账 | `ui_lvgl` 与 `mod_ibreader` 共享同一 `cart_font_t` 与字形缓存，不经 `fontpack_lvgl`、不绕过系统池记账。 |
| **D5** | 执行器与桌面先行 | S0 先在 `cartos-host` 接通 `rv32vm_runner`、`.cart` 文件加载与统一应用来源（设计 §7.3）；ESP32 宿主同时开启 `native_runner` 与 `rv32vm_runner`，Flash XIP 内置 `launcher.cart`（`is_xip = true, image_bytes = 0`）优先于 SD 卡 `/sd/apps/*.cart` | 桌面先打通统一目录与恶意卡带 `< 500 ms` 故障隔离，再上真机；内置 `launcher.cart` 走 XIP 且运行在 VM 沙箱内，崩溃时转原生恢复屏而不重启整机。 |
| **D6** | SRAM / PSRAM 双池划分 | `ports/esp32` 按用途分配物理内存：`cart_host` 固定表、FreeRTOS 任务栈与预留的原生恢复缓冲使用内部 SRAM（`MALLOC_CAP_INTERNAL \| MALLOC_CAP_8BIT`）；服务大块池（`mod_font`、`mod_ibreader`、`ui_lvgl`、`mod_audio`）与 `.cart` 的 `ram_bytes` / 非 XIP 段使用 PSRAM（`MALLOC_CAP_SPIRAM \| MALLOC_CAP_8BIT`） | 保护 DMA 与系统栈所需的片内 SRAM 余量，同时逻辑上统一受 `cart_host` 三池账本配额约束。 |

---

## 4. M4 双入口模块边界与接线设计

### 4.1 `eink-firmware` 同仓双入口架构

```text
                        eink-firmware / main/app_main.cc
         (初始化 NVS / EventLoop / PowerLifecycle / SdAccess 仲裁)
                                     │
              ┌──────────────────────┴──────────────────────┐
              │ CONFIG_EINK_RUNTIME_LEGACY (默认)            │ CONFIG_EINK_RUNTIME_CARTOS
              ▼                                             ▼
┌───────────────────────────────┐             ┌───────────────────────────────────────────┐
│   现网壳层 (Gen 1, 阶段 B 后冻结)│             │       CartOS 产品宿主层 (eink-firmware)    │
│  main/boards/* (旧 Board 门面) │             │  ┌─────────────────────────────────────┐  │
│  main/ui/* (桌面/设置/WeRead)  │             │  │ L4 卡带: Flash XIP launcher.cart    │  │
│  main/business/reader/*       │             │  │         SD 卡 weread.cart / ...     │  │
└───────────────┬───────────────┘             │  └──────────────────┬──────────────────┘  │
                │                             │                     │ ABI (7 原语)         │
                │                             │  ┌──────────────────▼──────────────────┐  │
                │                             │  │ L3 CartOS Core (cart_host_pump)     │  │
                │                             │  │  + native_runner + rv32vm_runner    │  │
                │                             │  │  + cart_loader_pair (Flash + SD)    │  │
                │                             │  └─┬────────┬──────────┬─────────────┬─┘  │
                │                             │    │        │          │             │    │
                │                             │    ▼        ▼          ▼             ▼    │
                │                             │ ui_lvgl  mod_font  mod_ibreader  mod_weread│
                │                             │(ui.tree) (共享字库) (reader.v1)  (阶段B过渡)│
                │                             └────┬────────┬──────────┬─────────────┬────┘
                │                                  │        │          │             │
                │            ┌─────────────────────┼────────┼──────────┼─────────────┘
                ▼            ▼                     │        │          │
┌─────────────────────────────────────────┐        │        │          │
│     共享系统策略底座 (sysmgmt + infra)    │◀───────┼────────┼──────────┘
│  • RuntimeLifecycleHooks (S1 新增切口)   │        │        ▼
│  • PowerPolicy / PowerLifecycle (LP待机)│        │   esp_partition_mmap (字体分区)
│  • WifiRadio + FirmwareUpdate (OTA)     │        │   infra/image (esp_new_jpeg 解码)
│  • SdAccessTransaction + nvs_access     │        │
└────────────────────┬────────────────────┘        │
                     │                             │ cart_panel_t.flush() / bsp_input_ops_t
                     ▼                             ▼
┌─────────────────────────────────────────────────────────────────────────────────────────┐
│                     components/eink_bsp (纯 C11 硬件机制层，0 反向依赖)                    │
│   bsp_profile  │  bsp_display (EPDiy/SSD1677)  │  bsp_input  │  bsp_power  │ bsp_storage│
└─────────────────────────────────────────────────────────────────────────────────────────┘
```

### 4.2 `sysmgmt` 生命周期切口：`RuntimeLifecycleHooks`

在 `eink-firmware/main/sysmgmt/` 抽取纯钩子表注入 `PowerLifecycleInit()`，彻底移除 `sysmgmt/` 对 `main/ui/*` 的直接 `#include`（清空 `dependency_boundaries.json` 中的 `system_presentation` 例外）：

| 钩子函数 | `LEGACY` 模式绑定（保持现网行为） | `CARTOS` 模式绑定（宿主适配器实现） |
|---|---|---|
| `on_prepare_standby()` | `UiPrepareStandbyOverlay()` | 暂停 `cart_host_pump` 输入派发，准备原生待机底图 |
| `on_pause_activities()` | `UiPauseStandbyApplications()` + 停壁纸解码 | 通知前台挂起、停止 `mod_ibreader`/`mod_audio` 工作线程并主动 `shutdown` 在途 HTTP socket，等待 `SdAccessIsIdle()` |
| `on_resume_activities()` | `UiResumeStandbyApplications()` + 刷状态栏 | 恢复 SD 与工作线程，触发一次 `CART_REFRESH_FULL` 重绘当前卡带 |
| `on_paint_shutdown(low_bat)` | `LVAdapterDisplay::ShowPoweredOffScreen()` / 低电提示 | 执行 `cart_host_shutdown()` 并 join 全部 Worker 后，直接通过 `bsp_display_ops_t` 刷入内置关机/低电底图（零卡带依赖） |
| `has_pending_work()` | 检查 `TtfConvertBusy()` 等既有标志 | 检查 `cart_work` 队列、`cart_host` 在途异步槽及显示刷屏状态 |

### 4.3 `ports/esp32/` 目录与职责

```text
ports/esp32/
├── CMakeLists.txt          # 仅在 ESP_PLATFORM 下构建，依赖 cartos_core / modules 接口与 eink_bsp 头文件
├── include/
│   └── cart_esp32.h        # HAL、Worker、受限文件、Panel、Input 与存储事务/调频注入钩子
├── esp32_hal.c             # esp_timer_get_time + FreeRTOS Mutex + TaskNotify + SRAM/PSRAM 统计分配器
├── esp32_work.c            # FreeRTOS Worker 封装 cart_work.h，支持 storage_begin/end 事务包裹与停机 join
├── esp32_files.c           # 受限根目录只读文件实现（cart_file.h），拒绝 .. 与越界路径，兼容浅睡排空
├── esp32_panel.c           # cart_panel_t -> bsp_display_ops_t（8-bit 灰度条带转 I1/I4/L8 + 刷新提示映射）
├── esp32_input.c           # bsp_input_ops_t 采样：系统键留宿主，语义键与触控转交 ui_lvgl / cart_post_input
└── esp32_recovery.c        # CART_STOP_FALLBACK_FAILED 零卡带/零 LVGL 原生恢复屏（预留静态缓冲直刷 bsp_display）
```

> **边界红线**：`ports/esp32/` 只引用 `eink_bsp` 公开契约头文件（`bsp_types.h`、`bsp_profile.h`、`bsp_display.h`、`bsp_input.h`、`bsp_power.h`、`bsp_frontlight.h`、`bsp_storage.h`），严禁 `#include` `eink-firmware/main/*` 或任何 `CONFIG_BOARD_TYPE_*` / `CONFIG_DISPLAY_BACKEND_*` / `CONFIG_METALIO_*` 宏。外部存储事务（`SdAccessTransaction`）与 CPU 调频锁（`PowerCpuWorkHold`）通过 `cart_esp32.h` 中的函数指针注入，使 `hosts/esp32_ref/` 脱离 `eink-firmware` 也可独立编过。

### 4.4 统一应用来源（S0）与过渡模块 `mod_weread`（S5–S6）

1. **统一应用来源（设计 §7.3）**：在 `runtime/` 补充合并“内置应用表（`is_xip = true`）+ 已扫描 `.cart` 目录（`is_xip` 按来源设置）”的统一注册源，供 `mod_catalog`、`cartos check` 和 `cart_loader_pair_t` 共用；修复目录检查固定传入 `is_xip = true` 导致非 XIP `.cart` 被误拒的问题。
2. **过渡契约 `abi/include/cart_weread_v1.h`**：定义 `weread.v1`（扫码登录、书架同步、目录获取、离线章节/进度读写与同步解决），由 `modules/mod_weread/` 封装 `libweread`（桌面对接 `wr_hal_posix`，ESP32 对接 `wr_hal_esp32`）。
3. **过渡权限定界**：`weread.v1` 不进入任何标准 Profile；宿主通过 `authorize_svc` 严格限制仅 `app_id == "weread"` 可绑定 `weread.v1`。接口传输层不得暴露 `libweread` 内部 C 结构体或裸指针，确保 Phase 2 切到方案 C 后只替换 `weread.cart` 而不影响其他应用。

---

## 5. 实施步骤

每步可独立编译、测试并提交；**S0、S1、S2 彼此无强前置，可分派三个 Agent 并行推进**。

| 步骤 | 涉及仓库 | 交付内容 | 验证与完成标准 |
|---|---|---|---|
| **S0 桌面 `.cart` 混用** | `cartos` | 统一应用来源；`cartos-host` 接入 `rv32vm_runner`、`cart_loader_pair_t`、`--app <id\|path.cart>` 与 `inspect`/`check`；提供 `CARTOS_RISCV_CC` 时编出三款 `.cart` | `build-desktop` 与 `build-headless`（含 `CARTOS_WITH_VM=ON`）全过；新增用例验证越界写及 `while(1)` 在 `< 500 ms` 内隔离并回落原生 `launcher` |
| **S1 清理与 `sysmgmt` 解耦** | `eink-firmware` | 删除 `main/business/weread/*` 及 `tools/firmware/test_weread.{py,cc}` 并更新 `TODO.md`；在 `sysmgmt/` 抽出 `RuntimeLifecycleHooks`，清空 `dependency_boundaries.json` 的 `system_presentation` 例外 | `check_dependencies.py` PASS（0 `system_presentation` 例外）；`test_eink_pal_integration.py`、`test_lifecycle_fixes.py` 及现网 4 目标洁净构建全绿 |
| **S2 ESP32 端口层** | `cartos` | 实现 `ports/esp32/*` 与最小验证入口 `hosts/esp32_ref/`；扩展 `tools/check_boundaries.sh` 守卫 `ports/esp32/` 零产品/板型宏 | `check_boundaries.sh`、`build-core`、`build-headless`、`build-desktop` 不退化；在 ESP-IDF 6.1 下可独立编过 `hosts/esp32_ref/` |
| **S3 同仓双入口装配** | `eink-firmware` | Pin 固定提交引入 `cartos`（及 `cartvm`）；新增 `CONFIG_EINK_RUNTIME_CARTOS` 与 `470-cartos`/`397-cartos` 配置；隔离旧 `ui/`、`boards/`、`--wrap=lv_malloc_core` 与 LVGL I1 补丁，接入 `ports/esp32`、字库 `mmap` 与 Flash XIP `launcher.cart` | `LEGACY` 既有 4 目标构建零退化；`470-cartos`（`esp32s31`）与 `397-cartos`（`esp32s3`）洁净构建通过，`check_dependencies.py` 通过 |
| **S4 真机 M4 与 VM 测速** | `eink-firmware`、`cartos` | 在 `470` 与 `397` 实机执行 **T17**（分阶段 SRAM/PSRAM 水位、零拷贝像素地址、最多两页）与 **T24**（100 次切换、低内存降级、原生恢复屏、浅睡卸卡与唤醒全刷），实测 `cartvm` 指令吞吐与单拍耗时 | 实机通过 T17/T24；100 次切换后 SRAM/PSRAM 净增与最大连续块无劣化；实测并回填 `cartvm` 吞吐与单拍耗时到文档 |
| **S5 过渡 `mod_weread` 与网络唤醒** | `cartos`、`eink-firmware` | 定义 `abi/include/cart_weread_v1.h` 与 `modules/mod_weread`；在 `ports/esp32` 网络传输层实现按请求交互标志自动持 `PowerNeedHold(ForegroundNetwork)` 唤醒 `WifiRadio`（零 URL 特判）与待机 socket 取消 | `cartos` 桌面无头回归 + `470-cartos` 编译通过；`mod_weread` 严格受 `authorize_svc` 限制仅对 `weread` 可见 |
| **S6 `weread.cart` 应用与双端回归** | `cartos` | 实现 `apps/weread/`（扫码、书架分页、目录、阅读排版、离线缓存、进度同步与冲突弹窗），接入 `sdk/ui_builder` 与 `sdk/reader_ui` | 桌面无头录制回放通过；同一份 `weread.cart` 放入 `470`/`397` SD 卡实机运行全部核心路径 |
| **S7 阶段 B 切流封版** | `eink-firmware`、`cartos` | 对照现网 `470-reader`/`397-reader` 验收功能、休眠功耗与 `LEGACY <-> CARTOS` OTA 往返升级；冻结现网旧壳层 | 核心体验追平现网、OTA 双向无损回退验证通过；`470-cartos` / `397-cartos` 升为主力构建，旧 `main/ui/*` 转入仅修严重 Bug |

依赖关系：

```text
S0 ──┐
S1 ──┼──▶ S3 ──▶ S4 ──┐
S2 ──┘     │          ├──▶ S6 ──▶ S7
           └──▶ S5 ───┘
```

### 5.1 各步关键执行提示

- **S0 提示**：`desk.c` 与 `hosts/desktop/host_main.c` 中的应用启动流程不要复制两份，统一经 `cart_loader_pair_t`（静态原生表在前、`.cart` 目录加载器在后）与统一应用来源查询；`tests/desktop/test_acceptance.c` 新增混合运行与恶意 `.cart` 故障回落用例时，仍须确保 [check_heap.sh](../tools/check_heap.sh) 通过。
- **S1 提示**：`eink-firmware` 删除 `main/business/weread/*` 前再次运行 `grep` 确认零外部引用；`RuntimeLifecycleHooks` 应保持纯 C 函数指针表或极简 C++ 纯虚/POD 结构，避免把 `lvgl.h` 带入 `sysmgmt/` 头文件传递依赖中。
- **S2 / S3 提示**：`eink_bsp` 的 `EPDiy` 组件因 LGPL-3.0 隔离在自身静态库中带有 `-fno-lto`，而 `eink-firmware` 对 `main` 与应用 ELF 开启了全局 LTO；S3 引入 `cartvm` 时允许为 `cartvm` 单独开启 `-O3` 以提升解释器吞吐，同时保持 `components/eink_bsp` 组件属性不被改写。
- **S4 提示**：`470-cartos` 的链接映射与分阶段堆快照（含 `MALLOC_CAP_INTERNAL`、`MALLOC_CAP_SPIRAM`、最大连续块、各任务栈余量及三池峰值）须记录在 [Phase 0 实施计划 §5.2](phase0-plan.md#52-m4-内存与回退验收) 或实机验收报告中，不凭估算填表。
- **S5 / S6 提示**：`apps/weread/` 的 JSON/书架列表响应如果在单拍内遍历过多条目可能逼近 `4,000 µs` 单拍上限，应由 `mod_weread` 在原生侧做好分页索引与结构化二进制编解码，`weread.cart` 仅拉取当前页条目；`apps/weread` 严禁引用任何 `libweread` 头文件。

---

## 6. 退出门禁

- [ ] **S0**：`cartos-host` 支持运行 `.cart`（`--app <path.cart>` 与桌面混用），`check` 与启动预检对 XIP / 非 XIP 一致；恶意 `.cart` 在 `< 500 ms` 内隔离并回落 `launcher`；现有 M1/M2/M3 与边界/堆检查全部通过。
- [ ] **S1**：`eink-firmware` 清理 `main/business/weread/` 与 `test_weread.{py,cc}`；`check_dependencies.py` 报告 `system_presentation` 例外为 `0`；现网 4 目标构建与既有主机测试全绿。
- [ ] **S2–S3**：`ports/esp32/` 零板型/产品宏依赖；`eink-firmware` 的 `470-cartos`、`397-cartos` 与 `LEGACY` 构建均洁净通过。
- [ ] **S4**：`470` 与 `397` 实机通过 **T17** 与 **T24**；连续切换 100 次卡带无 SRAM/PSRAM 净增与碎片劣化；休眠卸卡排空、唤醒全刷、原生恢复屏实机验证通过，且回填实测 `cartvm` 耗时数据。
- [ ] **S5–S7**：同一份 `weread.cart` 在 `cartos-host` 桌面与 `470`/`397` 真机跑通登录、书架、目录、阅读、离线缓存与进度同步；`LEGACY <-> CARTOS` OTA 双向验证通过，现网旧 UI 壳层正式冻结。

---

## 7. 风险与避坑

| 风险 | 触发原因 | 防护措施 |
|---|---|---|
| **LVGL 堆接管与 I1 补丁冲突** | 现网 `main/CMakeLists.txt` 全局 `--wrap=lv_malloc_core` 并重写 `lv_draw_sw_blend_to_i1.c`；CartOS `ui_lvgl` 依赖 `LV_STDLIB_CUSTOM`（`uil_mem.c`）与 8-bit 灰度条带 | S3 在 `CONFIG_EINK_RUNTIME_CARTOS` 下完全跳过现网 LVGL `--wrap=lv_malloc_core` 和 I1 补丁，使用独立 `lv_conf.h` 与 `uil_mem.c` 记账，条带到 `I1`/`I4` 转换留在 `esp32_panel.c`。 |
| **`EPDiy` LGPL-3.0 与 LTO 边界被破坏** | `eink-firmware` 顶层开启全局 LTO，若错误修改 `components/eink_bsp` 链接选项会破坏 LGPL-3.0 方案 B 可重链接要求 | 严禁改动 `components/eink_bsp/CMakeLists.txt` 的 `-fno-lto` 隔离；仅在 `cartvm` 与 `cartos_core` 目标上启用 `-O3` / LTO。 |
| **FatFS / NVS `--wrap` 与待机排空竞态** | `eink-firmware` 靠链接器 `--wrap` 实现 `SdAccessTransaction` 与 `Flash -> I2C -> NVS` 锁序 | `CARTOS` 模式保留 FatFS 与 NVS `--wrap`；`esp32_work.c` 每次磁盘操作包裹 `storage_begin/end`，浅睡前 `on_pause_activities` 先停止 Worker 再等 `SdAccessIsIdle()`。 |
| **`cartvm` 单拍超时误杀** | 在 ESP32-S31 PSRAM/Flash 缓存未命中时解析大块数据或一次性构建过多 UI 控件容易突破 `4,000 µs` 单拍墙钟 | 列表分页与章节解析留在宿主原生服务（`mod_weread` / `mod_ibreader`），控制面单拍只做轻量状态推进；大任务拆成多条事件分拍完成。 |
| **过渡模块 `mod_weread` 边界外溢** | 为图省事把 `libweread` 内部结构透传到 ABI 或开放给其他卡带，导致 Phase 2 方案 C 无法平滑移除 `mod_weread` | 严格限制 `weread.v1` 仅传输二进制值对象与句柄，通过 `authorize_svc` 仅向 `weread` 授权，其他应用一律不感知 `weread.v1`。 |
