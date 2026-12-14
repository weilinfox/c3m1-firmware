#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0
"""
c3m1_swd.py - Zero-dependency PC <-> C3M1 camera link over ST-Link V2 SWD (SEGGER RTT).

Uses OpenOCD 0.12+ native RTT server to talk to the running camera without
halting/resetting it and without needing any UART pins or USB hardware mod.

Examples:
    python3 scripts/c3m1_swd.py status
    python3 scripts/c3m1_swd.py sync-time
    python3 scripts/c3m1_swd.py ls
    python3 scripts/c3m1_swd.py get /CAYE_CAM/CDI00001.DNG
    python3 scripts/c3m1_swd.py log
"""

from __future__ import annotations

import argparse
import datetime
import fnmatch
import os
import re
import select
import shlex
import socket
import subprocess
import sys
import threading
import time
import zlib
from typing import Callable, List, Optional, Tuple


class RttError(RuntimeError):
    pass


class RttTimeoutError(RttError):
    pass


class OpenOcdRttServer:
    """Manages a short-lived OpenOCD process hosting SEGGER RTT over TCP."""

    def __init__(
        self,
        port: int,
        poll_ms: int,
        interface_cfg: str = "interface/stlink.cfg",
        speed_khz: int = 1800,
        openocd_bin: str = "openocd",
        verbose: bool = False,
    ):
        self.port = port
        self.poll_ms = max(1, int(poll_ms))
        self.interface_cfg = interface_cfg
        self.speed_khz = max(100, int(speed_khz))
        self.openocd_bin = openocd_bin
        self.verbose = verbose
        self.proc: Optional[subprocess.Popen[str]] = None
        self.logs: List[str] = []
        self._lock = threading.Lock()
        self._listening = threading.Event()
        self._cb_found = threading.Event()
        self._cb_not_found = threading.Event()
        self._reader_thread: Optional[threading.Thread] = None

    def _drain_stderr(self) -> None:
        assert self.proc is not None and self.proc.stderr is not None
        for raw in self.proc.stderr:
            line = raw.rstrip("\r\n")
            with self._lock:
                self.logs.append(line)
            if self.verbose:
                print(f"[openocd] {line}", file=sys.stderr)
            if "Listening on port" in line and "rtt" in line:
                self._listening.set()
            if "rtt: Control block found" in line:
                self._cb_found.set()
            if "rtt: No control block found" in line:
                self._cb_not_found.set()

    def start(self, timeout: float = 8.0) -> None:
        rtt_cmds = (
            f"adapter speed {self.speed_khz}; "
            "init; "
            'rtt setup 0x20000000 0x10000 "SEGGER RTT"; '
            f"rtt polling_interval {self.poll_ms}; "
            "rtt start; "
            f"rtt server start {self.port} 0"
        )
        cmd = [
            self.openocd_bin,
            "-f", self.interface_cfg,
            "-f", "target/stm32f1x.cfg",
            "-c", rtt_cmds,
        ]
        try:
            self.proc = subprocess.Popen(
                cmd,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.PIPE,
                text=True,
                bufsize=1,
            )
        except FileNotFoundError as exc:
            raise RttError(f"Cannot find '{self.openocd_bin}'. Install OpenOCD 0.12+ first.") from exc

        self._reader_thread = threading.Thread(target=self._drain_stderr, daemon=True)
        self._reader_thread.start()

        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                tail = "\n".join(self.tail_logs(12))
                raise RttError(
                    "OpenOCD exited before starting RTT server. "
                    "Check ST-Link connection and camera power.\n" + tail
                )
            if self._cb_not_found.is_set():
                tail = "\n".join(self.tail_logs(10))
                raise RttError(
                    "RTT control block not found in STM32 SRAM. "
                    "Ensure camera is powered on (not asleep) and running RTT-enabled firmware.\n" + tail
                )
            if self._listening.is_set() and self._cb_found.is_set():
                return
            time.sleep(0.05)

        tail = "\n".join(self.tail_logs(12))
        raise RttError("Timed out waiting for OpenOCD RTT server.\n" + tail)

    def tail_logs(self, n: int = 10) -> List[str]:
        with self._lock:
            return list(self.logs[-n:])

    def stop(self) -> None:
        if self.proc is None:
            return
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=2.0)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=2.0)
        self.proc = None


