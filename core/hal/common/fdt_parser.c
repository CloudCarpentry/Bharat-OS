#include "hal/fdt_parser.h"
#include "hal/hal.h"
#include "hal/hal_irq.h"
#include "hal/hal_boot.h"
#include "boot/boot_info.h"
#include "bharat/display/boot_video.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FDT_BEGIN_NODE 0x00000001
#define FDT_END_NODE 0x00000002
#define FDT_PROP 0x00000003
#define FDT_NOP 0x00000004
#define FDT_END 0x00000009

static inline uint32_t fdt32_to_cpu(uint32_t val) {
  return ((val >> 24) & 0xff) | ((val >> 8) & 0xff00) | ((val & 0xff00) << 8) |
         ((val & 0xff) << 24);
}

static int str_eq(const char *a, const char *b) {
  if (!a || !b)
    return 0;
  while (*a != '\0' && *b != '\0') {
    if (*a != *b)
      return 0;
    a++;
    b++;
  }
  return (*a == '\0' && *b == '\0') ? 1 : 0;
}

static int str_starts_with(const char *str, const char *prefix) {
  if (!str || !prefix)
    return 0;
  while (*prefix) {
    if (*str != *prefix)
      return 0;
    str++;
    prefix++;
  }
  return 1;
}

static void* hal_memset(void* s, int c, size_t n) {
    unsigned char* p = (unsigned char*)s;
    while (n--) *p++ = (unsigned char)c;
    return s;
}

static int fdt_bounded_strnlen(const char *s, size_t max_len, size_t *out_len) {
    if (!s || !out_len) {
        return -1;
    }

    for (size_t i = 0; i < max_len; ++i) {
        if (s[i] == '\0') {
            *out_len = i;
            return 0;
        }
    }

    return -1; // no NUL found within bounds
}

static const char *fdt_get_string(const struct fdt_header *fdt,
                                  uint32_t offset) {
  uint32_t strings_off = fdt32_to_cpu(fdt->off_dt_strings);
  uint32_t strings_size = fdt32_to_cpu(fdt->size_dt_strings);

  if (offset >= strings_size) {
      return NULL;
  }

  const char *str = (const char *)((uintptr_t)fdt + strings_off + offset);

  // Ensure the string is NUL-terminated within the strings block
  size_t max_len = strings_size - offset;
  size_t out_len = 0;
  if (fdt_bounded_strnlen(str, max_len, &out_len) != 0) {
      return NULL;
  }

  return str;
}

#define MAX_FDT_DEPTH 32

/*bool fdt_is_valid(const void* fdt_ptr) {
    if (!fdt_ptr) return false;
    const struct fdt_header* fdt = (const struct fdt_header*)fdt_ptr;
    return (fdt32_to_cpu(fdt->magic) == FDT_MAGIC);
}
*/

bool fdt_is_valid(const void *fdt_ptr) {
  if (!fdt_ptr)
    return false;
  const struct fdt_header *fdt = (const struct fdt_header *)fdt_ptr;
  uint32_t magic = fdt32_to_cpu(fdt->magic);
  return (magic == FDT_MAGIC);
}

