/* Host-only stubs for the legacy driver shim symbols referenced by
 * gpio_core_init()/gpio_controller_register(). Not used in production. */
#include <stdint.h>

int device_register(void *dev);
int driver_register(void *drv);

int device_register(void *dev) {
    (void)dev;
    return 0;
}

int driver_register(void *drv) {
    (void)drv;
    return 0;
}
