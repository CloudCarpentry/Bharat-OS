/* SPDX-License-Identifier: MIT */
#undef NDEBUG
#include "terminal_commands.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static bh_system_info_view_t view;
static char answer[TERMINAL_ANSWER_SIZE];

static const char *run(const char *line) {
    memset(answer, 'x', sizeof(answer));
    terminal_run(line, &view, 1234, answer);
    assert(memchr(answer, '\0', sizeof(answer)) != NULL);
    return answer;
}

int main(void) {
    char line[400];

    terminal_commands_init();
    assert(strcmp(run(""), "") == 0 && strcmp(run("   "), "") == 0);
    assert(strcmp(run("uptime"), "uptime_ms=1234\n") == 0);
    assert(strcmp(run("echo  one   two"), "one two\n") == 0);
    assert(strstr(run("nonsense"), "Unknown command") != NULL);
    /* Before the first answer nothing is made up */
    assert(strstr(run("ps"), "Not available") != NULL);

    view = (bh_system_info_view_t){.known = true, .load_known = true, .cpus = 4, .load_percent = 25,
                                   .memory_total_kib = 1000, .memory_used_kib = 300, .program_count = 2,
                                   .device_count = 1, .devices = {{0x1AF4, 0x1050, "Display", false}}};
    strcpy(view.programs[0].name, "init");
    strcpy(view.programs[1].name, "terminal");
    view.programs[1].memory_kib = 900;
    assert(strcmp(run("cpuinfo"), "processors  4\nload        25 %\n") == 0);
    assert(strstr(run("meminfo"), "free        700 KB\n") != NULL);
    assert(strstr(run("ps"), "\nterminal                900 KB\n") != NULL);
    assert(strcmp(run("device list"), "1af4:1050  Display\n") == 0);

    /* Each command of the help works, but for clear, which the window does itself */
    static char help[TERMINAL_ANSWER_SIZE];
    strcpy(help, run("help"));
    for (char *at = help; *at != '\0'; at = strchr(at, '\n') + 1) {
        const size_t length = strcspn(at, "<") < 14U ? strcspn(at, "<") : 14U;
        snprintf(line, sizeof(line), "%.*s", (int)length, at);
        if (strncmp(line, "clear", 5) == 0) continue;
        run(line);
        assert(strstr(answer, "Unknown") == NULL && strstr(answer, "Not available") == NULL);
    }
    /* The other commands of the system shell say that nobody answers */
    assert(strstr(run("hwcap"), "Not available") != NULL);
    assert(strstr(run("svc list"), "Not available") != NULL);

    /* As many programs as there can be are cut, and not written over the end */
    view.program_count = BH_SYSTEM_INFO_PROGRAMS;
    for (uint32_t i = 0; i < BH_SYSTEM_INFO_PROGRAMS; ++i) {
        memset(view.programs[i].name, 'p', sizeof(view.programs[i].name) - 1U);
        view.programs[i].memory_kib = UINT32_MAX;
    }
    assert(strlen(run("ps")) < sizeof(answer));
    memset(line, 'a', sizeof(line) - 1U);
    line[sizeof(line) - 1U] = '\0';
    assert(strstr(run(line), "too long") != NULL);
    assert(strstr(run("a b c d e f g h i j k l m n o p q"), "too many") != NULL);
    assert(strstr(run("\x01"), "not text") != NULL);

    /* No right to change anything, and three attempts lock the terminal */
    assert(strstr(run("reboot"), "access denied") != NULL);
    assert(strstr(run("reboot"), "access denied") != NULL);
    assert(strstr(run("diag"), "access denied") != NULL);
    assert(strstr(run("uptime"), "Locked") != NULL);
    terminal_commands_init();
    assert(strcmp(run("uptime"), "uptime_ms=1234\n") == 0);
    return 0;
}
