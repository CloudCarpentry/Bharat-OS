#include "mm/rt_pool.h"

#include "bharat/kernel/ds/bh_bitscan.h"
#include "console/console_core.h"
#include "hal/hal.h"
#include "irq/bh_irq.h"
#include "mm/physmap.h"
#include "numa.h"
#include "panic.h"
#include "sched/sched.h"
#include "spinlock.h"

#define SMALLEST 32U
#define WORDS BHARAT_CONFIG_KMEM_RT_WORDS /* of 32 objects each, at most 8 */
#define GROUPS BHARAT_CONFIG_KMEM_RT_GROUPS

/* From BHARAT_KMEM_RT_OBJECTS. Every number fills 1, 2, 4 ... pages. */
static const uint16_t g_objects_of[][RT_POOL_SIZES] = BHARAT_CONFIG_KMEM_RT_OBJECTS;
_Static_assert(sizeof(g_objects_of) / sizeof(g_objects_of[0]) == GROUPS, "a group for each CPU");
_Static_assert(WORDS >= 1U && WORDS <= 8U, "a fixed and small number of steps");
_Static_assert(SMALLEST << (RT_POOL_SIZES - 1U) == PAGE_SIZE, "the largest object is a page");

/* A free object belongs to no part. Each part, of which 0 is the common one, only has a number of
 * objects that it may still take, and together that is as many as are free. */
#define PARTS (RT_POOL_PROGRAMS + 1U)
#define COMMON 0U

typedef struct {
    uint16_t left; /* that it may still take */
    uint16_t used;
    uint16_t most; /* that were used at once */
    uint32_t went_empty;
} rt_part_t;

typedef struct {
    /* Threads of this CPU take, and any CPU gives back. Held for a fixed number of steps, with
     * interrupts disabled. */
    spinlock_t lock;
    uint32_t free[WORDS]; /* 1 = free */
    phys_addr_t base;     /* 0: nothing is reserved */
    uint32_t size;
    rt_pool_state_t state; /* without common, which is in part[] */
    rt_part_t part[PARTS];
    uint8_t returns_to[PARTS]; /* the part itself, or after its end the one that gets its objects */
    uint8_t taken_by[WORDS * 32U]; /* part of each object in use */
} rt_pool_t;

typedef struct {
    rt_pool_t of[RT_POOL_SIZES];
    bool reserved;
    /* Taken before the lock of a pool, never by the handler of an interrupt. For the next two */
    spinlock_t programs_lock;
    uint64_t program[PARTS]; /* the id of the one that has the part, or 0 */
    uint8_t giver[PARTS];    /* the part that its objects came from */
    uint32_t refused; /* what real-time threads of this CPU asked for in vain, strict mode only */
} __attribute__((aligned(64))) rt_pool_cpu_t;

static rt_pool_cpu_t g_pools[MAX_CPUS];

void rt_pool_reserve(void) {
    const uint32_t id = hal_cpu_get_id();
    rt_pool_cpu_t *cpu = &g_pools[id];
    if (cpu->reserved) return;
    for (uint32_t i = 0; i < RT_POOL_SIZES; ++i) {
        rt_pool_t *pool = &cpu->of[i];
        const uint32_t objects = g_objects_of[id < GROUPS ? id : GROUPS - 1U][i];
        pool->size = SMALLEST << i;
        pool->state = (rt_pool_state_t){.objects = objects, .free = objects, .fewest = objects};
        pool->part[COMMON].left = (uint16_t)objects;
        if (objects == 0U || pool->base != 0U) continue;

        const uint32_t pages = objects * pool->size / PAGE_SIZE;
        int order = 0;
        while ((1U << order) < pages) ++order;
        const phys_addr_t base = mm_alloc_pages_order(order, NUMA_NODE_ANY, PAGE_FLAG_KERNEL);
        if (base == 0U) kernel_panic("KMEM: no memory for the objects of real-time threads\n");

        for (uint32_t p = 0; p < pages; ++p) {
            page_t *page = phys_to_page(base + p * PAGE_SIZE);
            page->flags |= PAGE_FLAG_RT_POOL;
            page->object_id = (uintptr_t)pool;
        }
        for (uint32_t n = 0; n < objects; ++n) pool->free[n / 32U] |= 1U << (n % 32U);
        pool->base = base;
    }
    __atomic_store_n(&cpu->reserved, true, __ATOMIC_RELEASE);
}

#if defined(BHARAT_KMEM_RT_STRICT)
#define STRICT true
#else
#define STRICT false
#endif

/* An interrupt handler has no priority of its own and gets nothing. Usually a thread that lends
 * its priority to the one that holds a lock lends it this right as well. In the strict mode only
 * a thread's own class counts, so that nobody else can empty the pools of real-time threads. */
