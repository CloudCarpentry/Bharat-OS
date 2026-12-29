#include <bharat/vehicle/bh_vehicle_signals.h>

#include <stdio.h>

enum {
    SIGNAL_VOLTAGE = 1,
    SIGNAL_CURRENT,
    SIGNAL_TEMPERATURE,
    SIGNAL_SOC,
    SIGNAL_SOH,
    SIGNAL_SPEED,
    SIGNAL_STATUS
};

#define DEF(id, bus, can, start, bits, sign, order, scale, denom, offset, min, max, unit) \
    { (id), (bus), (can), false, (start), (bits), (sign), (order), (scale), \
      (denom), (offset), (min), (max), (unit), 50000U }

static const bh_vehicle_signal_definition_t device_a_definitions[] = {
    DEF(SIGNAL_VOLTAGE, 1U, 0x180U, 0U, 16U, false,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 10U, 0, 0, 60000, 1U),
    DEF(SIGNAL_CURRENT, 1U, 0x180U, 16U, 16U, true,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 10U, 0, -10000, 10000, 2U),
    DEF(SIGNAL_TEMPERATURE, 1U, 0x180U, 32U, 16U, true,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 10U, -20, -400, 1250, 3U),
    DEF(SIGNAL_SOC, 1U, 0x181U, 0U, 8U, false,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 1U, 0, 0, 100, 4U),
    DEF(SIGNAL_SOH, 1U, 0x181U, 8U, 8U, false,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 1U, 0, 0, 100, 5U),
    DEF(SIGNAL_SPEED, 1U, 0x181U, 16U, 16U, false,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 2U, 0, 0, 24000, 6U),
    DEF(SIGNAL_STATUS, 1U, 0x181U, 32U, 8U, false,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 1U, 0, 0, 255, 7U),
};

static const bh_vehicle_signal_definition_t device_b_definitions[] = {
    DEF(SIGNAL_VOLTAGE, 2U, 0x180U, 0U, 16U, false,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 10U, 0, 0, 60000, 1U),
    DEF(SIGNAL_CURRENT, 2U, 0x180U, 16U, 16U, true,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 10U, 0, -10000, 10000, 2U),
    DEF(SIGNAL_TEMPERATURE, 2U, 0x180U, 32U, 16U, true,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 10U, -20, -400, 1250, 3U),
    DEF(SIGNAL_SOC, 2U, 0x181U, 0U, 8U, false,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 1U, 0, 0, 100, 4U),
    DEF(SIGNAL_SOH, 2U, 0x181U, 8U, 8U, false,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 1U, 0, 0, 100, 5U),
    DEF(SIGNAL_SPEED, 2U, 0x181U, 16U, 16U, false,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 2U, 0, 0, 24000, 6U),
    DEF(SIGNAL_STATUS, 2U, 0x181U, 32U, 8U, false,
        BH_VEHICLE_SIGNAL_LITTLE_ENDIAN, 1, 1U, 0, 0, 255, 7U),
};

typedef struct {
    bh_vehicle_signal_catalogue_t catalogue;
    bh_vehicle_signal_store_t store;
    bh_vehicle_signal_sample_t samples[7];
} demo_device_t;

static can_frame_t make_frame(uint8_t bus, uint32_t id,
                              const uint8_t data[8], uint8_t length)
{
    can_frame_t frame = {0};
    frame.controller_id = bus;
    frame.id = id;
    frame.dlc = length;
    frame.data_len = length;
    frame.kind = CAN_FRAME_DATA;
    for (uint8_t i = 0U; i < length; i++) {
        frame.data[i] = data[i];
    }
    return frame;
}

static int feed_pair(demo_device_t *device, uint8_t bus,
                     uint16_t voltage_raw, int16_t current_raw,
                     int16_t temperature_raw, uint8_t soc,
                     uint8_t soh, uint16_t speed_raw, uint8_t status,
                     uint64_t now_us)
{
    uint8_t battery[8] = {
        (uint8_t)voltage_raw, (uint8_t)(voltage_raw >> 8U),
        (uint8_t)current_raw, (uint8_t)((uint16_t)current_raw >> 8U),
        (uint8_t)temperature_raw, (uint8_t)((uint16_t)temperature_raw >> 8U),
        0U, 0U
    };
    uint8_t vehicle[8] = {
        soc, soh, (uint8_t)speed_raw, (uint8_t)(speed_raw >> 8U),
        status, 0U, 0U, 0U
    };
    can_frame_t frames[2] = {
        make_frame(bus, 0x180U, battery, 8U),
        make_frame(bus, 0x181U, vehicle, 8U)
    };
    for (uint8_t i = 0U; i < 2U; i++) {
        bh_status_t result = bh_vehicle_signal_decode_frame(
            &device->catalogue, &device->store, &frames[i], now_us);
        if (result != BH_OK &&
            !(i == 1U && result == BH_ERR_INVALID_ARGUMENT)) {
            return 1;
        }
    }
    return 0;
}