// Old legacy function
int fdt_parse(const void *fdt_ptr, void *boot_info_ptr,
              fdt_devices_t *out_devices) {
  if (!fdt_is_valid(fdt_ptr) || !boot_info_ptr || !out_devices) {
    return -1;
  }

  boot_info_t *boot_info = (boot_info_t *)boot_info_ptr;
  const struct fdt_header *fdt = (const struct fdt_header *)fdt_ptr;

  // Clear outputs initially
  boot_info->mem_region_count = 0;

  out_devices->uart_base = 0;
  out_devices->gic_dist_base = 0;
  out_devices->gic_redist_base = 0;
  out_devices->plic_base = 0;
  out_devices->clint_base = 0;

  uint32_t off_dt_struct = fdt32_to_cpu(fdt->off_dt_struct);
  const uint32_t *p = (const uint32_t *)((uintptr_t)fdt + off_dt_struct);
  const uint32_t *end = (const uint32_t *)((uintptr_t)p + fdt32_to_cpu(fdt->size_dt_struct));

  int depth = 0;
  const char *current_node_name = NULL;

  int address_cells[MAX_FDT_DEPTH] = {2};
  int size_cells[MAX_FDT_DEPTH] = {2};

  int is_memory = 0;
  int is_cpu = 0;
  int is_uart = 0;
  int is_plic = 0;
  int is_clint = 0;
  int is_gic = 0;

  const void *reg_data = NULL;
  uint32_t reg_len = 0;

  while (p < end) {
    size_t remaining_for_tag = (size_t)((const uint8_t *)end - (const uint8_t *)p);
    if (remaining_for_tag < 4) {
      return -1;
    }

    uint32_t tag = fdt32_to_cpu(*p++);
    if (tag == FDT_BEGIN_NODE) {
      current_node_name = (const char *)p;

      size_t remaining = (size_t)((const uint8_t *)end - (const uint8_t *)p);
      size_t name_len = 0;
      if (fdt_bounded_strnlen(current_node_name, remaining, &name_len) != 0) {
        return -1;
      }

      // Include terminating NUL, then align to 4 bytes
      size_t consumed = (name_len + 1U + 3U) & ~3U;
      if (consumed > remaining) {
        return -1;
      }
      p = (const uint32_t *)((const uint8_t *)p + consumed);

      if (depth < MAX_FDT_DEPTH - 1) {
        address_cells[depth + 1] = address_cells[depth];
        size_cells[depth + 1] = size_cells[depth];
        depth++;
      }

      is_memory = str_starts_with(current_node_name, "memory@");
      is_cpu = str_starts_with(current_node_name, "cpu@");
      is_uart = 0;
      is_plic = 0;
      is_clint = 0;
      is_gic = 0;
      reg_data = NULL;
      reg_len = 0;

    } else if (tag == FDT_END_NODE) {
      if (reg_data != NULL) {
        int ac = (depth > 1) ? address_cells[depth - 1] : 2;
        int sc = (depth > 1) ? size_cells[depth - 1] : 2;

        if (reg_len >= (uint32_t)((ac + sc) * 4)) {
          uint64_t base = 0;
          uint64_t size = 0;

          const uint32_t *cell = (const uint32_t *)reg_data;

          if (ac == 2) {
            base =
                ((uint64_t)fdt32_to_cpu(cell[0]) << 32) | fdt32_to_cpu(cell[1]);
            cell += 2;
          } else if (ac == 1) {
            base = fdt32_to_cpu(cell[0]);
            cell += 1;
          }

          if (sc == 2) {
            size =
                ((uint64_t)fdt32_to_cpu(cell[0]) << 32) | fdt32_to_cpu(cell[1]);
            cell += 2;
          } else if (sc == 1) {
            size = fdt32_to_cpu(cell[0]);
            cell += 1;
          }

          if (is_memory &&
              boot_info->mem_region_count < BHARAT_BOOT_MAX_MEM_REGIONS) {
            boot_info->mem_regions[boot_info->mem_region_count].phys_start = base;
            boot_info->mem_regions[boot_info->mem_region_count].size = size;
            boot_info->mem_regions[boot_info->mem_region_count].type =
                BOOT_MEM_USABLE;
            boot_info->mem_region_count++;
          } else if (is_cpu) {
            // Hart IDs / topology handled in riscv_fdt_parse_common
            boot_info->boot_cpu_id = base;
          } else if (is_uart && out_devices->uart_base == 0) {
            out_devices->uart_base = base;
            out_devices->uart_size = size;
          } else if (is_plic && out_devices->plic_base == 0) {
            out_devices->plic_base = base;
            out_devices->plic_size = size;
          } else if (is_clint && out_devices->clint_base == 0) {
            out_devices->clint_base = base;
            out_devices->clint_size = size;
          } else if (is_gic && out_devices->gic_dist_base == 0) {
            out_devices->gic_dist_base = base;
            out_devices->gic_dist_size = size;

            // Parse redistributor if present (second reg tuple)
            if (reg_len >= (uint32_t)((ac + sc) * 8)) {
              if (ac == 2) {
                out_devices->gic_redist_base =
                    ((uint64_t)fdt32_to_cpu(cell[0]) << 32) |
                    fdt32_to_cpu(cell[1]);
                cell += 2;
              } else if (ac == 1) {
                out_devices->gic_redist_base = fdt32_to_cpu(cell[0]);
                cell += 1;
              }
            }
          }
        }
      }

      depth--;
      if (depth <= 0)
        break;
    } else if (tag == FDT_PROP) {
      size_t remaining_for_prop = (size_t)((const uint8_t *)end - (const uint8_t *)p);
      if (remaining_for_prop < 8) {
        return -1;
      }

      uint32_t len = fdt32_to_cpu(*p++);
      uint32_t nameoff = fdt32_to_cpu(*p++);
      const char *prop_name = fdt_get_string(fdt, nameoff);
      if (!prop_name) {
          return -1;
      }
      const void *prop_data = p;

      size_t consumed = (len + 3U) & ~3U;
      size_t remaining = (size_t)((const uint8_t *)end - (const uint8_t *)p);
      if (consumed > remaining) {
        return -1;
      }

      p = (const uint32_t *)((const uint8_t *)p + consumed);

      if (str_eq(prop_name, "device_type") &&
          str_eq((const char *)prop_data, "memory")) {
        is_memory = 1;
      } else if (str_eq(prop_name, "device_type") &&
                 str_eq((const char *)prop_data, "cpu")) {
        is_cpu = 1;
      } else if (str_eq(prop_name, "compatible")) {
        const char *comp = (const char *)prop_data;
        size_t c_len = 0;
        while (c_len < len) {
          size_t str_len = 0;
          if (fdt_bounded_strnlen(comp + c_len, len - c_len, &str_len) != 0) {
            break; // Truncated or malformed compatible string
          }

          if (str_eq(comp + c_len, "ns16550a") ||
              str_eq(comp + c_len, "arm,pl011") ||
              str_eq(comp + c_len, "brcm,bcm2835-aux-uart")) {
            is_uart = 1;
          } else if (str_eq(comp + c_len, "riscv,plic0") ||
                     str_eq(comp + c_len, "sifive,plic-1.0.0")) {
            is_plic = 1;
          } else if (str_eq(comp + c_len, "riscv,clint0") ||
                     str_eq(comp + c_len, "sifive,clint0")) {
            is_clint = 1;
          } else if (str_eq(comp + c_len, "arm,gic-v3") ||
                     str_eq(comp + c_len, "arm,cortex-a15-gic")) {
            is_gic = 1;
          }
          c_len += str_len + 1;
        }
      } else if (str_eq(prop_name, "#address-cells")) {
        if (depth < MAX_FDT_DEPTH) {
          address_cells[depth] = fdt32_to_cpu(*(const uint32_t *)prop_data);
        }
      } else if (str_eq(prop_name, "#size-cells")) {
        if (depth < MAX_FDT_DEPTH) {
          size_cells[depth] = fdt32_to_cpu(*(const uint32_t *)prop_data);
        }
      } else if (str_eq(prop_name, "reg")) {
        reg_data = prop_data;
        reg_len = len;

      } else if (str_eq(prop_name, "clock-frequency") && is_cpu) {
        // Ignore for now
      } else if (str_eq(prop_name, "timebase-frequency")) {
        if (len == 4) {
            out_devices->clock_freq = fdt32_to_cpu(*(const uint32_t *)prop_data);
        }
      }

    } else if (tag == FDT_NOP) {
      continue;
    } else if (tag == FDT_END) {
      break;
    }
  }

  return 0;
}

