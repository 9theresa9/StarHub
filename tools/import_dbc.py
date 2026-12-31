"""Convert a CAN or CAN FD DBC and optional role bindings to the NCU read-only matrix."""
import argparse
import json
import math
from pathlib import Path
import re
import tempfile

import cantools


def convert(dbc, mapping):
    database = cantools.database.load_file(dbc, database_format="dbc", strict=True)
    bindings = json.loads(mapping.read_text()) if mapping else {}
    rows, ids, names = [], set(), set()
    for message in database.messages:
        if (message.is_extended_frame or message.frame_id in ids
                or not (1 <= message.length <= 8 or message.is_fd and message.length in (12, 16, 20, 24, 32, 48, 64))
                or message.is_multiplexed()):
            raise ValueError(f"Unsupported message {message.name}")
        ids.add(message.frame_id)
        for signal in message.signals:
            name = f"{message.name}.{signal.name}"
            if (signal.is_float or signal.length > 32 or name in names or len(name) > 96
                    or not re.fullmatch(r"[A-Za-z0-9_]+\.[A-Za-z0-9_]+", name)):
                raise ValueError(f"Unsupported signal {name}")
            names.add(name)
            options = bindings.get(name, {})
            if options.keys() - {"role", "timeout_ms", "fallback"}:
                raise ValueError(f"Unknown binding option for {name}")
            role = options.get("role", "raw")
            units = {"speed": "km/h", "soc": "%", "charge": "", "alarms": ""}
            if role != "raw" and (role not in units or units[role] != (signal.unit or "")):
                raise ValueError(f"Unexpected role or unit for {name}")
            timeout = options.get("timeout_ms", 2000 if role == "speed" else 5000)
            if type(timeout) is not int or not 1 <= timeout <= 60000:
                raise ValueError(f"Invalid timeout for {name}")
            low = signal.minimum if signal.minimum is not None else -1e100
            high = signal.maximum if signal.maximum is not None else 1e100
            numbers = [signal.scale, signal.offset, low, high, options.get("fallback", -1)]
            if not all(type(v) in (int, float) and math.isfinite(v) for v in numbers):
                raise ValueError(f"Invalid conversion for {name}")
            rows.append(" ".join(map(str, [message.frame_id, message.length, name, signal.start,
                        signal.length, int(signal.byte_order == "big_endian"), int(signal.is_signed),
                        *numbers, timeout, role, int(message.is_fd)])))
    if bindings.keys() - names or not 1 <= len(rows) <= 4096:
        raise ValueError("Unknown mapping or signal count outside 1..4096")
    return f"NCU2 {len(rows)}\n" + "\n".join(rows) + "\n"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dbc", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--map", type=Path)
    args = parser.parse_args()
    if args.output.resolve() in [x.resolve() for x in (args.dbc, args.map) if x]:
        parser.error("output would overwrite input")
    data = convert(args.dbc, args.map)
    with tempfile.NamedTemporaryFile(mode="w", dir=args.output.parent, delete=False) as tmp:
        tmp.write(data)
    Path(tmp.name).replace(args.output)
