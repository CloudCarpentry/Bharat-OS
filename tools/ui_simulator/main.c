/* SPDX-License-Identifier: MIT */
#include "simulated_windows.h"
#include "simulator.h"
#include "window.h"

#include "bharat/ui/theme.h"
#include "bharat_shell.h"
#include "lvgl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char *const theme_names[BH_THEME_COUNT] = {"dark", "light", "high-contrast", "monochrome"};

static int usage(FILE *out) {
    size_t count;
    const bh_sim_profile_t *profiles = bh_sim_profiles(&count);
    fputs("Runs the Bharat-OS shell on this computer. All system data in it is simulated.\n\n"
          "  --profile NAME    device, see below (desktop)\n"
          "  --theme NAME      dark, light, high-contrast or monochrome (dark)\n"
          "  --scenario NAME   normal, degraded, failed, unavailable or full-log (normal)\n"
          "  --size WxH        another screen size\n"
          "  --rotate          swap width and height\n"
          "  --screen NAME     splash, home, system, devices, diagnostics, settings or recovery\n"
          "  --menu            with two windows and the menu open, on a device that has windows\n"
          "  --capture FILE    save the screen as PNG and exit, without a window\n"
          "  --measure         print memory use and drawing work, and exit\n\n"
          "Devices:\n",
          out);
    for (size_t i = 0; i < count; ++i) {
        fprintf(out, "  %-12s %4u x %-4u  %-8s  %s\n", profiles[i].name, (unsigned)profiles[i].width,
                (unsigned)profiles[i].height, bh_sim_format_name(profiles[i].format), profiles[i].about);
    }
    return out == stdout ? 0 : 2;
}

static double now_ms(void) {
    struct timespec time;
    (void)timespec_get(&time, TIME_UTC);
    return (double)time.tv_sec * 1000.0 + (double)time.tv_nsec / 1e6;
}

static void measure(double opened_ms) {
    lv_mem_monitor_t memory;
    bh_sim_counters_t before = bh_sim_counters();
    bh_sim_run(10000);
    bh_sim_counters_t after = bh_sim_counters();
    const double start = now_ms();
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    const double full_ms = now_ms() - start;
    lv_mem_monitor(&memory);
    printf("start until the first picture: %.1f ms on this computer\n", opened_ms);
    printf("drawing the whole screen: %.1f ms on this computer\n", full_ms);
    printf("10 s without input: %u areas, %llu pixels drawn\n", (unsigned)(after.draws - before.draws),
           (unsigned long long)(after.pixels - before.pixels));
    printf("LVGL memory: %u of %u bytes, most so far %u\n", (unsigned)(memory.total_size - memory.free_size),
           (unsigned)memory.total_size, (unsigned)memory.max_used);
}

static int find(const char *const *names, int count, const char *name) {
    for (int i = 0; i < count; ++i) {
        if (strcmp(names[i], name) == 0) return i;
    }
    fprintf(stderr, "Unknown name: %s\n", name);
    exit(2);
}

int main(int argc, char **argv) {
    const bh_sim_profile_t *profile = bh_sim_find_profile("desktop");
    const char *screen = NULL, *capture = NULL;
    bh_sim_scenario_t scenario = BH_SIM_NORMAL;
    unsigned width = 0, height = 0;
    bool rotate = false, measuring = false, menu = false;

    for (int i = 1; i < argc; ++i) {
        const char *option = argv[i];
        if (strcmp(option, "--help") == 0) return usage(stdout);
        if (strcmp(option, "--rotate") == 0) {
            rotate = true;
            continue;
        }
        if (strcmp(option, "--menu") == 0) {
            menu = true;
            continue;
        }
        if (strcmp(option, "--measure") == 0) {
            measuring = true;
            continue;
        }
        if (i + 1 == argc) return usage(stderr);
        const char *value = argv[++i];
        if (strcmp(option, "--profile") == 0) {
            profile = bh_sim_find_profile(value);
            if (profile == NULL) return usage(stderr);
        } else if (strcmp(option, "--theme") == 0) {
            (void)bh_theme_select((bh_theme_id_t)find(theme_names, BH_THEME_COUNT, value));
        } else if (strcmp(option, "--scenario") == 0) {
            scenario = (bh_sim_scenario_t)find(bh_sim_scenario_names, BH_SIM_SCENARIO_COUNT, value);
        } else if (strcmp(option, "--size") == 0) {
            if (sscanf(value, "%ux%u", &width, &height) != 2 || width < 64U || height < 32U || width > 4096U ||
                height > 4096U) {
                return usage(stderr);
            }
        } else if (strcmp(option, "--screen") == 0) {
            screen = value;
        } else if (strcmp(option, "--capture") == 0) {
            capture = value;
        } else {
            return usage(stderr);
        }
    }
    if (width == 0U) {
        width = profile->width;
        height = profile->height;
    }
    if (profile->format == BH_SIM_MONO1) (void)bh_theme_select(BH_THEME_DARK); /* white on black */
    const double start = now_ms();
    if (!bh_sim_open(profile, rotate ? height : width, rotate ? width : height, scenario)) {
        fprintf(stderr, "Not enough memory\n");
        return 1;
    }
    bh_sim_run(50);
    const double opened_ms = now_ms() - start;
    if (screen == NULL && (capture != NULL || measuring || menu)) screen = scenario == BH_SIM_FAILED ? "recovery" : "home";
    if (screen != NULL && !bh_sim_show(screen)) {
        fprintf(stderr, "The device %s has no screen %s\n", profile->name, screen);
        return 1;
    }
    if (menu && !bh_sim_open_menu()) {
        fprintf(stderr, "The device %s has no windows\n", profile->name);
        return 1;
    }
    if (measuring && profile->format != BH_SIM_MONO1) measure(opened_ms);
    if (capture != NULL && !bh_sim_capture(capture)) {
        fprintf(stderr, "Could not write %s\n", capture);
        return 1;
    }
    if (capture != NULL || measuring) return 0;
#ifdef BH_SIM_WINDOW
    return bh_sim_window(profile, scenario);
#else
    fprintf(stderr, "This build has no window, because SDL2 was missing. Use --capture FILE.\n");
    return 1;
#endif
}
