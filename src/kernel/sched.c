#include <kernel/sched.h>
#include <kernel/proc.h>
#include <kernel/mem.h>
#include <kernel/printk.h>
#include <aarch64/intrinsic.h>
#include <kernel/cpu.h>
#include <common/rbtree.h>
#include <driver/clock.h>
#include <kernel/pt.h>

extern bool panic_flag;

extern void swtch(KernelContext *new_ctx, KernelContext **old_ctx);

static SpinLock rqlock;
static ListNode rq;

// 前向声明
static u64 get_min_vruntime();

void init_sched()
{
    // TODO: initialize the scheduler
    // 1. initialize the resources (e.g. locks, semaphores)
    // 2. initialize the scheduler info of each CPU
    init_spinlock(&rqlock);
    init_list_node(&rq);
    
    for(int i = 0; i < NCPU; i++){
        Proc *p = kalloc(sizeof(Proc));
        p->idle = 1;
        p->state = RUNNING;
        
        // 初始化idle进程的调度信息
        init_schinfo(&p->schinfo);
        p->schinfo.runtime = 0;
        p->schinfo.last_start = 0;
        p->schinfo.time_slice = 0; // idle进程不需要时间片
        p->schinfo.vruntime = 0xFFFFFFFFFFFFFFFFULL; // idle进程的vruntime设为最大值，确保优先级最低
        
        cpus[i].sched.thisproc = cpus[i].sched.idle = p;
        
        // 初始化CPU调度器状态
        cpus[i].sched.timer_active = false;
        cpus[i].sched.total_runtime = 0;
    }
}


Proc *thisproc()
{
    // TODO: return the current process
    return cpus[cpuid()].sched.thisproc;
}

void init_schinfo(struct schinfo *p)
{
    // TODO: initialize your customized schinfo for every newly-created process
    init_list_node(&p->rq);
    
    // 初始化新增的调度字段
    p->runtime = 0;
    p->last_start = 0;
    p->time_slice = 20;  // 默认20ms时间片
    p->vruntime = 0;     // 新进程虚拟运行时间从0开始
}


void acquire_sched_lock()
{
    // TODO: acquire the sched_lock if need
    acquire_spinlock(&rqlock);
}

void release_sched_lock()
{
    // TODO: release the sched_lock if need
    release_spinlock(&rqlock);
}

bool is_zombie(Proc *p)
{
    bool r;
    acquire_sched_lock();
    r = p->state == ZOMBIE;
    release_sched_lock();
    return r;
}

bool is_unused(Proc *p)
{
    bool r;
    acquire_sched_lock();
    r = p->state == UNUSED;
    release_sched_lock();
    return r;
}

bool activate_proc(Proc *p)
{
    // TODO:
    // if the proc->state is RUNNING/RUNNABLE, do nothing
    // if the proc->state if SLEEPING/UNUSED, set the process state to RUNNABLE and add it to the sched queue
    // else: panic
    acquire_sched_lock();
    if(p->state == RUNNING || p->state ==RUNNABLE){
        release_sched_lock();
        return false;
    }
    if(p->state == SLEEPING || p->state == UNUSED){
        p->state = RUNNABLE;
        // 如果是新进程，初始化vruntime（注意：已经持有sched_lock，所以直接设置）
        if (p->schinfo.vruntime == 0 && !p->idle) {
            u64 min_vrt = get_min_vruntime();
            // 如果min_vrt是UINT64_MAX（说明队列中只有idle进程），设置为0
            if (min_vrt == 0xFFFFFFFFFFFFFFFFULL) {
                min_vrt = 0;
            }
            p->schinfo.vruntime = min_vrt;
            // printk("[activate_proc] pid=%d: initialized vruntime=%llu (min_vrt=%llu)\n", p->pid, p->schinfo.vruntime, min_vrt);
        }
        _insert_into_list(&rq, &p->schinfo.rq);
        // // printk("activate_proc: pid=%d added to runqueue, vruntime=%llu\n", p->pid, p->schinfo.vruntime);
    }
    else
        PANIC();
    release_sched_lock();
    return true;
}

// update the state of current process to new_state, and modify the sched queue if necessary
static void update_this_state(enum procstate new_state)
{
    Proc *cur = thisproc();
    bool in_queue = (cur->schinfo.rq.next != &cur->schinfo.rq);
    if (new_state != RUNNABLE && in_queue) {
        _detach_from_list(&cur->schinfo.rq);
        in_queue = false;
    }
    cur->state = new_state;
    if (new_state == RUNNABLE && !in_queue) {
        _insert_into_list(&rq, &cur->schinfo.rq);
    }
}

