# M4 与双线合流实施计划（ESP32 同仓双入口、现网解耦与阶段 B 切流）

> **状态**：待实施。基线为 CartOS M3 完成态（`4b5f2b1`）、`cartvm` V2（`fa80abc`，`cartos` 固定在代码相同的 `216d203`）、`eink-firmware` v0.1.0 后主干（`9a305ac`）。
>
> **上游文档**：[架构设计](design.md)（§3.3、§6.4、§7.3、§8）与 [Phase 0 实施计划 §5](phase0-plan.md#5-m4phase-0cesp32-s31-470-参考真机闭环) 规定契约与验收指标；[M3 实施计划](m3-plan.md) 与 [构建和运行 `.cart`](../sdk/cart/README.md) 提供桌面模块与字节码底座。本文规定现网与下一代双线并行期怎么管、按什么顺序解耦与接线、怎样算切流完成。标有“新定”的内容由本文拍板。
>
> **470 改为单槽（2027-01-01）**：要保留 10 MiB 的 `user_font`（ROM 字体），16 MiB 放不下两个应用，因此 `470-cartos` 使用 `partitions/470-single.csv`，CartOS 直接替换旧固件。下文凡是依赖第二个槽的内容（按键切回、崩溃自动回滚、`LEGACY <-> CARTOS` 双向 OTA、5 MiB 应用槽）只适用于 397；470 的应用槽是 4480 KiB，恢复旧固件靠整机备份，无线更新（S5b、S7）需另定方案。

> **审核修订（2026-12-31）**：对照 `cartos`、`eink-firmware`、`libweread`、`weread-app` 的实际代码核对后，改正了显示提交、字体来源、复用边界和网络分层，补上了音频、系统设置、切回旧固件和微信读书章节接入的缺口。结论见 [§2.3](#23-审核发现的缺口)。核对只读代码，没有上真机。
>
> **范围变更（2027-01-01，Han 决定）**：M4 包含真机出声，目标设备是 M5Stack Cardputer ADV，用途是 MP3 播放器，见 [§4.5](#45-cardputer-adv-播放器)。电子书仍用无声输出端，阅读与微信读书切流路线不变。
>
> **范围变更（2027-01-01，Han 决定，取代上一条中电子书无声的部分）**：470（Metalio E-Ink4-Plus）也要真实出声，新增步骤 **S4b**。以后在电子书上做 TTS 听书，见 [§4.6](#46-电子书出声与听书)。397 是否有喇叭未核实，暂时仍用无声输出端。
>
> **S3 的做法变更（2027-01-01）**：不设 `CONFIG_EINK_RUNTIME_CARTOS`，改为 `eink-firmware` 内并列的第二个 ESP-IDF 工程 `runtimes/cartos`，由同一个 `build_board.py` 以 `470-cartos`、`397-cartos` 构建。旧工程的 CMake、Kconfig 与 LVGL 补丁因此完全不动。下文各处的 `CONFIG_EINK_RUNTIME_CARTOS` 都指这个工程。用法见 `eink-firmware/docs/cartos.md`。

## 1. 双线管理总纲与三步止血路线

**现状基线**：`cartos` 已完成 M1（纯内核）、M2（ABI / Native Runner / Profile）、M3（`cartos-host` 桌面宿主、`mod_font`、`ui_lvgl`、`mod_ibreader`、`mod_audio`、三款参考应用），以及 `cartvm` RV32IMC 解释器和 `.cart` 打包/加载链（[A0](a0-plan.md) 已接入 `cartos-host`，真机待接入）。现网 `eink-firmware` 已完成 `components/eink_bsp`（v1.0 纯 C11 零反向依赖契约）及 `main/` 板型宏清零，微信读书已运行在 `ibreader` + `weread-app` 之上。

双线并行的主要风险不是开发慢，而是**业务双写**和**追赶移动靶**。管理策略是将“两条产品线”按**三层代码边界**拆开治理，用“阶段 B 切流”把止血点前置。

### 1.1 三层代码治理

| 层级 | 对应仓库与模块 | 管理策略 |
|---|---|---|
| **1. 共享核心资产层**<br>*(写一次，两代通吃)* | `inkbook`、`ibreader`、`libweread`、`eink-firmware/components/eink_bsp` | **主力投入区**。现网的排版与目录/锚点修复只进 `ibreader`，微信读书协议/同步/离线修复只进 `libweread`（保持纯 C + `wr_hal_t`，不混入 FreeRTOS/LVGL），硬件波形、触控、休眠与功耗调优只改 `components/eink_bsp`。上下游采用**单向固定 Commit（Pin Commit）**消费，严禁拷贝源码。 |
| **2. 现网壳层（Gen 1）**<br>*(受控迭代，架构封顶)* | `eink-firmware/main/{boards,ui,business/reader}`、`weread-app` 中的 `ibr_provider_t` 视图绑定 | 仅交付线上修复与直接影响留存的轻量体验。**立即冻结**旧 SD 卡原生 ELF 插件体系扩张；新增业务状态须写成纯 C 逻辑下沉，现网 LVGL 页面只做薄视图绑定。每次给现网新增交互能力，须同步做“反向契约检查”，确认 `ui.tree.v1` / `reader.v1` 可表达。 |
| **3. 下一代平台层（Gen 2）**<br>*(契约先行，寄生合流)* | `cartos`、`cartvm` | 不另起新固件仓重做分区、OTA 与电源管理；先在桌面 `cartos-host` 闭环 `.cart` 混用，再通过同仓双入口寄生进 `eink-firmware`。达到阶段 B 切流线前，不背现网细碎 UI 排期。 |

### 1.2 三阶段切流分水岭

1. **阶段 A（M4：桌面 `.cart` 混用 + 真机双入口底座探底，S0–S4）**：桌面 `cartos-host` 接通 `.cart` 与统一应用来源（细化扩展及 `starsand.cart` 见 [A0 实施计划](a0-plan.md)）；`eink-firmware` 增加 `CONFIG_EINK_RUNTIME_CARTOS` 双入口构建（`470-cartos`、`397-cartos`），在真机分别以原生和 `.cart` 形态跑通 `launcher` / `inkbook_reader` / `music`，完成 T17 / T24 内存水位、T26 待机唤醒与 `cartvm` 真机测速。电子书上的音乐应用接无声输出端。同时在 Cardputer ADV 上做出能出声的 MP3 播放器（P1–P3），见 D7、D9。
2. **阶段 B（Phase 1 止血点：`mod_weread` + `weread.cart` 追平切流，S5–S7）**：**不等方案 C 完成**，宿主先静态编入过渡模块 `mod_weread`（直接复用现网稳定的原生 `libweread`），将微信读书控制面与 UI 迁入 `weread.cart`。同时补齐配网、固件更新等脱离旧界面后必需的系统设置（S5b）。一旦 `470` / `397` 通过 §5.2 的切流对照表，**现网旧 UI 壳层与旧 C++ 本地阅读栈即刻转入仅修严重 Bug（Maintenance Only）**，终结双线分裂。
3. **阶段 C（Phase 2 方案 C：协议彻底入卡带，不在本计划内）**：战线统一后，再补齐 `http.v1` / `fs.v1` / `kv.v1` / `timer.v1` / `archive.v1` / `crypto.v1` 与 Guest 协同协程，重构 `libweread` 编入 `weread.cart`，移除宿主 `mod_weread`，实现微信读书改协议只换卡带不刷固件。

---

## 2. 现网未解耦清单与分期处置（审计基线）

对当前 `eink-firmware`（`9a305ac`）、`libweread` 与 `weread-app` 代码及依赖门禁的核查结果显示，上述范围内尚有 10 处未解耦点，其中只有部分阻塞 M4 与阶段 B，其余刻意延后至阶段 C，避免扰动现网稳定性。

### 2.1 `eink-firmware` 未解耦项

| 序号 | 位置与现状 | 阻塞阶段 | 处置方案 |
|---:|---|---|---|
| 1 | **`main/business/weread/{weread_service,weread_reading,weread_library}.{h,cc}`**：约 3000+ 行旧版 C++ WeRead 死代码，`main/CMakeLists.txt` 已不编译，`weread_service.*` 全仓零引用；其余两文件仅被旧主机脚本 `tools/firmware/test_weread.{py,cc}` 引用 | 清理噪音 | **S1 直接连同 `tools/firmware/test_weread.{py,cc}` 删除**，并在 `TODO.md`、`docs/{weread-470,weread-provider,implementation-plan}.md` 标明退役。该脚本还跑着 13 项 `libweread` 核心用例，删除前确认 `libweread` 仓内的 `test_core.c`、`test_sync.c`、`test_ikc.c` 已覆盖，缺的先迁过去。`TODO.md` 原定等 S31 实机验收后再删，此处提前的理由是它不进固件，Git 历史可恢复；仍在编译的 `main/ui/apps/weread/` 不动。 |
| 2 | **`main/boards/*`**（`tools/checks/dependency_boundaries.json` 中的 `board_assembly` 例外）：`wifi_board.cc`、`metalio_*_board.cc`、`frontlight.cc` 等反向引用 `main/ui/*`、`sysmgmt/*`。反过来，`sysmgmt/`、`infra/` 也依赖 `boards/common/`：SD 与 NVS 的 `--wrap` 实现就在 `boards/common/storage/{sd_access,SdCardManager,nvs_access}.cc`，Flash 锁在 `boards/common/bus/flash_access.cc`，电源在 `boards/common/power/` | **阻塞 M4 双入口** | `CARTOS` 不编译 `Board` 门面（`boards/common/board/`）、各板 `*_board.cc` 和显示部分，但**必须保留 `boards/common/{storage,bus,power,input}` 中被复用的文件**，以白名单列入 `CARTOS` 源文件表。S1 先让 `sysmgmt/`、`infra/` 中要复用的文件不再调用 `Board::GetInstance()`，改由启动时注入显示、网络接口。旧板级文件不搬家。 |
| 3 | **`main/sysmgmt/*`**（`dependency_boundaries.json` 中的 `system_presentation` 例外）：`application.cc`、`power_lifecycle.cc`、`power_policy*.cc`、`firmware_update.cc` 直接调用现网 `ui/`。另有一层**头文件检查看不到的链接依赖**：`standby_presentation.h`、`system_notice.h`、`update_presentation.h` 声明在 `sysmgmt/`，实现却在 `ui/` | **阻塞 M4 双入口** | **S1 抽出 `RuntimeLifecycleHooks` 回调表**，同时收纳上述三个头文件的函数，让 `LEGACY` 与 `CARTOS` 共用 `PowerPolicy`、LP 待机排空、`SdAccessTransaction` 与 OTA。`application.cc` 是现网启动流程，不复用：`CARTOS` 另写启动文件，其中的 `ui/` 引用随现网留在例外表。除它以外的例外清零，并用不含 `ui/` 的链接测试证明。 |
| 4 | **`main/ui/apps/weread/weread_screen.cc`**（`WraBackendHttpRequest`）：UI 文件直接操纵 `PowerNeedHold`、`Board::EnsureNetworkReady`、`WifiStation`，并用 `strncmp` 硬编码匹配 `/book/chapterdownload`、`/book/chapterInfos`、`/login`、`/wxticket`、`/connect/` 决定是否从 AppIdle LP 唤醒 Wi-Fi | 阻塞 `CARTOS` 网络策略复用 | **S5 下沉为 `eink-firmware` 的 `infra/network` 传输实现**，以 `wr_hal_t.http_request` 注入 `mod_weread`。它依赖产品的电源策略，不能放进 `ports/esp32`（§4.3 红线）：按调用方的交互优先级标志（前台交互 vs 后台同步）自动持 `PowerNeedHold(PowerNeed::ForegroundNetwork)` 唤醒 `WifiRadio`，严禁匹配任何业务 URL。 |
| 5 | **`main/ui/apps/weread/ibr_pal_font_esp32.cc`**：字体 PAL 错放在应用 UI 目录，反向引用 `ui/apps/book/book_font_runtime.h`、`book_reader_prefs.h`、`fontpack_lvgl.h` 并硬编码 `kRetainedIbrUiLiterals` | M4 不应沿用 | **M4 不复用该文件**；`CARTOS` 直接使用 `cartos/modules/mod_font`。它只认 TrueType / OpenType，而现网 `font_data` 分区是 `font.fontpack` 专用格式，**不能直接映射使用**，字体来源见 D4。 |
| 6 | **`main/CMakeLists.txt` 全局 `--wrap` 与 LVGL 编译冲突**：现网依赖 `lvgl__lvgl`（`LV_STDLIB_CLIB`）+ `-Wl,--wrap=lv_malloc_core` + I1 源补丁；CartOS `modules/ui_lvgl` 要求 `LV_USE_STDLIB_MALLOC=LV_STDLIB_CUSTOM`（由 `uil_mem.c` 定义 `lv_malloc_core` 并精确分摊 APP/SYSTEM 额度）且固定 8 位灰度输出 | **阻塞 M4 编译与额度** | **S3 通过 `CONFIG_EINK_RUNTIME_CARTOS` 与独立构建目标（`470-cartos`、`397-cartos`）在编译期彻底隔离**：`CARTOS` 目标不编译现网 `main/ui/*`、`main/business/reader/*` 与序号 2 白名单以外的 `main/boards/*`，不编译 `esp_lvgl_port` / `esp_lvgl_adapter`，不加 `--wrap=lv_malloc_core`、`lv_async_call` 与 LVGL I1 补丁；保留 FatFS 与 NVS 的 `--wrap` 以维持待机排空和 `Flash -> I2C -> NVS` 锁序。 |

### 2.2 `libweread` 与 `weread-app` 未解耦项

| 序号 | 位置与现状 | 阻塞阶段 | 处置方案 |
|---:|---|---|---|
| 1 | **`weread-app/src/weread_provider.c`**（7941 行）：混入 FreeRTOS/pthread 锁、全局静态可变单例（`g_http_backend`、`g_platform_hooks`、`g_initial_client`），且书架、批量缓存、冲突状态机与 `ibr_provider_t` UI 树强绑定 | 影响阶段 B 写 `weread.cart` | **S5 把无 UI 业务编排收拢在宿主 `mod_weread`（提供 `weread.v1`）**，直接复用 `libweread` 与不含界面的 `rd_source_weread`，不链接 `weread_provider.c`，卡带 `apps/weread` 只用 `ui.tree.v1` + `reader.v1` + `weread.v1` 写视图与交互状态机；同时停止在 `weread-app` 内继续新增全局静态单例。 |
| 2 | **`libweread/src/{storage,ikc,download,epub}/*`**（`wr_cache.c`、`wr_store.c`、`wr_sync.c`、`wr_ikc.c`、`wr_chapter.c`、`wr_image.c`、`zip.c`、`writer.c`）：绕过 `wr_hal_t` 直接调用 `fopen` / `stat` / `lstat` / `rename` / `remove` / `opendir` | 阶段 B 不阻塞；**阻塞阶段 C** | **阶段 B 暂不改动**（依赖固件 FatFS `--wrap` 与 `SdAccessTransaction` 保护）；留待 Phase 2（方案 C）抽为 VFS 回调对接 `fs.v1`。 |
| 3 | **`libweread/src/utils/{wr_crypto.c,wr_archive.c}`**：`#ifdef ESP_PLATFORM` 直接分支 `psa`/`mbedtls` 与 `miniz`/`zlib` | 阶段 B 不阻塞；**阻塞阶段 C** | **阶段 B 不动**；留待 Phase 2（方案 C）抽为可注入算子对接 `crypto.v1` / `archive.v1`。 |
| 4 | **`libweread/src/download/wr_chapter.c`**：`on_dl_body` 将整章压缩包累积进 `raw_body`（上限 4 MiB） | 阶段 B 不阻塞；**阻塞阶段 C** | **阶段 B 不改协议代码**，但 `wr_hal_t.malloc_fn` 必须接到账本：下载前按上限预留，不足时报错，不回退普通堆。单章可能占满 Reader 预设的 4 MiB APP 池，额度由 S4 实测后定；留待 Phase 2（方案 C）改为宿主句柄流式落盘解包，避免击穿 `.cart` 128–256 KiB 沙箱。 |

### 2.3 审核发现的缺口

原计划按下列假设排期，代码并不支持。处置已写进对应条目。

| # | 实际情况 | 影响 | 处置 |
|---|---|---|---|
| **G1** | `bsp_display_ops_t.submit()` 在两块板上都只收**整屏**帧，忽略 `dirty`，并阻塞到刷新结束（`supports_async_submit = false`）。397 没有可借用的帧缓冲。现网显示走 `lv_adapter_*`，没有调用过 `submit()`，也未找到它的真机验证记录 | 逐条带提交行不通，直接在 `flush()` 中提交会卡住主循环。显示质量也是未知数 | D3，S2、S4 |
| **G2** | `cart_font_create()` 需要 TTF / OTF，`font_data` 是 EFNT 字库包。10 MiB `user_font` 只存在于单槽分区表，由用户写入，内容不可信 | 双槽机型没有可用字体。改写 `font_data` 又会让切回的旧固件没有字库 | D4，S3 |
| **G3** | `eink_bsp` v1.0 没有音频接口，现网音频驱动已在 `59f48c2` 删除。470 的 I2S 时钟由蓝牙音频芯片提供，需要恢复那部分控制代码 | T17 要求“开启音频”，音乐应用在电子书上没有声音出口 | D7，S2、S4b |
| **G4** | `CARTOS` 去掉旧界面后，没有配网、时间、前光、固件更新和切回旧固件的入口 | 微信读书无法联网，OTA 只能单向，不能升为主力固件 | D8，S3、S5b |
| **G5** | `reader.v1` 只能打开完整的 `.ikb` 文件或 Blob。微信读书按章缓存 `.ikc`，缺章边读边下 | 仅有 `weread.v1` 时，卡带拿到了章节也无法交给阅读服务 | §4.4，S5 |
| **G6** | A0 已为桌面启用 100 ms 累计执行上限 | 真机需要复测执行预算与回落耗时 | S0 已完成 |
| **G7** | SD 卸载要求打开的文件数为 0，`mod_ibreader` 在整个阅读期间持有书籍文件，`mod_audio` 播放时也一样 | 只停工作线程，`SdAccessIsIdle()` 永远不成立，开着书就无法待机 | §4.2、§4.3，S2 |
| **G8** | `mod_audio` 只解 PCM WAV。音乐应用只播放启动参数指定的一个文件，没有曲目列表 | 还不能当 MP3 播放器用 | §4.5，P1 |
| **G9** | Cardputer ADV 没有 PSRAM。现有模块按大内存设备定额：`ui_lvgl` 每个应用固定计 128 KiB，`mod_audio` 固定计 128 KiB，`mod_font` 仅工作区就要 256 KiB | 电子书的配置无法直接搬过去 | D9，P1 |
| **G10** | `ui_lvgl` 只支持触摸。在 240 × 135 上实际渲染，音乐应用只露出标题、状态和时间，控制按钮全在屏幕外；内置备用字体还缺“乐”“播”等常用字 | 键盘设备无法操作，文字显示不全 | §4.5，P1 |

---

## 3. 关键取舍（新定）

| # | 问题 | 做法 | 理由 |
|---|---|---|---|
| **D1** | 固件仓库形态 | 不新建 `cartos-firmware`；在 `eink-firmware` 内增设 `CONFIG_EINK_RUNTIME_CARTOS` 与 `470-cartos` / `397-cartos` 构建配置，默认构建仍为 `LEGACY` | 复用同一份 Bootloader、分区表、OTA 升级链、Wi-Fi/NVS 与 `components/eink_bsp`；双槽内测设备可通过普通 OTA 双向切换，硬件修复零双写。`470-reader-single` 只有一个应用槽，不参与切换验证。 |
| **D2** | CartOS ESP32 端口粒度 | 新增芯片级端口 `ports/esp32/`（取代原先按板命名的 `ports/esp32_470/`），分成两个组件：`ports/esp32/`（时钟、锁、任务、文件）只依赖 ESP-IDF 6.1，供所有 ESP32 设备共用；`ports/esp32_eink/`（墨水屏、输入、恢复屏）另外依赖 `eink_bsp` v1.0 公开头文件（`bsp_*.h`）；`cartos` 仓内保留极简 `hosts/esp32_ref/` 校验独立装配 | 运行期通过 `bsp_board_get_profile()`、`bsp_has_cap()` 与 `bsp_display_caps_t` 自动适配 `470`（ESP32-S31 并口 4bpp）和 `397`（ESP32-S3 SPI 1bpp，`.cart` 由解释器执行，原生应用另行编译），避免每加一块板子复制一套端口代码。Cardputer ADV 没有 `eink_bsp`，拆开后它只用前一个组件。 |
| **D3** | 显示像素路径 | `ui_lvgl` 保持 8 位灰度条带渲染。`ports/esp32_eink` 持有**一份面板原生格式的整屏帧**：470 借用驱动的 I4 帧（342 × 1216 = 415,872 B），397 自行分配 I1 帧（60 × 800 = 48,000 B）。`flush()` 只把条带转换写入该帧，`last` 时交给独立显示任务调用 `submit()`。提交期间帧归显示任务，宿主暂停 `cart_ui_lvgl_tick()`，但继续运行 `cart_host_pump()`，完成后一次画出最新状态 | 适配 BSP 实际的整屏同步接口（G1），主循环不等刷屏，期间的多次更新自然合并。没有整页 L8 / RGB 中转，满足 T17。这份帧计入固定基线，470 在 [设计 §5.1](design.md#51-esp32-共享模型与资源预算) 的 1.59 MiB 驱动缓冲之外再加 0.40 MiB。画布尺寸取面板减去 `insets`，470 为 680 × 1212。CPU 调频锁只在 `submit()` 期间持有 |
| **D4** | 字体来源与归账 | 构建时用 `tools/firmware/subset_ttf.py` 从霞鹜臻楷（OFL-1.1，原文件 3.0 MiB）生成子集，**作为只读数据嵌入 `CARTOS` 应用镜像**，指针传入 `cart_font_create()`。字形缓存按 `cart_font_footprint()` 一次性向 `CART_SCOPE_SYSTEM` 记账。`font_data` 与 `user_font` 分区保持原样 | 字体随固件校验，满足 `mod_font` 对可信输入的要求，切回旧固件时字库仍在（G2）。代价是镜像变大：应用槽为 5 MiB，现网 470 镜像为 3.58 MiB，S3 记录实际大小，放不下就缩小字符集。不支持的字符显示缺字符号，不崩溃 |
| **D5** | 执行器与桌面先行 | S0 已在 `cartos-host` 接通 `rv32vm_runner`、`.cart` 文件加载与统一应用来源（设计 §7.3）；ESP32 宿主同时开启 `native_runner` 与 `rv32vm_runner`，Flash XIP 内置 `launcher.cart`（`is_xip = true, image_bytes = 0`）优先于 SD 卡 `/sd/apps/*.cart` | 桌面先打通统一目录与恶意卡带 `< 500 ms` 故障隔离，再上真机。ESP32 的查找顺序是内置原生表、Flash 内的 `.cart`、SD 卡，用两个 `cart_loader_pair_t` 嵌套实现。**发布配置的原生表不含 `launcher`**，否则会遮住同名的 `launcher.cart`；内置 `launcher.cart` 走 XIP 且运行在 VM 沙箱内，崩溃时转原生恢复屏而不重启整机。 |
| **D6** | SRAM / PSRAM 双池划分 | `ports/esp32` 按用途分配物理内存：`cart_host` 固定表、FreeRTOS 任务栈与预留的原生恢复缓冲使用内部 SRAM（`MALLOC_CAP_INTERNAL \| MALLOC_CAP_8BIT`）；服务大块池（`mod_font`、`mod_ibreader`、`ui_lvgl`、`mod_audio`）与 `.cart` 的 `ram_bytes` / 非 XIP 段使用 PSRAM（`MALLOC_CAP_SPIRAM \| MALLOC_CAP_8BIT`） | 保护 DMA 与系统栈所需的片内 SRAM 余量，同时逻辑上统一受 `cart_host` 三池账本配额约束。执行 Flash 写入或分区映射的任务必须使用内部 RAM 栈。LVGL 改用启动时一次预留的固定内存（M3 §8 遗留项），避免运行中分配失败触发断言。 |
| **D7** | 真机音频 | **Cardputer ADV 先出声，470 随后在 S4b 出声**。S4b 之前，电子书为 `cart_pcm_api_t` 接**按时钟消费数据的无声输出端**（由 `cart_sim_pcm` 移到平台无关目录得到），`mod_audio` 的解码、后台池和切换逻辑照常运行 | 470 的音乐应用和以后的听书都需要声音。它要先恢复蓝牙音频芯片驱动（G3），与微信读书切流互不依赖，所以单列一步。Phase 0 的“后台播音稳定”仍由 Cardputer ADV 的 T27 验收 |
| **D8** | 系统设置与切回旧固件 | 开机时按住指定键即把启动分区切回另一槽，由启动代码直接处理，不依赖卡带、字体和 SD 卡。配网、时间、前光、固件更新由产品私有的 `device.v1` 服务加 `apps/settings` 提供（S5b） | 切回入口必须先于首次内测存在。Settings 本来就是系统应用（设计 §3.2），不另做一套原生菜单（G4） |
| **D9** | Cardputer ADV 的裁剪 | 独立宿主 `hosts/cardputer_adv/` 放在 `cartos` 仓，不进 `eink-firmware`。只装 `ui_lvgl`、`mod_audio`、`mod_catalog` 与曲目列表服务，不装 `mod_ibreader`、`mod_font`，不启用 Wi-Fi 和蓝牙。新增 `cart_profile_player`；`ui_lvgl`、`mod_audio` 的固定额度改为创建时传入，默认值不变 | 它与电子书没有共用的板级代码，放进 `eink-firmware` 只会增加耦合。片内内存放得下这套组合（§4.5 预算），但放不下阅读引擎和 TrueType 字体引擎 |
| **D10** | MP3 解码库 | 采用 `minimp3`（CC0-1.0，单个 C 头文件），固定提交并放进 `mod_audio` 的解码器接口后面，桌面与真机共用 | 纯 C，许可证没有附加义务。用 ESP32-S3 的 GCC `-O2` 实测：代码 19.6 KB，状态 6,668 B，单帧解码栈 16.6 KB。它用单精度浮点，ESP32-S3 有硬件 FPU，但实际速度要在 P2 测。若解一帧的平均耗时超过该帧播放时长的 30%，换成定点的 `micro-mp3`：官方数据为 ESP32-S3 上约 7.6%（128 kbps），但它是 C++ |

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
│  Board 门面与各板 *_board.cc    │             │  ┌─────────────────────────────────────┐  │
│  main/ui/* (桌面/设置/WeRead)  │             │  │ L4 卡带: Flash XIP launcher.cart    │  │
│  main/business/reader/*       │             │  │         SD 卡 weread.cart / ...     │  │
└───────────────┬───────────────┘             │  └──────────────────┬──────────────────┘  │
                │                             │                     │ ABI (7 原语)         │
                │                             │  ┌──────────────────▼──────────────────┐  │
                │                             │  │ L3 CartOS Core (cart_host_pump)     │  │
                │                             │  │  + native_runner + rv32vm_runner    │  │
                │                             │  │  + cart_loader_pair (原生/Flash/SD) │  │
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
│ 共享底座 (sysmgmt/infra/boards白名单)    │◀───────┼────────┼──────────┘
│  • RuntimeLifecycleHooks (S1 新增切口)   │        │        ▼
│  • PowerPolicy / PowerLifecycle (LP待机)│        │   镜像内嵌 TTF 子集 (只读)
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

在 `eink-firmware/main/sysmgmt/` 抽取纯钩子表注入 `PowerLifecycleInit()`，移除 `sysmgmt/` 中除 `application.cc` 外对 `main/ui/*` 的直接引用和链接依赖（§2.1 第 3 项）。下表是骨架，S1 以三个头文件的实际函数为准补全：

| 钩子函数 | `LEGACY` 模式绑定（保持现网行为） | `CARTOS` 模式绑定（宿主适配器实现） |
|---|---|---|
| `post_to_ui(fn, arg, urgent)` | `ScreenLvAsync()` / `ScreenLvAsyncUrgent()` | 投递到宿主主任务队列并唤醒它。以下钩子除 `has_pending_work()` 外都在主任务执行 |
| `on_prepare_standby()` | `UiPrepareStandbyOverlay()` | 停止派发新输入，通知各模块取消在途 HTTP 与长时间任务，继续 `cart_host_pump()` 直到没有续跑事件（`needs_more = false`）且在途异步结果已交付，再停泵并准备原生待机底图 |
| `on_pause_activities()` | `UiPauseWallpaperDecode(true)` + `UiPauseStandbyApplications()` + `UiPauseStandbyViews()` | 暂停 `mod_audio`，让 `mod_ibreader` 与 `mod_weread` 工作线程停在两次任务之间，`esp32_files` 关闭全部底层文件（§4.3）。随后由现有流程等待 `SdAccessIsIdle()` |
| `on_resume_activities()` | `UiResumeStandbyApplications()` + 刷状态栏 | 恢复 SD 与工作线程，恢复泵送，以 `CART_REFRESH_FULL` 重绘当前界面。`ui_lvgl` 目前没有整屏重绘接口，S2 新增 `cart_ui_lvgl_redraw(ui, hint)` |
| `on_paint_shutdown(low_bat)` | `LVAdapterDisplay::ShowPoweredOffScreen()` / 低电提示 | 返回是否画成功。执行 `cart_host_shutdown()` 并 join 全部 Worker 后，直接通过 `bsp_display_ops_t` 刷入内置关机/低电底图（零卡带依赖） |
| `on_power_off_failed()` | `UiRollbackPowerOff()` | 宿主已停机，无法原地恢复，直接重启 |
| `stats()` | `EpdGetStats()` | 显示任务的已提交、已完成、失败计数，供唤醒首帧判定 |
| `show_notice()` 等提示与升级确认 | `system_notice.h`、`update_presentation.h` 的现有实现 | `cart_ui_lvgl_notice()` 或 `apps/settings` 页面 |
| `has_pending_work()` | 检查 `TtfConvertBusy()` 等既有标志 | 检查工作线程、在途异步请求及显示任务。由电源任务跨线程调用，只读原子量 |

**待机不向卡带发通知。** ABI 没有挂起事件，`PAUSE` 只表示即将卸载。待机对卡带透明：沙箱留在 PSRAM，停泵期间不派发事件。单事件墙钟从首次派发起算，`esp_timer_get_time()` 在浅睡中继续走，所以必须等当前事件结束后才能停泵，否则唤醒后会误判超时。超过 2 秒仍有在途工作则取消本次待机并记录原因。

### 4.3 `ports/esp32/` 与 `ports/esp32_eink/` 的目录与职责

```text
ports/esp32/                # 所有 ESP32 设备共用，不依赖 eink_bsp
├── cart_guard.h            # 一次访问前后要做的事（存储事务、调频锁），由产品注入
├── cart_esp32.{h,c}        # HAL（可把不小于给定大小的内存块放进 PSRAM）、Worker 与两次任务之间的暂停
└── cart_esp32_files.{h,c}  # 受限根目录的只读文件与目录，待机前收起、下次读取时重开；不用 FreeRTOS，主机可测

ports/esp32_eink/           # 墨水屏设备，依赖 ports/esp32 与 eink_bsp 公开头文件，主机可测
└── cart_eink.{h,c}         # cart_panel_t -> 整屏原生帧 -> 显示任务 -> submit()（D3）；触摸与按键队列；不经 LVGL 的整屏图片
ports/sim/                  # 平台无关的无声输出端 cart_sim_pcm
cmake/CartosEsp.cmake       # 把 CartOS 编成一个 ESP-IDF 组件，各设备宿主共用
hosts/esp32_ref/            # 最小宿主：测试图、桌面、设置
```

- **文件**：`cart_esp32_files` 给模块的是自己的句柄，记录路径、大小和修改时间。待机前关闭底层文件，唤醒后首次读取时重开并核对，文件变了或卡被拔出则返回 `CART_ERR_IO`，由应用提示重新打开（G7）。
- **刷新提示**：`AUTO → BALANCED`，`FAST → FAST`，`QUALITY → CLEAR`，`FULL → FULL`。397 驱动把 `BALANCED` 与 `FAST` 同样当作局部刷新处理。`clear_every` 让每第 N 帧自动升为 `CLEAR`，开机第一帧和刷新失败后的一帧用 `FULL`。刷新失败时隔 100 ms 再试，最多三次。
- **选板**：ESP-IDF 收集组件依赖时看不到 CMake 变量，`-DBSP_BOARD` 传不进去。`hosts/esp32_ref` 用 `idf_build_set_property()` 传递，S3 的运行时选择也用这个办法。
- **无声输出端**：使用平台无关的 `cart_sim_pcm`，不在 `ports/` 下另写（D7）。470 在 S4b 换成真实输出。

> **边界红线**：`ports/esp32/` 不引用 `eink_bsp`；`ports/esp32_eink/` 只引用其公开契约头文件（`bsp_types.h`、`bsp_profile.h`、`bsp_display.h`、`bsp_input.h`、`bsp_power.h`、`bsp_frontlight.h`、`bsp_storage.h`）。两者都严禁 `#include` `eink-firmware/main/*` 或任何 `CONFIG_BOARD_TYPE_*` / `CONFIG_DISPLAY_BACKEND_*` / `CONFIG_METALIO_*` 宏。外部存储事务（`SdAccessTransaction`）与 CPU 调频锁（`PowerCpuWorkHold`）通过 `cart_esp32.h` 中的函数指针注入，`hosts/esp32_ref/` 不链接 `eink-firmware/main`，可独立编过。`eink_bsp` 尚未拆仓，用 `EINK_BSP_DIR` 指向 `eink-firmware` 检出中的组件目录。

### 4.4 统一应用来源（S0）与过渡模块 `mod_weread`（S5–S6）

1. **统一应用来源（设计 §7.3）**：在 `runtime/` 补充合并“内置应用表（`is_xip = true`）+ 已扫描 `.cart` 目录（`is_xip` 按来源设置）”的统一注册源，供 `mod_catalog`、`cartos-host check` 和 `cart_loader_pair_t` 共用；修复目录检查固定传入 `is_xip = true` 导致非 XIP `.cart` 被误拒的问题。
2. **过渡契约 `abi/include/cart_weread_v1.h`**：定义 `weread.v1`（扫码登录、书架同步、目录获取、离线章节/进度读写与同步解决），由 `modules/mod_weread/` 封装 `libweread`，`wr_hal_t` 由宿主注入（桌面用 `wr_hal_posix`，ESP32 用 `wr_hal_esp32` 加 §2.1 第 4 项的传输实现）。`libweread` 是同步阻塞接口，扫码长轮询会占住线程，因此交互请求与后台同步、下载各用一个工作线程，都可取消。
3. **过渡权限定界**：`weread.v1` 不进入任何标准 Profile；宿主通过 `authorize_svc` 严格限制仅 `app_id == "weread"` 可绑定 `weread.v1`。接口传输层不得暴露 `libweread` 内部 C 结构体或裸指针，确保 Phase 2 切到方案 C 后只替换 `weread.cart` 而不影响其他应用。
4. **章节接入阅读服务（新定）**：`reader.v1` 的字节格式不变。`mod_ibreader` 增加宿主内部的内容源注册接口，接受 `ibreader` 已有的 `rd_source_t`。`mod_weread` 用 `rd_source_weread` 提供它，并返回一个形如 `weread:<book>` 的 URI，卡带交给 `OPEN`。内容源按调用方账户核对应用身份，其他应用打开该 URI 返回 `CART_ERR_DENIED`。遇到未下载的章节时 `RENDER` 返回 `CART_ERR_NOT_FOUND`，卡带经 `weread.v1` 请求下载，完成后重试。不采用每下载一章就合并整本 `book.ikb` 的做法，避免反复重写大文件。

5. **桌面已实现（2027-01-01）**：`abi/include/cart_weread_v1.h`、`modules/mod_weread/`、`apps/weread/`，并多了一项原计划没有的内容：书友的划线与想法（格式见 inkbook 的 `companion-formats.md`，只读）。与上文不同之处：内容源接口是 `modules/include/cart_book.h`，按章给出 `.ikc` 文件，不经过 `rd_source_weread`；只用一个工作线程，用户在等的请求会打断扫码轮询，因此不需要第二个；没有进度上传与冲突解决，只在首次打开时用账号里的进度。2027-01-02 用真实账号在桌面核对过一本 EPUB 格式书的书架、正文、划线、想法和回复，TXT 格式书只在真机上打开过一本。
6. **真机已联网（2027-01-02，仅 470）**：设置里有 Wi-Fi 页（`abi/include/cart_wifi_v1.h`、`modules/mod_wifi/`），平时不联网，微信读书要用时才连，闲置 60 秒后断开。设备上核对过书架、正文、划线和想法。397 的固件没有网络。

### 4.5 Cardputer ADV 播放器

**硬件**（[M5Stack 官方资料](https://docs.m5stack.com/en/core/Cardputer-Adv)）：

| 项目 | 规格 | 对计划的影响 |
|---|---|---|
| 芯片 | ESP32-S3FN8，双核 240 MHz，8 MB Flash，**无 PSRAM**（乐鑫型号规格） | `.cart` 由解释器执行，原生应用按 Xtensa 编译。内存是主要约束 |
| 屏幕 | 1.14 英寸 ST7789V2，240 × 135 彩色液晶，SPI | 条带转 RGB565 后直接发送，不需要整屏帧。界面先保持灰度 |
| 键盘 | 56 键，TCA8418，I2C（G8/G9），中断 G11 | 没有触摸，界面必须能用按键操作 |
| 音频 | ES8311 + NS4150B，1 W 喇叭，3.5 mm 耳机口；I2S 为 G41 位时钟、G43 声道时钟、G42 数据输出 | 引脚表没有单独的主时钟，[M5Unified](https://github.com/m5stack/M5Unified/blob/master/src/M5Unified.inl) 把 ES8311 设为以位时钟作主时钟，照此配置。插入耳机时喇叭功放由硬件关闭 |
| 存储 | microSD，SPI：G12 片选、G14、G40、G39 | 音乐来源，限定读取 `/sd/music` 或 `/sd/mp3`，都没有时读整张卡。支持 FAT32 与 exFAT |
| 供电 | 1,500 mAh 电池，物理电源开关 | 播放时可熄屏，本期不做深睡 |

**内存预算**（不开 Wi-Fi 和蓝牙）。用 ESP-IDF 6.1 实际编译 `hello_world`，`idf.py size` 报告剩余 296,313 B（289 KiB）。下列各项来自 ESP32-S3 编译结果、现有代码常量，或标明的估计：

| 用途 | KiB | 依据 |
|---|---:|---|
| `cart_host` 与事件、句柄、异步表 | 16 | 实测结构大小 × 默认容量 |
| `ui_lvgl` 实例 | 27 | 实测 27,216 B |
| LVGL 条带、公共部分 | 11 | 240 × 33 B；公共部分桌面实测 2.8 KB |
| 前台应用控件额度 | 32 | 桌面在 240 × 135 下实测最多 15.3 KB，估计值 19.4 KB。现为 128 |
| 应用内存 | 16 | `music.json` |
| MP3 状态与解码任务栈 | 27 | 6.5 + 20 |
| SD 预读与一帧 PCM | 21 | 16 + 4.5。预读在 320 kbps 下约 0.4 秒 |
| I2S 输出队列 | 19 | 100 ms，48 kHz 双声道。现为 300 ms |
| 曲目列表 | 12 | P1 新增，最多约 12 KiB 文件名，列不全时界面会说明 |
| 屏幕发送缓冲 | 15 | 两条 16 行 RGB565 |
| 主任务栈与其他任务 | 16 | 估计 |
| SD、文件系统与驱动 | 16 | 估计 |
| **合计** | **约 228** | 剩余约 61 |

**P1 桌面实测**：`cartos-host --player` 只用键盘走完选曲、自动下一首、进出文件夹后，堆峰值 131 KiB。表中对应的堆内项目（内核、界面、LVGL、控件、应用内存、MP3 状态、一帧 PCM、输出队列、曲目列表）合计 144 KiB，回放测试以此为上限。任务栈、SD 预读、屏幕缓冲和驱动在桌面上没有对应项，要等 P2 实测。桌面指针为 64 位，只会偏高。

**P2 真机实测**（2027-01-01，一张 64 GB exFAT 卡，连续播放约 40 秒）：播放中片内空闲 175 KiB，最低 167 KiB，远高于 40 KiB 的要求。音频任务占一个核心约 16%，其中读卡约 3%，低于 30% 的门槛，D10 维持 `minimp3`。主任务栈 12 KiB 中最少剩 4.8 KiB，音频任务栈 24 KiB 中最少剩 6.5 KiB，没有断流。

加上底部按键栏、设置和彩色特效后再测：播放并显示特效时片内空闲约 159 KiB，最低 151 KiB。特效每秒最多 25 帧，绘图占另一个核心约 25%，音频任务仍约 16%，没有断流。桌面回放的堆峰值 149 KiB，上限改为 152 KiB，增加的部分主要是特效约 15 KiB 的缓冲。

`mod_audio` 只有一个工作线程，既读文件又解码，输出队列只有 100 ms。实测最慢一次读卡 7.7 ms，因此没有实现表中的 16 KiB 预读。T27 的长时间播放若出现断流再补。

ESP-IDF 自带的 FatFs 关闭了 exFAT，也没有提供选项。工程在构建目录里复制一份并打开它，不改动 ESP-IDF。

结论是**放得下，但余量不大**。验收要求运行中片内空闲最低值不小于 40 KiB。加 Wi-Fi 或阅读功能都需要重新算账，不在本期承诺。

**要补的功能**：

1. **解码器接口**：`mod_audio` 把 WAV 与 MP3 放到同一接口后，按文件内容识别。MP3 支持 MPEG 1 / 2 / 2.5 Layer III、CBR 与 VBR、单双声道，跳过 ID3v2，读取 Xing / VBRI 头得到时长并用于跳转。没有这些头时按码率估算。坏帧跳过，不中断播放。`audio.v1` 字节格式不变。
2. **曲目列表**：新增只读、分页的 `library.v1`，按目录列出音乐文件，只授权给 `music`。`cart_file_api_t` 没有列目录接口，由宿主另外提供。Phase 2 的 `fs.v1` 完成后由它取代。2027-01-02 起改为通用的 `files.v1`：应用给出所需的扩展名，服务负责列目录、过滤和排序，随系统提供的应用可以使用。选文件的界面在 `sdk/file_picker`，音乐和阅读共用。
3. **音乐应用**：曲目列表、上一首、下一首、播完自动下一首。接哪一首由播放器自己决定（见第 8 项）。本期不做封面、歌词和播放列表文件，曲目先显示文件名。
4. **按键操作与小屏布局**：`ui_lvgl` 增加焦点移动与确认，由宿主把按键送入。音量、返回桌面由宿主处理。`music` 与 `launcher` 增加紧凑布局，控制按钮必须在首屏可见。
5. **底部按键栏、设置、关屏、特效**（已实现）：`ui.tree` v1 增加 `KEY_BAR`（底部五个按钮，对应屏幕下方的 3–7 键）、`STEP_ROW`（左右调节的一行）和 `VISUAL`（宿主绘制的声音画面）。新增 `settings.v1`，管音量、亮度、自动关屏时间和特效样式，最后一次改动 2 秒后写入 NVS。特效取输出队列里即将听到的 1024 个样本，由宿主绘制，应用拿不到声音数据。熄屏时不取样也不绘制。
6. **字体**：离线生成 12 像素中文点阵字体，覆盖 GB2312，放在 Flash 中直接读取。`cart_ui_lvgl_cfg_t` 增加备用字体指针。实际采用缝合像素字体 12 px（OFL-1.1），1 bpp，7,675 个字符，约 192 KB。字体本身缺 GB2312 中约 50 个生僻字；繁体和日文专用汉字不在字符集内，`tools/pixel_font.py` 可以扩充。

7. **图标桌面与 SD 卡应用**（已实现）：桌面横排图标，一屏三个，左右键选择。开机或插卡时扫描卡上 `/sd/apps` 里的 `.cart`，最多 16 个，坏文件跳过并写日志，与内置应用同 ID 的不采用。每个应用运行内存上限 48 KiB，程序上限 64 KiB，每登记一个约占 2.5 KiB。真机实测：`stopwatch.cart` 在 CartVM 里运行、音乐同时在后台播放时没有断流，片内空闲最低 113 KiB。实测用的 `.cart` 编在测试固件里，走同一套扫描、加载和执行代码，只有从卡上读文件这一段换成了读内存。
   《星砂》要 264 KiB 宿主内存，放不下，桌面会说明原因。
8. **连续播放与断点**（已实现）：`audio.v1` 增加 `PLAY_FOLDER` 和 `STEP`，由播放器自己扫描目录找下一首，退出音乐、切到其他应用或熄屏都接着放，坏文件跳过。正在放的歌和位置每 30 秒、暂停和切歌时写入 NVS，开机后 `RESUME` 从那里继续，列表也停在这首。
9. **U 盘**（已实现）：新增 `disk.v1` 和 `apps/disk`，只授权给这个应用。借出前停止音乐、不再打开任何文件，再把 USB 口从串口切给 TinyUSB 的存储设备，扇区读写直接落到卡上，写失败会报告给电脑。电脑没有推出就退出时再问一次。收回后设备重启，重新读卡。借出期间没有 USB 串口，刷机前先退出。芯片只有 USB 全速，真机从 Mac 读卡实测 0.65 MB/s；写入方向用内存盘验证了 USB 一侧，卡的写入在空白区单独验证，8 KiB 约 7.8 ms。首次连接时 macOS 会询问是否允许配件连接。芯片看不到拔线，只能看到总线静默，所以电脑睡眠时也显示“等待电脑”。桌面版只在回放测试里提供它（`--player --disk`），电脑一方由脚本扮演。2027-01-02 起 USB 一侧移到 `ports/esp32_usb_disk`，S3 用全速，S31 用高速，无名 4.7 共用同一个应用。借出和收回在 `mod_disk_tick` 里执行，`LEND` 改为异步，因为应用处理一个事件超过 200 毫秒就会被系统结束。4.7 真机实测：24 MB 随机数据写 4.9 MB/s，读 5.2 MB/s，内容一致，退出后重启并重新挂载。
10. **电源管理**（已实现）：分三层。平台只报告自己知道的（电量、外部供电、是否充电）并执行熄屏和休眠；`mod_power` 统一决定何时熄屏、休眠和提醒低电量；应用通过 `power.v1` 只能读电量，或请求工作期间不休眠，应用退出后请求失效。电量由系统画在标题栏右端，图标加数字。Cardputer 只有电池电压（G10，分压比 2），测不到是否在充电，所以连着电脑时只多显示“USB”，只供电的充电器识别不出来。没有按键也没有放歌时默认 10 分钟后浅睡，可选 5、10、30 分钟或从不；连着电脑、放歌或借出存储卡时不睡。电量降到 10% 提醒一次；显示 0% 且 30 秒没有按键时，保存播放位置后休眠，放歌也不例外。浅睡保留内存，键盘或 G0 唤醒，唤醒的那次按键不触发操作。睡前断开 USB 上拉、醒后恢复，电脑会重新识别设备。电量由电压粗略换算，放音乐时会偏低。串口按 `R` 可看上次休眠的时长和前后电压，省电效果还要用一整夜实测。桌面模拟器默认不显示电量，开发时用 `--battery N` 假装有电池。

```text
hosts/cardputer_adv/        # 独立 ESP-IDF 工程，板级引脚和驱动只出现在这里
├── partitions.csv          # 8 MB，单应用分区，USB 刷写
└── main/
    ├── main.c              # 装配、主循环、熄屏、最小错误画面
    ├── adv_lcd.c           # cart_panel_t -> ESP-IDF 自带的 ST7789 驱动，背光调亮度
    ├── adv_keyboard.c      # TCA8418 -> 焦点、确认、返回、音量
    ├── adv_audio.c         # cart_pcm_api_t -> I2S + ES8311，write 不阻塞
    ├── adv_store.c         # 设置写入 NVS
    └── adv_sd.c            # SPI 挂载与 library.v1 的目录读取
```

键盘与 ES8311 共用一条 I2C 总线，统一由主任务访问。首次刷写会覆盖原厂固件，可用官方 Easyloader 恢复，刷写由 Han 确认后进行。

### 4.6 电子书出声与听书

**470 的硬件**（取自 `eink-firmware` 的板级配置和 `docs/ble_chip-audio-protocol.md`）：喇叭由 NS4150 功放驱动，声音经外接的蓝牙音频芯片输出。主控用 UART 发 AT 命令控制该芯片，用 I2S 送 PCM，I2S 的时钟由芯片提供，旧驱动用 16 kHz。功放与芯片电源各由扩展 IO 的一个引脚控制。旧驱动已在 `59f48c2` 删除。

**做法（已实现）**：

1. `eink_bsp` 的 `bsp_audio.h` 只管 I2S 与功放开关，由 `BSP_CAP_SPEAKER` 报告这块板子有没有喇叭。芯片经串口切到本地喇叭模式，串口与面板校准值共用，所以放在 `runtimes/cartos` 的板级启动里。没有恢复蓝牙耳机、通话和录音。
2. `ports/esp32_eink/cart_speaker.c` 把它接成 `cart_pcm_api_t`。真机上的芯片固件是 V1.03，对 `AT+SAMPLE` 回答 `AT ERROR`，时钟固定 16 kHz，所以在端口层混成单声道并转换到 16 kHz，7 kHz 以上的声音会丢失。
3. 电子纸刷新时占用处理器，解码速度约减半，原来的 300 ms 队列会断。470 改为预存 1 秒，音量由 `cart_pcm_api_t` 的可选函数 `volume` 在输出端调节，预存的声音也立即生效。
4. 停止或暂停 3 秒后、以及休眠之前关闭功放。芯片与 4G 共用电源，与现网固件一样保持供电。播放期间不休眠、不降频。

`apps/music` 不需要改动。桌面模拟器已用同一份 `music.cart` 在 680 × 1212 触摸屏和 240 × 135 按键屏上运行。

**听书（以后做，不在 M4 内）**：`reader.v1` 提供当前位置之后的文字，新增 `tts.v1` 服务把文字变成 PCM，经 `mod_audio` 的同一输出播放。朗读在后台继续，翻页跟随朗读位置。语音在设备上合成还是由网络服务合成尚未决定，它决定内存、联网和费用，动手前先由 Han 选定。

---

## 5. 实施步骤

每步可独立编译、测试并提交；**S0、S1、S2 彼此无强前置，可并行推进**。S0、S2 同在 `cartos` 仓，S0 只改 `runtime/`、`hosts/desktop/`，S2 只改 `ports/` 和 `ui_lvgl` 的重绘接口，各自只提交自己的文件。P1 改 `mod_audio`、`ui_lvgl`、`apps/`，其中 `ui_lvgl` 与 S2 有交叠。P1 已先完成，S2 的重绘接口在其上添加。

| 步骤 | 涉及仓库 | 交付内容 | 验证与完成标准 |
|---|---|---|---|
| **S0 桌面 `.cart` 混用（已实现）** | `cartos` | 详见并由 [A0 实施计划](a0-plan.md) 扩展执行：统一应用来源；`cartos-host` 接入 `rv32vm_runner`、`cart_loader_pair_t`、`--app <id\|path.cart>` 与 `inspect`/`check`；自动发现 `CARTOS_RISCV_CC` 并编出 `.cart`（含 `starsand.cart`）；补齐 `CART_UI_OP_SURFACE`、`timer.v1` 与方向键；启用 `event_exec_timeout_ms = 100`（G6） | `build-desktop` 与 `build-headless`（含 `CARTOS_WITH_VM=ON`）全过；新增用例验证越界写及 `while(1)` 在 `< 500 ms` 内隔离并回落原生 `launcher`；`replay_starsand` 通过；CI 的 `desktop` 任务装上 RISC-V 编译器并实跑 `.cart` 用例 |
| **S1 清理与 `sysmgmt` 解耦（已完成，未在真机上复测）** | `eink-firmware` | 删除 `main/business/weread/*` 及 `tools/firmware/test_weread.{py,cc}` 并更新 `TODO.md`；在 `sysmgmt/` 抽出 `RuntimeLifecycleHooks`，收纳三个由 `ui/` 实现的头文件，去掉待复用文件对 `Board` 的调用；`system_presentation` 例外只剩 `application.cc` | `check_dependencies.py` PASS；新增链接测试，证明待复用的 `sysmgmt/`、`infra/`、`boards/common/` 白名单在没有 `ui/` 和 `Board` 时能链接；`test_eink_pal_integration.py`、`test_lifecycle_fixes.py` 及现网 4 目标洁净构建全绿 |
| **S2 ESP32 端口层（已完成，真机画面未测）** | `cartos` | 先实现共用的 `ports/esp32/`，再实现 `ports/esp32_eink/` 与最小验证入口 `hosts/esp32_ref/`；`cart_sim_pcm` 移到平台无关目录；`ui_lvgl` 增加整屏重绘接口；扩展 `tools/check_boundaries.sh` 守卫 `ports/esp32*/` 零产品/板型宏，且 `ports/esp32/` 不引用 `eink_bsp` | `check_boundaries.sh`、`build-core`、`build-headless`、`build-desktop` 不退化；像素转换与文件重开逻辑有主机单元测试；在 ESP-IDF 6.1 下为 `esp32s31`、`esp32s3` 独立编过 `hosts/esp32_ref/`。**有真机时先在 470 上刷一张测试图**，尽早验证 `submit()`（G1） |
| **S3 同仓双入口装配（代码完成，真机行为在 S4 验收）** | `eink-firmware` | Pin 固定提交引入 `cartos`（及 `cartvm`）；新增 `CONFIG_EINK_RUNTIME_CARTOS` 与 `470-cartos`/`397-cartos` 配置；隔离旧 `ui/`、`boards/`、`--wrap=lv_malloc_core` 与 LVGL I1 补丁，接入 `ports/esp32`、`ports/esp32_eink`、内嵌字体子集与 Flash XIP `launcher.cart`；实现按键切回另一启动槽；桌面首帧画出后才确认新固件有效 | `LEGACY` 既有 4 目标构建零退化；`470-cartos`（`esp32s31`）与 `397-cartos`（`esp32s3`）洁净构建通过，`check_dependencies.py` 通过；镜像小于 5 MiB 应用槽并记录余量 |
| **S4 真机 M4 与 VM 测速** | `eink-firmware`、`cartos` | 在 `470` 与 `397` 实机执行 **T17**（分阶段 SRAM/PSRAM 水位、零拷贝像素地址、最多两页）、**T24**（100 次切换、低内存降级、原生恢复屏）与 **T26**（待机，见 §5.2），实测 `cartvm` 指令吞吐与单拍耗时 | 实机通过 T17/T24/T26，原生与 `.cart` 两种形态各跑一遍；397 上新固件故意崩溃时自动回滚，按键能切回 `LEGACY`；470 为单槽，改为验证能用整机备份恢复；100 次切换后 SRAM/PSRAM 净增与最大连续块无劣化；实测并回填 `cartvm` 吞吐与单拍耗时到文档 |
| **S4b 470 出声（已完成，30 分钟连续播放与待机功耗未测）** | `eink-firmware`、`cartos` | `eink_bsp` 增加 `bsp_audio.h` 并恢复蓝牙音频芯片的本地喇叭通路；`ports/esp32_eink/` 接成 `cart_pcm_api_t`，含采样率转换（§4.6） | 先用独立测试固件放正弦波，确认喇叭通路；再从 SD 卡连续播放 MP3 30 分钟不断流，期间翻页和切换应用正常；停止后功放断电，待机功耗不高于 S4 的实测值 |
| **S5 过渡 `mod_weread` 与网络唤醒** | `cartos`、`eink-firmware` | 定义 `abi/include/cart_weread_v1.h` 与 `modules/mod_weread`，实现内容源接入（§4.4）；在 `eink-firmware` 的 `infra/network` 实现按请求交互标志自动持 `PowerNeedHold(ForegroundNetwork)` 唤醒 `WifiRadio`（零 URL 特判）与待机 socket 取消 | `cartos` 桌面无头回归 + `470-cartos` 编译通过；`mod_weread` 严格受 `authorize_svc` 限制仅对 `weread` 可见，其他应用打开 `weread:` URI 被拒；`libweread` 的分配全部入账；长轮询期间翻页和取消不受影响 |
| **S5b 系统设置** | `cartos`、`eink-firmware` | 产品私有 `device.v1`（Wi-Fi 扫描与连接、时间、前光、电量、固件更新、切回旧固件）与 `apps/settings`，只授权给 `settings` | 桌面用替身回归；清空 NVS 的设备只用 `CARTOS` 固件完成配网、对时和一次 OTA |
| **S6 `weread.cart` 应用与双端回归** | `cartos` | 实现 `apps/weread/`（扫码、书架分页、目录、阅读排版、离线缓存、进度同步与冲突弹窗），接入 `sdk/ui_builder` 与 `sdk/reader_ui` | 桌面无头录制回放通过（使用模拟服务器，不含真实账号数据）；同一份 `weread.cart` 放入 `470`/`397` SD 卡实机运行全部核心路径 |
| **S7 阶段 B 切流封版** | `eink-firmware`、`cartos` | 按 §5.2 对照现网 `470-reader`/`397-reader` 验收，并验证 `LEGACY <-> CARTOS` OTA 往返升级；冻结现网旧壳层 | 对照表全部通过，往返升级后登录状态、缓存、进度和字库完好；`470-cartos` / `397-cartos` 升为主力构建，旧 `main/ui/*` 转入仅修严重 Bug |
| **P1 MP3 与小屏，桌面先行（已完成）** | `cartos` | 解码器接口与 MP3、`library.v1`、音乐应用列表与自动下一首、按键焦点、紧凑布局、点阵字体、可配置额度与 `cart_profile_player` | 桌面以 `--player`（240 × 135、只有按键、播放器的内存配置）只用键盘完成选曲到自动下一首，见回放 `player.txt`；MP3 用例覆盖 CBR、VBR、单声道、ID3v2、截断与坏帧，并做模糊测试；峰值内存不超过 §4.5 预算；既有 WAV、界面与堆检查不退化 |
| **P2 Cardputer ADV 点亮（已完成，耳机未测）** | `cartos` | `hosts/cardputer_adv/` 工程与屏幕、键盘、SD、ES8311 四个驱动 | ESP-IDF 6.1 洁净编译；真机显示测试图、读到按键、列出 SD 文件、喇叭与耳机播出正弦波；实测 MP3 解码占用并确认 D10 的选型 |
| **P3 播放器装配与验收** | `cartos` | 装配内核、界面、音频与应用，先原生，再接 Flash 内的 `.cart` | 真机通过 **T27**（§5.2） |

依赖关系：

```text
S0 ──┐
S1 ──┼──▶ S3 ──┬──▶ S4 ───┐
S2 ──┘         ├──▶ S5 ───┼──▶ S6 ──▶ S7
               └──▶ S5b ──┘
S4 ──▶ S4b

S2（共用部分）──▶ P2 ──┐
P1 ────────────────────┴──▶ P3
```

**播放器是独立支线**：P1–P3 不等 S1、S3–S7，电子书各步也不等它。P3 的原生形态不需要 S0，`.cart` 形态需要。
S5、S5b 的桌面部分在 S0 完成后即可开始，真机部分等 S3。真机验收集中在 S4、S6、S7 和 P2、P3，需要有人操作设备。

### 5.1 各步关键执行提示

- **S0 提示**：`desk.c` 与 `hosts/desktop/host_main.c` 中的应用启动流程不要复制两份，统一经 `cart_loader_pair_t`（静态原生表在前、`.cart` 目录加载器在后）与统一应用来源查询；`tests/desktop/test_acceptance.c` 新增混合运行与恶意 `.cart` 故障回落用例时，仍须确保 [check_heap.sh](../tools/check_heap.sh) 通过。累计执行上限对原生应用同样生效，只能在其返回后判定；Sanitizer 构建较慢，上限作为测试参数放宽，`< 500 ms` 的断言只在 Release 构建执行。
- **S1 提示**：`eink-firmware` 删除 `main/business/weread/*` 前再次运行 `grep` 确认零外部引用；`RuntimeLifecycleHooks` 应保持纯 C 函数指针表或极简 C++ 纯虚/POD 结构，避免把 `lvgl.h` 带入 `sysmgmt/` 头文件传递依赖中。
- **S2 / S3 提示**：`eink_bsp` 的 `EPDiy` 组件因 LGPL-3.0 隔离在自身静态库中带有 `-fno-lto`，而 `eink-firmware` 对 `main`、LVGL、FreeType 等目标逐个开启 LTO；S3 引入 `cartvm` 时允许为 `cartvm` 单独开启 `-O3` 以提升解释器吞吐，同时保持 `components/eink_bsp` 组件属性不被改写。ESP-IDF 在读取 Kconfig 之前就展开组件依赖，`idf_component_register` 的 `REQUIRES` 不能由 `CONFIG_EINK_RUNTIME_CARTOS` 决定，须由 `build_board.py` 像 `BSP_BOARD` 一样用 `-D` 传入运行时类型，再写进对应的 Kconfig 项。
- **S4 提示**：`470-cartos` 的链接映射与分阶段堆快照（含 `MALLOC_CAP_INTERNAL`、`MALLOC_CAP_SPIRAM`、最大连续块、各任务栈余量及三池峰值）按 [Phase 0 实施计划 §5.2](phase0-plan.md#52-m4-内存与回退验收) 的阶段采样，写入实机验收报告，不凭估算填表。各 Profile 的额度是估计值，此时按实测调整。Reader 预设不含 `audio`，产品使用自己的 Profile。
- **S5 / S6 提示**：`apps/weread/` 的 JSON/书架列表响应如果在单拍内遍历过多条目可能逼近 `4,000 µs` 单拍上限，应由 `mod_weread` 在原生侧做好分页索引与结构化二进制编解码，`weread.cart` 仅拉取当前页条目；`apps/weread` 严禁引用任何 `libweread` 头文件。`check_boundaries.sh` 目前不允许模块包含 `weread/` 目录下的头文件，只为 `mod_weread` 放开，不放宽其他模块。

### 5.2 补充验收（新定）

**T26 `test_standby_resume`（S4，470 与 397）**：分别在桌面、开着书、播放中、翻页刷屏中、下载中进入待机。下载一项在 S6 补测。

- 2 秒内排空或明确取消，卸卡时打开的文件数为 0。
- 待机超过 5 分钟后唤醒，仍在原位置，没有超时故障，首帧全刷。
- 待机中拔卡再唤醒，应用报告读取失败，不崩溃。
- 连续 50 次后 SRAM / PSRAM 无净增。

**T27 `test_adv_player`（P3，Cardputer ADV）**：

- 喇叭和耳机都能正常出声，音量可调，插拔耳机不影响播放。
- 320 kbps、48 kHz 双声道 MP3 连续播放 2 小时，输出队列没有断流，片内空闲最低值不小于 40 KiB。
- 播放中反复按键、滚动列表、熄屏亮屏，没有可闻的卡顿。
- 播放中在桌面与音乐应用之间切换 100 次，声音不断，内存无净增。
- 200 首、含中文文件名的目录可以浏览，播完自动下一首。
- 坏文件跳过并提示；播放中拔出 SD 卡时停止并报错，不崩溃，重新插卡后可恢复。
- 记录解码占用、单曲开播耗时和播放时的续航。

**阶段 B 切流对照表（S7）**：S4 先在同一台设备的 `LEGACY` 固件上按同一方法采集基准。

| 项目 | 通过条件 |
|---|---|
| 功能 | 扫码登录、书架、目录、阅读、离线重开、进度同步与冲突处理、配网、固件更新逐项可用 |
| 翻页耗时（按下到刷新完成，中位数与 P95） | 不超过 `LEGACY` 的 1.2 倍 |
| 开书到首页 | 不超过 `LEGACY` 的 1.2 倍 |
| 待机平均电流 | 不超过 `LEGACY` 的 1.1 倍 |
| 稳定性 | 连续使用 7 天无重启、无丢失进度 |
| 未迁移的旧功能 | 壁纸、文件传输、USB U 盘、TXT / EPUB 阅读逐项列出，由 Han 决定迁移或放弃后才冻结 |

1.2 倍、1.1 倍和 7 天是起步值，拿到基准后可以调整。

---

## 6. 退出门禁

- [ ] **S0**：`cartos-host` 支持运行 `.cart`（`--app <path.cart>` 与桌面混用），`check` 与启动预检对 XIP / 非 XIP 一致；恶意 `.cart` 在 `< 500 ms` 内隔离并回落 `launcher`；现有 M1/M2/M3 与边界/堆检查全部通过。
- [ ] **S1**：`eink-firmware` 清理 `main/business/weread/` 与 `test_weread.{py,cc}`；`system_presentation` 例外只剩 `application.cc`，待复用代码可脱离 `ui/` 和 `Board` 链接；现网 4 目标构建与既有主机测试全绿。
- [ ] **S2–S3**：`ports/esp32*/` 零板型/产品宏依赖；`eink-firmware` 的 `470-cartos`、`397-cartos` 与 `LEGACY` 构建均洁净通过，镜像放得进 5 MiB 应用槽；按键可切回旧固件。
- [ ] **S4**：`470` 与 `397` 实机通过 **T17**、**T24** 与 **T26**；连续切换 100 次卡带无 SRAM/PSRAM 净增与碎片劣化；休眠卸卡排空、唤醒全刷、原生恢复屏实机验证通过，且回填实测 `cartvm` 耗时数据。电子书出声由 S4b 单独验收，不阻塞切流（D7）。
- [ ] **P1–P3**：Cardputer ADV 只用键盘即可从 SD 卡选曲并播放 MP3，喇叭和耳机出声，实机通过 **T27**。M4 需要本项与 S4 都通过才算完成；本项未完成不阻塞 S5–S7。
- [ ] **S5–S7**：同一份 `weread.cart` 在 `cartos-host` 桌面与 `470`/`397` 真机跑通登录、书架、目录、阅读、离线缓存与进度同步；配网与固件更新不依赖旧界面；§5.2 对照表通过；`LEGACY <-> CARTOS` OTA 双向验证通过，现网旧 UI 壳层正式冻结。

---

## 7. 风险与避坑

| 风险 | 触发原因 | 防护措施 |
|---|---|---|
| **LVGL 堆接管与 I1 补丁冲突** | 现网 `main/CMakeLists.txt` 全局 `--wrap=lv_malloc_core` 并重写 `lv_draw_sw_blend_to_i1.c`；CartOS `ui_lvgl` 依赖 `LV_STDLIB_CUSTOM`（`uil_mem.c`）与 8-bit 灰度条带 | S3 在 `CONFIG_EINK_RUNTIME_CARTOS` 下完全跳过现网 LVGL `--wrap=lv_malloc_core` 和 I1 补丁，使用独立 `lv_conf.h` 与 `uil_mem.c` 记账，条带到 `I1`/`I4` 转换留在 `ports/esp32_eink`。 |
| **`EPDiy` LGPL-3.0 与 LTO 边界被破坏** | `eink-firmware` 对多个目标开启 LTO，若错误修改 `components/eink_bsp` 链接选项会破坏 LGPL-3.0 方案 B 可重链接要求 | 严禁改动 `components/eink_bsp/CMakeLists.txt` 的 `-fno-lto` 隔离；仅在 `cartvm` 与 `cartos_core` 目标上启用 `-O3` / LTO。 |
| **`submit()` 首次用于产品显示** | 现网界面没有使用过它，局部刷新、残影和灰度效果未知 | S2 先刷测试图。效果不及现网时在 `eink_bsp` 内修驱动，不在 `ports/esp32_eink` 绕过。470 声明的 `supports_partial_rect = true` 与实现不符，一并改正。 |
| **切到 `CARTOS` 后回不去** | 新固件没有更新入口，或启动即崩溃 | 按键切槽在启动代码中实现；首帧画出后才确认固件有效，崩溃由 Bootloader 回滚。两种固件都不改分区表和 `font_data`，NVS 新增键使用独立命名空间。 |
| **Cardputer ADV 内存不足或碎片化** | 只有片内内存，预算余量约 61 KiB，其中两项是估计值 | 大块缓冲启动时一次分配，运行中不再申请。P2 点亮后立即用实测值更新预算。不足时依次缩减事件与句柄表容量、屏幕缓冲和 `ui_lvgl` 节点表。 |
| **SD 卡读取抖动导致断音** | SPI 卡偶发长延迟，输出队列只有 100 ms | 预读压缩数据而不是加长 PCM 队列；解码任务优先级高于界面，屏幕与 SD 使用不同 SPI 控制器。 |
| **FatFS / NVS `--wrap` 与待机排空竞态** | `eink-firmware` 靠链接器 `--wrap` 实现 `SdAccessTransaction` 与 `Flash -> I2C -> NVS` 锁序 | `CARTOS` 模式保留 FatFS 与 NVS `--wrap`；`esp32_work.c` 每次磁盘操作包裹 `storage_begin/end`，浅睡前 `on_pause_activities` 先停止 Worker 再等 `SdAccessIsIdle()`。 |
| **`cartvm` 单拍超时误杀** | 在 ESP32-S31 PSRAM/Flash 缓存未命中时解析大块数据或一次性构建过多 UI 控件容易突破 `4,000 µs` 单拍墙钟 | 列表分页与章节解析留在宿主原生服务（`mod_weread` / `mod_ibreader`），控制面单拍只做轻量状态推进；大任务拆成多条事件分拍完成。 |
| **过渡模块 `mod_weread` 边界外溢** | 为图省事把 `libweread` 内部结构透传到 ABI 或开放给其他卡带，导致 Phase 2 方案 C 无法平滑移除 `mod_weread` | 严格限制 `weread.v1` 仅传输二进制值对象与句柄，通过 `authorize_svc` 仅向 `weread` 授权，其他应用一律不感知 `weread.v1`。 |
