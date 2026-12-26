#include <stdlib.h>

typedef int (*compare_t)(const void *, const void *);

static void swap(char *a, char *b, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        const char kept = a[i];
        a[i] = b[i];
        b[i] = kept;
    }
}

/* Moves the item at root down until neither of its children is larger */
static void sift_down(char *base, size_t root, size_t count, size_t size, compare_t compare) {
    while (root < count / 2U) { /* otherwise it has no child */
        size_t child = 2U * root + 1U;
        if (child + 1U < count && compare(&base[child * size], &base[(child + 1U) * size]) < 0)
            ++child;
        if (compare(&base[root * size], &base[child * size]) >= 0) return;
        swap(&base[root * size], &base[child * size], size);
        root = child;
    }
}

/* Heapsort */
void qsort(void *base, size_t count, size_t size, compare_t compare) {
    char *items = base;
    for (size_t i = count / 2U; i > 0U; --i) sift_down(items, i - 1U, count, size, compare);
    for (size_t left = count; left > 1U; --left) {
        swap(items, &items[(left - 1U) * size], size);
        sift_down(items, 0U, left - 1U, size, compare);
    }
}

void *bsearch(const void *key, const void *base, size_t count, size_t size, compare_t compare) {
    const char *items = base;
    while (count > 0U) {
        const char *middle = &items[count / 2U * size];
        const int order = compare(key, middle);
        if (order == 0) return (void *)(__UINTPTR_TYPE__)middle;
        if (order > 0) {
            items = middle + size;
            --count;
        }
        count /= 2U;
    }
    return NULL;
}