static bool may_take(void) {
    const bh_thread_t *thread = sched_current_thread();
    if (bh_irq_in_hardirq() || (thread != NULL && thread->memory_setup != 0U)) return false;
    return STRICT ? sched_is_real_time(thread) : sched_is_above_background(thread);
}

void rt_pool_setup_begin(void) {
    bh_thread_t *thread = sched_current_thread();
    if (thread != NULL) thread->memory_setup++;
}

void rt_pool_setup_end(void) {
    bh_thread_t *thread = sched_current_thread();
    if (thread != NULL) thread->memory_setup--;
}

/* Returns whether that is the last word */
static bool none_reserved(void) {
    if (!STRICT) return false;
    __atomic_fetch_add(&g_pools[hal_cpu_get_id()].refused, 1U, __ATOMIC_RELAXED);
    return true;
}

static uint32_t part_of(const bh_process_t *process, uint32_t cpu) {
    return process ? __atomic_load_n(&process->rt_part[cpu], __ATOMIC_ACQUIRE) : COMMON;
}

bool rt_pool_serve(size_t size, void **out) {
    *out = NULL;
    if ((!STRICT && size > PAGE_SIZE) || !may_take()) return false;
    if (size > PAGE_SIZE) return none_reserved();
    uint32_t index = 0;
    while ((SMALLEST << index) < size) ++index;

    hal_irq_state_t irq_state = hal_irq_save_disable(); /* so that the thread stays here */
    const uint32_t cpu = hal_cpu_get_id();
    rt_pool_t *pool = &g_pools[cpu].of[index];
    const uint32_t mine = part_of(sched_current_thread()->process, cpu);
    rt_part_t *part = &pool->part[mine];
    if (!g_pools[cpu].reserved) {
        hal_irq_restore(irq_state);
        return none_reserved();
    }
    phys_addr_t paddr = 0U;
    spin_lock(&pool->lock);
    for (uint32_t w = 0; w < WORDS && part->left != 0U; ++w) {
        if (pool->free[w] == 0U) continue;
        const uint32_t bit = bh_ctz_u32(pool->free[w]);
        pool->free[w] &= ~(1U << bit);
        pool->taken_by[w * 32U + bit] = (uint8_t)mine;
        paddr = pool->base + (phys_addr_t)(w * 32U + bit) * pool->size;
        part->left--;
        if (++part->used > part->most) part->most = part->used;
        break;
    }
    if (paddr == 0U) {
        part->went_empty++;
        if (mine == COMMON) pool->state.went_empty++;
    } else if (--pool->state.free < pool->state.fewest) {
        pool->state.fewest = pool->state.free;
    }
    spin_unlock(&pool->lock);
    hal_irq_restore(irq_state);
    if (paddr == 0U) return none_reserved();

    void *object = physmap_phys_to_virt(paddr);
    *out = object ? object : (void *)(uintptr_t)paddr;
    return true;
}

bool rt_pool_free(phys_addr_t paddr, bool *ok) {
    const page_t *page = phys_to_page(paddr);
    if (page == NULL || (page->flags & PAGE_FLAG_RT_POOL) == 0U) return false;

    rt_pool_t *pool = (rt_pool_t *)(uintptr_t)page->object_id;
    const uint32_t offset = (uint32_t)(paddr - pool->base);
    const uint32_t n = offset / pool->size;
    const uint32_t bit = 1U << (n % 32U);
    hal_irq_state_t irq_state;
    spin_lock_irqsave(&pool->lock, &irq_state);
    *ok = n * pool->size == offset && (pool->free[n / 32U] & bit) == 0U;
    if (*ok) {
        pool->free[n / 32U] |= bit;
        pool->state.free++;
        const uint32_t owner = pool->taken_by[n];
        pool->part[owner].used--;
        pool->part[pool->returns_to[owner]].left++;
    }
    spin_unlock_irqrestore(&pool->lock, irq_state);
    return true;
}

rt_pool_state_t rt_pool_state(uint32_t cpu, uint32_t index) {
    rt_pool_t *pool = &g_pools[cpu].of[index];
    hal_irq_state_t irq_state;
    spin_lock_irqsave(&pool->lock, &irq_state);
    rt_pool_state_t state = pool->state;
    state.common = pool->part[COMMON].left;
    spin_unlock_irqrestore(&pool->lock, irq_state);
    return state;
}

/* A part without a program, of whose objects none is still in use */
static uint32_t find_unused_part(rt_pool_cpu_t *cpu) {
    for (uint32_t p = COMMON + 1U; p < PARTS; ++p) {
        bool unused = cpu->program[p] == 0U;
        for (uint32_t i = 0; unused && i < RT_POOL_SIZES; ++i) {
            hal_irq_state_t irq_state;
            spin_lock_irqsave(&cpu->of[i].lock, &irq_state);
            unused = cpu->of[i].part[p].used == 0U;
            spin_unlock_irqrestore(&cpu->of[i].lock, irq_state);
        }
        if (unused) return p;
    }
    return PARTS;
}

