# OS-25Fall-FDU 项目架构与运行说明

## 一、项目概述

这是一个基于 **ARM aarch64** 架构的教学操作系统内核，运行在 **QEMU** 虚拟机上。项目模拟了一个完整的操作系统内核，包括进程管理、内存管理、中断处理、多核支持等核心功能。

---

## 二、项目结构

```
OS-25Fall-FDU/
├── src/                    # 源代码目录
│   ├── aarch64/           # 架构相关代码（MMU、中断、上下文切换）
│   ├── common/            # 通用工具（链表、信号量、自旋锁等）
│   ├── kernel/            # 内核核心模块
│   │   ├── proc.c         # 进程管理
│   │   ├── sched.c        # 调度器
│   │   ├── mem.c          # 内存管理
│   │   ├── core.c         # 内核入口与核心逻辑
│   │   └── ...
│   ├── driver/            # 设备驱动
│   │   ├── uart.c         # 串口驱动（用于printk输出）
│   │   ├── gicv3.c        # 中断控制器驱动
│   │   ├── timer.c        # 定时器驱动
│   │   └── ...
│   ├── test/              # 测试代码
│   ├── user/              # 用户程序
│   ├── start.S            # 启动汇编代码（入口点）
│   ├── main.c             # 主函数（初始化流程）
│   └── linker.ld          # 链接脚本（内存布局）
├── boot/                  # 引导相关文件
│   ├── generate-image.py  # 生成SD卡镜像脚本
│   └── ...                # Raspberry Pi引导文件（用于真实硬件）
├── build/                 # 构建输出目录
├── docs/                  # 文档
└── CMakeLists.txt         # CMake构建配置
```

---

## 三、系统启动流程

### 3.1 从 QEMU 到内核运行

整个启动流程如下：

```
QEMU 启动
  ↓
加载 kernel8.elf 到内存
  ↓
跳转到 _start (start.S)
  ↓
初始化 MMU（内存管理单元）
  ↓
设置内核栈
  ↓
跳转到 main() 函数
  ↓
初始化各个子系统
  ↓
启动多核
  ↓
进入 idle_entry 或 kernel_entry
  ↓
开始调度运行
```

### 3.2 详细启动步骤

#### 步骤 1: QEMU 启动配置

在 `CMakeLists.txt` 中配置 QEMU：

```cmake
-machine virt,gic-version=3    # ARM虚拟机器，GIC v3中断控制器
-cpu cortex-a72                 # Cortex-A72 CPU
-smp 4                          # 4个CPU核心
-m 4096                         # 4GB内存
-kernel "${kernel_elf}"         # 加载内核ELF文件
```

QEMU 会：
- 创建虚拟的 ARM 机器
- 加载 `kernel8.elf` 到内存
- 将 PC（程序计数器）设置为 ELF 入口地址（`_start`）

#### 步骤 2: 汇编启动代码 (`start.S`)

**入口点：`_start`**

```assembly
_start:
  // 1. 设置页表基址（TTBR0/TTBR1）
  adrp x9, kernel_pt_level0
  msr ttbr0_el1, x9
  msr ttbr1_el1, x9
  
  // 2. 配置内存属性（MAIR）
  ldr x9, =MAIR_VALUE
  msr mair_el1, x9
  
  // 3. 配置地址转换（TCR）
  ldr x9, =TCR_VALUE
  msr tcr_el1, x9
  
  // 4. 启用 MMU
  mrs x9, sctlr_el1
  orr x9, x9, #SCTLR_MMU_ENABLED
  msr sctlr_el1, x9
  
  // 5. 设置每个CPU的内核栈
  mrs x0, mpidr_el1    // 获取CPU ID
  and x0, x0, #0xff
  add x0, x0, 1        // CPU ID + 1
  mov x1, #PAGE_SIZE   // 4096
  mul x0, x0, x1       // 计算栈偏移
  ldr x2, =kstack
  add x2, x2, x0       // 每个CPU有独立的栈
  mov sp, x2           // 设置栈指针
  
  // 6. 跳转到 main() 函数
  ldr x9, =main
  br  x9
```

**关键点：**
- **MMU 初始化**：设置页表，启用虚拟内存。采用**高半内核**布局（`0xFFFF000040000000`），用户空间和内核空间映射到同一物理内存。
- **多核栈设置**：每个 CPU 有独立的内核栈（`kstack + CPU_ID * PAGE_SIZE`），避免栈冲突。

