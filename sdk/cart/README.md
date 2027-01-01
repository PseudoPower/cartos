# 构建和运行 `.cart`

同一份应用源码可以用 `cartos_add_app` 编成原生库，也可以用 `cartos_add_cart` 编成在 VM 中运行的 `.cart`。文件格式、内存布局和调用约定见 [cartvm 设计](https://github.com/PseudoPower/cartvm/blob/main/docs/2026-12-31-cartvm-design.md)第 6–8 节。

## 构建应用

需要 RV32 裸机 GCC。首选 ESP-IDF 自带的 `riscv32-esp-elf-gcc`，Ubuntu 的 `riscv64-unknown-elf-gcc` 也可以。

```cmake
cartos_add_cart(weread
    ENTRY    app_weread          # 源码中 cart_app_entry_t 的名字
    MANIFEST weread.json         # 与原生构建共用
    SOURCES  app_weread.c
    STACK_BYTES 8192)            # 可选，默认 8192
```

```bash
cmake -S . -B build-cart -DCARTOS_BUILD_HEADLESS=ON -DCARTOS_WITH_VM=ON -DCARTOS_RISCV_CC=/path/to/riscv32-esp-elf-gcc
```

- **清单中的 `ram_bytes` 要算上栈。** 它至少为栈、96 B 事件区和应用状态之和。填小了打包器会报错并给出所需值，省略则自动计算。
- **可变数据放在应用状态里。** 打包器默认拒绝可写的全局变量，因为原生应用重新启动时不会重置它们。只以 `.cart` 发布的应用可以加 `ALLOW_DATA`。`state_bytes` 为 0 时，`on_event` 收到的 `state` 是空指针，与原生形态相同。
- **`<string.h>` 只有 8 个函数**：`memcpy`、`memmove`、`memset`、`memcmp`、`memchr`、`strlen`、`strcmp`、`strncmp`。没有堆和 `printf`。
- **向宿主传错指针会直接终止应用**，不返回错误码。长度为 0 的缓冲区可以传任意地址。

## 在宿主中运行

```c
cart_rv32vm_runner_init(&vm, &sys);
cfg.runners[CART_ARCH_RV32IM] = cart_rv32vm_runner_interface(&vm);

cart_loader_init(&carts, &(cart_loader_cfg_t){
    .sys = sys, .files = files,            /* 读文件的接口，见 cart_file.h */
    .isa_flags = cart_rv32vm_isa_flags(),
    .find = find_cart,                     /* 应用 ID → 文件路径或 Flash 映射地址 */
});
```

只有 `.cart` 应用时，把 `cart_loader_interface(&carts)` 设为宿主的加载器。与内置原生应用混用时，用 `cart_loader_pair_init` 合并两个加载器，内置应用放在前面，同名文件就无法顶替它。

`find` 收到的应用 ID 可能来自其他应用。**拼接路径之前必须检查它**，或只在已扫描的列表中查找。

应用故障后，原因、指令地址和出错地址保存在 `vm.fault` 中，卸载后仍可读取，直到下一个 `.cart` 载入。在构建目录的 `<名字>.dir/<名字>.elf` 上用 `addr2line` 可查到对应的源码行。
