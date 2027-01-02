# Bounded IPv4/IPv6 Packet Filtering and Firewall Policy Engine

Status: implemented as an isolated portable library (`core/lib/firewall`).
Task: BH-NET-P0-013A.

## 1. Position and isolation

The firewall engine is a freestanding C11 library. It is not bound to a NIC,
kernel path, netmgr product policy or socket ABI. No product-wide network
policy changes are included. The engine reuses:

- `core/lib/bridge/vlan.h` / `vlan.c` for 802.1Q parse, VID validation and
  nested-tag rejection.
- `core/lib/packet/include/bharat/packet/packet.h` (`packet_buf_t`) as an
  optional packet input wrapper.
- Netstack-compatible IPv4/IPv6 header field knowledge (network-byte-order
  address bytes, protocol numbers, TCP flags, IPv6 extension header layout).

## 2. Packet classification

`bh_firewall_classify_frame()` validates an Ethernet frame and fills
`bh_fw_packet_t` with:

| Field | Source |
|---|---|
| interface | caller metadata (`iface_id`) |
| direction | caller metadata: `INBOUND`, `OUTBOUND`, `FORWARD` |
| family | EtherType `0x0800` or `0x86DD` |
| source/destination | IPv4 bytes `[0..3]` network order, or IPv6 16 bytes |
| protocol | IPv4 protocol / IPv6 final next-header |
| source/destination port | TCP/UDP, first fragment only |
| ICMP/ICMPv6 type and code | ICMPv4/ICMPv6, first fragment only |
| VLAN ID and tag state | parsed 802.1Q tag, untagged = 0 |
| packet length | full Layer-2 frame length in bytes |
| TCP sequence, ACK and flags | TCP header, used only by connection tracking |

### Malformed packets

Classification returns `BH_FW_ERR_MALFORMED` and processing returns
`BH_FW_ACTION_DROP` with `res.malformed = true`. Rejections include:

- frame shorter than Ethernet header, truncated VLAN tag, nested VLAN tag,
  VLAN ID 0 or above 4094;
- non-IPv4/IPv6 EtherType (returns `BH_FW_ERR_UNSUPPORTED`);
- bad IP version, IPv4 IHL below 20 or beyond frame, IPv4 total length below
  IHL or beyond frame;
- IPv6 payload length beyond frame, extension header length beyond payload,
  duplicate fragment header;
- truncated TCP (<20 bytes), UDP (<8 bytes), ICMP/ICMPv6 (<4 bytes);
- too many IPv6 extension headers (more than four).

Malformed packets are dropped before rule evaluation even when the default
policy is `ACCEPT`.

### Fragments

- IPv4: `MF` or non-zero fragment offset marks a fragment. Offset 0 is a first
  fragment and is classified normally (ports, ICMP type available). Non-first
  fragments are classified with protocol only: `has_ports = false` and
  `has_icmp_type = false`. Port and ICMP-type rules therefore never match them.
  Rules without port/ICMP constraints still match and a fragment-specific rule
  can be written with `fragment_mode`.
- IPv6: fragment header (44) is parsed; offset 0 is a first fragment with
  normal transport classification, non-zero offset is a non-first fragment
  with no transport fields. A second fragment header is malformed.

### Unsupported extension headers

- Hop-by-hop (0), routing (43), destination options (60) and authentication
  (51) are bounds-checked and skipped (at most four headers).
- ESP (50) and No Next Header (59) return `BH_FW_ERR_UNSUPPORTED`; processing
  drops the packet with `res.unsupported = true`. Unsupported input fails
  closed.

## 3. Rule engine

Rules are loaded with `bh_firewall_load_rules()`.

- Actions: `DROP` or `ACCEPT`.
- New contexts use default policy `DROP`; only an explicit
  `bh_firewall_set_default_policy()` or explicit non-zero config value changes
  it.
- Ordering: ascending `priority` (smaller number first); equal priorities keep
  load order. Evaluation is first-match.
