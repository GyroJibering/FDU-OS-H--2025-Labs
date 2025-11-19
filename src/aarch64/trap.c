#include <aarch64/trap.h>
#include <aarch64/intrinsic.h>
#include <kernel/sched.h>
#include <kernel/printk.h>
#include <driver/interrupt.h>
#include <kernel/proc.h>
#include <kernel/syscall.h>

void trap_global_handler(UserContext *context)
{
    Proc *current = thisproc();
    current->ucontext = context;

    u64 esr = arch_get_esr();
    u64 ec = esr >> ESR_EC_SHIFT;
    u64 iss = esr & ESR_ISS_MASK;
    u64 ir = esr & ESR_IR_MASK;

    (void)iss;

    arch_reset_esr();

    switch (ec) {
    case ESR_EC_UNKNOWN: {
        if (ir)
            PANIC();
        else {
            // // printk("[trap] pid=%d CPU%lld: interrupt\n", current->pid, cpuid());
            interrupt_global_handler();
        }
    } break;
    case ESR_EC_SVC64: {
        // printk("[trap] pid=%d CPU%lld: syscall trap\n", current->pid, cpuid());
        syscall_entry(context);
    } break;
    case ESR_EC_IABORT_EL0:
    case ESR_EC_IABORT_EL1:
    case ESR_EC_DABORT_EL0:
    case ESR_EC_DABORT_EL1: {
        // printk("Page fault\n");
        PANIC();
    } break;
    default: {
        // printk("Unknwon exception %llu\n", ec);
        PANIC();
    }
    }

    // TODO: stop killed process while returning to user space
    // 检查当前进程是否被标记为killed
    if (current && current->killed) {
        // 检查是否即将返回到用户态（EL0）
        // SPSR的低4位表示异常级别，0表示EL0（用户态）
        if ((context->spsr & 0xF) == 0) {
            // printk("[trap] pid=%d CPU%lld: killed, exiting before return to user\n", current->pid, cpuid());
            // 进程被kill且即将返回用户态，调用exit终止进程
            exit(-1);
        }
    }
    
    // 打印返回用户态的信息（仅对系统调用）
    if (ec == ESR_EC_SVC64) {
        // printk("[trap] pid=%d CPU%lld: returning to user mode\n", current->pid, cpuid());
    }
}

NO_RETURN void trap_error_handler(u64 type)
{
    // printk("Unknown trap type %llu\n", type);
    PANIC();
}