class RttConn:
    """Binary-safe buffered TCP stream over OpenOCD's RTT channel 0 socket."""

    def __init__(self, host: str = "127.0.0.1", port: int = 9090, timeout: float = 5.0):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock.setblocking(False)
        self.buf = bytearray()

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass

    def _fill(self, timeout: float) -> bool:
        r, _, _ = select.select([self.sock], [], [], max(0.0, timeout))
        if not r:
            return False
        chunk = self.sock.recv(4096)
        if not chunk:
            raise RttError("RTT connection closed by OpenOCD.")
        self.buf.extend(chunk)
        return True

    def drain(self, quiet_window: float = 0.06) -> None:
        self.buf.clear()
        deadline = time.monotonic() + quiet_window
        while True:
            rem = deadline - time.monotonic()
            if rem <= 0:
                break
            if not self._fill(rem):
                break
            self.buf.clear()

    def send_cmd(self, cmd: str) -> None:
        cleaned = cmd.strip()
        if "\r" in cleaned or "\n" in cleaned:
            raise RttError("Command must be a single line without CR/LF.")
        try:
            payload = (cleaned + "\n").encode("ascii")
        except UnicodeEncodeError as exc:
            raise RttError(f"Command must be ASCII-only: {exc}") from exc
        self.sock.setblocking(True)
        try:
            self.sock.sendall(payload)
        finally:
            self.sock.setblocking(False)

    def send_raw(self, data: bytes) -> None:
        self.sock.setblocking(True)
        try:
            self.sock.sendall(data)
        finally:
            self.sock.setblocking(False)

    def read_line(self, timeout: float = 3.0) -> str:
        deadline = time.monotonic() + timeout
        while True:
            nl = self.buf.find(b"\n")
            if nl >= 0:
                raw = bytes(self.buf[:nl])
                del self.buf[: nl + 1]
                return raw.decode("utf-8", errors="replace").rstrip("\r")
            rem = deadline - time.monotonic()
            if rem <= 0:
                raise RttTimeoutError("Timed out waiting for camera response (open MENU -> SWD PC LINK on the camera).")
            self._fill(rem)

    def read_reply_line(self, timeout: float = 3.0) -> str:
        """Read next non-LOG reply line so background 1 Hz telemetry cannot confuse commands."""
        deadline = time.monotonic() + timeout
        while True:
            rem = deadline - time.monotonic()
            if rem <= 0:
                raise RttTimeoutError("Timed out waiting for camera reply.")
            line = self.read_line(timeout=rem)
            if line.startswith("LOG "):
                continue
            return line

    def read_exact(
        self,
        total: int,
        stall_timeout: float = 3.0,
        on_progress: Optional[Callable[[int, int], None]] = None,
    ) -> bytes:
        out = bytearray()
        last_prog = time.monotonic()
        while len(out) < total:
            need = total - len(out)
            if self.buf:
                take = min(need, len(self.buf))
                out.extend(self.buf[:take])
                del self.buf[:take]
                last_prog = time.monotonic()
                if on_progress is not None:
                    on_progress(len(out), total)
                continue
            rem = stall_timeout - (time.monotonic() - last_prog)
            if rem <= 0:
                raise RttError(f"Transfer stalled at {len(out)}/{total} bytes.")
            self._fill(min(rem, 0.25))
        return bytes(out)


def cmd_ping(conn: RttConn) -> int:
    conn.drain()
    t0 = time.monotonic()
    conn.send_cmd("ping")
    reply = conn.read_reply_line()
    dt_ms = (time.monotonic() - t0) * 1000.0
    if not reply.startswith("OK "):
        raise RttError(f"Camera error: {reply}")
    print(f"{reply} ({dt_ms:.1f} ms)")
    return 0


