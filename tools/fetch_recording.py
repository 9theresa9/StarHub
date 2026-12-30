"""Download a closed recording via an existing read-only SFTP account."""
import argparse
import gzip
from pathlib import Path, PurePosixPath
import re
import stat
import paramiko
from can_logs import HEADER, publish


def fetch(host, port, user, key, known_hosts, remote, output):
    path = PurePosixPath(remote)
    if (not path.is_absolute() or ".." in path.parts or not re.fullmatch(
            r"ncu-(?:event-\d+-\d+(?:-manual|-impact|-sos)+(?:-partial)?\.csv\.gz"
            r"|archive-\d+-\d+\.csv(?:\.gz)?|can-\d+\.csv\.gz)", path.name)):
        raise ValueError("expected absolute archive or event path")
    if (path.suffix == ".gz") != (output.suffix == ".gz"):
        raise ValueError("keep the remote compression suffix")
    with publish(output) as local, paramiko.SSHClient() as client:
        client.load_host_keys(str(known_hosts))
        client.set_missing_host_key_policy(paramiko.RejectPolicy())
        client.connect(host, port=port, username=user, key_filename=str(key), timeout=10,
                       auth_timeout=10, banner_timeout=10, channel_timeout=10,
                       allow_agent=False, look_for_keys=False)
        with client.open_sftp() as sftp:
            sftp.get_channel().settimeout(15)
            before = sftp.lstat(remote)
            if not stat.S_ISREG(before.st_mode) or not 0 < before.st_size <= 2**32:
                raise ValueError("expected regular recording up to 4 GiB")
            with sftp.open(remote, "rb") as src, local.open("xb") as dst:
                remaining = before.st_size
                while remaining:
                    chunk = src.read(min(65536, remaining))
                    if not chunk:
                        raise EOFError("short download")
                    dst.write(chunk)
                    remaining -= len(chunk)
                if src.read(1):
                    raise ValueError("recording grew during transfer")
            after = sftp.lstat(remote)
            if (before.st_mode, before.st_size, before.st_mtime) != (after.st_mode, after.st_size, after.st_mtime):
                raise ValueError("recording changed during transfer")
        opener = gzip.open if path.suffix == ".gz" else open
        with opener(local, "rb") as stream:
            if stream.readline(len(HEADER) + 2) != HEADER.encode() + b"\n":
                raise ValueError("unexpected recording header")
            while stream.read(65536):
                pass


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host")
    parser.add_argument("remote")
    parser.add_argument("output", type=Path)
    parser.add_argument("--user", required=True)
    parser.add_argument("--key", type=Path, required=True)
    parser.add_argument("--known-hosts", type=Path, required=True)
    parser.add_argument("--port", type=int, default=22)
    try:
        fetch(**vars(parser.parse_args()))
    except (ValueError, OSError, paramiko.SSHException, EOFError) as exc:
        parser.error(str(exc))
