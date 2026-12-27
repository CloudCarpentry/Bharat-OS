#include <bharat/kernel/ds/bh_cpumask.h>
#include <assert.h>
#include <stdio.h>

/* Derive distinct CPU indices from this build's configured BHARAT_MAX_CPUS. */
#define MID  (BHARAT_MAX_CPUS / 2U)
#define LAST (BHARAT_MAX_CPUS - 1U)
_Static_assert(BHARAT_MAX_CPUS >= 5U, "need at least 5 CPUs for distinct test indices");
_Static_assert(MID > 1U && MID < (LAST - 1U), "MID must not collide with 1 or LAST - 1");

void test_cpumask_basic() {
    bh_cpumask_t mask;
    bh_cpumask_zero(&mask);
    assert(bh_cpumask_empty(&mask));
    assert(bh_cpumask_weight(&mask) == 0);

    bh_cpumask_set(&mask, 0);
    bh_cpumask_set(&mask, MID);
    bh_cpumask_set(&mask, LAST);

    assert(!bh_cpumask_empty(&mask));
    assert(bh_cpumask_weight(&mask) == 3);
    assert(bh_cpumask_test(&mask, 0));
    assert(bh_cpumask_test(&mask, MID));
    assert(bh_cpumask_test(&mask, LAST));
    assert(!bh_cpumask_test(&mask, 1));
    assert(!bh_cpumask_test(&mask, LAST - 1));

    bh_cpumask_clear(&mask, MID);
    assert(bh_cpumask_weight(&mask) == 2);
    assert(!bh_cpumask_test(&mask, MID));

    bh_cpumask_fill(&mask);
    assert(bh_cpumask_weight(&mask) == BHARAT_MAX_CPUS);
    assert(bh_cpumask_test(&mask, 0));
    assert(bh_cpumask_test(&mask, BHARAT_MAX_CPUS - 1));

    printf("test_cpumask_basic passed\n");
}

void test_cpumask_ops() {
    bh_cpumask_t a, b, res;
    bh_cpumask_zero(&a);
    bh_cpumask_zero(&b);

    bh_cpumask_set(&a, 1);
    bh_cpumask_set(&a, 2);
    bh_cpumask_set(&b, 2);
    bh_cpumask_set(&b, 3);

    bh_cpumask_and(&res, &a, &b);
    assert(bh_cpumask_weight(&res) == 1);
    assert(bh_cpumask_test(&res, 2));

    bh_cpumask_or(&res, &a, &b);
    assert(bh_cpumask_weight(&res) == 3);
    assert(bh_cpumask_test(&res, 1));
    assert(bh_cpumask_test(&res, 2));
    assert(bh_cpumask_test(&res, 3));

    bh_cpumask_xor(&res, &a, &b);
    assert(bh_cpumask_weight(&res) == 2);
    assert(bh_cpumask_test(&res, 1));
    assert(bh_cpumask_test(&res, 3));

    bh_cpumask_andnot(&res, &a, &b);
    assert(bh_cpumask_weight(&res) == 1);
    assert(bh_cpumask_test(&res, 1));

    assert(bh_cpumask_intersects(&a, &b));
    bh_cpumask_clear(&a, 2);
    assert(!bh_cpumask_intersects(&a, &b));

    printf("test_cpumask_ops passed\n");
}

void test_cpumask_iteration() {
    bh_cpumask_t mask;
    bh_cpumask_zero(&mask);
    bh_cpumask_set(&mask, 1);
    bh_cpumask_set(&mask, MID);
    bh_cpumask_set(&mask, LAST);

    assert(bh_cpumask_first(&mask) == 1);
    assert(bh_cpumask_next(&mask, 1) == (int32_t)MID);
    assert(bh_cpumask_next(&mask, MID) == (int32_t)LAST);
    assert(bh_cpumask_next(&mask, LAST) == -1);

    printf("test_cpumask_iteration passed\n");
}

void test_cpumask_checked() {
    bh_cpumask_t mask;
    bh_cpumask_zero(&mask);

    assert(bh_cpumask_set_checked(&mask, 0) == K_OK);
    assert(bh_cpumask_set_checked(&mask, BHARAT_MAX_CPUS) == K_ERR_INVALID_ARG);

    assert(bh_cpumask_clear_checked(&mask, 0) == K_OK);
    assert(bh_cpumask_clear_checked(&mask, BHARAT_MAX_CPUS) == K_ERR_INVALID_ARG);

    bool val;
    assert(bh_cpumask_test_checked(&mask, 0, &val) == K_OK);
    assert(val == false);
    assert(bh_cpumask_test_checked(&mask, BHARAT_MAX_CPUS, &val) == K_ERR_INVALID_ARG);

    printf("test_cpumask_checked passed\n");
}

int main() {
    test_cpumask_basic();
    test_cpumask_ops();
    test_cpumask_iteration();
    test_cpumask_checked();
    return 0;
}