def cmd_simple(conn: RttConn, text: str) -> int:
    conn.drain()
    conn.send_cmd(text)
    reply = conn.read_reply_line()
    if not reply.startswith("OK "):
        raise RttError(f"Camera error: {reply}")
    print(reply[3:])
    return 0


def cmd_sync_time(conn: RttConn, custom: Optional[str]) -> int:
    if custom:
        ts = custom.strip()
    else:
        ts = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    return cmd_simple(conn, f"sync {ts}")


def list_remote_entries(conn: RttConn, path: Optional[str]) -> Tuple[str, List[Tuple[str, int, str]]]:
    conn.drain()
    conn.send_cmd(f"ls {path}" if path else "ls")
    head = conn.read_reply_line()
    if not head.startswith("OK LS "):
        raise RttError(f"Camera error: {head}")
    remote_dir = head[6:].strip()
    entries: List[Tuple[str, int, str]] = []
    while True:
        line = conn.read_reply_line(timeout=5.0)
        if line == "END":
            break
        if line.startswith("ERR "):
            raise RttError(f"Camera error: {line}")
        if line.startswith("D "):
            entries.append(("D", 0, line[2:]))
        elif line.startswith("F "):
            parts = line.split(" ", 2)
            if len(parts) == 3:
                entries.append(("F", int(parts[1]), parts[2]))
    return remote_dir, entries


def cmd_ls(conn: RttConn, path: Optional[str]) -> int:
    remote_dir, entries = list_remote_entries(conn, path)
    print(f"LS {remote_dir}")
    total_bytes = 0
    for kind, sz, name in entries:
        if kind == "D":
            print(f"  [DIR]           {name}/")
        else:
            total_bytes += sz
            print(f"  {sz:>10,d} B   {name}")
    print(f"Total: {len(entries)} entries, {total_bytes:,d} bytes")
    return 0


def cmd_pull(
    conn: RttConn,
    remote_dir: str,
    local_dir: str,
    patterns: Optional[List[str]],
    num_range: Optional[str],
    skip_existing: bool,
    recursive: bool = False,
) -> int:
    lo_hi: Optional[Tuple[int, int]] = None
    if num_range:
        m = re.fullmatch(r"\s*(\d+)\s*[-:]\s*(\d+)\s*", num_range)
        if not m:
            raise RttError(f"Invalid --range '{num_range}', expected e.g. 1368-1372")
        a, b = int(m.group(1)), int(m.group(2))
        lo_hi = (min(a, b), max(a, b))

    def norm_dir(d: str) -> str:
        c = d[2:] if d.startswith("0:") else d
        if not c.startswith("/"):
            c = "/" + c
        return c.rstrip("/")

    def is_safe_entry_name(name: str) -> bool:
        return bool(name) and name not in (".", "..") and "/" not in name and "\\" not in name and "\x00" not in name

    queue: List[Tuple[str, str]] = [(remote_dir, "")]
    selected: List[Tuple[str, str, int]] = []
    scanned_dirs: List[str] = []
    while queue:
        cur, rel_dir = queue.pop(0)
        resolved_dir, entries = list_remote_entries(conn, cur)
        clean_dir = norm_dir(resolved_dir)
        scanned_dirs.append(resolved_dir)
        for kind, sz, name in entries:
            if name.startswith("._"):
                continue
            if not is_safe_entry_name(name):
                raise RttError(f"Unsafe remote entry name rejected: {name!r}")
            rel_path = os.path.join(rel_dir, name) if rel_dir else name
            if kind == "D":
                if recursive:
                    queue.append((f"{clean_dir}/{name}", rel_path))
                continue
            if patterns:
                nl = name.lower()
                if not any(fnmatch.fnmatch(nl, pat.lower()) for pat in patterns):
                    continue
            if lo_hi is not None:
                nums = [int(x) for x in re.findall(r"\d+", name)]
                if not any(lo_hi[0] <= n <= lo_hi[1] for n in nums):
                    continue
            selected.append((f"{clean_dir}/{name}", rel_path if recursive else name, sz))

    if not selected:
        print(f"No matching files in {', '.join(scanned_dirs)}")
        return 0

    base_abs = os.path.abspath(local_dir)
    os.makedirs(base_abs, exist_ok=True)
    pulled = 0
    skipped = 0
    total_bytes = 0
    t_start = time.monotonic()
    for rpath, rel_out, sz in selected:
        dst = os.path.abspath(os.path.join(base_abs, rel_out))
        if os.path.commonpath([base_abs, dst]) != base_abs:
            raise RttError(f"Path traversal blocked for remote entry: {rel_out!r}")
        if skip_existing and os.path.exists(dst) and os.path.getsize(dst) == sz:
            print(f"Skipping existing {rel_out} ({sz:,d} B)")
            skipped += 1
            continue
        cmd_get(conn, rpath, dst)
        pulled += 1
        total_bytes += sz
    dt = max(1e-3, time.monotonic() - t_start)
    print(
        f"Pull complete: {pulled} downloaded ({total_bytes:,d} B, {(total_bytes / 1024.0) / dt:.1f} KB/s), "
        f"{skipped} skipped -> {local_dir}"
    )
    return 0


