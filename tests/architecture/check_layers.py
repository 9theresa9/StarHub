"""Check project includes, per-service isolation and layer ownership."""
from pathlib import Path
import re

project = Path(__file__).resolve().parents[2] / "Project"
allowed = {
    "Application": {"Application", "RTE/ports.hpp"},
    "BSW": {"BSW", "RTE/ports.hpp"},
    "Config": {"Config", "BSW/Communication/types.hpp", "BSW/Diagnostics/events.hpp"},
    "RTE": {"RTE", "Application", "BSW"},
    "Platform": {"Platform", "BSW", "RTE"},
    "System": {"System", "RTE", "Platform", "BSW/Storage/nvm.hpp"},
}
linux = {"sys", "net", "linux", "unistd.h", "fcntl.h", "netinet", "arpa"}
entry = project.parent / "main.cpp"
if not entry.is_file() or (project.parent / "main.c").exists():
    raise SystemExit("Expected a single C++ entry point in main.cpp")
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
    includes = re.findall(r'^\s*#\s*include\s*([<"])([^>"]+)', source.read_text(), re.M)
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
        if not (project / dep).is_file():
            raise SystemExit(f"Missing project header in {relative}: {name}")
        if not ({top, name} & allowed[layer]) or relative == Path("RTE/ports.hpp"):
            raise SystemExit(f"Invalid layer dependency: {relative} -> {name}")
        if layer == top == "Application" and relative.parts[1] != dep.parts[1]:
            raise SystemExit(f"Direct service dependency: {relative} -> {name}")

if missing := allowed.keys() - seen:
    raise SystemExit(f"Missing source layers: {sorted(missing)}")
for service in (project / "Application").iterdir():
    if not service.is_dir() or not service.name.endswith("_service"):
        raise SystemExit(f"Expected service directory: {service}")
    for suffix in (".cpp", ".hpp"):
        if not (service / (service.name + suffix)).is_file():
            raise SystemExit(f"Missing service entry point for {service.name}: {suffix}")
print("CP include boundaries and service layout passed")
