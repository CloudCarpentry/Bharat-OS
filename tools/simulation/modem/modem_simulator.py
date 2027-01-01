"""Deterministic virtual cellular modem simulator (byte-stream boundary).

This module implements a standalone, Python-based AT modem simulator.
All outputs are explicitly simulated. No real modem, SIM, or network
access is performed. Time is caller-controlled; no wall-clock sleeps.
"""

from __future__ import annotations

import json
import random
import re
from dataclasses import dataclass, field
from typing import Any, Dict, List, Optional, Tuple


SIM_STATES = ("absent", "inserted", "pin_required", "puk_required", "ready", "error")
REG_STATES = ("not_registered", "searching", "home", "roaming", "denied")
RAT_VALUES = ("none", "gsm", "umts", "lte", "nr_5g")
MODEM_STATES = ("offline", "initializing", "ready", "restarting", "fault")


def _rssi_to_bars(rssi: int) -> int:
    if rssi == 99:
        return 0
    if rssi == 0:
        return 0
    if rssi < 10:
        return 1
    if rssi < 15:
        return 2
    if rssi < 20:
        return 3
    return 4


def _rssi_to_dbm(rssi: int) -> int:
    if rssi == 99:
        return -32768
    return -113 + 2 * rssi


class VirtualModemError(Exception):
    pass


@dataclass
class ModemState:
    sim_state: str = "ready"
    pin_retries: int = 3
    puk_retries: int = 10
    reg_state: str = "home"
    roaming: bool = False
    operator_name: str = "BharatSim"
    mcc: int = 0
    mnc: int = 0
    rat: str = "lte"
    rssi: int = 20  # 0..31 or 99
    ber: int = 99  # 0..7 or 99
    echo_enabled: bool = True
    modem_state: str = "ready"
    restart_count: int = 0

    def __getitem__(self, key):
        return self.snapshot()[key]

    def get(self, key, default=None):
        return self.snapshot().get(key, default)

    def keys(self):
        return self.snapshot().keys()

    def items(self):
        return self.snapshot().items()

    def __contains__(self, key):
        return key in self.snapshot()

    def snapshot(self) -> Dict[str, Any]:
        rssi = self.rssi
        if rssi == 99:
            rssi_dbm = -32768
        else:
            rssi_dbm = -113 + 2 * rssi
        return {
            "sim_state": self.sim_state,
            "pin_retries_left": self.pin_retries,
            "puk_retries_left": self.puk_retries,
            "reg_state": self.reg_state,
            "roaming": self.roaming,
            "operator_name": self.operator_name,
            "mcc": self.mcc,
            "mnc": self.mnc,
            "rat": self.rat,
            "rssi": self.rssi,
            "rssi_dbm": rssi_dbm,
            "ber": self.ber,
            "signal_bars": _rssi_to_bars(rssi),
            "echo_enabled": self.echo_enabled,
            "modem_state": self.modem_state,
            "restart_count": self.restart_count,
            "is_simulated": True,
        }


@dataclass
class ScheduledItem:
    due_ms: int
    data: bytes
    kind: str = "response"  # response, urc, event, reset
    meta: Dict[str, Any] = field(default_factory=dict)


