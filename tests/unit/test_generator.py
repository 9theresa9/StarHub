"""Offline generator checks. No C++ tools, sockets, hardware or optional packages."""
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "tools"))
from gateway_config import catalog, export_catalog, generate, unique

fixtures = root / "tests/fixtures"
spec = json.loads((fixtures / "gateway.json").read_text(), object_pairs_hook=unique)
dbc = fixtures / "passenger.dbc"
arxml = fixtures / "motion.arxml"


class Generator(unittest.TestCase):
    def test_stable(self):
        expected = (fixtures / "gateway.routes").read_text()
        for path in (dbc, arxml):
            self.assertEqual(generate(spec, catalog(path)), expected)

    def test_collectors(self):
        self.assertIn("COLLECT A\nCOLLECT B\n", generate({**spec, "collect": ["A", "B"]}, catalog(dbc)))
        for collectors in ([], ["A", "A"], ["A", "Z"], [None]):
            with self.subTest(collectors=collectors), self.assertRaises(ValueError):
                generate({**spec, "collect": collectors}, catalog(dbc))

    def test_invalid(self):
        for change in ({"targets": "BB"}, {"to": 1280}, {"bits": [0, 1, 8, 1]}, {"out": "XYZ"},
                       {"min": 0}, {"every": 25, "ttl": 25}, {"unknown": 3}, {"id": 123}):
            obj = deepcopy(spec)
            obj["rules"][0].update(change)
            with self.subTest(change=change), self.assertRaises(ValueError):
                generate(obj, catalog(dbc))
        with self.assertRaises(ValueError):
            json.loads('{"version":2,"version":1}', object_pairs_hook=unique)

    def test_cycle(self):
        obj = deepcopy(spec)
        obj["rules"].append(dict(id=817, length=4, to=801, group="BODY", targets="A", **{"from": "B"}))
        with self.assertRaisesRegex(ValueError, "cycle"):
            generate(obj, catalog(dbc))

    def test_bindings(self):
        obj = deepcopy(spec)
        obj["channels"]["C"]["notification"] = [0x5202, 0x8102]
        obj["channels"]["H"] = {"driver": "memory", "device": "loop", "mode": "RX"}
        obj["diagnostics"][0].append(0xe10)
        obj["isotp"] = ["B", 0x710, 0x718]
        result = generate(obj, catalog(dbc))
        for expected in ("PORT H memory loop RX", "ISOTP B 710 718", "SOMEIP 5202 8102",
                         "DIAG A 1001 700 708 35003 0E10"):
            self.assertIn(expected, result)
        for invalid in (["A", 0x700, 0x701], ["B", 0x331, 0x332], ["C", 1, 2], ["H", 1, 2]):
            obj["isotp"] = invalid
            with self.assertRaises(ValueError):
                generate(obj, catalog(dbc))

    def test_multi_ecu(self):
        obj = deepcopy(spec)
        first = obj["diagnostics"][0]
        second = ["A", 0x1002, 0x710, 0x718, 35006, 0xe10]
        obj["diagnostics"] = [first, second]
        self.assertIn("DIAG A 1001 700 708 35003\nDIAG A 1002 710 718 35006 0E10",
                      generate(obj, catalog(dbc)))
        for field, value in [(1, 0x1001), (1, 0xe00), (2, 0x708), (3, 0x700), (4, 35003), (5, 0x1001)]:
            invalid = deepcopy(obj)
            invalid["diagnostics"][1][field] = value
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, "collision"):
                generate(invalid, catalog(dbc))
        with self.assertRaisesRegex(ValueError, "capacity"):
            generate(dict(obj, diagnostics=[first] * 9), catalog(dbc))

    def test_single_and_multiple_ecus_use_one_schema(self):
        obj = deepcopy(spec)
        first, = obj.pop("diagnostics")
        for old in (dict(obj, diagnostic=first), dict(spec, diagnostic=first)):
            with self.assertRaisesRegex(ValueError, "manifest keys"):
                generate(old, catalog(dbc))
        self.assertNotIn("DIAG ", generate(obj, catalog(dbc)))

    def test_shared_targets(self):
        obj = dict(spec, targets=[["A", 0x1002, 0x710, 0x718, 35003]])
        self.assertIn("TARGET A 1002 710 718 35003", generate(obj, catalog(dbc)))
        for field, value in [(0, "B"), (1, 0x1001), (1, 0xe00), (2, 0x708), (4, 35004)]:
            bad = deepcopy(obj)
            bad["targets"][0][field] = value
            with self.assertRaises(ValueError):
                generate(bad, catalog(dbc))

    def test_arxml_roundtrip(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "bench.arxml"
            frames = catalog(dbc)
            path.write_text(export_catalog(frames))
            self.assertEqual(catalog(path), frames)
            self.assertEqual(generate(spec, frames), generate(spec, catalog(path)))
            for original, replacement in [("/Bench/Motion", "/Wrong/Motion"), ("DEST=\"CAN-FRAME\"", "DEST=\"PDU\""),
                                          ("<IDENTIFIER>", "<IDENTIFIER>801</IDENTIFIER><IDENTIFIER>")]:
                path.write_text(arxml.read_text().replace(original, replacement))
                with self.assertRaises(ValueError):
                    catalog(path)

    def test_driver_rejection(self):
        for driver in ("socketcan", "udp", "", "bad name", "/tmp/plugin"):
            obj = deepcopy(spec)
            obj["channels"]["B"]["driver"] = driver
            with self.assertRaises(ValueError):
                generate(obj, catalog(dbc))
        for profile in ([0, 32768], [1, 42], [1, 65535]):
            obj = deepcopy(spec)
            obj["channels"]["C"]["notification"] = profile
            with self.assertRaises(ValueError):
                generate(obj, catalog(dbc))

    def test_xml(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "bad.arxml"
            for data in ('<!DOCTYPE AUTOSAR><AUTOSAR/>', arxml.read_text().replace("STANDARD", "EXTENDED"),
                         arxml.read_text().replace("/Bench/Motion", "/Bench/Missing"),
                         arxml.read_text().replace(">801<", ">2048<")):
                path.write_text(data)
                with self.assertRaises(ValueError):
                    catalog(path)

    def test_publication(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "policy"
            header = Path(folder) / "policy.hpp"
            args = [sys.executable, "-B", str(root / "tools/gateway_config.py"), str(fixtures / "gateway.json"),
                    str(path), "--header", str(header), "--catalog"]
            subprocess.run(args + [str(dbc)], check=True)
            original = path.read_text()
            self.assertIn(original, header.read_text())
            failed = subprocess.run(args + [str(path)], capture_output=True)
            self.assertNotEqual(failed.returncode, 0)
            self.assertEqual(original, path.read_text())


if __name__ == "__main__":
    unittest.main()
