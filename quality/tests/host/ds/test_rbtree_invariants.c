#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lib/rbtree/rbtree.h"

#define MAX_KEYS 256

typedef struct {
    int key;
    bool present;
    struct rb_node node;
} test_entry_t;

static test_entry_t g_entries[MAX_KEYS];

static test_entry_t *entry_of(const struct rb_node *n) {
    return (test_entry_t *)((char *)n - offsetof(test_entry_t, node));
}

static uint64_t rng_next(uint64_t *state) {
    uint64_t x = *state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

static size_t verify_subtree(const struct rb_node *node,
                             const struct rb_node *expected_parent,
                             bool has_min, int min_key,
                             bool has_max, int max_key,
                             int *out_black_height) {
    if (!node) {
        *out_black_height = 1;
        return 0;
    }

    assert(rb_parent(node) == expected_parent);

    const test_entry_t *e = entry_of(node);
    assert(e->present);
    if (has_min) assert(e->key > min_key);
    if (has_max) assert(e->key < max_key);

    if (rb_is_red(node)) {
        assert(!node->rb_left || rb_is_black(node->rb_left));
        assert(!node->rb_right || rb_is_black(node->rb_right));
    }

    int left_bh = 0;
    int right_bh = 0;
    size_t left_n = verify_subtree(node->rb_left, node, has_min, min_key, true, e->key, &left_bh);
    size_t right_n = verify_subtree(node->rb_right, node, true, e->key, has_max, max_key, &right_bh);

    assert(left_bh == right_bh);
    *out_black_height = left_bh + (rb_is_black(node) ? 1 : 0);
    return left_n + right_n + 1u;
}

static void verify_tree(const struct rb_root *root, size_t expected_count) {
    if (root->rb_node) {
        assert(rb_is_black(root->rb_node));
    }

    int bh = 0;
    size_t actual_count = verify_subtree(root->rb_node, NULL, false, 0, false, 0, &bh);
    assert(actual_count == expected_count);

    /* Differential check against reference presence array via in-order traversal */
    int expected_keys[MAX_KEYS];
    size_t exp_n = 0;
    for (int k = 0; k < MAX_KEYS; k++) {
        if (g_entries[k].present) {
            expected_keys[exp_n++] = k;
        }
    }
    assert(exp_n == expected_count);

    size_t idx = 0;
    for (struct rb_node *n = rb_first(root); n != NULL; n = rb_next(n)) {
        assert(idx < exp_n);
        assert(entry_of(n)->key == expected_keys[idx]);
        idx++;
    }
    assert(idx == exp_n);
}

static test_entry_t *rb_find_key(const struct rb_root *root, int key) {
    struct rb_node *n = root->rb_node;
    while (n) {
        test_entry_t *e = entry_of(n);
        if (key < e->key) {
            n = n->rb_left;
        } else if (key > e->key) {
            n = n->rb_right;
        } else {
            return e;
        }
    }
    return NULL;
}

static void rb_insert_key(struct rb_root *root, int key) {
    struct rb_node **link = &root->rb_node;
    struct rb_node *parent = NULL;
    while (*link) {
        parent = *link;
        test_entry_t *cur = entry_of(parent);
        if (key < cur->key) {
            link = &parent->rb_left;
        } else if (key > cur->key) {
            link = &parent->rb_right;
        } else {
            assert(0 && "duplicate insert attempted");
        }
    }
    g_entries[key].key = key;
    g_entries[key].present = true;
    rb_link_node(&g_entries[key].node, parent, link);
    rb_insert_color(&g_entries[key].node, root);
}

static void rb_erase_key(struct rb_root *root, int key) {
    test_entry_t *e = rb_find_key(root, key);
    assert(e != NULL && e->key == key);
    rb_erase(&e->node, root);
    e->present = false;
}

static void reset_all(struct rb_root *root) {
    *root = RB_ROOT;
    memset(g_entries, 0, sizeof(g_entries));
}

int main(void) {
    struct rb_root root;
    size_t count = 0;

    /* 1. Ascending insert & descending erase (worst-case unbalanced BST pattern) */
    reset_all(&root);
    for (int k = 0; k < MAX_KEYS; k++) {
        rb_insert_key(&root, k);
        count++;
        verify_tree(&root, count);
    }
    for (int k = MAX_KEYS - 1; k >= 0; k--) {
        rb_erase_key(&root, k);
        count--;
        verify_tree(&root, count);
    }
    assert(root.rb_node == NULL && count == 0);

    /* 2. Descending insert & ascending erase */
    reset_all(&root);
    for (int k = MAX_KEYS - 1; k >= 0; k--) {
        rb_insert_key(&root, k);
        count++;
        verify_tree(&root, count);
    }
    for (int k = 0; k < MAX_KEYS; k++) {
        rb_erase_key(&root, k);
        count--;
        verify_tree(&root, count);
    }
    assert(root.rb_node == NULL && count == 0);

    /* 3. Alternating min/max erase after stride insert */
    reset_all(&root);
    for (int i = 0; i < MAX_KEYS; i++) {
        int k = (i * 73) & (MAX_KEYS - 1); /* 73 coprime to 256 -> full permutation */
        rb_insert_key(&root, k);
        count++;
    }
    verify_tree(&root, count);
    for (int i = 0; i < MAX_KEYS / 2; i++) {
        rb_erase_key(&root, i);
        count--;
        verify_tree(&root, count);
        rb_erase_key(&root, MAX_KEYS - 1 - i);
        count--;
        verify_tree(&root, count);
    }
    assert(root.rb_node == NULL && count == 0);

    /* 4. Deterministic randomized differential test (4000 ops) */
    reset_all(&root);
    uint64_t rng = 0xDEADBEEF12345678ULL;
    for (int step = 0; step < 4000; step++) {
        int k = (int)(rng_next(&rng) % MAX_KEYS);
        test_entry_t *found = rb_find_key(&root, k);
        assert((found != NULL) == g_entries[k].present);
        if (found) {
            rb_erase_key(&root, k);
            count--;
        } else {
            rb_insert_key(&root, k);
            count++;
        }
        verify_tree(&root, count);
    }

    printf("PASS: test_rbtree_invariants (ascending, descending, alternating, 4000 random ops)\n");
    return 0;
}
