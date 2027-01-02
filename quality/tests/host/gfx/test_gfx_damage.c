#include <assert.h>
#include <stdio.h>
#include "damage.h"

int main(void) {
    bh_gfx_damage_t d;
    bh_gfx_damage_init(&d, 4, 100, 100);
    bh_gfx_damage_rect_t r1 = {10,10,20,20};
    bh_gfx_damage_rect_t r2 = {15,15,20,20};
    assert(bh_gfx_damage_add(&d, r1)==0);
    assert(bh_gfx_damage_add(&d, r2)==0); /* merges */
    assert(bh_gfx_damage_count(&d)==1);
    assert(!bh_gfx_damage_is_full_frame(&d));

    /* redundant inside */
    bh_gfx_damage_rect_t r3 = {12,12,5,5};
    bh_gfx_damage_add(&d, r3);
    assert(bh_gfx_damage_count(&d)==1);

    /* capacity exceeded -> full frame */
    bh_gfx_damage_t d2;
    bh_gfx_damage_init(&d2, 2, 100, 100);
    bh_gfx_damage_add(&d2, (bh_gfx_damage_rect_t){0,0,10,10});
    bh_gfx_damage_add(&d2, (bh_gfx_damage_rect_t){50,50,10,10});
    int rc = bh_gfx_damage_add(&d2, (bh_gfx_damage_rect_t){80,80,10,10});
    assert(rc==1);
    assert(bh_gfx_damage_is_full_frame(&d2));
    assert(bh_gfx_damage_dirty_area(&d2)==10000);

    /* stats */
    uint64_t dirty, frame, adds, merges, red, fb;
    bh_gfx_damage_get_stats(&d, &dirty, &frame, &adds, &merges, &red, &fb);
    printf("dirty=%llu adds=%llu merges=%llu red=%llu fb=%llu\n",
           (unsigned long long)dirty,(unsigned long long)adds,(unsigned long long)merges,(unsigned long long)red,(unsigned long long)fb);
    printf("test_gfx_damage passed\n");
    return 0;
}