def cmd_get(conn: RttConn, remote_path: str, local_out: Optional[str]) -> int:
    conn.drain()
    conn.send_cmd(f"get {remote_path}")
    head = conn.read_reply_line(timeout=5.0)
    if not head.startswith("OK SIZE="):
        raise RttError(f"Camera error: {head}")
    total_sz = int(head.split("=", 1)[1])

    out_path = local_out if local_out else os.path.basename(remote_path.rstrip("/"))
    if not out_path:
        raise RttError("Cannot determine output filename; pass a local output path.")

    t0 = time.monotonic()
    last_print = 0.0

    def show_progress(done: int, total: int) -> None:
        nonlocal last_print
        now = time.monotonic()
        if done < total and (now - last_print) < 0.15:
            return
        last_print = now
        elapsed = max(1e-3, now - t0)
        kbps = (done / 1024.0) / elapsed
        pct = (100.0 * done / total) if total > 0 else 100.0
        print(
            f"\rDownloading {remote_path}: {done:,d}/{total:,d} B ({pct:5.1f}%) {kbps:6.1f} KB/s",
            end="",
            file=sys.stderr,
            flush=True,
        )

    data = conn.read_exact(total_sz, stall_timeout=4.0, on_progress=show_progress)
    elapsed = max(1e-3, time.monotonic() - t0)
    if total_sz > 0:
        print(file=sys.stderr)

    crc_line = conn.read_reply_line(timeout=5.0)
    if not crc_line.startswith("CRC32="):
        raise RttError(f"Expected CRC32 trailer, got: {crc_line}")
    remote_crc = int(crc_line.split("=", 1)[1], 16)
    local_crc = zlib.crc32(data) & 0xFFFFFFFF
    if remote_crc != local_crc:
        raise RttError(
            f"CRC32 mismatch! camera=0x{remote_crc:08X} host=0x{local_crc:08X} (file NOT saved)"
        )

    parent = os.path.dirname(os.path.abspath(out_path))
    if parent:
        os.makedirs(parent, exist_ok=True)
    tmp_path = out_path + ".part"
    with open(tmp_path, "wb") as f:
        f.write(data)
    os.replace(tmp_path, out_path)

    kbps = (len(data) / 1024.0) / elapsed
    print(f"Saved {out_path} ({len(data):,d} B, CRC32={local_crc:08X} OK, {kbps:.1f} KB/s)")
    return 0