/* Moves what the part has left, or count of it, to another one. */
static bool move_objects(rt_pool_t *pool, uint32_t from, uint32_t to, uint32_t count) {
    const bool enough = pool->part[from].left >= count;
    if (enough) {
        pool->part[from].left -= (uint16_t)count;
        pool->part[to].left += (uint16_t)count;
    }
    return enough;
}

kstatus_t rt_pool_admit(const bh_process_t *launcher, bh_process_t *program, uint32_t cpu,
                        const uint16_t objects[RT_POOL_SIZES]) {
    uint32_t wanted = 0U;
    for (uint32_t i = 0; i < RT_POOL_SIZES; ++i) wanted |= objects[i];
    if (cpu >= MAX_CPUS || wanted == 0U) return K_ERR_INVALID_ARG;
    rt_pool_cpu_t *pools = &g_pools[cpu];
    if (!__atomic_load_n(&pools->reserved, __ATOMIC_ACQUIRE)) return K_ERR_INVALID_ARG;

    spin_lock(&pools->programs_lock);
    kstatus_t status = K_OK;
    const uint32_t giver = part_of(launcher, cpu);
    const uint32_t mine = find_unused_part(pools);
    if (part_of(program, cpu) != COMMON) status = K_ERR_BAD_STATE;
    else if (giver == COMMON && launcher->starter != NULL) status = K_ERR_DENIED;
    else if (mine == PARTS) status = K_ERR_NO_RESOURCES;

    uint32_t done = 0U;
    while (status == K_OK && done < RT_POOL_SIZES) {
        rt_pool_t *pool = &pools->of[done];
        hal_irq_state_t irq_state;
        spin_lock_irqsave(&pool->lock, &irq_state);
        pool->part[mine] = (rt_part_t){0};
        pool->returns_to[mine] = (uint8_t)mine;
        if (move_objects(pool, giver, mine, objects[done])) ++done;
        else status = K_ERR_NO_RESOURCES;
        spin_unlock_irqrestore(&pool->lock, irq_state);
    }
    if (status == K_OK) {
        pools->program[mine] = program->process_id;
        pools->giver[mine] = (uint8_t)giver;
        __atomic_store_n(&program->rt_part[cpu], (uint8_t)mine, __ATOMIC_RELEASE);
    }
    while (status != K_OK && done != 0U) { /* nobody has used the part yet */
        rt_pool_t *pool = &pools->of[--done];
        hal_irq_state_t irq_state;
        spin_lock_irqsave(&pool->lock, &irq_state);
        (void)move_objects(pool, mine, giver, objects[done]);
        spin_unlock_irqrestore(&pool->lock, irq_state);
    }
    spin_unlock(&pools->programs_lock);
    return status;
}

static void end_part(rt_pool_cpu_t *pools, uint32_t mine) {
    spin_lock(&pools->programs_lock);
    const uint8_t giver = pools->giver[mine];
    for (uint32_t i = 0; i < RT_POOL_SIZES; ++i) {
        rt_pool_t *pool = &pools->of[i];
        hal_irq_state_t irq_state;
        spin_lock_irqsave(&pool->lock, &irq_state);
        (void)move_objects(pool, mine, giver, pool->part[mine].left);
        for (uint32_t p = COMMON + 1U; p < PARTS; ++p) {
            if (pool->returns_to[p] == mine) pool->returns_to[p] = giver;
        }
        spin_unlock_irqrestore(&pool->lock, irq_state);
    }
    /* What the program gave to others does not come back to it */
    for (uint32_t p = COMMON + 1U; p < PARTS; ++p) {
        if (pools->giver[p] == mine) pools->giver[p] = giver;
    }
    pools->program[mine] = 0U;
    spin_unlock(&pools->programs_lock);
}

void rt_pool_end_program(bh_process_t *program) {
    for (uint32_t cpu = 0; cpu < MAX_CPUS; ++cpu) {
        const uint32_t part = part_of(program, cpu);
        if (part == COMMON) continue;
        __atomic_store_n(&program->rt_part[cpu], COMMON, __ATOMIC_RELAXED);
        end_part(&g_pools[cpu], part);
    }
}

uint32_t rt_pool_refused(uint32_t cpu) {
    return __atomic_load_n(&g_pools[cpu].refused, __ATOMIC_RELAXED);
}

void rt_pool_restart_counts(uint32_t cpu) {
    for (uint32_t i = 0; i < RT_POOL_SIZES; ++i) {
        rt_pool_t *pool = &g_pools[cpu].of[i];
        hal_irq_state_t irq_state;
        spin_lock_irqsave(&pool->lock, &irq_state);
        pool->state.fewest = pool->state.free;
        pool->state.went_empty = 0U;
        spin_unlock_irqrestore(&pool->lock, irq_state);
    }
    __atomic_store_n(&g_pools[cpu].refused, 0U, __ATOMIC_RELAXED);
}

