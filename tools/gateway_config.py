"""Generate an explicit gateway policy from a bench manifest and optional frame catalog."""
import argparse
import json
from pathlib import Path
import re
import tempfile
import xml.etree.ElementTree as ET

LENGTHS = (*range(9), 12, 16, 20, 24, 32, 48, 64)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def unique(pairs):
    obj = {}
    for key, value in pairs:
        require(key not in obj, f"duplicate key {key}")
        obj[key] = value
    return obj


def read(path):
    require(path.is_file() and path.stat().st_size <= 4 * 1024 * 1024, "input size")
    return path.read_text(encoding="utf-8-sig")


def short_name(element):
    names = element.findall("SHORT-NAME")
    require(len(names) == 1 and re.fullmatch(r"[a-zA-Z][a-zA-Z0-9_]*", names[0].text or ""), "SHORT-NAME")
    return names[0].text


def export_catalog(frames):
    """Export the single-channel teaching subset, without inferring signals or routes."""
    require(frames, "catalog required for export")
    root = ET.Element("AUTOSAR", xmlns="http://autosar.org/schema/r4.0")
    package = ET.SubElement(ET.SubElement(root, "AR-PACKAGES"), "AR-PACKAGE")
    ET.SubElement(package, "SHORT-NAME").text = "StarHub"
    elements = ET.SubElement(package, "ELEMENTS")
    cluster = ET.SubElement(elements, "CAN-CLUSTER")
    ET.SubElement(cluster, "SHORT-NAME").text = "Bench"
    parent = cluster
    for tag in ("CAN-CLUSTER-VARIANTS", "CAN-CLUSTER-CONDITIONAL", "PHYSICAL-CHANNELS", "CAN-PHYSICAL-CHANNEL"):
        parent = ET.SubElement(parent, tag)
    ET.SubElement(parent, "SHORT-NAME").text = "Bus"
    triggers = ET.SubElement(parent, "FRAME-TRIGGERINGS")
    ids = set()
    for name, (msg, size) in sorted(frames.items()):
        require(msg not in ids and name != "Bench", "ambiguous single-channel catalog")
        ids.add(msg)
        frame = ET.SubElement(elements, "CAN-FRAME")
        ET.SubElement(frame, "SHORT-NAME").text = name
        short_name(frame)
        ET.SubElement(frame, "FRAME-LENGTH").text = str(size)
        trigger = ET.SubElement(triggers, "CAN-FRAME-TRIGGERING")
        ET.SubElement(trigger, "SHORT-NAME").text = name + "Trigger"
        ET.SubElement(trigger, "FRAME-REF", DEST="CAN-FRAME").text = "/StarHub/" + name
        ET.SubElement(trigger, "CAN-ADDRESSING-MODE").text = "STANDARD"
        ET.SubElement(trigger, "IDENTIFIER").text = str(msg)
    ET.indent(root)
    text = ET.tostring(root, encoding="unicode") + "\n"
    require(len(text.encode()) <= 4 * 1024 * 1024, "export size")
    return text


def catalog(path):
    """Accept only unambiguous standard CAN frames. Never infer a forwarding permission."""
    frames = {}
    if not path:
        return frames

    def add(name, ident, length):
        require(name and name not in frames and 0 <= ident <= 2047 and length in LENGTHS,
                f"invalid or ambiguous frame {name}")
        frames[name] = (ident, length)

    data = read(path)
    if path.suffix.lower() == ".dbc":
        for line in data.splitlines():
            if re.match(r"^\s*BO_\s", line):
                match = re.fullmatch(r"\s*BO_\s+(\d+)\s+(\w+)\s*:\s*(\d+)\s+\w+\s*", line)
                require(match, "invalid DBC frame")
                add(match[2], int(match[1]), int(match[3]))
    else:
        require(path.suffix.lower() == ".arxml" and "<!DOCTYPE" not in data, "unsupported XML")
        root = ET.fromstring(data)
        for element in root.iter():
            element.tag = element.tag.rsplit("}", 1)[-1]
        require(root.tag == "AUTOSAR", "expected AUTOSAR root")
        lengths = {}
        packages = set()
        todo = [(root, "")]
        while todo:
            parent, base = todo.pop()
            for package in parent.findall("AR-PACKAGES/AR-PACKAGE"):
                name = short_name(package)
                full = base + "/" + name
                require(full not in packages, "duplicate package")
                packages.add(full)
                todo.append((package, full))
                for frame in package.findall("ELEMENTS/CAN-FRAME"):
                    ref = full + "/" + short_name(frame)
                    require(ref not in lengths and len(frame.findall("FRAME-LENGTH")) == 1, "ambiguous frame")
                    lengths[ref] = int(frame.findtext("FRAME-LENGTH"))
        for event in root.iter("CAN-FRAME-TRIGGERING"):
            refs = event.findall("FRAME-REF")
            require(len(refs) == 1 and refs[0].get("DEST") == "CAN-FRAME"
                    and refs[0].text in lengths and len(event.findall("IDENTIFIER")) == 1
                    and len(event.findall("CAN-ADDRESSING-MODE")) == 1
                    and event.findtext("CAN-ADDRESSING-MODE") == "STANDARD",
                    "unsupported or dangling CAN-FRAME-TRIGGERING")
            full = refs[0].text
            add(full.rsplit("/", 1)[1], int(event.findtext("IDENTIFIER"), 0), lengths[full])
    require(frames, "empty frame catalog")
    return frames