/* ARM has no such lists, and a kernel in machine mode uses the comparator of that mode */
#if !defined(__arm__) && !defined(__aarch64__) && !defined(BHARAT_RISCV_PRIV_MODE_M)
#define FDT_READS_EXTENSIONS 1

/* In a list like "rv64imac_zba_sstc" or one of strings: "zba", "sstc" */
static bool fdt_names_extension(const char *list, uint32_t len, const char *name) {
    uint32_t at = 0;
    while (at < len) {
        uint32_t same = 0;
        while (at + same < len && name[same] != '\0' && list[at + same] == name[same]) ++same;
        const uint32_t end = at + same;
        if (name[same] == '\0' && (end == len || list[end] == '\0' || list[end] == '_')) return true;
        while (at < len && list[at] != '\0' && list[at] != '_') ++at;
        ++at;
    }
    return false;
}
#endif

typedef struct {
    int is_memory;
    int is_cpu;
    int is_plic;
    int is_gic;
    int is_gicv3;
    int is_fb;
    int is_pci;
    int is_psci;
    const void *reg_data;
    uint32_t reg_len;
    const void *ranges_data;
    uint32_t ranges_len;
    const void *irq_map;
    uint32_t irq_map_len;
    uint32_t phandle;
    uint32_t irq_cells;
    uint32_t ac;
    uint32_t sc;
    uint32_t own_ac; /* 0 if the node does not say it */
    /* simple-framebuffer specific properties */
    uint32_t fb_width;
    uint32_t fb_height;
    uint32_t fb_stride;
} fdt_node_state_t;