static Proc *pick_next()
{
    Proc *best = NULL;
    u64 min_vruntime = 0xFFFFFFFFFFFFFFFFULL;  // UINT64_MAX
    
    // 使用CFS算法：选择虚拟运行时间最小的进程
    int runnable_found = 0;
    Proc *all_procs[64];  // 保存所有可运行进程
    int proc_count = 0;
    
    // 收集所有可运行进程，并找到最小vruntime
    _for_in_list(p, &rq) {
        if(p == &rq)
            continue;
        Proc *proc = container_of(p, Proc, schinfo.rq);
        if(proc->state == RUNNABLE) {
            if (proc_count < 64) {
                all_procs[proc_count++] = proc;
            }
            runnable_found++;
            if (proc->schinfo.vruntime < min_vruntime) {
                min_vruntime = proc->schinfo.vruntime;
            }
        }
    }
    
    // 如果有多个进程，使用负载均衡策略：让每个CPU选择不同的进程
    if (proc_count > 0) {
        // 负载均衡策略：当有多个进程时，让每个CPU优先选择不同的进程
        // 这样可以避免某些CPU总是获取不到进程
        
        // 如果进程数量 >= CPU数量，使用CPU ID来选择，实现负载均衡
        // 这样可以确保每个CPU都能获取到进程
        if (proc_count >= NCPU) {
            // 使用CPU ID来选择不同的进程
            int selected_idx = cpuid() % proc_count;
            best = all_procs[selected_idx];
            
            // 但还是要确保选择的进程vruntime不会太大（保持CFS的公平性）
            // 如果选择的进程vruntime比最小vruntime大太多，选择vruntime最小的进程
            if (best->schinfo.vruntime > min_vruntime + 50) {  // 如果相差超过50ms，选择最小的
                for (int i = 0; i < proc_count; i++) {
                    if (all_procs[i]->schinfo.vruntime == min_vruntime) {
                        best = all_procs[i];
                        break;
                    }
                }
            }
        } else {
            // 如果进程数量 < CPU数量，使用CFS算法选择vruntime最小的进程
            // 先找到所有vruntime最小的进程
            Proc *candidates[64];
            int candidate_count = 0;
            u64 tolerance = 10;  // 允许10ms的容差，认为vruntime相近的进程可以互换
            
            for (int i = 0; i < proc_count; i++) {
                if (all_procs[i]->schinfo.vruntime <= min_vruntime + tolerance) {
                    candidates[candidate_count++] = all_procs[i];
                }
            }
            
            // 如果有多个候选进程，使用CPU ID来选择，实现负载均衡
            if (candidate_count > 0) {
                int selected_idx = cpuid() % candidate_count;
                best = candidates[selected_idx];
            } else {
                // 如果没有候选进程（不应该发生），选择vruntime最小的进程
                for (int i = 0; i < proc_count; i++) {
                    if (all_procs[i]->schinfo.vruntime == min_vruntime) {
                        best = all_procs[i];
                        break;
                    }
                }
            }
        }
    }
    
    if (best) {
        _detach_from_list(&best->schinfo.rq);
        
        // CFS调度器的时间片策略
        // 为了体现CFS的公平性，使用一个合理的最小时间片
        // 即使有很多进程，也要保证足够的时间片让vruntime有明显增长
        if (runnable_found > 0) {
            // 使用固定最小时间片20ms，确保vruntime有足够时间增长
            // 这样可以更好地体现CFS的公平性：vruntime小的进程会被优先调度
            best->schinfo.time_slice = 20;  // 固定20ms，让CFS效果更明显
        } else {
            best->schinfo.time_slice = 20;
        }
        
        // printk("[pick_next] CPU%lld: selected pid=%d, vruntime=%llu, candidates=%d, runnable_found=%d\n", 
        //        cpuid(), best->pid, best->schinfo.vruntime, candidate_count, runnable_found);
        return best;
    }
    
    return cpus[cpuid()].sched.idle;
}



static void update_this_proc(Proc *p)
{
    /* tick programming can be added here if needed */
    cpus[cpuid()].sched.thisproc = p;
}