#### 步骤 3: C 语言初始化 (`main.c`)

**主函数流程：**

```c
void main() {
    if (cpuid() == 0) {
        // ===== CPU 0（主核）初始化 =====
        
        // 1. 清零 BSS 段
        memset(edata, 0, end - edata);
        
        // 2. 初始化中断处理
        init_interrupt();
        
        // 3. 初始化串口（用于 printk 输出）
        uart_init();
        printk_init();
        
        // 4. 初始化中断控制器（GICv3）
        gicv3_init();
        gicv3_init_percpu();
        
        // 5. 初始化时钟中断
        init_clock_handler();
        
        // 6. 初始化内核内存分配器
        kinit();
        
        // 7. 初始化调度器
        init_sched();
        
        // 8. 初始化内核进程（root_proc）
        init_kproc();
        
        // 9. 初始化多核（SMP）
        smp_init();
        
        // 10. 内存屏障，确保初始化完成
        arch_fence();
        
        // 11. 设置标志，允许其他CPU启动
        boot_secondary_cpus = true;
        
    } else {
        // ===== CPU 1-3（从核）初始化 =====
        
        // 等待主核完成初始化
        while (!boot_secondary_cpus)
            ;
        arch_fence();
        
        // 只初始化每核相关的中断控制器
        gicv3_init_percpu();
    }
    
    // 所有CPU最终都跳转到 idle_entry
    set_return_addr(idle_entry);
}
```

**关键点：**
- **主核（CPU 0）**：负责全局初始化（内存、调度器、进程系统等）
- **从核（CPU 1-3）**：等待主核完成，然后只初始化每核相关资源
- **最终跳转**：所有 CPU 都跳转到 `idle_entry`，进入空闲循环

#### 步骤 4: 进入运行阶段

**`idle_entry`（空闲进程）：**

```c
NO_RETURN void idle_entry() {
    set_cpu_on();
    while (1) {
        yield();              // 让出CPU，尝试调度其他进程
        if (panic_flag)
            break;
        arch_with_trap {
            arch_wfi();       // Wait For Interrupt（CPU进入低功耗状态）
        }
    }
    set_cpu_off();
    arch_stop_cpu();
}
```

**`kernel_entry`（内核主进程）：**

```c
NO_RETURN void kernel_entry() {
    printk("Hello world! (Core %lld)\n", cpuid());
    vm_test();              // 虚拟内存测试
    user_proc_test();       // 用户进程测试
    
    while (1)
        yield();            // 持续让出CPU
}
```

---

## 四、内存布局

### 4.1 链接脚本 (`linker.ld`)

```ld
ENTRY(_start)

SECTIONS
{
    . = 0xFFFF000040000000;    // 高半内核起始地址
    
    .text.boot : {              // 启动代码段
      KEEP(*(.text.boot))
    }
    
    .text : {                   // 代码段
      *(.text) 
      *(.text.*)
    }
    
    .rodata : {                 // 只读数据段
       *(.rodata)
       *(.rodata.*)
    }
    
    .data : {                   // 数据段
      *(.data)
      *(.data.*)
    }
    
    .bss : {                    // BSS段（未初始化数据）
      *(.bss .bss.*) 
    }
}
```

### 4.2 内存映射

- **内核虚拟地址**：`0xFFFF000040000000` 开始（高半内核）
- **物理地址**：`0x40000000` 开始（QEMU virt 机器默认）
- **映射方式**：高半和低半映射到同一物理内存（简化设计）

### 4.3 内核栈布局

```assembly
kstack:
  .zero 4096   // CPU 0 栈
  .zero 4096   // CPU 1 栈
  .zero 4096   // CPU 2 栈
  .zero 4096   // CPU 3 栈
  .zero 4096   // 保护页（防止栈溢出）
```

每个 CPU 有独立的 4KB 内核栈。

---

## 五、如何模拟操作系统

### 5.1 虚拟化层次

```
┌─────────────────────────────────────┐
│  你的应用程序（用户态）                │
├─────────────────────────────────────┤
│  系统调用接口                        │
├─────────────────────────────────────┤
│  内核（进程管理、内存管理、调度等）    │
├─────────────────────────────────────┤
│  QEMU 虚拟化层（模拟硬件）            │
├─────────────────────────────────────┤
│  宿主操作系统（Linux）                │
└─────────────────────────────────────┘
```

### 5.2 关键模拟组件