#if defined(BHARAT_KMEM_RT_REPORT)
static size_t put_text(char *line, size_t n, const char *text) {
    while (*text != '\0') line[n++] = *text++;
    return n;
}

static size_t put_number(char *line, size_t n, uint32_t value) {
    char digits[10];
    uint32_t count = 0U;
    do {
        digits[count++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value != 0U);
    while (count != 0U) line[n++] = digits[--count];
    return n;
}

typedef struct {
    uint32_t used[RT_POOL_SIZES]; /* the most at once */
    uint32_t objects[RT_POOL_SIZES];
    uint32_t went_empty[RT_POOL_SIZES];
} numbers_t;

/* Appends them, and returns a sum that every change makes larger. */
static uint32_t put_numbers(char *line, size_t *at, const numbers_t *numbers) {
    uint32_t sum = 0U;
    size_t n = put_text(line, *at, " used");
    for (uint32_t i = 0; i < RT_POOL_SIZES; ++i) {
        sum += numbers->used[i] + numbers->went_empty[i];
        n = put_number(line, put_text(line, n, " "), numbers->used[i]);
        n = put_number(line, put_text(line, n, "/"), numbers->objects[i]);
        if (numbers->went_empty[i] != 0U) {
            n = put_number(line, put_text(line, n, "+"), numbers->went_empty[i]);
        }
    }
    *at = n;
    return sum;
}

/* "KMEM_RT: cpu 1 program 12 used 0/0 1/4+1 ...": the same for the part of an admitted program */
static void report_program(uint32_t cpu, uint32_t p) {
    static uint64_t told_id[MAX_CPUS][PARTS];
    static uint32_t told[MAX_CPUS][PARTS];
    rt_pool_cpu_t *pools = &g_pools[cpu];
    numbers_t numbers;
    spin_lock(&pools->programs_lock);
    const uint64_t id = pools->program[p];
    for (uint32_t i = 0; id != 0U && i < RT_POOL_SIZES; ++i) {
        rt_pool_t *pool = &pools->of[i];
        hal_irq_state_t irq_state;
        spin_lock_irqsave(&pool->lock, &irq_state);
        numbers.used[i] = pool->part[p].most;
        numbers.objects[i] = (uint32_t)pool->part[p].left + pool->part[p].used;
        numbers.went_empty[i] = pool->part[p].went_empty;
        spin_unlock_irqrestore(&pool->lock, irq_state);
    }
    spin_unlock(&pools->programs_lock);
    if (id == 0U) return;

    char line[320];
    size_t n = put_number(line, put_text(line, 0U, "KMEM_RT: cpu "), cpu);
    n = put_number(line, put_text(line, n, " program "), (uint32_t)id);
    const uint32_t sum = put_numbers(line, &n, &numbers);
    line[n++] = '\n';
    if (told_id[cpu][p] == id && told[cpu][p] == sum) return;
    told_id[cpu][p] = id;
    told[cpu][p] = sum;
    console_write_raw(line, n);
}

/* "KMEM_RT: cpu 1 used 3/128 0/64 ... 4/4+2 refused 2": the most that were used at once, of how
 * many, and how often there was none left. tools/bench/rt_pool_sizes.py reads it. */
static void report_cpu(uint32_t cpu) {
    static uint32_t told[MAX_CPUS];
    char line[320]; /* 8 sizes of at most 3 + 3 + 10 digits, and the words */
    numbers_t numbers;
    for (uint32_t i = 0; i < RT_POOL_SIZES; ++i) {
        const rt_pool_state_t state = rt_pool_state(cpu, i);
        numbers.used[i] = state.objects - state.fewest;
        numbers.objects[i] = state.objects;
        numbers.went_empty[i] = state.went_empty;
    }
    const uint32_t refused = rt_pool_refused(cpu);
    size_t n = put_number(line, put_text(line, 0U, "KMEM_RT: cpu "), cpu);
    const uint32_t sum = 1U + refused + put_numbers(line, &n, &numbers);
    n = put_number(line, put_text(line, n, " refused "), refused);
    line[n++] = '\n';
    if (sum == told[cpu]) return;
    told[cpu] = sum;
    console_write_raw(line, n);
}

void rt_pool_report(void) {
    for (uint32_t cpu = 0; cpu < MAX_CPUS; ++cpu) {
        if (__atomic_load_n(&g_pools[cpu].reserved, __ATOMIC_ACQUIRE)) {
            report_cpu(cpu);
            for (uint32_t p = COMMON + 1U; p < PARTS; ++p) report_program(cpu, p);
        }
    }
}
#endif
