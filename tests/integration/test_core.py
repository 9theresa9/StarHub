"""Replay a three-channel policy with the product libraries disabled."""
from pathlib import Path
import tempfile
from host import run

fixtures = Path(__file__).resolve().parents[1] / "fixtures"
assert "TX B 123#0102" in run("CAN A 123#0102\n")
result = run("CAN A 321#100EFFF6\nSIGNAL Motion.Speed\nCAN B 125#0011\n"
             "BUS B OFF\nCAN A 321#100EFFF6\nBUS B RESTARTED\nTICK 100\n"
             "CAN A 321#100EFFF6\nCAN C 555#\nSTATUS\n",
             NCU_ROUTES=str(fixtures / "central.routes"),
             NCU_SIGNALS=str(fixtures / "passenger.signals"))
assert result.count("TX C 321#100EFFF6") == 3, result
assert result.count("TX B 321#100EFFF6") == 2, result
assert "TX A 125#0011" in result and "quality=VALID value=36" in result, result
assert "rx=5 rejected=0 unmatched=1" in result and "tx=4" in result, result
assert "tx=0" in run("CAN A 123#0102\0\n" + "x" * 200 + "\nSTATUS\n", 2)
run("", 1, NCU_BACKEND="service")

with tempfile.TemporaryDirectory() as folder:
    profile = Path(folder) / "gateway.profile"
    options = dict(NCU_PROFILE=str(profile))
    profile.write_text(f"# core\r\nNCU_ROUTES={fixtures / 'central.routes'}\r\nNCU_BACKEND=replay\r\n")
    assert "TX A 125#0011" in run("CAN B 125#0011\n", **options)
    run("", 1, NCU_BACKEND="replay", **options)
    for data in ("NCU_SOCKET=unused", "NCU_BACKEND=", "NCU_BACKEND=replay\nNCU_BACKEND=replay",
                 "NCU_BACKEND=replay\0", "NCU_PROFILE=nested", "NCU_BACKEND=replay\n#" + "a" * 65536):
        profile.write_text(data)
        run("", 1, **options)
    alias = Path(folder) / "alias"
    alias.symlink_to(profile)
    profile.write_text("NCU_BACKEND=replay")
    run("", 1, NCU_PROFILE=str(alias))

extended = dict(NCU_ROUTES=str(fixtures / "gateway.routes"))
payload = bytes(range(64)).hex().upper()
result = run(f"CAN A 323##1{payload}\nCAN A 323##0{payload}\n"
             "CAN C 330#F00A\nCAN D 332#12\nTICK 100\nTICK 150\nNETWORK\nSTATUS\n", **extended)
assert result.count("TX B 323##1" + payload) == 1, result
assert "TX A 330#AF" in result and result.count("TX A 332#12") == 2, result
assert "expired=1 periodic=1" in result and "bad_length=1" in result, result
run("CAN A 323##1" + "FF" * 63 + "\n", 2, **extended)

result = run(f"CAN A 323##1{payload}\nSIGNAL Bulk.LastByte\n", **extended,
             NCU_SIGNALS=str(fixtures / "fd.signals"))
assert "quality=VALID value=63" in result and "TX B 323##1" in result, result

with tempfile.TemporaryDirectory() as folder:
    policy = Path(folder) / "multi.routes"
    policy.write_text("BUS A x\nBUS H y\nCOLLECT A\nCOLLECT H\n")
    matrix = Path(folder) / "raw.signals"
    matrix.write_text("NCU2 1\n801 4 Motion.Speed 0 8 0 0 1 0 0 255 -1 500 raw 0\n")
    multi = dict(NCU_ROUTES=str(policy), NCU_SIGNALS_A=str(fixtures / "passenger.signals"),
                 NCU_SIGNALS_H=str(matrix))
    result = run("CAN A 321#100EFFF6\nCAN H 321#07000000\nSIGNAL H:Motion.Speed\n"
                 "BUS H OFF\nSIGNAL H:Motion.Speed\nSIGNAL A:Motion.Speed\n"
                 "BUS H RESTARTED\nTICK 100\nSIGNAL H:Motion.Speed\n", **multi)
    assert "quality=VALID value=7" in result and "quality=VALID value=36" in result, result
    assert "quality=OFFLINE" in result and "quality=MISSING" in result, result
    run("SIGNAL Motion.Speed\n", 2, **multi)
    run("", 1, NCU_SIGNALS=str(matrix), **multi)
    run("", 1, NCU_ROUTES=str(policy), NCU_SIGNALS_H=str(matrix))

