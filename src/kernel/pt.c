#include <kernel/pt.h>
#include <kernel/mem.h>
#include <common/string.h>
#include <aarch64/intrinsic.h>

PTEntriesPtr get_pte(struct pgdir *pgdir, u64 va, bool alloc)
{
    // TODO:
    // Return a pointer to the PTE (Page Table Entry) for virtual address 'va'
    // If the entry not exists (NEEDN'T BE VALID), allocate it if alloc=true, or return NULL if false.
    // THIS ROUTINUE GETS THE PTE, NOT THE PAGE DESCRIBED BY PTE.
    // Return Kernel Address.
    // 如果pgdir->pt为空，需要分配Level 0页表
    if (pgdir->pt == NULL) {
        if (!alloc) {
            return NULL;
        }
        
        // 使用kalloc_page分配一个页面作为Level 0页表
        void *page = kalloc_page();
        if (page == NULL) {
            return NULL;
        }
        
        pgdir->pt = (PTEntriesPtr)page;
        
        // 清零页表
        memset(pgdir->pt, 0, PAGE_SIZE);
    }
    PTEntriesPtr current_table = pgdir->pt;
    
    // Level 0: 使用VA_PART0提取索引
    u64 index0 = VA_PART0(va);
    PTEntry *entry0 = &current_table[index0];
    
    if (!(*entry0 & PTE_VALID)) {
        if (!alloc) return NULL;
        
        void *page = kalloc_page();
        if (page == NULL) return NULL;
        PTEntriesPtr level1_table = (PTEntriesPtr)page;
        memset(level1_table, 0, PAGE_SIZE);
        
        *entry0 = K2P(level1_table) | PTE_TABLE;
    }
    
    // 获取Level 1页表
    u64 level1_pa = PTE_ADDRESS(*entry0);
    PTEntriesPtr level1_table = (PTEntriesPtr)P2K(level1_pa);
    
    // Level 1: 使用VA_PART1提取索引
    u64 index1 = VA_PART1(va);
    PTEntry *entry1 = &level1_table[index1];
    
    if (!(*entry1 & PTE_VALID)) {
        if (!alloc) return NULL;
        
        void *page = kalloc_page();
        if (page == NULL) return NULL;
        PTEntriesPtr level2_table = (PTEntriesPtr)page;
        memset(level2_table, 0, PAGE_SIZE);
        
        *entry1 = K2P(level2_table) | PTE_TABLE;
    }
    
    // 获取Level 2页表
    u64 level2_pa = PTE_ADDRESS(*entry1);
    PTEntriesPtr level2_table = (PTEntriesPtr)P2K(level2_pa);
    
    // Level 2: 使用VA_PART2提取索引
    u64 index2 = VA_PART2(va);
    PTEntry *entry2 = &level2_table[index2];
    
    if (!(*entry2 & PTE_VALID)) {
        if (!alloc) return NULL;
        
        void *page = kalloc_page();
        if (page == NULL) return NULL;
        PTEntriesPtr level3_table = (PTEntriesPtr)page;
        memset(level3_table, 0, PAGE_SIZE);
        
        *entry2 = K2P(level3_table) | PTE_TABLE;
    }
    
    // 获取Level 3页表
    u64 level3_pa = PTE_ADDRESS(*entry2);
    PTEntriesPtr level3_table = (PTEntriesPtr)P2K(level3_pa);
    
    // Level 3: 使用VA_PART3提取索引，返回页表项指针
    u64 index3 = VA_PART3(va);
    return &level3_table[index3];
}

void init_pgdir(struct pgdir *pgdir)
{
    pgdir->pt = NULL;
}

void free_pgdir(struct pgdir *pgdir)
{
    // TODO:
    // Free pages used by the page table. If pgdir->pt=NULL, do nothing.
    // DONT FREE PAGES DESCRIBED BY THE PAGE TABLE
    if (pgdir->pt == NULL) {
        return;
    }
    
    // 递归释放页表的辅助函数
    void free_table_recursive(PTEntriesPtr table, int level) {
        if (table == NULL) {
            return;
        }
        
        // 如果不是最后一级页表(Level 3)，需要递归释放下级页表
        if (level < 3) {
            for (int i = 0; i < N_PTE_PER_TABLE; i++) {
                PTEntry entry = table[i];
                
                // 检查页表项是否有效且指向下级页表
                // PTE_TABLE = 0x3，包含了PTE_VALID位
                if ((entry & PTE_TABLE) == PTE_TABLE) {
                    // 获取下级页表的物理地址
                    u64 next_table_pa = PTE_ADDRESS(entry);
                    PTEntriesPtr next_table = (PTEntriesPtr)P2K(next_table_pa);
                    
                    // 递归释放下级页表
                    free_table_recursive(next_table, level + 1);
                }
            }
        }
        
        // 释放当前页表页面
        kfree_page(table);
    }
    
    // 从Level 0开始递归释放
    free_table_recursive(pgdir->pt, 0);
    
    // 将指针置空
    pgdir->pt = NULL;
}

void attach_pgdir(struct pgdir *pgdir)
{
    extern PTEntries invalid_pt;
    if (pgdir->pt)
        arch_set_ttbr0(K2P(pgdir->pt));
    else
        arch_set_ttbr0(K2P(&invalid_pt));
}
