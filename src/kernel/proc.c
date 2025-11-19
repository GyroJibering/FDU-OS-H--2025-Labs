#include <kernel/proc.h>
#include <kernel/mem.h>
#include <kernel/sched.h>
#include <aarch64/mmu.h>
#include <common/list.h>
#include <common/string.h>
#include <kernel/printk.h>
#include <kernel/pt.h>

Proc root_proc;

void kernel_entry();
void proc_entry();

static SpinLock plock;
static int pid;
// init_kproc initializes the kernel process
// NOTE: should call after kinit
void init_kproc()
{
    // TODO:
    // 1. init global resources (e.g. locks, semaphores)
    // 2. init the root_proc (finished)

    init_spinlock(&plock);
    init_proc(&root_proc);
    root_proc.parent = &root_proc;
    start_proc(&root_proc, kernel_entry, 123456);
    // printk("init_kproc: root pid=%d started\n", root_proc.pid);
}

void init_proc(Proc *p) {
    // TODO
    // setup the struct proc with kstack and pid allocated
    // NOTE: be careful of concurrency 
    memset(p, 0, sizeof(*p));
    acquire_spinlock(&plock);
    p->pid = ++pid;
    release_spinlock(&plock);

    init_sem(&p->childexit, 0);
    init_list_node(&p->children);
    init_list_node(&p->ptnode);
    p->kstack = kalloc_page();
    init_schinfo(&p->schinfo);
    init_pgdir(&p->pgdir);
    p->kcontext = (KernelContext*)((u64)p->kstack + PAGE_SIZE - 16 - sizeof(KernelContext) - sizeof(UserContext));
    p->ucontext = (UserContext*)((u64)p->kstack + PAGE_SIZE - 16 - sizeof(UserContext));
    
    p->state = UNUSED;
    p->parent = NULL;
    p->killed = false;
    p->idle = false;
    // printk("init_proc: pid=%d kstack=%p\n", p->pid, p->kstack);
}

Proc *create_proc()
{
    Proc *p = kalloc(sizeof(Proc));
    init_proc(p);
    // printk("create_proc: %p\n", p);
    // printk("pid: %d\n", p->pid);
    return p;
}

void set_parent_to_this(Proc *proc)
{
    // TODO: set the parent of proc to thisproc
    // NOTE: maybe you need to lock the process tree
    // NOTE: it's ensured that the old proc->parent = NULL
    acquire_spinlock(&plock);
    proc->parent = thisproc();
    _insert_into_list(&thisproc()->children, &proc->ptnode);
    release_spinlock(&plock);
}

int start_proc(Proc *p, void (*entry)(u64), u64 arg)
{
    // TODO:
    // 1. set the parent to root_proc if NULL
    // 2. setup the kcontext to make the proc start with proc_entry(entry, arg)
    // 3. activate the proc and return its pid
    // NOTE: be careful of concurrency
    if (p->parent == NULL)
    {
        acquire_spinlock(&plock);
        p->parent = &root_proc;
        _insert_into_list(&root_proc.children, &p->ptnode);
        release_spinlock(&plock);
    }
    // printk("[start_proc] pid=%d entry=%p arg=%llx\n", p->pid, entry, (unsigned long long)arg);
    p->kcontext->lr = (u64)&proc_entry;
    p->kcontext->x0 = (u64)entry;
    p->kcontext->x1 = (u64)arg;
    int id = p->pid; // why?
    activate_proc(p);
    // printk("[start_proc] pid=%d activated, state=RUNNABLE\n", p->pid);
    return id;
}