def cmd_log(conn: RttConn, duration: float) -> int:
    conn.drain()
    conn.send_cmd("log 1")
    reply = conn.read_reply_line()
    if not reply.startswith("OK "):
        raise RttError(f"Camera error: {reply}")
    print("Streaming 1 Hz camera telemetry over SWD RTT (Ctrl-C to stop)...", file=sys.stderr)
    deadline = (time.monotonic() + duration) if duration > 0 else None
    try:
        while True:
            if deadline is not None and time.monotonic() >= deadline:
                break
            try:
                line = conn.read_line(timeout=0.5)
            except RttTimeoutError:
                continue
            ts = datetime.datetime.now().strftime("%H:%M:%S")
            print(f"[{ts}] {line}", flush=True)
    except KeyboardInterrupt:
        pass
    finally:
        try:
            conn.send_cmd("log 0")
            conn.read_reply_line(timeout=1.0)
        except Exception:
            pass
    return 0


def cmd_put(conn: RttConn, local_path: str, remote_path: str) -> int:
    if not os.path.isfile(local_path):
        raise RttError(f"Local file not found: {local_path}")
    with open(local_path, "rb") as f:
        data = f.read()
    total = len(data)
    if total == 0:
        raise RttError("Refusing to upload empty file.")
    exp_crc = zlib.crc32(data) & 0xFFFFFFFF

    conn.drain()
    t0 = time.monotonic()
    conn.send_cmd(f"put {total} {exp_crc:08X} {remote_path}")
    reply = conn.read_reply_line(timeout=5.0)
    if not reply.startswith("OK READY "):
        raise RttError(f"Camera error: {reply}")
    try:
        chunk_max = int(reply.split()[2])
    except (IndexError, ValueError) as exc:
        raise RttError(f"Unexpected READY reply: {reply}") from exc
    if chunk_max <= 0:
        raise RttError(f"Invalid chunk size: {chunk_max}")

    sent = 0
    last_print = 0.0
    while sent < total:
        end = min(total, sent + chunk_max)
        conn.send_raw(data[sent:end])
        sent = end
        if sent < total:
            ack = conn.read_reply_line(timeout=5.0)
            if ack != "OK":
                raise RttError(f"Upload aborted at {sent}/{total}: {ack}")
        now = time.monotonic()
        if now - last_print >= 0.15 or sent == total:
            pct = (sent * 100.0) / total
            rate = (sent / 1024.0) / max(0.001, now - t0)
            print(
                f"\rUploading {os.path.basename(local_path)} -> {remote_path}: "
                f"{sent}/{total} B ({pct:5.1f}%, {rate:5.1f} KB/s)",
                end="",
                flush=True,
                file=sys.stderr,
            )
            last_print = now

    final = conn.read_reply_line(timeout=5.0)
    print(file=sys.stderr)
    if not final.startswith("OK PUT CRC32="):
        raise RttError(f"Upload verification failed: {final}")
    try:
        got_crc = int(final.split("=", 1)[1].strip(), 16)
    except ValueError as exc:
        raise RttError(f"Malformed PUT CRC32 reply: {final}") from exc
    if got_crc != exp_crc:
        raise RttError(f"CRC32 mismatch! local={exp_crc:08X} camera={got_crc:08X}")
    dt = max(0.001, time.monotonic() - t0)
    print(f"Uploaded {remote_path} ({total} B, CRC32={got_crc:08X}, {(total / 1024.0) / dt:.1f} KB/s)")
    return 0


def cmd_bl_flash(conn: RttConn) -> int:
    conn.drain()
    conn.send_cmd("flash")
    first = conn.read_reply_line(timeout=5.0)
    if first != "OK FLASHING":
        raise RttError(f"Camera rejected flash command (only supported in Bootloader rescue mode): {first}")
    print("Bootloader flashing /CAYE_FW/c3m1_app.c3fw ...", flush=True)
    res = conn.read_reply_line(timeout=30.0)
    if res != "OK UPDATE_OK":
        raise RttError(f"Bootloader flash failed: {res}")
    print("Bootloader flash OK! Camera is booting into the new App.")
    return 0