// A simple scheduler.
// You are allowed to replace it with whatever you like.
// call with sched_lock
void sched(enum procstate new_state)
{
    Proc *thisp = thisproc();
    ASSERT(thisp->state == RUNNING);
    
    // 检查killed标记
    if (thisp->killed && new_state != ZOMBIE) {
        release_sched_lock();
        return;
    }
    
    // 更新当前进程的运行时间统计
    u64 now = get_timestamp_ms();
    struct sched *cpu_sched = &cpus[cpuid()].sched;
    
    if (thisp->schinfo.last_start > 0 && !thisp->idle) {
        u64 runtime_delta = now - thisp->schinfo.last_start;
        thisp->schinfo.runtime += runtime_delta;
        thisp->schinfo.vruntime += runtime_delta;
        cpu_sched->total_runtime += runtime_delta;
    }
    
    // 取消当前的抢占定时器
    if (cpu_sched->timer_active) {
        cancel_cpu_timer(&cpu_sched->preempt_timer);
        cpu_sched->timer_active = false;
    }
    
    update_this_state(new_state);
    Proc *next = pick_next();
    update_this_proc(next);
    
    ASSERT(next->state == RUNNABLE);
    next->state = RUNNING;
    
    // 为新进程设置开始时间
    next->schinfo.last_start = now;
    
    // 设置抢占定时器（除非是idle进程）
    if (!next->idle) {
        cpu_sched->preempt_timer.elapse = next->schinfo.time_slice;
        cpu_sched->preempt_timer.handler = preempt_handler;
        cpu_sched->preempt_timer.data = 0;
        set_cpu_timer(&cpu_sched->preempt_timer);
        cpu_sched->timer_active = true;
    }
    
    if (next != thisp) {
        // printk("[sched] CPU%lld: switching from pid=%d to pid=%d (new_state=%d)\n", cpuid(), thisp->pid, next->pid, new_state);
        attach_pgdir(&next->pgdir);
        swtch(next->kcontext, &thisp->kcontext);
        // 切换回来后，当前进程已经改变
    } else {
        // printk("[sched] CPU%lld: staying with pid=%d (new_state=%d)\n", cpuid(), thisp->pid, new_state);
    }
    release_sched_lock();
}


u64 proc_entry(void (*entry)(u64), u64 arg)
{
    // Proc *current = thisproc();
    // printk("[proc_entry] pid=%d CPU%lld: entry=%p arg=%llu, about to return to user\n", current->pid, cpuid(), entry, (unsigned long long)arg);
    release_sched_lock();
    set_return_addr(entry);
    return arg;
}

bool try_acquire_sched_lock()
{
    return try_acquire_spinlock(&rqlock);
}

// 抢占定时器处理函数
void preempt_handler(struct timer *timer)
{
    (void)timer;  // 避免未使用参数警告
    // 标记定时器为非激活状态
    cpus[cpuid()].sched.timer_active = false;
    
    // 尝试获取调度锁，避免死锁
    if (!try_acquire_sched_lock()) {
        // 如果无法获取锁，短暂延迟后重试
        struct timer *retry_timer = &cpus[cpuid()].sched.preempt_timer;
        retry_timer->elapse = 1; // 1ms后重试
        retry_timer->handler = preempt_handler;
        retry_timer->data = 0;
        set_cpu_timer(retry_timer);
        cpus[cpuid()].sched.timer_active = true;
        return;
    }
    
    Proc *current = thisproc();
    
    // 检查当前进程是否仍在运行且不是idle进程
    if (current && current->state == RUNNING && !current->idle) {
        // printk("[preempt] CPU%lld: preempting pid=%d (time slice expired)\n", cpuid(), current->pid);
        // 将当前进程重新加入就绪队列
        _insert_into_list(&rq, &current->schinfo.rq);
        // 触发重新调度（注意：此时已经持有锁）
        sched(RUNNABLE);
    } else {
        release_sched_lock();
    }
}

// 获取系统最小虚拟运行时间（用于新进程初始化）
static u64 get_min_vruntime()
{
    u64 min_vrt = 0;
    bool found = false;
    
    _for_in_list(p, &rq) {
        if(p == &rq)
            continue;
        Proc *proc = container_of(p, Proc, schinfo.rq);
        if(proc->state == RUNNABLE) {
            if (!found || proc->schinfo.vruntime < min_vrt) {
                min_vrt = proc->schinfo.vruntime;
                found = true;
            }
        }
    }
    
    // 如果队列为空，返回0（新进程从0开始是合理的）
    return found ? min_vrt : 0;
}

// 为新进程设置合适的初始虚拟运行时间
void init_proc_vruntime(Proc *proc)
{
    acquire_sched_lock();
    u64 min_vrt = get_min_vruntime();
    // 新进程的虚拟运行时间设置为当前最小值，确保公平性
    proc->schinfo.vruntime = min_vrt;
    release_sched_lock();
}
