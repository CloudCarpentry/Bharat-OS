#include "sensor_hub.h"
#include <conveyor_registers.h>
#include <machine_link.h>

/* The sensor hub of the static runtime: reads one speed sensor, checks what it says, and
 * sends it to one program, or tells it to whoever asks. Also says so when the sensor does not say
 * anything any more. */

#define READ_NS (BH_MACHINE_CYCLE_TICKS * 1000000ULL)

static bh_sensor_hub_t g_hub;
static uint32_t g_reader_cap;
static bh_sensor_sample_t g_latest = {.sensor = BH_MACHINE_ID_CONVEYOR, .type = BH_SENSOR_SPEED,
                                      .value_count = 1U, .flags = BH_SENSOR_SAMPLE_FAULT};

static void send_reading(uint32_t subscriber, const bh_sensor_reading_t *reading, void *context) {
    (void)subscriber;
    (void)context;
    g_latest = (bh_sensor_sample_t){.sensor = reading->sensor_id, .type = BH_SENSOR_SPEED,
        .timestamp_ns = reading->timestamp_ns, .value_count = 1U,
        .flags = reading->valid ? BH_SENSOR_SAMPLE_VALID : BH_SENSOR_SAMPLE_FAULT,
        .values = {reading->valid ? reading->value : 0.0f}};
    if (g_reader_cap != 0U) (void)ipc_endpoint_send(g_reader_cap, &g_latest, sizeof(g_latest), 0, 0, 0);
}

void _start(const bharat_user_startup_t *startup) {
    bh_machine_program_t self = bh_machine_begin(startup);
    const bh_sensor_caller_t me = {.caller_id = self.id,
        .rights = BH_SENSOR_RIGHT_REGISTER | BH_SENSOR_RIGHT_PUBLISH | BH_SENSOR_RIGHT_SUBSCRIBE |
                  BH_SENSOR_RIGHT_CONFIGURE};
    const bh_sensor_config_t speed = {.sample_rate_hz = 100U, .min_valid = -0.1f, .max_valid = 1.2f,
        .staleness_timeout_ns = BH_MACHINE_SAMPLE_AGE_NS, .check_bounds = true};
    /* The device counts in millionths */
    const bh_sensor_calibration_t to_m_s = {.scale = 0.000001f, .enabled = true};
    const uint32_t sensor = BH_MACHINE_ID_CONVEYOR;
    bh_sensor_hub_init(&g_hub);
    if (bh_sensor_hub_register(&g_hub, &me, sensor, "belt", BH_SENSOR_BACKEND_VIRTUAL,
                               BH_SENSOR_UNIT_MPS, &speed) != BH_SENSOR_OK ||
        bh_sensor_hub_set_calibration(&g_hub, &me, sensor, &to_m_s) != BH_SENSOR_OK ||
        bh_sensor_hub_subscribe(&g_hub, &me, sensor, send_reading, NULL) != BH_SENSOR_OK)
        bh_machine_stop(&self, 2);

    const bh_conveyor_sensor_t *device = NULL;
    uint64_t next_ns = 0;
    uint64_t last_time_ns = 0;
    for (;;) {
        bh_machine_message_t message;
        uint64_t sender = 0;
        uint32_t cap = 0;
        const uint32_t length = bh_machine_receive(&self, BH_MACHINE_CYCLE_TICKS, &message, &sender, &cap);
        if (bh_machine_is_link(&self, &message, length, sender)) {
            void *address = NULL;
            if (message.link.kind == BH_MACHINE_LINK_REGISTERS && device == NULL) {
                if (bh_shared_map(self.process_cap, cap, BH_MACHINE_REGISTERS_ADDRESS,
                                  BH_MACHINE_REGISTERS_LENGTH, BH_VM_PROT_READ, &address) != 0)
                    bh_machine_stop(&self, 3);
                device = address;
                cap = 0;
            } else if (message.link.kind == BH_MACHINE_LINK_SEND_TO && g_reader_cap == 0U) {
                g_reader_cap = cap;
                cap = 0;
            }
        }
        const bool asks = length == sizeof(message.link) && message.link.version == BH_MACHINE_LINK_VERSION &&
                          message.link.kind == BH_MACHINE_LINK_SAMPLE;
        if (cap != 0U && !asks) (void)ipc_endpoint_close(cap);

        const uint64_t now = bh_machine_now();
        if (device != NULL && now >= next_ns) {
            next_ns = now + READ_NS;
            bh_conveyor_sensor_t measured;
            /* A register that did not change is no new sample */
            if (bh_conveyor_copy(&device->sequence, device, &measured, sizeof(measured) / 4U) &&
                measured.time_ns != last_time_ns) {
                last_time_ns = measured.time_ns;
                /* The device can have measured after `now`, and nobody trusts a sample from the future */
                (void)bh_sensor_hub_publish(&g_hub, &me, sensor, (float)measured.speed_um_s,
                                            measured.time_ns, bh_machine_now(), NULL);
            }
            (void)bh_sensor_hub_check_silence(&g_hub, now);
        }
        if (cap != 0U && asks) {
            /* It waits for this already. If not, it gave up. */
            (void)ipc_endpoint_send(cap, &g_latest, sizeof(g_latest), 0, 0, 0);
            (void)ipc_endpoint_close(cap);
        }
        bh_machine_alive(&self, now);
    }
}