def cmd_shell(conn: RttConn) -> int:
    print("C3M1 SWD RTT shell (type 'help', 'status', 'time', 'ls', or 'quit').")
    conn.drain()
    while True:
        try:
            line = input("c3m1> ").strip()
        except (EOFError, KeyboardInterrupt):
            print()
            return 0
        if not line:
            continue
        if line in ("quit", "exit", "q"):
            return 0
        if line.startswith("get ") or line.startswith("put ") or line == "ls" or line.startswith("ls "):
            try:
                parts = shlex.split(line)
            except ValueError as exc:
                print(f"ERROR: {exc}", file=sys.stderr)
                continue
            cmd_name = parts[0]
            if cmd_name == "get":
                if len(parts) < 2:
                    print("Usage: get <remote_path> [local_file]", file=sys.stderr)
                    continue
                try:
                    cmd_get(conn, parts[1], parts[2] if len(parts) > 2 else None)
                except RttError as exc:
                    print(f"ERROR: {exc}", file=sys.stderr)
                continue
            if cmd_name == "put":
                if len(parts) < 3:
                    print("Usage: put <local_file> <remote_path>", file=sys.stderr)
                    continue
                try:
                    cmd_put(conn, parts[1], parts[2])
                except RttError as exc:
                    print(f"ERROR: {exc}", file=sys.stderr)
                continue
            if cmd_name == "ls":
                try:
                    cmd_ls(conn, parts[1] if len(parts) > 1 else None)
                except RttError as exc:
                    print(f"ERROR: {exc}", file=sys.stderr)
                continue
        if line == "flash":
            try:
                cmd_bl_flash(conn)
            except RttError as exc:
                print(f"ERROR: {exc}", file=sys.stderr)
            continue
        conn.drain(0.02)
        try:
            conn.send_cmd(line)
            print(conn.read_reply_line(timeout=3.0))
        except RttError as exc:
            print(f"ERROR: {exc}", file=sys.stderr)


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="Connect to C3M1 camera over ST-Link V2 SWD using SEGGER RTT (OpenOCD 0.12+)."
    )
    p.add_argument("--port", type=int, default=9090, help="Local TCP port for OpenOCD RTT server (default: 9090)")
    p.add_argument("--poll-ms", type=int, default=1, help="OpenOCD RTT polling interval in ms (default: 1)")
    p.add_argument("--interface", default="interface/stlink.cfg", help="OpenOCD interface cfg (default: interface/stlink.cfg)")
    p.add_argument("--speed", type=int, default=1800, help="SWD clock speed in kHz (default: 1800)")
    p.add_argument("--openocd", default="openocd", help="Path to openocd binary (default: openocd)")
    p.add_argument("--connect-only", action="store_true", help="Attach to an already-running OpenOCD RTT server")
    p.add_argument("-v", "--verbose", action="store_true", help="Print OpenOCD stderr logs")

    sub = p.add_subparsers(dest="command", required=True)
    sub.add_parser("ping", help="Check RTT link latency")
    sub.add_parser("status", help="Read live camera telemetry (FW, battery, FPS/paint, WB, BL, SD)")
    sub.add_parser("time", help="Read camera clock")
    p_sync = sub.add_parser("sync-time", help="Sync camera clock to PC local time (or --time)")
    p_sync.add_argument("--time", dest="custom_time", default=None, help='Explicit "YYYY-MM-DD HH:MM:SS"')
    p_ls = sub.add_parser("ls", help="List files on camera SD card (default: /CAYE_CAM)")
    p_ls.add_argument("path", nargs="?", default=None, help="Directory path on SD card")
    p_get = sub.add_parser("get", help="Download a file from camera SD card with CRC-32 verification")
    p_get.add_argument("remote_path", help="Remote path, e.g. /CAYE_CAM/CDI00001.DNG or /CAYE_CFG/c3m1.cfg")
    p_get.add_argument("local_out", nargs="?", default=None, help="Optional local destination path")
    p_put = sub.add_parser("put", help="Upload a local file to camera SD card with CRC-32 verification")
    p_put.add_argument("local_path", help="Local source file path")
    p_put.add_argument("remote_path", help="Remote path on SD card, e.g. /CAYE_FW/c3m1_app.c3fw")
    p_push = sub.add_parser("push-fw", help="Upload a .c3fw firmware package to /CAYE_FW/c3m1_app.c3fw")
    p_push.add_argument("local_c3fw", nargs="?", default="build/c3m1_app.c3fw", help="Path to .c3fw file")
    p_push.add_argument("--flash", action="store_true", help="Trigger Bootloader SD flash immediately after upload (4X Rescue mode)")
    sub.add_parser("flash", help="Trigger Bootloader to flash /CAYE_FW/c3m1_app.c3fw (4X Rescue mode)")
    sub.add_parser("boot", help="Tell Bootloader rescue mode to boot the existing valid App")
    p_pull = sub.add_parser("pull", help="Batch-download files from a remote directory in one SWD session")
    p_pull.add_argument("remote_dir", help="Remote directory, e.g. /CAYE_CAM/20261129")
    p_pull.add_argument("local_dir", nargs="?", default=".", help="Local destination directory (default: .)")
    p_pull.add_argument("--match", action="append", default=None, help="Case-insensitive glob filter (repeatable)")
    p_pull.add_argument("--range", dest="num_range", default=None, help="Numeric ID range filter, e.g. 1368-1372")
    p_pull.add_argument("-r", "--recursive", action="store_true", help="Descend into subdirectories")
    p_pull.add_argument("--skip-existing", action="store_true", help="Skip files already present with matching size")
    p_log = sub.add_parser("log", help="Stream live 1 Hz viewfinder telemetry")
    p_log.add_argument("--seconds", type=float, default=0.0, help="Stop automatically after N seconds (0 = infinite)")
    sub.add_parser("shell", help="Interactive RTT command shell")
    return p


