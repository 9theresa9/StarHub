"""Check project includes, per-service isolation and layer ownership."""
from collections import Counter
from pathlib import Path
import re

project = Path(__file__).resolve().parents[2] / "Project"
allowed = {
    "Application": {"Application", "RTE/ports.hpp"},
    "BSW": {"BSW", "RTE/ports.hpp"},
    "Config": {"Config", "BSW/Communication/routes.hpp", "BSW/Communication/types.hpp", "BSW/Diagnostics/events.hpp"},
    "RTE": {"RTE", "Application", "BSW"},
    "Platform": {"Platform", "BSW", "RTE", "Config/schedule.hpp", "Config/network.hpp"},
    "System": {"System", "RTE", "Platform", "BSW/Storage/nvm.hpp"},
}
linux = {"sys", "net", "linux", "unistd.h", "fcntl.h", "netinet", "arpa"}
entry = project.parent / "main.cpp"
if not entry.is_file() or (project.parent / "main.c").exists():
    raise SystemExit("Expected a single C++ entry point in main.cpp")
# 源清单也要受检。否则重构后少链接一个实现文件，单看头文件无法发现。
manifest = (project / "CMakeLists.txt").read_text()
root_manifest = (project.parent / "CMakeLists.txt").read_text()
listed = Counter(re.findall(r"[\w/]+\.cpp\b", manifest))
listed.update(re.findall(r"Project/([\w/]+\.cpp)\b", root_manifest))
actual = {str(source.relative_to(project)) for source in project.rglob("*.cpp")}
if set(listed) != actual or any(count != 1 for count in listed.values()):
    raise SystemExit(f"CMake source mismatch: {actual ^ set(listed)}, duplicates: {listed - Counter(actual)}")
core = re.search(r"add_library\(ncu_gateway_core STATIC([^)]*)\)", manifest)
if not core:
    raise SystemExit("Gateway core target missing")
portable = set(re.findall(r"[\w/]+\.cpp\b", core[1]))
roots = portable | {"System/core.cpp", "Platform/Linux/can/standalone.cpp",
                    "Platform/Linux/can/frame_port.cpp", "Platform/Linux/can/matrices.cpp", "Platform/Linux/can/udp.cpp",
                    "Platform/Linux/can/socketcan.cpp", "Platform/Linux/can/text.cpp",
                    "Platform/Linux/os/fd.cpp", "Platform/Linux/os/profile.cpp", "Platform/Linux/storage/files.cpp"}
dependencies = {}
seen = set()
for source in sorted(project.rglob("*")):
    if source.suffix == ".c":
        raise SystemExit(f"Expected C++ implementation: {source}")
    if source.suffix not in {".cpp", ".hpp", ".h"}:
        continue
    relative = source.relative_to(project)
    layer = relative.parts[0]
    if layer not in allowed:
        raise SystemExit(f"Unknown source layer in {relative}")
    seen.add(layer)
    dependencies[str(relative)] = set()
    text = source.read_text()
    if layer != "Platform" and re.search(r"^\s*#include\s*<(thread|future|filesystem|poll.h|signal.h)>", text, re.M):
        raise SystemExit(f"OS service must remain behind a platform port: {relative}")
    if str(relative) != "Platform/Linux/os/profile.cpp" and re.search(r"\bgetenv\s*\(", text):
        raise SystemExit(f"Read startup options through the shared profile: {relative}")
    if str(relative).startswith("Platform/Linux/communication/") and "RTE/runtime.hpp" in text:
        raise SystemExit(f"Communication must use SessionPort: {relative}")
    if relative.stem == "pdur" and re.search(r"Medium::|\.driver\b|\.device\(|socketcan|<sys/", text):
        raise SystemExit("Route policy cannot select platform drivers")
    if str(relative) == "Platform/Linux/communication/client.cpp" and re.search(
            r"make_(https|mqtt|gatt)\b|Protocol::|#include <(curl|mosquitto)", text):
        raise SystemExit("Communication session must use the selected transport factory")
    if relative.stem == "pdur" and any(x in text for x in ("database.hpp", "com.hpp", "Database::")):
        raise SystemExit("PduR may not acquire a signal database")
    if str(relative) in ("Platform/Linux/os/reactor.cpp", "Platform/Linux/bench/replay.cpp") and \
            "storage/checkpoint.hpp" in text:
        raise SystemExit("Use the checkpoint port in the reactor and replay")
    if relative == Path("Platform/Linux/os/reactor.cpp") and re.search(r"\b(?:fsync|commit|signed_image|load_secret)\s*\(", text):
        raise SystemExit("Blocking file operation in the product event loop")
    includes = re.findall(r'^\s*#\s*include\s*([<"])([^>"]+)', text, re.M)
    for delimiter, name in includes:
        dep = Path(name)
        top = dep.parts[0]
        if dep.is_absolute() or ".." in dep.parts or name != str(dep):
            raise SystemExit(f"Invalid include in {relative}: {name}")
        if layer != "Platform" and top in linux:
            raise SystemExit(f"Linux header in {relative}: {name}")
        if str(relative) in {"Platform/Linux/ble/gatt.cpp", "Platform/Linux/cloud/https.cpp",
                             "Platform/Linux/cloud/mqtt.cpp"} and top == "RTE":
            raise SystemExit(f"Transport must use the common exchange interface: {relative}")
        if delimiter == "<" and top not in allowed:
            continue
        dependencies[str(relative)].add(name)
        if relative.parts[:3] == ("Platform", "Linux", "ethernet") and name.startswith("Platform/Linux/") and not name.startswith(
                ("Platform/Linux/ethernet/", "Platform/Linux/os/fd.hpp", "Platform/Linux/storage/files.hpp")):
            raise SystemExit(f"Product dependency in Ethernet adapter: {name}")
        if str(relative).startswith("Platform/Linux/ethernet/") and name.startswith("RTE/") and name != "RTE/ethernet.hpp":
            raise SystemExit(f"Ethernet must use the read-only port: {relative}")
        if not (project / dep).is_file():
            raise SystemExit(f"Missing project header in {relative}: {name}")
        if not ({top, name} & allowed[layer]) or relative == Path("RTE/ports.hpp"):
            raise SystemExit(f"Invalid layer dependency: {relative} -> {name}")
        if layer == top == "Application" and relative.parts[1] != dep.parts[1]:
            raise SystemExit(f"Direct service dependency: {relative} -> {name}")

for root in roots:
    todo = [root]
    visited = set()
    while todo:
        path = todo.pop()
        if path in visited:
            continue
        visited.add(path)
        if (path.startswith(("BSW/Security/", "BSW/Diagnostics/", "BSW/Storage/"))
                or path.startswith("Application/") and not path.startswith("Application/gateway_service/")
                or path.startswith("RTE/") and Path(path).stem not in {"gateway", "ports", "scheduler"}
                or root in portable and path.startswith(("Platform/", "System/"))):
            raise SystemExit(f"Non-core dependency: {root} -> {path}")
        todo.extend(dependencies[path])

if missing := allowed.keys() - seen:
    raise SystemExit(f"Missing source layers: {sorted(missing)}")
for service in (project / "Application").iterdir():
    if not service.is_dir() or not service.name.endswith("_service"):
        raise SystemExit(f"Expected service directory: {service}")
    for suffix in (".cpp", ".hpp"):
        if not (service / (service.name + suffix)).is_file():
            raise SystemExit(f"Missing service entry point for {service.name}: {suffix}")
print(f"CP boundaries, {len(roots)} core roots and {len(actual)} source registrations passed")
