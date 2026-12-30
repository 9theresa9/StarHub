"""Record the Linux build dependencies and require installed license notices."""
from pathlib import Path
import subprocess

out = Path("quality/licenses")
out.mkdir(parents=True, exist_ok=True)
with Path("quality/packages.tsv").open("w") as inventory:
    inventory.write("package\tversion\tarchitecture\tlicense_notice\n")
    for package in ("libstdc++6", "zlib1g-dev", "libsodium-dev", "libsystemd-dev", "libssl-dev",
                    "libcurl4-openssl-dev", "libmosquitto-dev"):
        info = subprocess.check_output(["dpkg-query", "-W", "-f=${Package}\t${Version}\t${Architecture}",
                                        package], text=True)
        notice = (Path("/usr/share/doc") / package / "copyright").read_bytes()
        if not notice.strip():
            raise SystemExit(f"Missing license notice for {package}")
        path = out / f"{package}.txt"
        path.write_bytes(notice)
        inventory.write(f"{info}\t{path.name}\n")