with tempfile.TemporaryDirectory() as folder:
    policy = Path(folder) / "timers.routes"
    policy.write_text("BUS A a\nBUS B b\nCOLLECT A\nNM A 500 1 10 30 10\n"
                      "ROUTE A 100 1 BODY B MIN=10 EVERY=10 TTL=50\n")
    result = run("CAN A 321#0000FFF6\nNM A RELEASE\nCAN A 100#AA\nTICK 19\nTICK 1\n"
                 "NETWORK\nTICK 9\nNETWORK\nTICK 1\nSIGNAL Motion.Speed\n"
                 "NM A REQUEST\nSIGNAL Motion.Speed\nTICK 10\nNETWORK\n",
                 NCU_ROUTES=str(policy), NCU_SIGNALS=str(fixtures / "passenger.signals"))
    rows = [line.split() for line in result.splitlines() if line.startswith("NETWORK ")]
    assert len(rows) == 3, result
    assert all(f"periodic={n}" in row for n, row in zip((1, 2, 2), rows)), result
    assert result.count("TX B 100#AA") == 3, result
    assert "quality=OFFLINE" in result and "quality=MISSING" in result, result

# 直接加载 DBC 时默认只采集。命名规则和旧数字规则在同一张表上执行。
dbc = str(fixtures / "whitelist.dbc")
named = str(fixtures / "whitelist.routes")
sample = "CAN A 321#100EFFF6\nSIGNAL Motion.Speed\nSIGNAL Motion.Temperature\n"
result = run(sample + "CAN A 123#0102\nSTATUS\n", NCU_SIGNALS=dbc)
assert "TX " not in result and "quality=VALID value=36" in result and "value=-15" in result, result
result = run(sample + "CAN A 322#01\nSIGNAL Energy.Charging\nCAN A 323#FF\n"
             "CAN A 321#AA\nTICK 5000\nSIGNAL Motion.Speed\nSTATUS\n",
             NCU_SIGNALS=dbc, NCU_ROUTES=named)
assert result.count("TX ") == 1 and "TX B 331#100EFFF6" in result, result
assert "Energy.Charging quality=VALID value=1" in result and "quality=STALE value=-1" in result, result
assert all(k in result for k in ("unmatched=1", "bad_length=1", "collected=2")), result
run("", 1, NCU_ROUTES=named)
run("", 1, NCU_ROUTES=named, NCU_SIGNALS=str(fixtures / "passenger.signals"))
with tempfile.TemporaryDirectory() as folder:
    policy = Path(folder) / "named.routes"
    policy.write_text("BUS A a\nBUS B b\nBUS C c\nCOLLECT A\nCOLLECT C\n"
                      "ROUTE A @Motion BODY B\nROUTE C @Motion BODY B TO=333\n")
    second = Path(folder) / "other.dbc"
    second.write_text("BO_ 804 Motion: 1 Vehicle\n SG_ Speed : 0|8@1+ (1,0) [0|255] \"\" Gateway\n")
    result = run("CAN A 321#100EFFF6\nCAN C 321#100EFFF6\nCAN C 324#07\nSIGNAL C:Motion.Speed\n",
                 NCU_SIGNALS_A=dbc, NCU_SIGNALS_C=str(second), NCU_ROUTES=str(policy))
    assert result.count("TX ") == 2 and "TX B 333#07" in result and "value=7" in result, result
    second.write_text("BO_ 804 Motion: 1 Vehicle\n SG_ Truncated : 0|8@1+\n")
    run("", 1, NCU_SIGNALS_A=dbc, NCU_SIGNALS_C=str(second), NCU_ROUTES=str(policy))
