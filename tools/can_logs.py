"""Export closed NCU recordings. Keep the original CSV for forensic use."""
import argparse
from contextlib import contextmanager
import csv
import gzip
import os
from pathlib import Path
import re
import shutil
import tempfile

HEADER = "time,clock,ifindex,channel,direction,id,extended,kind,dlc,length,fd_flags,data"
LENGTHS = (0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64)


@contextmanager
def publish(destination):
    """只在完整写入后发布，拒绝覆盖现有文件。"""
    if os.path.lexists(destination):
        raise FileExistsError(destination)
    with tempfile.TemporaryDirectory(dir=destination.parent) as folder:
        path = Path(folder) / destination.name
        yield path
        path.chmod(0o600)
        with path.open("rb") as stream:
            os.fsync(stream.fileno())
        os.link(path, destination)


def messages(source, clock_filter, channels):
    import can
    opener = gzip.open if source.suffix == ".gz" else open
    clock = None
    previous = -1
    with opener(source, "rt", encoding="ascii", newline="") as stream:
        if stream.readline().rstrip("\r\n") != HEADER:
            raise ValueError("unexpected recording header")
        for line, fields in enumerate(csv.reader(stream, strict=True), 2):
            stamp, unit, index, name, direction, ident, extended, kind, dlc, length, flags, data = fields
            if unit not in ("virtual_ms", "realtime_ns"):
                raise ValueError(f"line {line}: unknown clock")
            if clock_filter and unit != clock_filter:
                continue
            if clock and clock != unit:
                raise ValueError("mixed clock domains, select --clock")
            clock = unit
            stamp, index, dlc, length, flags = map(int, (stamp, index, dlc, length, flags))
            remote, fd, error = kind == "RTR", kind == "FD", kind == "ERR"
            if (stamp < 0 or stamp < previous or (unit == "realtime_ns" and not stamp)
                    or direction not in ("RX", "TX") or extended not in ("0", "1")
                    or kind not in ("CAN", "FD", "ERR", "RTR")
                    or not re.fullmatch("[0-9A-Fa-f]{8}", ident) or int(ident, 16) > 0x1FFFFFFF
                    or not 0 <= dlc <= 15 or length != (LENGTHS[dlc] if fd else min(8, dlc))
                    or not 0 <= flags <= (7 if fd else 0)
                    or len(data) != (0 if remote else 2 * length)
                    or not re.fullmatch("[0-9A-Fa-f]*", data)):
                raise ValueError(f"line {line}: invalid frame or timestamp")
            previous = stamp
            if unit == "virtual_ms":
                if index or name not in ("A", "B"):
                    raise ValueError(f"line {line}: invalid bench channel")
                channel = int(name == "B")
                timestamp = 946684800 + stamp / 1000
            else:
                if index <= 0 or not re.fullmatch(r"[\w.?-]+", name, re.ASCII):
                    raise ValueError(f"line {line}: invalid interface")
                channel = channels.setdefault((index, name), len(channels))
                timestamp = stamp / 1e9
            if channel >= 255:
                raise ValueError("too many channels")
            channels[(index, name)] = channel
            yield can.Message(timestamp=timestamp, channel=channel, arbitration_id=int(ident, 16),
                              is_extended_id=extended == "1", is_error_frame=error,
                              is_remote_frame=remote, is_fd=fd, is_rx=direction == "RX",
                              bitrate_switch=bool(flags & 1), error_state_indicator=bool(flags & 2),
                              dlc=length, data=bytes.fromhex(data), check=not error)


def export(source, destination, clock=None):
    channels = {}
    with publish(destination) as path:
        if destination.name.endswith(".csv.gz") and source.suffix == ".csv" and not clock:
            with source.open("rb") as src, gzip.open(path, "wb", compresslevel=3) as dst:
                header = src.readline(len(HEADER) + 2)
                if header.rstrip(b"\r\n") != HEADER.encode():
                    raise ValueError("unexpected recording header")
                dst.write(header)
                shutil.copyfileobj(src, dst)
            return
        import can
        writers = {".asc": can.ASCWriter, ".blf": can.BLFWriter, ".mf4": can.MF4Writer}
        if destination.suffix not in writers:
            raise ValueError("expected .asc, .blf, .mf4 or .csv.gz")
        count = 0
        with writers[destination.suffix](path) as writer:
            for msg in messages(source, clock, channels):
                writer(msg)
                count += 1
            if not count:
                raise ValueError("no matching frames")
    print(f"{count} frames", *(f"{i}/{name}=>{c + 1}" for (i, name), c in channels.items()))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--clock", choices=("virtual_ms", "realtime_ns"))
    args = parser.parse_args()
    try:
        export(args.source, args.destination, args.clock)
    except (ValueError, OSError, ImportError, EOFError, csv.Error) as exc:
        parser.error(str(exc))