typedef struct {
    uint32_t phandle;
    uint32_t address_cells;
    uint32_t irq_cells;
} fdt_irq_ctrl_t;

/* 0: not an interrupt that a PCI device can have here */
static uint32_t fdt_irq_number(const uint32_t *cells, uint32_t count) {
    if (count == 1U) return HAL_PLIC_IRQ_BASE + fdt32_to_cpu(cells[0]);
    if (count == 3U && fdt32_to_cpu(cells[0]) == 0U) return 32U + fdt32_to_cpu(cells[1]); /* GIC */
    return 0U;
}

/* Each entry of "interrupt-map" has the address of a device (3 cells) and its pin, and then the
 * controller, an address there, and the interrupt. The lines are usually shared so that they
 * depend on (slot + pin) % 4 only. Of a machine that does it differently none is known. */
static void fdt_read_pin_irqs(const uint32_t *cells, uint32_t count, const fdt_irq_ctrl_t *ctrls,
                              uint32_t ctrl_count, uint32_t out[4]) {
    uint32_t at = 0;
    while (at + 5U <= count) {
        const uint32_t slot = (fdt32_to_cpu(cells[at]) >> 11) & 31U;
        const uint32_t pin = fdt32_to_cpu(cells[at + 3U]);
        const fdt_irq_ctrl_t *ctrl = NULL;
        for (uint32_t i = 0; i < ctrl_count; i++) {
            if (ctrls[i].phandle == fdt32_to_cpu(cells[at + 4U])) ctrl = &ctrls[i];
        }
        if (!ctrl || pin == 0U || pin > 4U || ctrl->address_cells > 2U || ctrl->irq_cells > 3U) break;
        at += 5U + ctrl->address_cells;
        if (at + ctrl->irq_cells > count) break;
        const uint32_t irq = fdt_irq_number(&cells[at], ctrl->irq_cells);
        at += ctrl->irq_cells;
        uint32_t *line = &out[(slot + pin - 1U) % 4U];
        if (irq == 0U || (*line != 0U && *line != irq)) break;
        *line = irq;
        if (at == count) return;
    }
    hal_memset(out, 0, 4U * sizeof(out[0]));
}

