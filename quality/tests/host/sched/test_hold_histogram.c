#include <hold_histogram.h>

#include <assert.h>
#include <stdio.h>

static void test_every_time_has_the_right_place(void) {
    uint32_t last = 0U;
    for (uint64_t ns = 0U; ns < 1000000U; ++ns) {
        const uint32_t place = hold_place_of(ns);
        assert(place == last || place == last + 1U);
        last = place;
        assert(hold_time_of(place) >= ns);
        assert(hold_time_of(place) - ns <= ns / 8U);
        assert(place == 0U || hold_time_of(place - 1U) < ns);
    }
}

static void test_long_times_stay_inside(void) {
    for (uint32_t bit = 20U; bit < 64U; ++bit) assert(hold_place_of(1ULL << bit) < HOLD_PLACES);
    assert(hold_place_of(UINT64_MAX) == HOLD_PLACES - 1U);
    for (uint32_t place = 0U; place < HOLD_PLACES; ++place)
        assert(hold_place_of(hold_time_of(place)) == place);
}

static void test_percentiles(void) {
    uint64_t counts[HOLD_PLACES] = {0};
    counts[hold_place_of(3U)] = 95U;
    counts[hold_place_of(10U)] = 4U;
    counts[hold_place_of(5000U)] = 1U;
    assert(hold_percentile(counts, 100U, 50U) == 3U);
    assert(hold_percentile(counts, 100U, 95U) == 3U);
    assert(hold_percentile(counts, 100U, 99U) == 10U);
    assert(hold_percentile(counts, 100U, 100U) >= 5000U);
}

int main(void) {
    test_every_time_has_the_right_place();
    test_long_times_stay_inside();
    test_percentiles();
    puts("hold histogram: all tests passed");
    return 0;
}
