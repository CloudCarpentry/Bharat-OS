/* SPDX-License-Identifier: MIT */
#include "terminal_commands.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "shell_auth.h"
#include "shell_dispatch.h"
#include "shell_parser.h"
#include "shell_session.h"

/* Every other command of the system shell needs a service that does not exist yet, and says so. */
static const char help[] =
    "cpuinfo       processors and their load\n"
    "meminfo       memory of the system\n"
    "ps            programs that run\n"
    "device list   devices that were found\n"
    "uptime        time since the start\n"
    "version       version of this shell\n"
    "echo <text>   writes the text\n"
    "clear         empties this window\n";

static shell_session_t g_session;
static const bh_system_info_view_t *g_system;
static uint64_t g_uptime_ms;

typedef struct {
  char *at;
  size_t left;
} writer_t;

__attribute__((format(printf, 2, 3))) static void put(writer_t *writer, const char *format, ...) {
  va_list arguments;
  int length;

  va_start(arguments, format);
  length = vsnprintf(writer->at, writer->left, format, arguments);
  va_end(arguments);
  if (length > 0) {
    const size_t used = (size_t)length < writer->left ? (size_t)length : writer->left - 1U;

    writer->at += used;
    writer->left -= used;
  }
}

static int uptime(uint64_t *uptime_ms) {
  *uptime_ms = g_uptime_ms;
  return 0;
}

static int diagnostic(const bh_shell_diag_request_v1_t *request, char *out, size_t size) {
  writer_t writer = {out, size};

  out[0] = '\0';
  if (!g_system->known) {
    return -1;
  }
  switch (request->query) {
  case BH_SHELL_DIAG_CPU_INFO:
    put(&writer, "processors  %u\n", (unsigned)g_system->cpus);
    if (g_system->load_known) {
      put(&writer, "load        %u %%\n", (unsigned)g_system->load_percent);
    }
    return 0;
  case BH_SHELL_DIAG_MEMORY_INFO:
    put(&writer, "total  %8u KB\nused   %8u KB\nfree   %8u KB\n",
        (unsigned)g_system->memory_total_kib, (unsigned)g_system->memory_used_kib,
        (unsigned)(g_system->memory_total_kib - g_system->memory_used_kib));
    return 0;
  case BH_SHELL_DIAG_PROCESS_LIST:
    for (uint32_t i = 0; i < g_system->program_count; ++i) {
      put(&writer, "%-20.20s %6u KB\n", g_system->programs[i].name,
          (unsigned)g_system->programs[i].memory_kib);
    }
    return 0;
  case BH_SHELL_DIAG_DEVICE_LIST:
    for (uint32_t i = 0; i < g_system->device_count; ++i) {
      put(&writer, "%04x:%04x  %s\n", g_system->devices[i].vendor, g_system->devices[i].device,
          g_system->devices[i].kind);
    }
    return 0;
  default:
    return -1;
  }
}

void terminal_commands_init(void) {
  shell_session_init(&g_session, SHELL_MODE_PROD, SHELL_CAP_NONE);
}

void terminal_run(const char *line, const bh_system_info_view_t *system, uint64_t uptime_ms,
                  char out[TERMINAL_ANSWER_SIZE]) {
  static const shell_backend_api_t backend = {.get_uptime_ms = uptime, .diag_query = diagnostic};
  static char words[SHELL_MAX_INPUT_LEN]; /* the parser cuts it into pieces */
  writer_t writer = {out, TERMINAL_ANSWER_SIZE};
  shell_argv_t arguments = {0};
  shell_response_t response;

  g_system = system;
  g_uptime_ms = uptime_ms;
  out[0] = '\0';
  if (strlen(line) >= sizeof(words)) {
    put(&writer, "The line is too long.\n");
    return;
  }
  memcpy(words, line, strlen(line) + 1U);
  if (shell_parse_line(words, &arguments) != SHELL_RC_OK) {
    put(&writer, "The line has too many words, or characters that are not text.\n");
    return;
  }
  if (arguments.count == 0U) {
    return;
  }
  if (strcmp(arguments.tokens[0], "help") == 0) {
    put(&writer, "%s", help);
    return;
  }
  response = shell_dispatch(&g_session, &backend, &arguments);
  if (response.code == SHELL_RC_OK) {
    const char *text = response.payload != NULL ? response.payload : "";
    const size_t length = strlen(text);

    put(&writer, "%s%s", text, length != 0U && text[length - 1U] == '\n' ? "" : "\n");
  } else if (response.code == SHELL_RC_UNKNOWN_COMMAND) {
    put(&writer, "Unknown command. Type help for the list.\n");
  } else if (response.code == SHELL_RC_AUTH_LOCKED) {
    put(&writer, "Locked after three commands that are not allowed. Open a new terminal.\n");
  } else if (response.code == SHELL_RC_BACKEND_UNAVAILABLE) {
    put(&writer, "Not available: no service answers this yet.\n");
  } else {
    put(&writer, "%s\n", response.message != NULL ? response.message : "The command failed.");
  }
}