1. **CPU 模拟**：QEMU 模拟 ARM Cortex-A72 CPU，支持 4 核
2. **内存模拟**：QEMU 提供 4GB 虚拟内存
3. **中断控制器**：QEMU 模拟 GICv3（通用中断控制器）
4. **串口设备**：QEMU 将串口输出重定向到终端（`-nographic -serial mon:stdio`）
5. **定时器**：QEMU 模拟虚拟定时器，触发时钟中断

### 5.3 内核功能实现

- **进程管理**：`Proc` 结构体、进程创建/退出/等待
- **调度器**：就绪队列、进程切换（`swtch`）
- **内存管理**：页分配器（`kalloc/kfree`）
- **中断处理**：GICv3 驱动、中断向量表
- **多核支持**：SMP 初始化、每核独立栈和调度器

---

## 六、如何运行系统

### 6.1 构建系统

```bash
cd /root/data/OS-25Fall-FDU
mkdir -p build
cd build
cmake ..
make -j$(nproc)
```

**构建过程：**
1. 编译所有源文件（`.c` 和 `.S`）
2. 链接生成 `kernel8.elf`（ELF 格式）
3. 使用 `objcopy` 生成 `kernel8.img`（二进制镜像）
4. 生成 SD 卡镜像 `sd.img`（包含内核和引导文件）

### 6.2 运行系统

```bash
cd build
make qemu
```

**QEMU 启动参数：**
```bash
qemu-system-aarch64 \
  -machine virt,gic-version=3 \
  -cpu cortex-a72 \
  -smp 4 \
  -m 4096 \
  -nographic \
  -monitor none \
  -serial "mon:stdio" \
  -kernel kernel8.elf
```

**运行流程：**
1. QEMU 启动虚拟 ARM 机器
2. 加载 `kernel8.elf` 到内存
3. 跳转到 `_start`，开始执行内核代码
4. 内核初始化完成后，进入调度循环
5. 输出通过串口显示在终端

### 6.3 调试系统

**使用 GDB 调试：**

```bash
# 终端1：启动 QEMU（等待 GDB 连接）
make qemu-debug

# 终端2：启动 GDB
make debug
```

在 GDB 中：
- `break main`：在 main 函数设置断点
- `continue`：继续执行
- `info registers`：查看寄存器
- `x/10i $pc`：查看当前指令

---

## 七、系统运行时的状态

### 7.1 多核运行

- **CPU 0**：主核，负责全局初始化，运行 `kernel_entry`（执行测试）
- **CPU 1-3**：从核，运行 `idle_entry`（空闲循环）

### 7.2 进程调度

1. **就绪队列**：所有 `RUNNABLE` 进程在队列中
2. **调度算法**：简单轮询（`pick_next` 选择第一个 RUNNABLE 进程）
3. **上下文切换**：`swtch` 保存/恢复 `KernelContext`
4. **空闲进程**：当没有可运行进程时，CPU 运行 `idle` 进程

### 7.3 中断处理

- **时钟中断**：定时器触发，打印 "CPU X: living"
- **中断流程**：硬件中断 → GICv3 → 中断向量表 → 中断处理函数

---

## 八、关键设计决策

### 8.1 为什么使用高半内核？

- **简化设计**：内核和用户空间映射到同一物理内存
- **地址空间隔离**：高地址（`0xFFFF...`）是内核，低地址是用户空间
- **符合 ARM64 标准**：ARM64 Linux 也采用类似布局

### 8.2 为什么每个 CPU 有独立栈？

- **并发安全**：多核同时执行时，每个核需要独立的栈空间
- **避免冲突**：共享栈会导致数据竞争和栈损坏

### 8.3 为什么主核和从核初始化不同？

- **避免竞争**：全局资源（内存分配器、调度器）只需初始化一次
- **性能优化**：从核只需初始化每核相关资源（中断控制器）

---

## 九、总结

这个项目通过 **QEMU 虚拟化** 模拟了一个完整的 ARM64 操作系统内核：

1. **启动**：从 `_start` 汇编代码开始，初始化 MMU、栈，跳转到 `main()`
2. **初始化**：主核初始化全局子系统，从核等待后初始化每核资源
3. **运行**：进入调度循环，多核并发执行进程
4. **输出**：通过串口输出到终端，可以看到内核运行日志

整个系统在 **QEMU 虚拟环境** 中运行，无需真实硬件，非常适合教学和实验。