def integer(value, low=0, high=65535):
    require(type(value) is int and low <= value <= high, f"invalid number {value}")
    return value


def ident(value):
    return f"{integer(value, 0, 2047):03X}"


def generate(obj, frames):
    """Validate the manifest and emit deterministic input for the C++ policy loader."""
    require(type(obj) is dict and not obj.keys() - {"version", "channels", "collect", "rules", "diagnostics", "targets", "isotp"},
            "manifest keys")
    rows = [f"VERSION {integer(obj['version'], 1, 4294967295)}"]
    channels = obj["channels"]
    require(type(channels) is dict and 1 <= len(channels) <= 8, "channels")
    devices, ports, blocked, fd, listen = set(), set(), set(), set(), set()
    for bus, cfg in channels.items():
        require(re.fullmatch("[A-H]", bus) and type(cfg) is dict, "channel")
        mode = cfg.get("mode", "CAN")
        if mode in ("RAW", "SOMEIP"):
            require(not cfg.keys() - {"mode", "local", "peer", "nm", "notification"}, "UDP keys")
            for key in ("local", "peer"):
                port = integer(cfg[key], 1024)
                require(port not in ports, "port collision")
                ports.add(port)
            rows.append(f"UDP {bus} {cfg['local']} {cfg['peer']} {mode}")
            if "notification" in cfg:
                service, event = cfg["notification"]
                require(mode == "SOMEIP", "notification requires SOMEIP")
                rows[-1] += f" {integer(service, 1, 65534):04X} {integer(event, 32768, 65534):04X}"
            fd.add(bus)
        else:
            require(mode in ("CAN", "FD", "RX", "RXFD") and
                    not cfg.keys() - {"mode", "device", "rate", "nm", "driver"}, "CAN keys")
            device = cfg["device"]
            require(re.fullmatch("[a-zA-Z0-9_-]{1,15}", device) and device not in devices, "device")
            devices.add(device)
            prefix = f"BUS {bus}"
            if "driver" in cfg:
                driver = cfg["driver"]
                require(re.fullmatch("[a-z0-9_-]{1,32}", driver) and driver not in ("socketcan", "udp")
                        and "rate" not in cfg, "external driver")
                prefix = f"PORT {bus} {driver}"
            rows.append(f"{prefix} {device}" + (f" {mode}" if mode != "CAN" else ""))
            if "FD" in mode:
                fd.add(bus)
            if "RX" in mode:
                listen.add(bus)
            if "rate" in cfg:
                slow, fast = cfg["rate"]
                rows.append(f"RATE {bus} {integer(slow, 1, 1000000)} {integer(fast, slow, 12000000)}")
        if "nm" in cfg:
            msg, node, cycle, timeout, wait = cfg["nm"]
            require(bus not in listen, "passive NM")
            blocked.add((bus, msg))
            rows.append(f"NM {bus} {ident(msg)} {integer(node, 0, 255)} {integer(cycle, 1, 59999)} "
                        f"{integer(timeout, cycle + 1, 60000)} {integer(wait, 1, 60000)}")
    links = obj.get("diagnostics", [])
    require(type(links) is list and len(links) <= 8, "diagnostic capacity")
    additional = obj.get("targets", [])
    require(type(additional) is list and len(links) + len(additional) <= 8, "diagnostic capacity")
    addresses, testers, listeners = set(), set(), {}
    for link in links:
        require(type(link) is list and len(link) in (5, 6), "diagnostic fields")
        bus, address, tx, rx, port, *source = link
        integer(address, 1)
        integer(port, 1024)
        ident(tx)
        ident(rx)
        tester = integer(source[0], 1, 65534) if source else 0x0e00
        require(bus in channels and channels[bus].get("mode", "CAN") in ("CAN", "FD")
                and "driver" not in channels[bus] and "nm" not in channels[bus]
                and address != tester and tx != rx, "diagnostic")
        require(port not in listeners and address not in addresses and address not in testers
                and tester not in addresses and (bus, tx) not in blocked and (bus, rx) not in blocked,
                "diagnostic collision")
        addresses.add(address)
        testers.add(tester)
        listeners[port] = bus
        blocked.update([(bus, tx), (bus, rx)])
        rows.append(f"DIAG {bus} {integer(address, 1):04X} {ident(tx)} {ident(rx)} {integer(port, 1024)}")
        if source:
            rows[-1] += f" {tester:04X}"
    for target in additional:
        require(type(target) is list and len(target) == 5, "target fields")
        bus, address, tx, rx, port = target
        integer(port, 1024)
        integer(address, 1)
        ident(tx)
        ident(rx)
        require(type(bus) is str and listeners.get(port) == bus and address not in addresses
                and address not in testers and tx != rx and (bus, tx) not in blocked
                and (bus, rx) not in blocked, "target collision or missing listener")
        addresses.add(address)
        blocked.update([(bus, tx), (bus, rx)])
        rows.append(f"TARGET {bus} {address:04X} {ident(tx)} {ident(rx)} {port}")
    if "isotp" in obj:
        bus, request, response = obj["isotp"]
        require(bus in channels and channels[bus].get("mode", "CAN") in ("CAN", "FD")
                and "driver" not in channels[bus] and request != response
                and (bus, request) not in blocked and (bus, response) not in blocked, "isotp")
        blocked.update([(bus, request), (bus, response)])
        rows.append(f"ISOTP {bus} {ident(request)} {ident(response)}")
    if "collect" in obj:
        sources = obj["collect"] if isinstance(obj["collect"], list) else [obj["collect"]]
        require(sources and all(isinstance(bus, str) and bus in channels for bus in sources)
                and len(set(sources)) == len(sources), "invalid collectors")
        rows.extend("COLLECT " + bus for bus in sources)
    edges = {}
    require(type(obj["rules"]) is list and len(obj["rules"]) <= 256, "rules")
    for rule in obj["rules"]:
        require(type(rule) is dict and not rule.keys() - {"from", "targets", "group", "frame", "id", "length",
                "in", "out", "to", "min", "every", "ttl", "bits"}, "rule keys")
        bus, targets, group = rule["from"], rule["targets"], rule["group"]
        require(bus in channels and type(targets) is str and targets and len(set(targets)) == len(targets)
                and set(targets) <= set(channels) - listen - {bus}, "targets")
        require(group in ("DRIVE", "BODY", "ENERGY"), "group")
        if "frame" in rule:
            require(not {"id", "length"} & rule.keys(), "ambiguous input")
            msg, size = frames[rule["frame"]]
        else:
            msg, size = integer(rule["id"], 0, 2047), integer(rule["length"], 0, 64)
        dest = integer(rule.get("to", msg), 0, 2047)
        inp = rule.get("in", "CAN")
        out = rule.get("out", inp)
        output_size = size
        opts = []
        if "bits" in rule:
            start, width, offset, output_size = rule["bits"]
            require(integer(start, 0, 511) + integer(width, 1, 512) <= 8 * size and
                    integer(offset, 0, 511) + width <= 8 * integer(output_size, 1, 64), "bit range")
            opts.append("BITS=" + ",".join(map(str, rule["bits"])))
        for b, fmt, length in [(bus, inp, size)] + [(b, out, output_size) for b in targets]:
            require(length in LENGTHS and (fmt == "CAN" and length <= 8 or fmt in ("FD", "BRS") and b in fd),
                    "frame format")
        if "to" in rule:
            opts.append("TO=" + ident(dest))
        for key in ("in", "out", "min", "every", "ttl"):
            if key in rule:
                value = rule[key] if key in ("in", "out") else integer(rule[key], 1, 3600000)
                opts.append(f"{key.upper()}={value}")
        require(("every" not in rule and "ttl" not in rule) or
                ("every" in rule and rule.get("min", 0) <= rule["every"] < rule.get("ttl", 0)), "period")
        key = (bus, msg)
        require(key not in edges and key not in blocked, "duplicate or reserved input")
        edges[key] = {(target, dest) for target in targets}
        require(not edges[key] & blocked, "reserved output")
        rows.append(" ".join([f"ROUTE {bus} {ident(msg)} {size} {group} {targets}", *opts]))
    done, visiting = set(), set()

    def visit(key):
        if key in done:
            return
        require(key not in visiting, "routing cycle")
        visiting.add(key)
        for node in edges.get(key, ()):
            visit(node)
        visiting.remove(key)
        done.add(key)

    for key in edges:
        visit(key)
    result = "\n".join(rows) + "\n"
    require(len(result) <= 65536, "policy too large")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--catalog", type=Path)
    parser.add_argument("--header", type=Path)
    parser.add_argument("--export-arxml", type=Path)
    args = parser.parse_args()
    try:
        paths = [p.resolve() for p in (args.manifest, args.catalog, args.output, args.header, args.export_arxml) if p]
        require(len(paths) == len(set(paths)), "path collision")
        frames = catalog(args.catalog)
        data = generate(json.loads(read(args.manifest), object_pairs_hook=unique), frames)
        outputs = [(args.output, data)]
        if args.export_arxml:
            outputs.insert(0, (args.export_arxml, export_catalog(frames)))
        if args.header:
            outputs.insert(0, (args.header, '#pragma once\n#include <string_view>\nnamespace cp::config {\n'
                               'inline constexpr std::string_view routes = R"POLICY(' + data + ')POLICY";\n}\n'))
        for path, text in outputs:
            with tempfile.NamedTemporaryFile(mode="w", dir=path.parent, encoding="utf-8", delete=False) as tmp:
                tmp.write(text)
            Path(tmp.name).replace(path)
    except (OSError, ValueError, KeyError, TypeError, ET.ParseError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
