"""One NCU1 peer and the same delivery checks for every transport."""
import queue
import time

from host import send


def wait_for(peer, text, command="STATUS", timeout=7):
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        row = send(peer, command)
        if text in row:
            return row
        time.sleep(0.03)
    raise AssertionError((text, row))


def reply(request):
    version, device, nonce, kind, *rest = request.split()
    assert version == "NCU1" and device == "car01" and len(nonce) == 32
    response = {"LOGIN": "LOGIN_OK", "HEARTBEAT": "PONG"}.get(kind)
    if kind == "UPLOAD":
        response = "ACK " + rest[0]
    return f"{version} {device} {nonce} {response}"


class StaleReplies:
    def __init__(self):
        self.uploads = []

    def __call__(self, message):
        answer = reply(message)
        if " UPLOAD " in message:
            self.uploads.append(message)
            if len(self.uploads) == 1:
                return answer.replace("ACK 1", "ACK 2")
            if len(self.uploads) == 2:
                return reply(self.uploads[0])
        return answer


def check_delivery(peer, responder, transport):
    wait_for(peer, "session=2")
    assert f"transport={transport} " in send(peer, "COMM")
    for command in ("ACK 1", "LOGIN_OK", "LINK DOWN"):
        send(peer, command, "REJECTED")
    send(peer, "GNSS 101 202")
    wait_for(peer, "rejected=2", "COMM", timeout=10)
    assert "depth=1" in send(peer, "STATUS")
    status = wait_for(peer, "acked=1")
    assert "timeouts=2" in status and "depth=0" in status, status
    assert len({m.split()[2] for m in responder.uploads}) == 3
    for retry, message in enumerate(responder.uploads):
        assert f" UPLOAD 1 {retry} POSITION " in message
        assert " lat=" not in message and " lon=" not in message


class Commands:
    """Return one command per poll. Store every result for cross-transport checks."""
    def __init__(self, *commands):
        self.pending = queue.Queue()
        self.results = queue.Queue()
        self.uploads = queue.Queue()
        for command in commands:
            self.pending.put(command)

    def __call__(self, request):
        if " UPLOAD " in request:
            self.uploads.put(request)
        if " POLL " not in request:
            return reply(request)
        prefix, body = request.split(" POLL ", 1)
        self.results.put(body)
        try:
            return prefix + " CMD " + self.pending.get_nowait()
        except queue.Empty:
            return prefix + " IDLE"

    def expect(self, start):
        result = self.results.get(timeout=5)
        assert result.startswith(start), (start, result)
        return result
