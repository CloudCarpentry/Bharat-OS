# USB Memory Footprint (BH-USB-P1-007B)

Static, bounded, no heap allocation. Sizes are sizeof() on x86_64 (host) for default limits.

- bh_usb_enumerator_t: one per host bus; contains BH_USB_ENUM_MAX_DEVICES (default 8) device slots, each BH_USB_ENUM_CONFIG_BUF_SIZE (1024) scratch.
- bh_usb_address_pool_t: 2x uint64_t allocated/retiring + counters (~24 bytes).
- bh_usb_topology_t: BH_USB_TOPO_MAX_NODES (128) nodes; each ~ (path 9 bytes + children 32*4 + fields).
- bh_usb_interface_manager_t: BH_USB_IFACE_MAX_INTERFACES (16) * (BH_USB_IFACE_MAX_ALT (8) settings, each BH_USB_IFACE_MAX_ENDPOINTS (16) endpoints).
- bh_usb_classdrv_registry_t: BH_USB_CLASSDRV_MAX (16) registrations.

All limits configurable at compile time. No floating point, no POSIX dependency. Host tests use system libc; production compiles freestanding.