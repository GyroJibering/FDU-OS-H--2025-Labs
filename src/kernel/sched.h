#pragma once

#include <kernel/proc.h>

// 前向声明
struct timer;

void init_sched();
void init_schinfo(struct schinfo *);

bool activate_proc(Proc *);
bool is_zombie(Proc *);
bool is_unused(Proc *);
void acquire_sched_lock();
void release_sched_lock();
void sched(enum procstate new_state);

// MUST call lock_for_sched() before sched() !!!
#define yield() (acquire_sched_lock(), sched(RUNNABLE))

Proc *thisproc();
bool try_acquire_sched_lock();
void preempt_handler(struct timer *timer);
void init_proc_vruntime(Proc *proc);