static int print_sample(demo_device_t *device, uint16_t signal_id,
                        uint64_t now_us, const char *name)
{
    const bh_vehicle_signal_sample_t *sample;
    bh_status_t status = bh_vehicle_signal_store_get(
        &device->catalogue, &device->store, signal_id, now_us, &sample);
    if (sample == NULL) {
        return 1;
    }
    printf("  %-18s %lld/%u (validity=%u%s)\n",
           name,
           (long long)sample->value_numerator,
           sample->value_denominator,
           (unsigned)sample->validity,
           status == BH_ERR_TRY_AGAIN ? ", not currently valid" : "");
    return 0;
}

int main(void)
{
    demo_device_t device_a = {0};
    demo_device_t device_b = {0};
    if (bh_vehicle_signal_catalogue_init(
            &device_a.catalogue, device_a_definitions, 7U) != BH_OK ||
        bh_vehicle_signal_catalogue_init(
            &device_b.catalogue, device_b_definitions, 7U) != BH_OK ||
        bh_vehicle_signal_store_init(
            &device_a.store, &device_a.catalogue,
            device_a.samples, 7U) != BH_OK ||
        bh_vehicle_signal_store_init(
            &device_b.store, &device_b.catalogue,
            device_b.samples, 7U) != BH_OK) {
        puts("signal catalogue initialization failed");
        return 1;
    }

    if (feed_pair(&device_a, 1U, 4000U, -125, 450, 75U, 98U,
                  176U, 0x05U, 1000U) != 0 ||
        feed_pair(&device_b, 2U, 4120U, 50, 390, 120U, 96U,
                  120U, 0x01U, 1000U) != 0) {
        puts("synthetic CAN frame decoding failed");
        return 1;
    }

    puts("Synthetic BMS/dashboard values (numerator/denominator):");
    puts("Device A:");
    if (print_sample(&device_a, SIGNAL_VOLTAGE, 1000U, "voltage (V)") ||
        print_sample(&device_a, SIGNAL_CURRENT, 1000U, "current (A)") ||
        print_sample(&device_a, SIGNAL_TEMPERATURE, 1000U, "temperature (C)") ||
        print_sample(&device_a, SIGNAL_SOC, 1000U, "state of charge (%)") ||
        print_sample(&device_a, SIGNAL_SOH, 1000U, "state of health (%)") ||
        print_sample(&device_a, SIGNAL_SPEED, 1000U, "vehicle speed (km/h)") ||
        print_sample(&device_a, SIGNAL_STATUS, 1000U, "device status")) {
        return 1;
    }

    const bh_vehicle_signal_sample_t *sample;
    if (bh_vehicle_signal_store_get(&device_b.catalogue, &device_b.store,
                                    SIGNAL_SOC, 1000U, &sample) !=
            BH_ERR_TRY_AGAIN ||
        sample == NULL ||
        sample->validity != BH_VEHICLE_SIGNAL_OUT_OF_RANGE) {
        puts("out-of-range SOC assertion failed");
        return 1;
    }
    puts("Device B SOC correctly marked out of range.");

    if (bh_vehicle_signal_store_get(&device_a.catalogue, &device_a.store,
                                    SIGNAL_VOLTAGE, 52001U, &sample) !=
            BH_ERR_TRY_AGAIN ||
        sample == NULL ||
        sample->validity != BH_VEHICLE_SIGNAL_STALE) {
        puts("stale-value assertion failed");
        return 1;
    }
    puts("Device A voltage correctly marked stale.");

    uint8_t truncated_data[8] = {0};
    can_frame_t malformed = make_frame(1U, 0x180U, truncated_data, 1U);
    uint64_t prior_voltage = device_a.samples[0].timestamp_us;
    int64_t prior_value = device_a.samples[0].value_numerator;
    if (bh_vehicle_signal_decode_frame(&device_a.catalogue, &device_a.store,
                                       &malformed, 53000U) !=
            BH_ERR_INVALID_ARGUMENT ||
        device_a.samples[0].validity != BH_VEHICLE_SIGNAL_MALFORMED ||
        device_a.samples[0].timestamp_us == prior_voltage ||
        device_a.samples[0].value_numerator != prior_value) {
        puts("malformed-frame preservation assertion failed");
        return 1;
    }
    puts("Malformed frame marked invalid without erasing the last value.");
    return 0;
}
