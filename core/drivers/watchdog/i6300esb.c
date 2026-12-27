/* Watchdog of the Intel 6300ESB I/O Controller Hub: a PCI device with two timers. When the
 * first one ends the second one starts, and when that ends the device resets the machine. */
#include "device/watchdog.h"
#include "device/device_mmio.h"
#include "device/pci.h"
#include "hal/hal.h"
#include <bharat/uapi/bootstrap/service_launch.h>
#include <stddef.h>

#define VENDOR_INTEL 0x8086U
#define DEVICE_6300ESB_WATCHDOG 0x25ABU

/* PCI configuration space */
#define CONFIG 0x60U
#define CONFIG_NO_INTERRUPT 0x03U /* with the other bits 0: 1 kHz clock, reset at the end */
#define LOCK 0x68U
#define LOCK_LOCKED 0x01U /* until the next reset, the device cannot be stopped */
#define LOCK_ENABLED 0x02U

/* Registers */
#define TIMER1 0x00U
#define TIMER2 0x04U
#define RELOAD 0x0CU
#define RELOAD_TIMERS (1U << 8)
#define RELOAD_TIMED_OUT (1U << 9) /* it reset the machine. Writing 1 clears it. */
#define REGISTERS_LENGTH 0x10U

/* The clock is the 33 MHz PCI clock divided by 2^15 */
#define PCI_CLOCK_KHZ 33000U
#define CLOCK_SHIFT 15U
#define TIMER_MAX 0xFFFFFU
#define MIN_TIMEOUT_MS 100U
#define MAX_TIMEOUT_MS 2000000U

static pci_device_t g_pci; /* a copy: the list of devices is built anew by each search */
static volatile uint8_t *g_registers;

/* Lets the next write to a register through */
static void unlock(void) {
    *(volatile uint16_t *)(g_registers + RELOAD) = 0x80U;
    *(volatile uint16_t *)(g_registers + RELOAD) = 0x86U;
}

static void write_timer(uint32_t offset, uint32_t value) {
    unlock();
    *(volatile uint32_t *)(g_registers + offset) = value;
}

static void write_reload(uint16_t value) {
    unlock();
    *(volatile uint16_t *)(g_registers + RELOAD) = value;
}

static void kick(void) { write_reload(RELOAD_TIMERS); }

static kstatus_t start(uint32_t timeout_ms) {
    /* Each of the two timers takes half of the time */
    const uint64_t length = 2ULL << CLOCK_SHIFT;
    const uint64_t ticks = ((uint64_t)timeout_ms * PCI_CLOCK_KHZ + length - 1U) / length;
    if (ticks == 0U || ticks > TIMER_MAX) return K_ERR_INVALID_ARG;
    pci_config_write16(&g_pci, CONFIG, CONFIG_NO_INTERRUPT);
    write_timer(TIMER1, (uint32_t)ticks);
    write_timer(TIMER2, (uint32_t)ticks);
    kick();
    pci_config_write8(&g_pci, LOCK, LOCK_ENABLED | LOCK_LOCKED);
    const uint8_t state = pci_config_read8(&g_pci, LOCK);
    return (state & (LOCK_ENABLED | LOCK_LOCKED)) == (LOCK_ENABLED | LOCK_LOCKED) ? K_OK : K_ERR_BAD_STATE;
}

static bool map_registers(pci_device_t *device) {
    uint64_t physical;
    void *registers = NULL;
    if (pci_assign_bars(device) != 0 || !pci_bar_address(device, 0U, &physical) ||
        device->bar_size[0] < REGISTERS_LENGTH || pci_enable_device(device) != 0 ||
        bh_device_mmio_map(physical, REGISTERS_LENGTH, 0U, &registers) != 0) return false;
    g_registers = registers;
    return true;
}

bool bh_i6300esb_find(bh_watchdog_device_t *out) {
    if (!pci_map_config_space() || pci_enumerate() < 0) return false;
    pci_device_t *device = pci_get_device_list();
    while (device != NULL && (device->vendor_id != VENDOR_INTEL ||
                              device->device_id != DEVICE_6300ESB_WATCHDOG)) device = device->next;
    if (device == NULL) return false;
    if (!map_registers(device)) {
        hal_serial_write("  [WATCHDOG] The Intel 6300ESB cannot be used.\n");
        return false;
    }
    g_pci = *device;
    const bool timed_out =
        (*(volatile uint16_t *)(g_registers + RELOAD) & RELOAD_TIMED_OUT) != 0U;
    if (timed_out) write_reload(RELOAD_TIMED_OUT | RELOAD_TIMERS);
    *out = (bh_watchdog_device_t){
        .name = "Intel 6300ESB",
        .kind = BH_WATCHDOG_KIND_HARDWARE,
        .reset_reason = timed_out ? BH_RESET_REASON_WATCHDOG : BH_RESET_REASON_NOT_WATCHDOG,
        .min_timeout_ms = MIN_TIMEOUT_MS,
        .max_timeout_ms = MAX_TIMEOUT_MS,
        .start = start,
        .kick = kick,
    };
    return true;
}
