# M2 实施计划（Phase 0b-1：ABI、Native Runner、Profile）

> **状态**：S0–S8 已完成，D1–D3 按推荐执行，§6.3 的退出门禁全部满足。ABI 为 v0.1，不承诺冻结。实现时补上的细节见 §8。
>
> **上游文档**：[Phase 0 实施计划 §3](phase0-plan.md#3-m2phase-0b-1abi-v01native_runnerprofile-与依赖门禁) 规定 M2 交付什么，[架构设计](design.md) 规定契约。本文规定怎么做、按什么顺序做、怎样算完成。标有“新定”的内容是上游没有写明、由本文补上的。

## 1. 目标

M1 证明了内核在模拟执行器上是对的。M2 要证明**真实的 C 应用只靠公开 ABI 就能在这个内核上运行**，全程不需要屏幕、SDL 或 LVGL。

完成时，下面这条链路由 CTest 自动跑通：

1. 宿主按 Profile 装配服务，从静态应用表启动 Launcher 探针应用。
2. 探针通过 `catalog.v1` 分页列出应用，能看到某个应用因缺少 `reader.v1` 而不可用。
3. 强行启动该应用会失败，探针仍在前台，并收到具体原因。
4. 换成带 `reader.v1` 的装配后，同一份探针能启动该应用，该应用退出后回到探针。

**不在 M2 内**：真实 UI 绘制、真实排版和音频、桌面窗口与命令行程序（M3），ESP32 移植（M4），RV32IM 执行器和 `.cart` 打包（Phase 1）。

## 2. 需要你拍板的三件事

每项都给了推荐做法。没有异议就按推荐执行。

### D1. 应用和内核共用的类型放在哪里

`cart_err_t`、`cart_event_t`、`cart_handle_t` 等类型现在只定义在 `core/include/cart_host.h`。应用也需要它们，但应用不允许引用内核头文件。

- **推荐：移到 `abi/include/cart_abi_types.h`，由 `cart_host.h` 包含它。** 定义只有一份，不会两边走样。代价是 `core/` 多一个只含类型的头文件依赖，`core/CMakeLists.txt` 和 `check_headers.sh` 要加一条包含路径。已有的宿主代码不用改。
- 备选：在 `abi/` 里另写一份，用编译期断言保证一致。内核保持完全独立，但每次改动都要改两处，而且同一个源文件不能同时包含两份同名类型。

### D2. 静态 Manifest 用什么工具生成

M2 要把 JSON 清单转成 C 结构体，并拒绝负数、小数、越界值和自相矛盾的声明。

- **推荐：Python 3 脚本，只用标准库。** 能严格报错，Phase 1 的 `.cart` 打包器可以复用，ESP-IDF 本来就需要 Python。代价是 M2 的外部依赖从“C11 + CMake”变为“C11 + CMake + Python 3”。只构建内核时仍不需要 Python。
- 备选：CMake 自带的 `string(JSON)`。不增加依赖，但我在本机 CMake 4.5.1 上试过，它会**静默接受重复的键（取最后一个）和 JSON 末尾的多余内容**，达不到上面的要求。它还要求把 CMake 最低版本从 3.16 提到 3.19。

### D3. ABI 编解码是手写还是生成

设计 §9 把这个问题留到首份 UI 契约落地时决定，也就是现在。

- **推荐：M2 手写 C，用固定字节样例锁定格式。** 目前只有 4 个服务，格式还会变，而最复杂的 UI 批次是变长指令流，生成器帮助不大。等 Phase 2 服务变多再考虑生成器，届时用同一组字节样例验证它的输出。
- 备选：现在就写 IDL 和 Python 生成器。以后加服务更快，但 M2 要多做并维护一个工具。

## 3. 目录与构建目标

```text
abi/include/        cart_abi_types.h  cart_abi_wire.h  cart_guest.h
                    cart_ui_v1.h  cart_audio_v1.h  cart_reader_v1.h  cart_catalog_v1.h
runtime/native/     native_runner.c/.h  guest_native.c
runtime/static_loader/  cart_registry.c/.h  static_loader.c/.h
modules/mod_catalog/    mod_catalog.c/.h
profiles/           cart_profile.c/.h  和五份预设
sdk/                catalog/  ui_builder/  reader_ui/
tools/              cart_manifest_gen.py  check_boundaries.sh
tests/headless/     测试替身、探针应用、T15/T16/T22
```

| CMake 目标 | 可以依赖 | 谁使用 |
|---|---|---|
| `cartos_abi`（仅头文件） | 标准 C11 | 所有人 |
| `cartos_core` | `cartos_abi` | 宿主侧 |
| `cartos_app_sdk` | `cartos_abi`、`sdk/` | 应用。**不得依赖 `cartos_core` 或任何模块** |
| `cartos_native_runtime` | `cartos_core` | 宿主侧，提供执行器、加载器和 Guest 函数的实现 |
| `cartos_mod_catalog`、`cartos_profiles` | `cartos_core`、应用注册表 | 宿主侧 |

应用只编译和链接 `cartos_app_sdk`。`cart_guest.h` 里的函数在应用目标中保持未解析，由最终的宿主程序通过 `cartos_native_runtime` 补上。

**构建开关（新定）**：`CARTOS_BUILD_CORE_ONLY` 目前默认 `ON`，而计划中的 M2、M3 构建命令都没有显式关掉它。M2 把默认值改为 `OFF`，新增 `CARTOS_BUILD_HEADLESS`。两者同时为 `ON` 时配置直接报错。M1 的命令本来就显式传 `ON`，不受影响。

## 4. 关键设计

### 4.1 编码规则

- 全部小端、定长字段，逐字节读写，不把缓冲区强转为结构体指针。这样 RV32 上不会出现未对齐访问。
- 读写都走带边界检查的游标。越界后游标进入错误状态，后续操作不再访问内存，调用方最后检查一次即可。
- 保留字段写 0，读到非 0 返回 `CART_ERR_INVALID`。未知操作码同样拒绝，不静默跳过。
- 每种消息至少有一份写死的字节样例，同时测试编码和解码。另外逐字节截断每份样例，确认解码器返回错误且不越界。

### 4.2 Native Runner 与应用入口（新定）

```c
typedef enum { CART_APP_WAIT, CART_APP_MORE, CART_APP_EXIT, CART_APP_FAIL } cart_app_result_t;

typedef struct {
    uint32_t state_bytes;                                      /* 可写状态大小 */
    cart_app_result_t (*on_event)(void *state, const cart_event_t *ev); /* NULL 表示续跑 */
} cart_native_app_entry_t;
```

| 应用返回 | 执行器返回给内核 | 含义 |
|---|---|---|
| `WAIT` | `CART_STEP_WAITING` | 事件处理完毕 |
| `MORE` | `CART_STEP_BUDGET_HIT` | 主动让出，下一拍以 `NULL` 续跑 |
| `EXIT` | `CART_STEP_EXITED` | 正常退出 |
| `FAIL` 或未知值 | `CART_STEP_FAULT` | 按故障回落 |

- **应用状态由执行器分配。** `load` 时分配 `state_bytes` 并清零，`unload` 时释放，分配失败返回 `CART_ERR_NOMEM`，走现有的加载失败回落。`load` 只接受内置应用表中的入口地址（设计 §7.3）。装配时检查 `state_bytes <= manifest.ram_bytes`。
- **应用禁止使用可写的全局变量和静态变量。** 原生应用再次启动时，全局变量会留着上次的值，而 Phase 1 每次启动都是全新镜像，两者行为会不一致。边界脚本检查应用目标文件中没有可写数据段。
- **Guest 函数不带宿主参数**，例如 `cart_svc_call(svc_id, op, ...)`。执行器在 `step` 期间设置线程局部的当前上下文，返回前清除。在 `step` 之外调用，有返回值的函数返回 `CART_ERR_STALE`。Phase 1 只替换这些函数的实现。
- 原生代码无法被强行中断，应用必须尽快返回。死循环的强制终止仍由 M1 的模拟执行器覆盖。

### 4.3 静态应用表与加载器

- 每条记录含注册 ID、UTF-8 展示名、是否在目录中显示、清单指针和应用入口。加载器与目录服务读同一张表，该表在宿主存活期间不变。
- 装配时拒绝空 ID、重复 ID、超长字段、非 `native` 架构和缺失的 home / fallback。**其他清单问题不在这里拒绝**，而是由统一预检报告，这样 Launcher 才能显示原因。fallback 应用例外，它必须通过预检，否则装配失败。
- 加载器实现现有的两段式接口，`is_xip` 为 `true`，正文指针就是应用入口本身。固定 4 个加载槽，不动态分配。未知 ID 在 `begin_inspect` 同步返回 `CART_ERR_NOT_FOUND`。

### 4.4 `catalog.v1`

只有一个同步操作 `LIST`，没有内存分配。对每个可见应用，用**该应用自己的 ID** 调用 `cart_host_check_manifest`，不使用 Launcher 的权限。

| 消息 | 布局（新定） | 大小 |
|---|---|---:|
| 请求 | `offset:u32, limit:u16, reserved:u16` | 8 B |
| 响应头 | `next_offset:u32, count:u16, flags:u16`，bit0 表示已到末尾 | 8 B |
| 条目 | `id[32], name[48], detail[24], expected:u32, actual:u32, grant:u32, io_err:i32, reason:u16, optional_issues:u8, flags:u8`，bit0 表示降级 | 124 B |

- `limit = 0` 返回 `CART_ERR_INVALID`。`offset` 超过末尾时返回空页和末尾标志。有条目可返回、但缓冲区连一条都放不下时返回 `CART_ERR_OVERFLOW`。
- 展示名连同结尾 NUL 最多 48 B，约 15 个汉字，超长由 Manifest 生成器拒绝。
- 授予值小于**非零**的期望值时置降级标志。期望值为 0 表示“给多少用多少”，不算降级。

### 4.5 `ui.tree.v1`

M2 交付编解码和无头替身，不绘制。

- 批次由指令序列组成，每条指令带操作码、长度和 `node_id`，按 4 字节对齐。单个批次上限 4 KiB，恰好以一条 `COMMIT` 结尾。
- **整批原子生效（新定）**：先完整校验再应用。任何一条出错，控件树保持原样，返回首个错误。校验器放在 `abi/`，M3 的 LVGL 后端直接复用。
- `CART_EV_UI` 的 `arg0` 为 `node_id`，`arg1` 为值，事件子类型放在 payload 开头。列表的 `LIST_REQUEST_RANGE` 以 `node_id` 为合并键，快速滚动时只保留最新范围。点击类事件不合并。
- 设置 Canvas 的 Surface 时，替身校验句柄类型和 `cart_surface_valid`，然后 `retain`。换页或卸载时 `release`。

### 4.6 `audio.v1` 与 `reader.v1`

M2 定稿格式，并用替身验证兼容性，真实实现在 M3。

- **audio**：7 个操作全部走同步调用，`PLAY` 返回成功只表示已受理，实际结果通过状态事件通知（新定）。进度事件使用非零合并键。音频事件会送达任何前台应用，SDK 默认忽略来源不认识的事件。
- **reader**：打开、载入章节、渲染、预取、读目录走异步，样式、进度、定位走同步，与设计 §6.3 一致。文档句柄类型取 `CART_TYPE_USER`（`0x0100`），在 `abi/` 中统一登记，避免模块间撞号（新定）。大目录通过 Blob 返回。
- reader 替身按请求复制输入、走内存票据，产出 T16 的固定像素页。它能注册为 v1 或 v2，用来测试版本不匹配。

### 4.7 Profile

Profile 是一份常量数据，包含内存上限和“服务名、主版本、内存策略、是否必需”的列表。装配函数把它与实际可用的服务实现匹配后逐个注册：必需服务没有实现则装配失败，可选服务缺失则跳过并报告。服务描述符存放在调用方提供的数组中，存活到宿主销毁。

`fs`、`http`、`kv` 等服务在 Phase 0 没有实现。预设会列出它们，但**不会注册空壳**，测试中才用替身补上。

初始额度如下，仅供起步，M4 真机实测后再调整。

| Profile | 单应用上限 | 应用总池 | 系统池 | 后台池 |
|---|---:|---:|---:|---:|
| Minimal | 0 | 0 | 0 | 0 |
| Standard | 512 KiB | 1 MiB | 512 KiB | 0 |
| Reader | 3 MiB | 4 MiB | 1 MiB | 0 |
| Audio | 1 MiB | 1.5 MiB | 512 KiB | 512 KiB |
| Desktop | 8 MiB | 16 MiB | 4 MiB | 1 MiB |

## 5. 实施步骤

每步都能独立编译和测试，完成一步就提交到 `main`。先用 S1–S4 打通最短链路，再补齐其余契约，这样入口和类型划分上的问题会最先暴露。

| 步骤 | 内容 | 完成标准 |
|---|---|---|
| **S0 准备** | 更新 README 和计划中过时的状态描述。调整构建开关。加 GitHub Actions，在 Ubuntu 上跑 M1 的 Release、ASan/UBSan、TSan 和头文件检查 | CI 首次全绿 |
| **S1 类型与边界** | 按 D1 拆出公共类型，加入编解码游标、`cart_guest.h` 和 `check_boundaries.sh` | M1 测试无需修改即通过。故意违规的样例会被脚本拦下 |
| **S2 运行时** | Native Runner、静态应用表、静态加载器 | 两个小应用能启动、切换、退出、故障回落。再次启动时状态为零 |
| **S3 Manifest** | 生成器，以及接入 CMake 的辅助函数 | 合法样例的生成结果与手写结构体一致，非法样例逐个报错 |
| **S4 目录闭环** | `catalog.v1`、`mod_catalog`、SDK 目录客户端、Launcher 探针 | **T15 通过** |
| **S5 Profile** | 五份预设和装配函数，共用的检查函数 | **T22 通过** |
| **S6 其余契约** | UI、audio、reader 的编解码和测试替身，像素夹具 | 字节样例与截断测试通过，**T16 的 M2 部分通过** |
| **S7 SDK** | `ui_builder`，以及 `reader_ui` 的最小骨架 | 示例应用仅靠 SDK 打开替身文档、显示一页、翻页并释放旧页 |
| **S8 验收** | 跑完 §6 全部检查，更新文档状态，做一轮代码复审 | 退出门禁全部满足 |

依赖关系：S0 → S1 → S2 → S3 → S4 → S5。S6 只依赖 S1，S7 依赖 S2 和 S6。

如果需要压缩范围，优先把 S7 的 `reader_ui` 推迟到 M3，它不影响任何 M2 门禁用例。

## 6. 测试与退出门禁

### 6.1 门禁用例

| 用例 | 必须覆盖 |
|---|---|
| **T15** | 分页列出两条以上记录，检查顺序、末尾、缓冲不足和中文展示名。移除 reader 或只留 v2 后，原因分别为“缺失”和“版本不符”。分别改变 Launcher 和目标的授权，结果只随目标变化。强制启动失败时保留前台。换回 v1 后能进入并返回 |
| **T22** | 同一清单经目录、检查函数和实际启动得到相同结论。低于最低额度时保留前台。64 B 启动参数原样送达，且 `arg0` 为实际授予值。旧代际占用额度导致激活失败时回落，额度归还后同一应用可以再次启动 |
| **T16（M2 部分）** | I1 宽 9、I4 宽 3、stride 为 3 的两行固定字节，逐像素对照期望值，填充和无效尾位不影响结果。拒绝短 stride、短缓冲和单边引用回调。换页、丢弃句柄、卸载后，最后一次读取结束才回收，且只回收一次 |

### 6.2 补充用例（新定）

- **编解码**：固定字节样例、逐字节截断、未知操作码、非零保留字段、整批回滚。
- **Native Runner**：四种返回值、状态清零、分配失败回落、`step` 之外调用 Guest 函数、连续切换 100 次后内存净增为零。
- **Manifest 生成器**：负数、小数、科学计数法、超过 `UINT32_MAX`、字符串形式的数字、重复键、同一服务既必需又可选、期望值小于最低值、超长字段。
- **边界脚本自检**：应用包含内核头文件、应用引用内核符号、应用含可写全局变量、内核包含非标准头文件，四种违规都必须被检出。

### 6.3 退出门禁

- [x] T15、T22 和 T16 的 M2 部分通过，§6.2 全部通过。
- [x] M1 的全部测试仍通过，内核默认占用仍不超过 20 KiB。
- [x] Release（含 512 B 栈帧检查）、ASan/UBSan、TSan 三种构建均通过。
- [x] ESP GCC 能以 RV32IM 编译内核、ABI、运行时和目录模块。
- [x] `check_boundaries.sh` 通过，且自检能检出全部违规样例。
- [x] 无头构建不查找 SDL2、LVGL、`ibreader` 或 ESP-IDF。

```sh
./tools/check_headers.sh
./tools/check_boundaries.sh
cmake -S . -B build-headless -DCARTOS_BUILD_HEADLESS=ON
cmake --build build-headless -j
ctest --test-dir build-headless --no-tests=error --output-on-failure
```

ASan/UBSan 和 TSan 另用独立目录，加 `-DCARTOS_SANITIZER=address-undefined` 或 `thread`。

## 7. 风险与遗留

| 项目 | 影响 | 处理 |
|---|---|---|
| ABI 只有替身验证过，到 M3 接 LVGL 时可能要改 | 格式返工 | M2 结束时标为 v0.1，不承诺冻结。字节样例让改动一目了然 |
| 公共类型拆分触及内核头文件 | 可能影响 M1 | S1 只移动定义，不改布局和行为，由 M1 测试和 `test_contracts` 的尺寸断言把关 |
| 直接提交 `main`，CI 只能事后报警 | 可能短暂提交坏代码 | 每次推送前在本地跑完对应步骤的检查，CI 变红时优先修复 |
| CI 默认没有 ESP GCC | RV32 只做语法和布局检查 | CI 用现有的 Clang 路径，ESP GCC 检查在本机执行，S8 必跑 |
| 应用的 `log_msg` 目前被内核直接丢弃 | 无头调试不便 | M2 靠测试断言定位问题。日志出口涉及宿主接口变更，留到 M3 与桌面宿主一起设计 |

## 8. 实现时补上的约定

| 位置 | 约定 |
|---|---|
| Profile | 五份预设中只有 `ui.tree` 是必需服务，其余可缺。设计 §3.5 允许产品裁掉任一引擎，需要它的应用由预检拦下。预设没有列出的服务（如 `catalog`、前光）由产品直接注册，传给装配函数会报错 |
| fallback 检查 | 装配服务后，产品必须对 fallback 应用调用一次 `cart_registry_check`，不通过就不要启动。装配函数本身不做这一步 |
| `ui.tree.v1` | 同时只能有一个 `Screen`，替换时在同一批次里先删后建。文本必须是合法 UTF-8 |
| `audio.v1` | `PLAY` 返回曲目号，之后的状态事件带同一个号，用来区分先后两次播放 |
| `reader.v1` | 位置用“章节号加章内字符偏移”（M3 改为 UTF-8 字节偏移），换字号后仍有效。以 Blob 打开文档时，服务在调用返回前复制内容，因为 Blob 没有引用计数。大文件应使用 URI |
| `reader_ui` | 只含正文、翻页、跳转和换样式。设置面板和目录抽屉随 M3 实现 |
| 栈帧检查 | 512 B 上限对产品代码在 GCC 和 Clang 下都生效。测试代码只用 Clang 检查，且关闭内联，因为 GCC 会给每个断言单独分配临时空间 |