int wait(int *exitcode)
{
    // TODO:
    // 1. return -1 if no children
    // 2. wait for childexit
    // 3. if any child exits, clean it up and return its pid and exitcode
    // NOTE: be careful of concurrency
    Proc *thisp = thisproc();

    for (;;) {
        acquire_spinlock(&plock);

        // 1. 检查是否有子进程
        // 检查 children 是否为空
        if (_empty_list(&thisp->children)) {
            release_spinlock(&plock);
            return -1;
        }

        // 3. 查找已退出的子进程 (ZOMBIE)
        Proc *zombie_child = NULL;

        // 进程状态 (state) 受 rqlock (sched_lock) 保护
        acquire_sched_lock();
        _for_in_list(node, &thisp->children) {
            Proc *p = container_of(node, Proc, ptnode);
            if (p->state == ZOMBIE) {
                zombie_child = p;
                break;
            }
        }
        release_sched_lock();

        if (zombie_child) {
            // 找到了一个僵尸子进程，清理它
            int child_pid = zombie_child->pid;
            if (exitcode) {
                *exitcode = zombie_child->exitcode;
            }
            // printk("wait: reaping child pid=%d code=%d\n", child_pid, zombie_child->exitcode);

            // 从父进程的子进程列表中移除
            // 从列表中移除（已持有 plock，使用无锁版本）
            _detach_from_list(&zombie_child->ptnode);

            // 释放资源
            kfree_page(zombie_child->kstack);
            zombie_child->kstack = NULL;
            kfree(zombie_child);

            release_spinlock(&plock);
            return child_pid;
        }

        // 没有找到僵尸子进程，释放 plock 并等待
        release_spinlock(&plock);

        // 2. 等待 childexit 信号量
        // printk("wait: pid=%d sleeping for childexit\n", thisp->pid);
        wait_sem(&thisp->childexit);

        // 循环回去重新检查
    }
}

NO_RETURN void exit(int code)
{
    // TODO:
    // 1. set the exitcode
    // 2. clean up the resources (由 wait() 完成)
    // 3. transfer children to the root_proc, and notify the root_proc if there is zombie
    // 4. sched(ZOMBIE)
    // NOTE: be careful of concurrency
    Proc *thisp = thisproc();
    // printk("[exit] pid=%d CPU%lld: code=%d\n", thisp->pid, cpuid(), code);
    acquire_spinlock(&plock);

    // 1. 设置退出码
    thisp->exitcode = code;

    // 3. 转移子进程给 root_proc（避免在遍历中修改，用 while 弹出第一个）
    while (!_empty_list(&thisp->children)) {
        ListNode *node = thisp->children.next;
        _detach_from_list(node); // 从 thisp->children 移除
        Proc *p = container_of(node, Proc, ptnode);
        p->parent = &root_proc;
        _insert_into_list(&root_proc.children, &p->ptnode); // 添加到 root_proc.children

        // 如果该子进程已经是 ZOMBIE，通知 root_proc 来清理
        bool is_z = false;
        acquire_sched_lock();
        is_z = (p->state == ZOMBIE);
        release_sched_lock();

        if (is_z) {
            post_sem(&root_proc.childexit);
        }
    }

    // 唤醒正在等待的父进程
    post_sem(&thisp->parent->childexit);

    release_spinlock(&plock);

    // 2. 释放页表资源
    free_pgdir(&thisp->pgdir);

    // 4. 切换到 ZOMBIE 状态并永久让出 CPU
    acquire_sched_lock();
    // printk("exit: pid=%d scheduling to ZOMBIE\n", thisp->pid);
    sched(ZOMBIE);

    // sched(ZOMBIE) 不会返回
    PANIC(); // 防止 'no_return function returns' 警告
}


// 辅助函数，递归查找指定PID的进程
static Proc* find_proc_recursive(Proc* proc, int target_pid)
{
    // 检查当前进程
    if (proc->pid == target_pid) {
        return proc;
    }
    
    // 递归查找子进程
    _for_in_list(node, &proc->children) {
        Proc *child = container_of(node, Proc, ptnode);
        Proc *result = find_proc_recursive(child, target_pid);
        if (result != NULL) {
            return result;
        }
    }
    
    return NULL;
}
int kill(int pid)
{
    // TODO:
    // Set the killed flag of the proc to true and return 0.
    // Return -1 if the pid is invalid (proc not found).
    Proc *target = NULL;
    
    // printk("[kill] trying to kill pid=%d\n", pid);
    acquire_spinlock(&plock);
    
    // 从root_proc开始递归查找
    target = find_proc_recursive(&root_proc, pid);
    
    if (target != NULL) {
        // bool was_sleeping = false;
        acquire_sched_lock();
        // was_sleeping = (target->state == SLEEPING);
        release_sched_lock();
        
        target->killed = true;
        activate_proc(target);
        release_spinlock(&plock);
        // printk("[kill] pid=%d killed successfully (was_sleeping=%d)\n", pid, was_sleeping);
        return 0;
    }
    
    release_spinlock(&plock);
    // printk("[kill] pid=%d not found\n", pid);
    return -1;
}