// New unified function to parse FDT and fill out discovery structs
int fdt_parse_discovery(const void *fdt_ptr, system_discovery_t *discovery) {
  if (!fdt_is_valid(fdt_ptr) || !discovery) {
    return -1;
  }
  if (discovery->fdt_parsed) {
    return 0;
  }

  const struct fdt_header *fdt = (const struct fdt_header *)fdt_ptr;
  uint32_t off_dt_struct = fdt32_to_cpu(fdt->off_dt_struct);
  const uint32_t *p = (const uint32_t *)((uintptr_t)fdt + off_dt_struct);
  const uint32_t *end = (const uint32_t *)((uintptr_t)p + fdt32_to_cpu(fdt->size_dt_struct));

  fdt_irq_ctrl_t irq_ctrls[BHARAT_MAX_IRQ_CONTROLLERS];
  uint32_t irq_ctrl_count = 0;
  /* The controllers can come after the hosts that use them */
  const uint32_t *pci_irq_maps[BHARAT_MAX_PCI_HOSTS];
  uint32_t pci_irq_map_cells[BHARAT_MAX_PCI_HOSTS];
  uint32_t first_pci_host = discovery->pci_host_count;

  int depth = 0;
  fdt_node_state_t stack[MAX_FDT_DEPTH];
  hal_memset(stack, 0, sizeof(stack));

  // Initialize root state
  stack[0].ac = 2;
  stack[0].sc = 2;

  while (p < end) {
    size_t remaining_for_tag = (size_t)((const uint8_t *)end - (const uint8_t *)p);
    if (remaining_for_tag < 4) {
      return -1;
    }

    uint32_t tag = fdt32_to_cpu(*p++);
    if (tag == FDT_BEGIN_NODE) {
      const char *node_name = (const char *)p;

      size_t remaining = (size_t)((const uint8_t *)end - (const uint8_t *)p);
      size_t name_len = 0;
      if (fdt_bounded_strnlen(node_name, remaining, &name_len) != 0) {
        return -1;
      }

      size_t consumed = (name_len + 1U + 3U) & ~3U;
      if (consumed > remaining) {
        return -1;
      }
      p = (const uint32_t *)((const uint8_t *)p + consumed);

      depth++;
      if (depth >= MAX_FDT_DEPTH) return -1;

      hal_memset(&stack[depth], 0, sizeof(fdt_node_state_t));
      stack[depth].ac = stack[depth-1].ac;
      stack[depth].sc = stack[depth-1].sc;

      if (str_starts_with(node_name, "memory@") || str_eq(node_name, "memory"))
          stack[depth].is_memory = 1;
      if (str_starts_with(node_name, "cpu@") || str_eq(node_name, "cpu"))
          stack[depth].is_cpu = 1;
      if (str_starts_with(node_name, "framebuffer@") || str_eq(node_name, "framebuffer"))
          stack[depth].is_fb = 1;
      if (str_eq(node_name, "psci"))
          stack[depth].is_psci = 1;

    } else if (tag == FDT_END_NODE) {
      fdt_node_state_t *s = &stack[depth];
      if ((s->is_gic || s->is_plic) && irq_ctrl_count < BHARAT_MAX_IRQ_CONTROLLERS) {
        irq_ctrls[irq_ctrl_count++] = (fdt_irq_ctrl_t){
            .phandle = s->phandle, .address_cells = s->own_ac, .irq_cells = s->irq_cells};
      }
      if (s->reg_data != NULL) {
        const uint32_t *cell = (const uint32_t *)s->reg_data;
        uint64_t base = 0;
        uint64_t size = 0;
        uint32_t ac = stack[depth-1].ac;
        uint32_t sc = stack[depth-1].sc;

        if (ac == 2) {
          base = ((uint64_t)fdt32_to_cpu(cell[0]) << 32) | fdt32_to_cpu(cell[1]);
          cell += 2;
        } else {
          base = fdt32_to_cpu(cell[0]);
          cell += 1;
        }

        if (sc == 2) {
          size = ((uint64_t)fdt32_to_cpu(cell[0]) << 32) | fdt32_to_cpu(cell[1]);
          cell += 2;
        } else if (sc == 1) {
          size = fdt32_to_cpu(cell[0]);
          cell += 1;
        }

        if (s->is_memory && discovery->topology.mem_region_count < BHARAT_MAX_MEM_REGIONS) {
          discovery->topology.mem_regions[discovery->topology.mem_region_count].base = base;
          discovery->topology.mem_regions[discovery->topology.mem_region_count].size = size;
          discovery->topology.mem_regions[discovery->topology.mem_region_count].type = 1;
          discovery->topology.mem_region_count++;
        } else if (s->is_cpu && discovery->topology.cpu_count < BHARAT_MAX_FIRMWARE_CPUS) {
          uint32_t cid = discovery->topology.cpu_count;
          discovery->topology.cpus[cid].cpu_id = cid;
          discovery->topology.cpus[cid].hw_id = base;
          discovery->topology.cpus[cid].node_id = 0;
          discovery->topology.cpus[cid].is_bsp = (cid == 0);
          discovery->topology.cpu_count++;
        } else if (s->is_gic && discovery->irq_ctrl_count < BHARAT_MAX_IRQ_CONTROLLERS) {
          discovery->irq_ctrls[discovery->irq_ctrl_count].type =
              s->is_gicv3 ? IRQ_CTRL_GICV3 : IRQ_CTRL_GICV2;
          discovery->irq_ctrls[discovery->irq_ctrl_count].base = base;
          discovery->irq_ctrls[discovery->irq_ctrl_count].size = size;
          // Redistributor check
          if (s->reg_len >= (ac + sc) * 8) {
              if (ac == 2) {
                  discovery->irq_ctrls[discovery->irq_ctrl_count].aux_base = 
                      ((uint64_t)fdt32_to_cpu(cell[0]) << 32) | fdt32_to_cpu(cell[1]);
              } else {
                  discovery->irq_ctrls[discovery->irq_ctrl_count].aux_base = fdt32_to_cpu(cell[0]);
              }
          }
          discovery->irq_ctrl_count++;
        } else if (s->is_plic && discovery->irq_ctrl_count < BHARAT_MAX_IRQ_CONTROLLERS) {
          discovery->irq_ctrls[discovery->irq_ctrl_count].type = IRQ_CTRL_PLIC;
          discovery->irq_ctrls[discovery->irq_ctrl_count].base = base;
          discovery->irq_ctrls[discovery->irq_ctrl_count].size = size;
          discovery->irq_ctrl_count++;
        } else if (s->is_pci && discovery->pci_host_count < BHARAT_MAX_PCI_HOSTS) {
          discovery->pci_hosts[discovery->pci_host_count].ecam_base = base;
          discovery->pci_hosts[discovery->pci_host_count].ecam_size = size;
          discovery->pci_hosts[discovery->pci_host_count].mmio32_pci_base = 0;
          discovery->pci_hosts[discovery->pci_host_count].mmio32_base = 0;
          discovery->pci_hosts[discovery->pci_host_count].mmio32_size = 0;
          discovery->pci_hosts[discovery->pci_host_count].mmio64_pci_base = 0;
          discovery->pci_hosts[discovery->pci_host_count].mmio64_base = 0;
          discovery->pci_hosts[discovery->pci_host_count].mmio64_size = 0;

          if (s->ranges_data && s->ranges_len > 0) {
              const uint32_t *r_cell = (const uint32_t *)s->ranges_data;
              uint32_t r_len_cells = s->ranges_len / 4;
              uint32_t p_ac = stack[depth-1].ac;
              uint32_t c_sc = s->sc;
              if (c_sc == 0) c_sc = 2; // Default to 2
              if (p_ac == 0) p_ac = 2; // Default to 2
              uint32_t entry_cells = 3 + p_ac + c_sc;

              for (uint32_t i = 0; i + entry_cells <= r_len_cells; i += entry_cells) {
                  uint32_t flags_word = fdt32_to_cpu(r_cell[i]);
                  uint32_t space_type = (flags_word >> 24) & 0x3;

                  /* PCI ranges always use three child address cells.  The
                   * first contains flags and the remaining two are the PCI
                   * bus address.  Keep it separate from the parent CPU
                   * address: on ARM virt these address spaces are offset. */
                  uint64_t pci_base = ((uint64_t)fdt32_to_cpu(r_cell[i + 1]) << 32) |
                                      fdt32_to_cpu(r_cell[i + 2]);

                  uint64_t parent_base = 0;
                  if (p_ac == 2) {
                      parent_base = ((uint64_t)fdt32_to_cpu(r_cell[i + 3]) << 32) | fdt32_to_cpu(r_cell[i + 4]);
                  } else {
                      parent_base = fdt32_to_cpu(r_cell[i + 3]);
                  }

                  uint64_t range_size = 0;
                  if (c_sc == 2) {
                      range_size = ((uint64_t)fdt32_to_cpu(r_cell[i + 3 + p_ac]) << 32) | fdt32_to_cpu(r_cell[i + 4 + p_ac]);
                  } else {
                      range_size = fdt32_to_cpu(r_cell[i + 3 + p_ac]);
                  }

                  if (space_type == 0x2) { // 32-bit MMIO
                      discovery->pci_hosts[discovery->pci_host_count].mmio32_pci_base = pci_base;
                      discovery->pci_hosts[discovery->pci_host_count].mmio32_base = parent_base;
                      discovery->pci_hosts[discovery->pci_host_count].mmio32_size = range_size;
                  } else if (space_type == 0x3) { // 64-bit MMIO
                      discovery->pci_hosts[discovery->pci_host_count].mmio64_pci_base = pci_base;
                      discovery->pci_hosts[discovery->pci_host_count].mmio64_base = parent_base;
                      discovery->pci_hosts[discovery->pci_host_count].mmio64_size = range_size;
                  }
              }
          }
          pci_irq_maps[discovery->pci_host_count] = (const uint32_t *)s->irq_map;
          pci_irq_map_cells[discovery->pci_host_count] = s->irq_map_len / 4U;
          discovery->pci_host_count++;
        } else if (s->is_fb) {
          discovery->boot_video.phys_addr    = base;
          discovery->boot_video.size         = size;
          /* width/height/stride gathered from properties below */
          discovery->boot_video.width        = s->fb_width;
          discovery->boot_video.height       = s->fb_height;
          discovery->boot_video.stride_bytes = s->fb_stride;
          discovery->boot_video.format       = PIXEL_FORMAT_XRGB8888;
          /* Mark valid only if we have non-zero geometry */
          discovery->boot_video.valid = (s->fb_width > 0 && s->fb_height > 0 &&
                                         s->fb_stride > 0 && base != 0);
          if (!discovery->boot_video.valid) {
            /* Fallback: derive stride from width assuming 32bpp */
            if (s->fb_width > 0 && s->fb_height > 0 && s->fb_stride == 0) {
                discovery->boot_video.stride_bytes = s->fb_width * 4;
                discovery->boot_video.size = (size > 0) ? size :
                    (uint64_t)s->fb_height * s->fb_width * 4;
                discovery->boot_video.valid = true;
            }
          }
        }
      }
      depth--;
      if (depth < 0) break;
    } else if (tag == FDT_PROP) {
      size_t remaining_for_prop = (size_t)((const uint8_t *)end - (const uint8_t *)p);
      if (remaining_for_prop < 8) {
        return -1;
      }

      uint32_t len = fdt32_to_cpu(*p++);
      uint32_t nameoff = fdt32_to_cpu(*p++);
      const char *prop_name = fdt_get_string(fdt, nameoff);
      if (!prop_name) {
          return -1;
      }
      const void *prop_data = p;

      size_t consumed = (len + 3U) & ~3U;
      size_t remaining = (size_t)((const uint8_t *)end - (const uint8_t *)p);
      if (consumed > remaining) {
        return -1;
      }

      p = (const uint32_t *)((const uint8_t *)p + consumed);

      if (str_eq(prop_name, "reg")) {
        stack[depth].reg_data = prop_data;
        stack[depth].reg_len = len;
      } else if (str_eq(prop_name, "ranges")) {
        stack[depth].ranges_data = prop_data;
        stack[depth].ranges_len = len;
      } else if (str_eq(prop_name, "interrupt-map")) {
        stack[depth].irq_map = prop_data;
        stack[depth].irq_map_len = len;
      } else if (str_eq(prop_name, "phandle") && len == 4U) {
        stack[depth].phandle = fdt32_to_cpu(*(const uint32_t *)prop_data);
      } else if (str_eq(prop_name, "#interrupt-cells") && len == 4U) {
        stack[depth].irq_cells = fdt32_to_cpu(*(const uint32_t *)prop_data);
      } else if (str_eq(prop_name, "method")) {
        if (str_eq((const char *)prop_data, "smc")) {
            discovery->psci_method = 1;
        } else if (str_eq((const char *)prop_data, "hvc")) {
            discovery->psci_method = 2;
        }
      } else if (str_eq(prop_name, "#address-cells")) {
        stack[depth].ac = fdt32_to_cpu(*(const uint32_t *)prop_data);
        stack[depth].own_ac = stack[depth].ac;
      } else if (str_eq(prop_name, "#size-cells")) {
        stack[depth].sc = fdt32_to_cpu(*(const uint32_t *)prop_data);
      } else if (str_eq(prop_name, "width")) {
        if (len >= 4)
            stack[depth].fb_width = fdt32_to_cpu(*(const uint32_t *)prop_data);
      } else if (str_eq(prop_name, "height")) {
        if (len >= 4)
            stack[depth].fb_height = fdt32_to_cpu(*(const uint32_t *)prop_data);
      } else if (str_eq(prop_name, "stride")) {
        if (len >= 4)
            stack[depth].fb_stride = fdt32_to_cpu(*(const uint32_t *)prop_data);
      } else if (str_eq(prop_name, "format")) {
        /* e.g. "a8r8g8b8" — we just accept any, default to XRGB8888 */
        (void)prop_data;
#if defined(FDT_READS_EXTENSIONS)
      } else if (str_eq(prop_name, "riscv,isa") || str_eq(prop_name, "riscv,isa-extensions")) {
        if (!fdt_names_extension((const char *)prop_data, len, "sstc")) {
            discovery->riscv_sstc = RISCV_SSTC_NOT_ALL;
        } else if (discovery->riscv_sstc == RISCV_SSTC_UNKNOWN) {
            discovery->riscv_sstc = RISCV_SSTC_ALL;
        }
#endif
      } else if (str_eq(prop_name, "timebase-frequency")) {
        if (len == 4) {
            discovery->timers[0].type = TIMER_RISCV_SBI;
            discovery->timers[0].frequency = fdt32_to_cpu(*(const uint32_t *)prop_data);
            if (discovery->timer_count == 0) {
                discovery->timer_count = 1;
            }
        }
      } else if (str_eq(prop_name, "compatible")) {
        const char *comp = (const char *)prop_data;
        size_t c_len = 0;
        while (c_len < len) {
          size_t str_len = 0;
          if (fdt_bounded_strnlen(comp + c_len, len - c_len, &str_len) != 0) {
            break; // Truncated or malformed compatible string
          }

          if (str_eq(comp + c_len, "arm,gic-v3") || str_eq(comp + c_len, "arm,cortex-a15-gic") ||
              str_eq(comp + c_len, "arm,gic-400") || str_eq(comp + c_len, "arm,gic-v2")) {
            stack[depth].is_gic = 1;
            if (str_eq(comp + c_len, "arm,gic-v3")) {
              stack[depth].is_gicv3 = 1;
            }
          } else if (str_eq(comp + c_len, "riscv,plic0")) {
            stack[depth].is_plic = 1;
          } else if (str_eq(comp + c_len, "simple-framebuffer")) {
            stack[depth].is_fb = 1;
          } else if (str_eq(comp + c_len, "pci-host-ecam-generic") || str_eq(comp + c_len, "pci-host-cam-generic")) {
            stack[depth].is_pci = 1;
          } else if (str_eq(comp + c_len, "arm,psci") || str_eq(comp + c_len, "arm,psci-0.2") ||
                     str_eq(comp + c_len, "arm,psci-1.0")) {
            stack[depth].is_psci = 1;
          }
          c_len += str_len + 1;
        }
      }
    } else if (tag == FDT_END) {
      break;
    }
  }
  for (uint32_t i = first_pci_host; i < discovery->pci_host_count; i++) {
    hal_memset(discovery->pci_hosts[i].pin_irq, 0, sizeof(discovery->pci_hosts[i].pin_irq));
    if (pci_irq_maps[i]) {
      fdt_read_pin_irqs(pci_irq_maps[i], pci_irq_map_cells[i], irq_ctrls, irq_ctrl_count,
                        discovery->pci_hosts[i].pin_irq);
    }
  }
  discovery->fdt_parsed = true;
  return 0;
}