def main() -> int:
    args = build_parser().parse_args()
    server: Optional[OpenOcdRttServer] = None
    conn: Optional[RttConn] = None
    try:
        if not args.connect_only:
            server = OpenOcdRttServer(
                port=args.port,
                poll_ms=args.poll_ms,
                interface_cfg=args.interface,
                speed_khz=args.speed,
                openocd_bin=args.openocd,
                verbose=args.verbose,
            )
            server.start()
        conn = RttConn(port=args.port)

        if args.command == "ping":
            return cmd_ping(conn)
        if args.command == "status":
            return cmd_simple(conn, "status")
        if args.command == "time":
            return cmd_simple(conn, "time")
        if args.command == "sync-time":
            return cmd_sync_time(conn, args.custom_time)
        if args.command == "ls":
            return cmd_ls(conn, args.path)
        if args.command == "get":
            return cmd_get(conn, args.remote_path, args.local_out)
        if args.command == "put":
            return cmd_put(conn, args.local_path, args.remote_path)
        if args.command == "push-fw":
            rc = cmd_put(conn, args.local_c3fw, "/CAYE_FW/c3m1_app.c3fw")
            if rc == 0 and args.flash:
                return cmd_bl_flash(conn)
            return rc
        if args.command == "flash":
            return cmd_bl_flash(conn)
        if args.command == "boot":
            return cmd_simple(conn, "boot")
        if args.command == "pull":
            return cmd_pull(
                conn,
                args.remote_dir,
                args.local_dir,
                args.match,
                args.num_range,
                args.skip_existing,
                args.recursive,
            )
        if args.command == "log":
            return cmd_log(conn, args.seconds)
        if args.command == "shell":
            return cmd_shell(conn)
        return 2
    except RttError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    finally:
        if conn is not None:
            conn.close()
        if server is not None:
            server.stop()


if __name__ == "__main__":
    sys.exit(main())
