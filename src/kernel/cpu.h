#pragma once

#include <kernel/proc.h>
#include <common/rbtree.h>

#define NCPU 4

// 前向声明
struct timer;

struct timer {
    bool triggered;
    int elapse;
    u64 _key;
    struct rb_node_ _node;
    void (*handler)(struct timer *);
    u64 data;
};

struct sched {
    // TODO: customize your sched info
    Proc *thisproc;
    Proc *idle;

    // 新增抢占式调度字段
    struct timer preempt_timer;     // 抢占定时器
    bool timer_active;              // 定时器是否激活
    u64 total_runtime;              // 所有进程总运行时间
};

struct cpu {
    bool online;
    struct rb_root_ timer;
    struct sched sched;
};

extern struct cpu cpus[NCPU];

void init_clock_handler();

void set_cpu_on();
void set_cpu_off();

void set_cpu_timer(struct timer *timer);
void cancel_cpu_timer(struct timer *timer);