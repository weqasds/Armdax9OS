#include <arch/arm64/mmu.h>
#include <arch/arm64/system.h>
#include <common/kprintf.h>
#include <common/macro.h>
#include <kernel/timer.h>
#include <mm/mm.h>

static bool test_page_allocator(void)
{
    struct mm_stats before;
    struct mm_stats after;
    void *single;
    void *block;
    const unsigned int block_order = 3;
    size_t block_size = PAGE_SIZE << block_order;
    bool ok = true;

    mm_get_stats(&before);
    single = alloc_pages(0);
    block = alloc_pages(block_order);
    if (single == NULL || block == NULL || single == block) {
        kprintf("[TEST] pages: FAIL allocation returned null/duplicate\n");
        return false;
    }
    if (!IS_ALIGNED(single, PAGE_SIZE) || !IS_ALIGNED(block, block_size)) {
        kprintf("[TEST] pages: FAIL alignment single=%p block=%p\n",
                single, block);
        ok = false;
    }

    memset(single, 0x5a, PAGE_SIZE);
    memset(block, 0xa5, block_size);
    for (size_t i = 0; i < PAGE_SIZE; i++) {
        if (((u8 *)single)[i] != 0x5a) {
            ok = false;
            break;
        }
    }
    for (size_t i = 0; i < block_size; i++) {
        if (((u8 *)block)[i] != 0xa5) {
            ok = false;
            break;
        }
    }
    free_pages(block, block_order);
    free_pages(single, 0);

    mm_get_stats(&after);
    if (after.free_pages != before.free_pages) {
        kprintf("[TEST] pages: FAIL free count before=%lu after=%lu\n",
                before.free_pages, after.free_pages);
        ok = false;
    }

    kprintf("[TEST] pages: %s (order0=%p order%u=%p free=%lu)\n",
            ok ? "PASS" : "FAIL", single, block_order, block,
            after.free_pages);
    return ok;
}

static bool test_slab_allocator(void)
{
    static const size_t sizes[] = {
        16, 24, 100, 255, 512, 777, 1024, 2048, 4096, 5000,
    };
    void *objects[ARRAY_SIZE(sizes)][2];
    bool ok = true;

    for (unsigned int i = 0; i < ARRAY_SIZE(sizes); i++) {
        objects[i][0] = kmalloc(sizes[i]);
        objects[i][1] = kmalloc(sizes[i]);
        if (objects[i][0] == NULL || objects[i][1] == NULL ||
            objects[i][0] == objects[i][1]) {
            kprintf("[TEST] slab: FAIL size=%lu allocation\n", (u64)sizes[i]);
            return false;
        }
        if (!IS_ALIGNED(objects[i][0], 16) || !IS_ALIGNED(objects[i][1], 16)) {
            kprintf("[TEST] slab: FAIL size=%lu alignment\n", (u64)sizes[i]);
            ok = false;
        }
        memset(objects[i][0], (int)(0x30 + i), sizes[i]);
        memset(objects[i][1], (int)(0x70 + i), sizes[i]);
        for (size_t j = 0; j < sizes[i]; j++) {
            if (((u8 *)objects[i][0])[j] != (u8)(0x30 + i) ||
                ((u8 *)objects[i][1])[j] != (u8)(0x70 + i)) {
                kprintf("[TEST] slab: FAIL size=%lu data at %lu\n",
                        (u64)sizes[i], (u64)j);
                ok = false;
                break;
            }
        }
    }

    for (unsigned int i = ARRAY_SIZE(sizes); i-- > 0;) {
        kfree(objects[i][1]);
        kfree(objects[i][0]);
    }

    void *reuse = kmalloc(64);
    if (reuse == NULL || !IS_ALIGNED(reuse, 16)) {
        kprintf("[TEST] slab: FAIL post-free reuse allocation\n");
        return false;
    }
    kfree(reuse);

    kprintf("[TEST] slab: %s (%u sizes, allocate/write/read/free)\n",
            ok ? "PASS" : "FAIL", (u32)ARRAY_SIZE(sizes));
    return ok;
}

static bool test_generic_timer_irq(void)
{
    u64 start;
    u64 deadline;
    u64 ticks;
    u64 unhandled;
    bool ok;

    arch_irq_enable();
    start = timer_counter();
    deadline = start + timer_frequency() * 2ULL;
    while (timer_ticks() < 10 && timer_counter() < deadline) {
    }
    ticks = timer_ticks();
    unhandled = timer_unhandled_irqs();
    ok = ticks >= 10 && unhandled == 0;

    kprintf("[TEST] timer: %s (ticks=%lu unhandled_irqs=%lu counter=%lu)\n",
            ok ? "PASS" : "FAIL", ticks, unhandled, timer_counter() - start);
    return ok;
}

int kernel_self_test(void)
{
    bool ok = true;

    kprintf("\n=== ArmDax9OS kernel self-tests ===\n");
    ok &= test_page_allocator();
    ok &= test_slab_allocator();
    ok &= test_generic_timer_irq();
    kprintf("KERNEL_SELF_TEST: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : -1;
}