- Match fields: interface, direction, family, source/destination CIDR
  (IPv4 0..32, IPv6 0..128), protocol, source/destination port ranges, ICMP/
  ICMPv6 type, VLAN (0 = untagged), packet length range, fragment mode.
- Counters: per-rule packets and bytes, plus per-context totals, rule hits,
  default-policy hits, malformed/unsupported counts and flow counters.
- Validation: all rules are validated before any allocation swap. Invalid
  rules return `BH_FW_ERR_RULE`; the previous table stays installed.
- Replacement: a new sorted rule table is built off-line, then swapped under
  the optional lock hooks (`bh_fw_lock_ops_t`). Without lock hooks, callers
  serialize calls. Replacement increments the rule generation and preserves
  the flow table.
- Limits: `max_rules` is configured at create time (capped at
  `BH_FIREWALL_HARD_MAX_RULES = 8192`). Loading more returns
  `BH_FW_ERR_LIMIT` and keeps the old table.

## 4. Bounded connection tracking

`bh_fw_config_t.enable_conntrack` enables tracking of accepted TCP/UDP flows.

- Tuple: family, protocol, initiator/responder address and ports.
- Reverse-flow association: a packet matching the reversed tuple maps to the
  same flow entry and increments its reverse-packet counter.
- TCP handshake: a new flow starts in `NEW`. A forward SYN moves it to
  `SYN_SEEN`; a reverse SYN+ACK with the expected acknowledgement moves it to
  `SYN_ACK_SEEN`; a forward ACK acknowledging the reverse SYN moves it to
  `ESTABLISHED`. An ACK flag alone does not make a TCP flow established.
- UDP flows move directly to `UDP` state on the first accepted packet.
- Bounded table: `max_flows` entries, plus optional `max_tcp_flows` and
  `max_udp_flows` quotas.
- Idle expiry: `tcp_idle_ms` and `udp_idle_ms`, checked lazily on evaluation
  and explicitly with `bh_firewall_flow_age()`.
- Exhaustion: when the table or quota is full, the new flow is not created;
  `res.flow_limit = true`, `flow_exhausted` increments, and the stateless
  filtering decision is unchanged. Valid flows are never evicted to make room.
- Lifecycle: every created flow receives a monotonic non-zero generation.
  Expired slots are invalidated; reuse gets a new generation so stale
  references are distinguishable.
- Flows are only created/updated for accepted packets; dropped packets never
  create state.

## 5. Security and performance

- No allocation in the per-packet path. Allocation happens only at context
  creation and rule-table load; sizes are bounded by configuration.
- No per-packet logging.
- Packets are inspected in place by pointer and offset; no frame copy occurs
  in classification, matching or connection tracking.
- Deterministic ordered scan over the bounded rule table; worst-case lookup is
  O(rule_count). Flow lookup is a bounded scan over the flow table.
- Optional lock hooks serialize rule replacement against evaluation. No
  global mutable state exists.

## 6. Hardware offload extension point

`bh_firewall_set_offload()` installs `bh_fw_offload_ops_t` callbacks:
`begin(ctx, generation, rule_count)`, `add(ctx, rule, eval_index)`,
`commit(ctx, generation)` and `flush(ctx)`. They are invoked after a rule-table
replacement. The software table is always installed and remains authoritative.
A failed offload increments `offload_errors` and never widens policy.

## 7. Virtual firewall appliance demonstration

`quality/tests/host/firewall/test_virtual_appliance.c` builds a host-only
appliance between a trusted access segment (iface 1, VLAN 10) and an untrusted
access segment (iface 2, VLAN 20). It combines VLAN ingress/egress checks with
the firewall engine and proves allowed forwarding, denial, VLAN isolation,
independent IPv4 and IPv6 rules, malformed-packet fail-closed behavior,
default-deny on a fresh context, flow preservation across rule replacement,
and safe failure on rule/flow exhaustion. No kernel, NIC, DMA or QEMU path is
bound.

## 8. Non-goals

No NAT, VPN, production NIC binding, kernel changes, DMA, ADR-056 changes,
native socket ABI redesign, or modification of the merged VLAN bridge.