class VirtualModem:
    """Deterministic virtual AT modem operating at the byte-stream boundary."""

    def __init__(
        self,
        seed: int = 0,
        echo: bool = True,
        response_delay_ms: int = 0,
        command_timeout_ms: int = 1000,
        resync_quiet_ms: int = 10,
        max_line_length: int = 127,
        max_output_queue: int = 4096,
        max_pending_commands: int = 64,
        fragment_size: Optional[int] = None,
        faults: Optional[Dict[str, Any]] = None,
        initial_state: Optional[Dict[str, Any]] = None,
    ) -> None:
        self.seed = int(seed)
        self.rng = random.Random(self.seed)
        self.response_delay_ms = int(response_delay_ms)
        self.command_timeout_ms = int(command_timeout_ms)
        self.resync_quiet_ms = int(resync_quiet_ms)
        self.max_line_length = int(max_line_length)
        self.max_output_queue = int(max_output_queue)
        self.max_pending_commands = int(max_pending_commands)
        self.fragment_size = fragment_size
        self.faults = dict(faults or {})
        self.state = ModemState(echo_enabled=bool(echo))
        if initial_state:
            self._apply_state(initial_state)

        self.now_ms: int = 0
        self.input_buffer: bytearray = bytearray()
        self.output_buffer: bytearray = bytearray()
        self.pending: List[ScheduledItem] = []
        self.transcript_commands: List[Dict[str, Any]] = []
        self.events_log: List[Dict[str, Any]] = []
        self._pending_command_count = 0
        self._disconnected = False
        self._restart_pending_at: Optional[int] = None

    # ---------- state helpers ----------
    def _apply_state(self, d: Dict[str, Any]) -> None:
        s = self.state
        if "sim_state" in d:
            s.sim_state = d["sim_state"]
        if "pin_retries" in d:
            s.pin_retries = int(d["pin_retries"])
        if "puk_retries" in d:
            s.puk_retries = int(d["puk_retries"])
        if "reg_state" in d:
            s.reg_state = d["reg_state"]
        if "roaming" in d:
            s.roaming = bool(d["roaming"])
        if "operator_name" in d:
            s.operator_name = str(d["operator_name"])
        if "mcc" in d:
            s.mcc = int(d["mcc"])
        if "mnc" in d:
            s.mnc = int(d["mnc"])
        if "rat" in d:
            s.rat = d["rat"]
        if "rssi" in d:
            s.rssi = int(d["rssi"])
        if "ber" in d:
            s.ber = int(d["ber"])
        if "echo" in d:
            s.echo_enabled = bool(d["echo"])
        if "echo_enabled" in d:
            s.echo_enabled = bool(d["echo_enabled"])
        if "modem_state" in d:
            s.modem_state = d["modem_state"]
        if "restart_count" in d:
            s.restart_count = int(d["restart_count"])

    def get_state(self) -> Dict[str, Any]:
        return self.state.snapshot()

    state_property = property(get_state)

    @property
    def state_snapshot(self) -> Dict[str, Any]:
        return self.get_state()

    # ---------- time control ----------
    def set_time(self, now_ms: int) -> None:
        if now_ms < self.now_ms:
            raise VirtualModemError("time cannot move backwards")
        self.advance(now_ms - self.now_ms)

    def advance(self, ms: int = 0) -> None:
        if ms < 0:
            raise VirtualModemError("advance amount must be non-negative")
        target = self.now_ms + int(ms)
        # process in small steps? just process due items up to target
        self.now_ms = target
        self._process_due()
        # process any scheduled events that changed state already handled in _process_due
        # process input
        self._process_input()

    def advance_time(self, ms: int) -> None:
        self.advance(ms)

    def tick(self, now_ms: int) -> None:
        self.set_time(now_ms)

    # ---------- input ----------
    def feed(self, data: bytes | str) -> None:
        if isinstance(data, str):
            data = data.encode("ascii", errors="replace")
        if self._disconnected:
            # disconnected: ignore input? but still record? We'll ignore.
            return
        if len(self.input_buffer) + len(data) > self.max_line_length * 4 + 64:
            # bound input buffer
            pass
        self.input_buffer.extend(data)
        self._process_input()

    feed_input = feed
    write = feed

    def _process_input(self) -> None:
        # process complete commands terminated by CR or LF
        buf = self.input_buffer
        i = 0
        # We'll scan for terminators
        while True:
            # find next terminator
            term_idx = None
            for idx, b in enumerate(buf):
                if b in (0x0D, 0x0A):
                    term_idx = idx
                    break
            if term_idx is None:
                break
            # command bytes before terminator
            cmd_bytes = bytes(buf[:term_idx])
            # remove through terminator
            del buf[: term_idx + 1]
            # skip empty
            if len(cmd_bytes) == 0:
                # consecutive LF after CR? ignore
                continue
            # validate ASCII
            text = None
            try:
                text = cmd_bytes.decode("ascii")
            except Exception:
                text = None
            if text is None or any((ord(c) < 0x20 or ord(c) > 0x7E) for c in text):
                # malformed command -> schedule ERROR
                self._schedule_command_response("", malformed=True)
                self._pending_command_count += 1
                if self._pending_command_count > self.max_pending_commands:
                    raise VirtualModemError("pending command limit exceeded")
                continue
            cmd = text.strip()
            self._enqueue_command(cmd)
            self._pending_command_count += 1
            if self._pending_command_count > self.max_pending_commands:
                raise VirtualModemError("pending command limit exceeded")

    def _enqueue_command(self, cmd: str) -> None:
        if self._pending_command_count >= self.max_pending_commands:
            raise VirtualModemError("pending command limit exceeded")
        # schedule response
        delay = self.response_delay_ms
        # fault: delayed responses
        faults = self.faults
        if "delayed_response_ms" in faults:
            delay += int(faults["delayed_response_ms"])
        if "response_delay_ms" in faults:
            delay = int(faults["response_delay_ms"])
        due = self.now_ms + delay
        # build response bytes
        resp_bytes = self._build_response(cmd)
        # apply faults
        resp_bytes = self._apply_faults_to_response(cmd, resp_bytes)
        # fragmented response fault: split into multiple scheduled chunks
        if faults.get("fragmented_response"):
            chunk = int(faults.get("fragment_chunk_size", 4))
            # schedule each chunk separately with small gaps
            gap = int(faults.get("fragment_gap_ms", 1))
            offset = 0
            t = due
            while offset < len(resp_bytes):
                part = resp_bytes[offset: offset + chunk]
                self.pending.append(ScheduledItem(due_ms=t, data=part, kind="response"))
                offset += chunk
                t += gap
            # adjust due for transcript? use original due
        else:
            self.pending.append(ScheduledItem(due_ms=due, data=resp_bytes, kind="response"))
        # interleaved URC fault
        if faults.get("interleaved_urc"):
            urc_text = faults.get("interleaved_urc_text", "+CREG: 1")
            # schedule URC in middle
            mid = due + max(0, delay // 2) if delay else due
            self.pending.append(ScheduledItem(due_ms=mid, data=(urc_text + "\r\n").encode(), kind="urc"))
        # record transcript command placeholder
        entry = {
            "command": cmd,
            "command_bytes": (cmd + "\r").encode() if False else (cmd + "\r\n").encode(),
            "scheduled_due_ms": due,
            "response_delay_ms": delay,
            "faults": dict(faults),
        }
        self.transcript_commands.append(entry)
        # Note: response bytes recorded when read? We'll store in entry later via _process_due hook? We'll update entry with response bytes now.
        entry["response_bytes"] = resp_bytes

    def _build_response(self, cmd: str) -> bytes:
        c = cmd.strip().upper()
        # normalize spaces
        s = self.state
        echo_prefix = ""
        if s.echo_enabled:
            echo_prefix = cmd + "\r\n"
        # handle commands
        if c == "AT":
            body = "OK\r\n"
        elif c == "AT+CPIN?":
            body = self._cpin_response()
        elif c == "AT+CREG?":
            body = self._creg_response()
        elif c == "AT+COPS?":
            body = self._cops_response()
        elif c == "AT+CSQ":
            body = self._csq_response()
        elif c.startswith("AT+CPIN="):
            # no real unlock; documented error
            body = "ERROR\r\n"
        else:
            body = "ERROR\r\n"
        # unsupported handling: if command not in supported set, maybe CME error
        if c not in ("AT", "AT+CPIN?", "AT+CREG?", "AT+COPS?", "AT+CSQ") and not c.startswith("AT+CPIN="):
            # unsupported command documented error
            body = "+CME ERROR: 3\r\n" if self.faults.get("use_cme_for_unsupported") else "ERROR\r\n"
        # missing final result code fault
        if self.faults.get("missing_final_result"):
            # remove trailing OK/ERROR/CME line
            lines = body.split("\r\n")
            # drop last non-empty
            # remove final result code tokens
            filtered = []
            for ln in lines:
                if ln.strip() in ("OK", "ERROR") or ln.strip().startswith("+CME ERROR") or ln.strip().startswith("+CMS ERROR"):
                    continue
                filtered.append(ln)
            body = "\r\n".join(filtered)
            if not body.endswith("\r\n") and body != "":
                body += "\r\n"
        # incorrect response prefix fault
        if self.faults.get("incorrect_prefix"):
            body = body.replace("+CPIN:", "+CPINX:", 1)
            body = body.replace("+CREG:", "+CREGX:", 1)
            body = body.replace("+COPS:", "+COPSX:", 1)
            body = body.replace("+CSQ:", "+CSQX:", 1)
        # oversized response line fault
        if self.faults.get("oversized_line"):
            pad = "X" * (self.max_line_length + 5)
            body = body.replace("OK\r\n", pad + "\r\nOK\r\n", 1)
        # malformed ascii fault
        if self.faults.get("malformed_ascii"):
            body = body.replace("OK", "O\x01K", 1)
        # response buffer overflow fault: many lines
        if self.faults.get("response_overflow"):
            body = ("INFO\r\n" * 40) + body
        # echo
        if s.echo_enabled:
            return (echo_prefix + body).encode("ascii", errors="replace")
        else:
            return body.encode("ascii", errors="replace")

    def _cpin_response(self) -> str:
        s = self.state
        st = s.sim_state
        if st == "absent":
            return "+CME ERROR: 10\r\n"
        if st == "pin_required":
            return "+CPIN: SIM PIN\r\nOK\r\n"
        if st == "puk_required":
            return "+CPIN: SIM PUK\r\nOK\r\n"
        if st == "inserted":
            return "+CPIN: NOT READY\r\nOK\r\n"
        if st == "error":
            return "+CME ERROR: 13\r\n"
        return "+CPIN: READY\r\nOK\r\n"

    def _creg_response(self) -> str:
        s = self.state
        stat_map = {
            "not_registered": 0,
            "searching": 2,
            "home": 1,
            "roaming": 5,
            "denied": 3,
        }
        stat = stat_map.get(s.reg_state, 0)
        # roaming reflects reg_state roaming
        if s.reg_state == "roaming":
            s.roaming = True
        # include act for rat
        act_map = {"gsm": 0, "umts": 2, "lte": 7, "nr_5g": 11, "none": 0}
        act = act_map.get(s.rat, 0)
        if s.rat == "none":
            return f"+CREG: 0,{stat}\r\nOK\r\n"
        return f"+CREG: 0,{stat},\"0001\",\"0002\",{act}\r\nOK\r\n"

    def _cops_response(self) -> str:
        s = self.state
        if s.operator_name and s.mcc == 0 and s.mnc == 0:
            return f'+COPS: 0,0,"{s.operator_name}",{self._rat_act()}\r\nOK\r\n'
        if s.mcc != 0:
            if s.mnc < 10:
                code = f"{s.mcc:03d}{s.mnc:01d}"
            elif s.mnc < 100:
                code = f"{s.mcc:03d}{s.mnc:02d}"
            else:
                code = f"{s.mcc:03d}{s.mnc:03d}"
            return f'+COPS: 0,2,"{code}",{self._rat_act()}\r\nOK\r\n'
        return '+COPS: 0\r\nOK\r\n'

    def _rat_act(self) -> int:
        return {"gsm": 0, "umts": 2, "lte": 7, "nr_5g": 11, "none": 0}.get(self.state.rat, 0)

    def _csq_response(self) -> str:
        s = self.state
        rssi = s.rssi
        ber = s.ber
        return f"+CSQ: {rssi},{ber}\r\nOK\r\n"

    def _apply_faults_to_response(self, cmd: str, data: bytes) -> bytes:
        faults = self.faults
        # late reply beyond quiet period is handled by scenario scheduling, not here
        # same-prefix ambiguity: prepend a URC with same prefix
        if faults.get("same_prefix_ambiguity"):
            prefix = "+CREG:"
            if "CPIN" in cmd:
                prefix = "+CPIN:"
            elif "COPS" in cmd:
                prefix = "+COPS:"
            elif "CSQ" in cmd:
                prefix = "+CSQ:"
            urc = (prefix + " 99\r\n").encode()
            data = urc + data
        # interleaved async URCs already scheduled; also can inline
        if faults.get("inline_interleaved_urc"):
            data = data.replace(b"OK\r\n", b"+CMTI: \"SM\",1\r\nOK\r\n", 1)
        return data

    # ---------- due processing ----------
    def _process_due(self) -> None:
        # process scheduled items with due_ms <= now_ms, in due order
        # stable sort
        self.pending.sort(key=lambda x: x.due_ms)
        i = 0
        progressed = True
        # We need to process all due items; new items may be added? no.
        changed = True
        while changed:
            changed = False
            due_items = [it for it in self.pending if it.due_ms <= self.now_ms]
            # process in order of due_ms then insertion? pending list order approximates insertion
            # We'll process the first due item each loop
            if not due_items:
                break
            # pick earliest due; if ties, first in pending order
            idx = None
            best_due = None
            for j, it in enumerate(self.pending):
                if it.due_ms <= self.now_ms:
                    if best_due is None or it.due_ms < best_due:
                        best_due = it.due_ms
                        idx = j
            if idx is None:
                break
            item = self.pending.pop(idx)
            if item.kind == "response":
                # check output queue bound
                if len(self.output_buffer) + len(item.data) > self.max_output_queue:
                    raise VirtualModemError("output queue overflow")
                self.output_buffer.extend(item.data)
            elif item.kind == "urc":
                if len(self.output_buffer) + len(item.data) > self.max_output_queue:
                    raise VirtualModemError("output queue overflow")
                self.output_buffer.extend(item.data)
            elif item.kind == "event":
                self._apply_event(item.meta)
                self.events_log.append({"time_ms": self.now_ms, "event": item.meta})
            elif item.kind == "reset":
                self._do_reset()
            elif item.kind == "disconnect":
                self._disconnected = True
                self.state.modem_state = "offline"
            elif item.kind == "reconnect":
                self._disconnected = False
                self.state.modem_state = "ready"
            changed = True

        # scheduled modem reset
        if self._restart_pending_at is not None and self.now_ms >= self._restart_pending_at:
            self._do_reset()
            self._restart_pending_at = None

    def _apply_event(self, meta: Dict[str, Any]) -> None:
        etype = meta.get("type")
        if etype == "network_change":
            if "reg_state" in meta:
                self.state.reg_state = meta["reg_state"]
            if "rat" in meta:
                self.state.rat = meta["rat"]
            if "roaming" in meta:
                self.state.roaming = bool(meta["roaming"])
            if "operator_name" in meta:
                self.state.operator_name = meta["operator_name"]
            if "mcc" in meta:
                self.state.mcc = int(meta["mcc"])
            if "mnc" in meta:
                self.state.mnc = int(meta["mnc"])
            if "rssi" in meta:
                self.state.rssi = int(meta["rssi"])
            if "ber" in meta:
                self.state.ber = int(meta["ber"])
        elif etype == "sim_change":
            if "sim_state" in meta:
                self.state.sim_state = meta["sim_state"]
        elif etype == "signal_change":
            if "rssi" in meta:
                self.state.rssi = int(meta["rssi"])
            if "ber" in meta:
                self.state.ber = int(meta["ber"])
        elif etype == "urc":
            text = meta.get("text", "")
            self.output_buffer.extend((text + "\r\n").encode())
        self.events_log.append({"time_ms": self.now_ms, "event": meta})

    # ---------- public scheduling helpers ----------
    def schedule_urc(self, text: str, delay_ms: int = 0) -> None:
        self.pending.append(ScheduledItem(due_ms=self.now_ms + int(delay_ms), data=(text + "\r\n").encode(), kind="urc"))

    def schedule_event(self, meta: Dict[str, Any], delay_ms: int = 0) -> None:
        self.pending.append(ScheduledItem(due_ms=self.now_ms + int(delay_ms), data=b"", kind="event", meta=meta))

    def schedule_network_change(self, delay_ms: int = 0, **kwargs) -> None:
        meta = {"type": "network_change"}
        meta.update(kwargs)
        self.schedule_event(meta, delay_ms)

    def schedule_sim_change(self, delay_ms: int = 0, **kwargs) -> None:
        meta = {"type": "sim_change"}
        meta.update(kwargs)
        self.schedule_event(meta, delay_ms)

    def schedule_signal_change(self, delay_ms: int = 0, **kwargs) -> None:
        meta = {"type": "signal_change"}
        meta.update(kwargs)
        self.schedule_event(meta, delay_ms)

    def disconnect(self, delay_ms: int = 0) -> None:
        self.pending.append(ScheduledItem(due_ms=self.now_ms + int(delay_ms), data=b"", kind="disconnect"))

    def reconnect(self, delay_ms: int = 0) -> None:
        self.pending.append(ScheduledItem(due_ms=self.now_ms + int(delay_ms), data=b"", kind="reconnect"))

    def reset_modem(self, delay_ms: int = 0) -> None:
        if delay_ms <= 0:
            self._do_reset()
        else:
            self._restart_pending_at = self.now_ms + int(delay_ms)

    def _do_reset(self) -> None:
        # controlled modem reset
        self.state.restart_count += 1
        self.state.modem_state = "ready"
        # clear buffers? Keep output? Reset clears input/pending/output
        self.input_buffer.clear()
        self.pending.clear()
        self.output_buffer.clear()
        self._disconnected = False
        self._pending_command_count = 0
        self.events_log.append({"time_ms": self.now_ms, "event": {"type": "reset"}})

    # ---------- output ----------
    def read(self, max_bytes: int = 256) -> bytes:
        if max_bytes < 0:
            raise VirtualModemError("max_bytes must be non-negative")
        if max_bytes == 0:
            return b""
        n = min(max_bytes, len(self.output_buffer))
        data = bytes(self.output_buffer[:n])
        del self.output_buffer[:n]
        return data

    read_output = read
    read_bytes = read

    def pending_output_size(self) -> int:
        return len(self.output_buffer)

    def reset(self) -> None:
        # full simulation reset to initial? Reset state to defaults but keep config
        self.state = ModemState(echo_enabled=self.state.echo_enabled)
        self.now_ms = 0
        self.input_buffer.clear()
        self.output_buffer.clear()
        self.pending.clear()
        self.transcript_commands.clear()
        self.events_log.clear()
        self._pending_command_count = 0
        self._disconnected = False
        self._restart_pending_at = None
        self.rng = random.Random(self.seed)

    # ---------- helpers for faults config ----------
    def set_faults(self, faults: Dict[str, Any]) -> None:
        self.faults = dict(faults or {})

    def clear_faults(self) -> None:
        self.faults = {}

    def snapshot_transcript(self) -> Dict[str, Any]:
        return {
            "simulated": True,
            "seed": self.seed,
            "final_time_ms": self.now_ms,
            "final_state": self.get_state(),
            "commands": self.transcript_commands,
            "events": self.events_log,
            "faults": self.faults,
        }
