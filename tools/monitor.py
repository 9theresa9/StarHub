"""Read StarHub shared counters or export a single OBSERVE snapshot."""
import argparse
import array
import fcntl
import json
import mmap
import os
import socket
import struct
import sys
import time

if __package__:
    from . import observability
else:
    import observability

LAYOUT = struct.Struct("<12Q")
FIELDS = ("sequence", "version", "ms", "rx", "tx", "tx_fail", "blocked",
          "rejected", "unmatched", "observed", "bad_length", "stopped")


def attach(peer):
    """Receive one sealed read-only memfd over an authenticated local control socket."""
    peer.sendall(b"MONITOR")
    descriptors = array.array("i")
    try:
        data, ancillary, flags, _ = peer.recvmsg(4096, socket.CMSG_SPACE(descriptors.itemsize),
                                                socket.MSG_CMSG_CLOEXEC)
        for level, kind, body in ancillary:
            if (level, kind) == (socket.SOL_SOCKET, socket.SCM_RIGHTS):
                descriptors.frombytes(body)
        if not data or flags & (socket.MSG_CTRUNC | socket.MSG_TRUNC) or data in (b"REJECTED", b"OK"):
            raise RuntimeError("monitor unavailable")
        if len(descriptors) != 1 or data != b"MONITOR 1":
            raise RuntimeError("invalid monitor reply")
        for _ in range(64):
            packet = peer.recv(4096)
            if packet == b"OK":
                break
            if not packet or packet == b"REJECTED":
                raise RuntimeError("monitor acknowledgement missing")
        else:
            raise RuntimeError("monitor response budget exceeded")
        fd = descriptors[0]
        seals = fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_GROW | fcntl.F_SEAL_SEAL | 0x10
        if (os.fstat(fd).st_size != LAYOUT.size or fcntl.fcntl(fd, fcntl.F_GETFL) & os.O_ACCMODE
                or fcntl.fcntl(fd, fcntl.F_GET_SEALS) & seals != seals):
            raise RuntimeError("unexpected shared page permissions")
        return mmap.mmap(fd, LAYOUT.size, access=mmap.ACCESS_READ)
    finally:
        for fd in descriptors:
            os.close(fd)


def snapshot(page):
    """Check for overlap with the single writer and reject inconsistent samples."""
    for _ in range(32):
        before, = struct.unpack_from("<Q", page)
        values = LAYOUT.unpack_from(page)
        after, = struct.unpack_from("<Q", page)
        if before == after == values[0] and not before & 1:
            if values[1] != 1 or values[3] != sum(values[4:11]):
                raise ValueError("unsupported layout or inconsistent frame count")
            return dict(zip(FIELDS, values))
    raise RuntimeError("writer busy or interrupted")


def observe(peer):
    """@brief 仅读取一次 OBSERVE 请求，拒绝截断、断连和缺失的完成回执。
    @param[in] peer 调用者独占并已设置超时的本机控制连接
    @return 经过完整性校验的结构化快照
    """
    peer.sendall(b"OBSERVE")
    lines = []
    for _ in range(64):
        packet, _, flags, _ = peer.recvmsg(8192)
        if not packet or flags & (socket.MSG_TRUNC | socket.MSG_CTRUNC) or packet == b"REJECTED":
            raise RuntimeError("OBSERVE unavailable or incomplete")
        if packet == b"OK":
            return observability.snapshot(lines, service=True)
        lines.append(packet.decode("utf-8"))
    raise RuntimeError("OBSERVE response budget exceeded")


def export(data, format_name):
    """@brief 整份文档完成编码后再输出，固定使用 UTF-8 和 LF。"""
    sys.stdout.buffer.write(observability.render(data, format_name).encode("utf-8"))


def main():
    """@brief 默认保留版本一共享页采样，指定格式时只导出一次组合快照。"""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("socket", help="abstract socket name without @, or - for replay with --format")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--samples", type=int, default=1)
    mode.add_argument("--format", choices=("json", "prometheus"))
    args = parser.parse_args()
    if not 1 <= args.samples <= 36000:
        parser.error("samples must be in [1, 36000]")
    if args.format and args.socket == "-":
        export(observability.snapshot(sys.stdin), args.format)
        return
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as peer:
        peer.settimeout(5)
        peer.connect("\0" + args.socket)
        credentials = peer.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, struct.calcsize("iII"))
        if struct.unpack("iII", credentials)[1] != os.geteuid():
            raise PermissionError("control server is owned by a different user")
        if args.format:
            data = observe(peer)
        else:
            page = attach(peer)
    if args.format:
        export(data, args.format)
        return
    with page:
        for index in range(args.samples):
            if index:
                time.sleep(0.1)
            row = snapshot(page)
            print(json.dumps(row), flush=True)
            if row["stopped"]:
                break


if __name__ == "__main__":
    main()
