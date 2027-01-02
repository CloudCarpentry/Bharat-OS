# BH-NET-P1-012A Performance

Host, single core, O2 (host-test preset):
- Forwarding lookup: O(n) scan over bounded FDB (<=256 entries).
- Copies per frame: 0 in forwarding decision (raw frame pointer).
- Memory: ~ (max_ports * port_size) + (max_fdb_entries * entry_size).
- Fuzz: 100k malformed frames < 1s.
