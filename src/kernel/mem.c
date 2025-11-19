#include <aarch64/mmu.h>
#include <common/rc.h>
#include <common/spinlock.h>
#include <common/defines.h>
#include <common/list.h>
#include <common/string.h>
#include <driver/memlayout.h>
#include <kernel/mem.h>
#include <kernel/printk.h>

#define NUM_FREE_LISTS 14  // 8个不同大小等级：8,16,32,64,128,256,512,1024+

static const unsigned int class_size_arr[NUM_FREE_LISTS] =
    {8, 16, 32, 48, 64, 72, 96, 112, 128, 192, 256, 512, 1024, 2048};

typedef struct BlockHeader {
    unsigned short int size;
    // unsigned int free;
    struct BlockHeader *next;
} BlockHeader;

typedef struct Page {
    ListNode node;
    // unsigned int used_cut;
    // unsigned int free;
    // struct Page *next;
} Page;

static ListNode freelist;            // 空闲页链表
static SpinLock freelist_lock;
static SpinLock kalloc_lock;
RefCount kalloc_page_cnt;

static BlockHeader *free_lists[NUM_FREE_LISTS]; // 分离空闲链表

extern char end[];

static inline unsigned int align_size(unsigned short int size) {
    return (size + 7) & ~7;
}

static inline Page *get_page_of(void *ptr) {
    return (Page*)((unsigned long long)ptr & ~(PAGE_SIZE - 1));
}

static int size_to_index(unsigned short int size) {
    if (size <= 8) return 0;
    if (size <= 16) return 1;
    if (size <= 32) return 2;
    if (size <= 48) return 3;
    if (size <= 64) return 4;
    if (size <= 72) return 5;
    if (size <= 96) return 6;
    if (size <= 112) return 7;
    if (size <= 128) return 8;
    if (size <= 192) return 9;
    if (size <= 256) return 10;
    if (size <= 512) return 11;
    if (size <= 1024) return 12;
    return 13;
}

void kinit() {
    init_rc(&kalloc_page_cnt);
    init_list_node(&freelist);
    init_spinlock(&freelist_lock);
    init_spinlock(&kalloc_lock);

    for (int i = 0; i < NUM_FREE_LISTS; i++)
        free_lists[i] = NULL;

    unsigned long end_va = (unsigned long)end;
    unsigned long start_pa = K2P_WO(end_va);
    start_pa = (start_pa + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);

    printk("[kinit] start_pa=%lx, PHYSTOP=%x\n", start_pa, PHYSTOP);

    for (unsigned long pa = start_pa; pa + PAGE_SIZE <= PHYSTOP; pa += PAGE_SIZE) {
        void *page_va = (void*)P2K_WO(pa);
        ListNode *node = (ListNode*)page_va;
        _insert_into_list(&freelist, node);
    }
    printk("[kinit] freelist initialized.\n");
}

void *kalloc_page(void) {
    acquire_spinlock(&freelist_lock);

    if (freelist.next == &freelist) {
        release_spinlock(&freelist_lock);
        // printk("[kalloc_page] freelist empty!\n");
        return NULL;
    }

    ListNode *n = freelist.next;
    _detach_from_list(n);
    release_spinlock(&freelist_lock);

    Page *p = container_of(n, Page, node);
    increment_rc(&kalloc_page_cnt);
    memset(p, 0, PAGE_SIZE);
    // p->used_cut = 0;
    // printk("[kalloc_page] -> %p (count=%lld)\n", p, kalloc_page_cnt.count);
    return (void*)p;
}

void kfree_page(void *p) {
    if (!p) return;
    Page *page = (Page*)p;
    ListNode *node = &page->node;

    acquire_spinlock(&freelist_lock);
    _insert_into_list(&freelist, node);
    release_spinlock(&freelist_lock);

    decrement_rc(&kalloc_page_cnt);
    // printk("[kfree_page] <- %p (count=%lld)\n", p, kalloc_page_cnt.count);
}

void split_page_for_class(void *page_va, int class_idx) {
    unsigned int block_size = class_size_arr[class_idx];
    unsigned int total_block_size = sizeof(BlockHeader) + block_size;

    // 计算可分割块数
    int blocks = (PAGE_SIZE - sizeof(Page)) / total_block_size;
    
    // 初始化所有块
    for (int i = 0; i < blocks; i++) {
        BlockHeader *blk = (BlockHeader*)((char*)page_va + sizeof(Page) + i * total_block_size);
        // BlockHeader *blk = (BlockHeader*)((char*)page_va + i * total_block_size);
        blk->size = block_size;
        // blk->free = 1;
        
        // 加入当前大小级别的空闲链表
        blk->next = free_lists[class_idx];
        free_lists[class_idx] = blk;
    }
}

void *kalloc(unsigned long long size) {
    acquire_spinlock(&kalloc_lock);
    size = align_size(size);
    int idx = size_to_index(size);
    // printk("[kalloc] request size=%llu (aligned=%llu, list=%d)\n", size, size, idx);

    BlockHeader *b = free_lists[idx];
    if (!b) {
        // 没有可用块 -> 分配新页
        void *page_va = kalloc_page();
        if (!page_va) {
            release_spinlock(&kalloc_lock);
            // printk("[kalloc] no memory\n");
            return NULL;
        }
        split_page_for_class(page_va, idx);
        b = free_lists[idx];

        // get_page_of(b)->used_cut += 1;              // 记录使用了多少块

        if (!b) {
            release_spinlock(&kalloc_lock);
            // printk("[kalloc] page split failed!\n");
            return NULL;
        }
    }
    // Page *page = get_page_of(b);
    // page->used_cut += 1;
    free_lists[idx] = b->next;
    b->next = NULL;
    void *ret = (void*)(b + 1);

    // printk("[kalloc] -> alloc block=%p size=%u (list=%d)\n", b, b->size, idx);
    release_spinlock(&kalloc_lock);
    return ret;
}



void kfree(void *ptr) {
    if (!ptr) return;
    BlockHeader *b = (BlockHeader*)ptr - 1;
    int idx = size_to_index(b->size);
    // Page *p = get_page_of(b);

    acquire_spinlock(&kalloc_lock);
    // p->used_cut -= 1;
    // // printk("[kfree] page=%p used_cut=%u\n", p, p->used_cut);
    // if (p->used_cut == 0) {
    //     // 该页所有块均已释放，归还整页
    //     kfree_page((void*)p);
    //     printk("[kfree] <- free entire page %p\n", p);
    // }
    
    b->next = free_lists[idx];
    free_lists[idx] = b;
    release_spinlock(&kalloc_lock);

    // printk("[kfree] <- block=%p size=%u (list=%d)\n", b, b->size, idx);
}
