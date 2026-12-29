# ISO-TP Usage

Include `stack/can/isotp.h`. Initialize a caller-owned `bh_isotp_session_t` with a receive buffer and transmit callback.

```c
bh_isotp_config_t config = {
    .tx_can_id = 0x7E0U,
    .rx_can_id = 0x7E8U,
    .block_size = 4U,
    .stmin_us = 1000U,
    .rx_timeout_us = 100000U,
    .tx_timeout_us = 100000U,
    .max_wait_frames = 2U,
    .max_message_length = 4095U,
    .transmit = transmit_callback,
    .transmit_context = transmit_context,
};
bh_isotp_session_t session;
uint8_t receive_buffer[4095];
bh_isotp_init(&session, &config, receive_buffer, sizeof(receive_buffer));
```

Call `bh_isotp_tx_send()` to start transmission, then `bh_isotp_tx_poll()` with monotonic microsecond time until the session becomes idle or an error is returned. Pass incoming frames to `bh_isotp_rx_feed()` and call `bh_isotp_rx_poll()` for timeouts and pending Flow Control retransmission.

The library does not allocate memory, create threads or timers, perform busy waiting, or mutate global state. The caller supplies clock values, scheduling, synchronization, transmit acceptance, and receive routing.
