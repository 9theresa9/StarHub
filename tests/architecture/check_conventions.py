"""Small source checks for the hand-written gateway. No compiler required."""
from pathlib import Path
import re

project = Path(__file__).resolve().parents[2] / "Project"
# 仅检查已按契约整理的模块，避免把旧应用的历史欠账标为已解决。
contracts = ("Application/", "RTE/", "BSW/Communication/", "Platform/Linux/can/",
             "Platform/Linux/device/", "Platform/Linux/ethernet/", "Platform/Linux/storage/",
             "Platform/Linux/bench/commands.cpp", "Platform/Linux/communication/",
             "Platform/Linux/recorder/capture.cpp", "Platform/Linux/recorder/storage.cpp", "Platform/Linux/ipc/", "Platform/Linux/os/", "System/")
label = re.compile(r"^(?P<indent>\t+)(?:case [\w:]+|default):(?:\s*//.*)?$")
signature = re.compile(r"^[a-zA-Z_][\w:<>, &*~]*\(")
checked = branches = 0

for source in sorted(project.rglob("*.cpp")):
    relative = source.relative_to(project).as_posix()
    lines = source.read_text().splitlines()
    for index, line in enumerate(lines):
        place = f"{relative}:{index + 1}"
        if line.lstrip().startswith(("case ", "default:")):
            match = label.fullmatch(line)
            if not match:
                raise SystemExit(f"{place}: keep the case label on its own line")
            indent = match["indent"]
            following = lines[index + 1]
            if following != indent + "{" and not label.fullmatch(following):
                raise SystemExit(f"{place}: group labels or open a separate block")
            if not label.fullmatch(lines[index - 1]) and lines[index - 1].strip() and \
                    not lines[index - 1].startswith(indent[:-1] + "switch ("):
                raise SystemExit(f"{place}: separate case blocks with an empty line")
            branches += 1

        if not relative.startswith(contracts) or not signature.match(line) or line.endswith(";"):
            continue
        before = index - 1
        while before >= 0 and lines[before].startswith("template<"):
            before -= 1
        if before < 0 or not lines[before].endswith("*/"):
            raise SystemExit(f"{place}: missing function contract")
        while before > 0 and not lines[before].startswith("/**"):
            before -= 1
        doc = "\n".join(lines[before:index])
        if "@brief" not in doc or not re.search(r"[\u4e00-\u9fff]", doc):
            raise SystemExit(f"{place}: describe the function in Chinese")
        head = "\n".join(lines[index:index + 10]).split("\n{", 1)[0]
        for param in re.findall(r"@param\[[^]]+\]\s+(\w+)", doc):
            if not re.search(rf"\b{param}\b", head):
                raise SystemExit(f"{place}: unknown documented parameter {param}")
        checked += 1

print(f"Checked {checked} gateway function comments and {branches} case labels")
