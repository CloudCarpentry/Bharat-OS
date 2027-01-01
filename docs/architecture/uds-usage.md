# UDS Diagnostic Usage

Include `stack/can/uds.h`.

Create caller-owned DID and DTC registries, initialize them, register read-only DID callbacks, and add synthetic DTC records. Initialize a `bh_uds_context_t` once the registries are ready.

```c
bh_uds_did_t did_entries[16];
bh_uds_dtc_t dtc_entries[16];
bh_uds_did_registry_t dids;
bh_uds_dtc_registry_t dtcs;
bh_uds_context_t ecu;

bh_uds_did_registry_init(&dids, did_entries, 16U);
bh_uds_dtc_registry_init(&dtcs, dtc_entries, 16U);
bh_uds_context_init(&ecu, &dids, &dtcs);
```

Pass complete UDS request bytes to `bh_uds_dispatch()`. The caller supplies the response buffer and receives the generated positive or negative response and exact response length. Diagnostic status is reported separately from transport/BH status codes.

The library is transport-independent and owns no CAN or ISO-TP session state. It performs no allocation, floating-point operations, threads, timers, busy waiting or global mutable state. Registry lookup is linear and bounded by caller-provided capacity.
