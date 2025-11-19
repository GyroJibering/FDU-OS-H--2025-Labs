#include <kernel/syscall.h>
#include <kernel/sched.h>
#include <kernel/printk.h>
#include <common/sem.h>
#include <test/test.h>
#include <aarch64/intrinsic.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"

void *syscall_table[NR_SYSCALL] = {
    [0 ... NR_SYSCALL - 1] = NULL,
    [SYS_myreport] = (void *)syscall_myreport,
};

void syscall_entry(UserContext *context)
{
    // TODO
    // Invoke syscall_table[id] with args and set the return value.
    // id is stored in x8. args are stored in x0-x5. return value is stored in x0.
    // be sure to check the range of id. if id >= NR_SYSCALL, panic.
    //Proc *current = thisproc();
    // 1. 从 x8 获取系统调用号
    u64 syscall_id = context->x[8];  // 或者根据结构调整访问方式
    // printk("[syscall] pid=%d CPU%lld: syscall_id=%llu arg0=%llu\n", current->pid, cpuid(), syscall_id, context->x[0]);
    
    // 2. 边界检查
    if (syscall_id >= NR_SYSCALL) {
        _panic("Invalid syscall id: %llu", syscall_id);
    }
    
    // 3. 检查系统调用是否存在
    if (syscall_table[syscall_id] == NULL) {
        // 可以panic或者返回错误码
        context->x[0] = -1;  // 设置错误返回值
        return;
    }
    
    // 4. 提取参数 x0-x5
    u64 arg0 = context->x[0];
    u64 arg1 = context->x[1];
    u64 arg2 = context->x[2];
    u64 arg3 = context->x[3];
    u64 arg4 = context->x[4];
    u64 arg5 = context->x[5];
    
    // 5. 获取系统调用函数指针并调用
    typedef u64 (*syscall_func_t)(u64, u64, u64, u64, u64, u64);
    syscall_func_t func = (syscall_func_t)syscall_table[syscall_id];
    
    u64 result = func(arg0, arg1, arg2, arg3, arg4, arg5);
    
    // 6. 将返回值保存到 x0
    context->x[0] = result;
}

#pragma GCC diagnostic pop