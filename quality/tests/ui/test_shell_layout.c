/* SPDX-License-Identifier: MIT */
#undef NDEBUG
#include "shell_layout.h"

#include <assert.h>
#include <string.h>

int main(void) {
    static const struct { uint32_t width, height; bh_layout_kind_t kind; } cases[] = {
        {1920, 1080, BH_LAYOUT_DESKTOP}, {1024, 768, BH_LAYOUT_DESKTOP}, {1000, 600, BH_LAYOUT_DESKTOP},
        {999, 600, BH_LAYOUT_PANEL},     {800, 480, BH_LAYOUT_PANEL},    {320, 320, BH_LAYOUT_PANEL},
        {1280, 480, BH_LAYOUT_CAR},      {960, 480, BH_LAYOUT_CAR},      {720, 1280, BH_LAYOUT_PHONE},
        {480, 800, BH_LAYOUT_PHONE},     {319, 800, BH_LAYOUT_WATCH},    {240, 240, BH_LAYOUT_WATCH},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const bh_shell_layout_t layout = bh_shell_layout_for(cases[i].width, cases[i].height, false);
        assert(layout.kind == cases[i].kind);
        assert(layout.tile_columns >= 1U && layout.tile_columns <= 6U);
        assert((uint32_t)layout.rail_width * 4U < cases[i].width);
        assert(strcmp(bh_layout_name(layout.kind), "Unknown") != 0);
    }
    /* A round screen keeps its text away from the corners. */
    assert(bh_shell_layout_for(240, 240, true).side_margin == 30U);
    assert(bh_shell_layout_for(240, 240, true).end_margin == 40U);
    assert(strcmp(bh_layout_name((bh_layout_kind_t)99), "Unknown") == 0);
    return 0;
}
