"""Common nearest-rank statistics for IPC and isolated SocketCAN measurements."""


def summary(samples):
    ordered = sorted(samples)
    if not ordered or ordered[0] < 0:
        raise ValueError("expected non-negative measurements")
    count = len(ordered)
    points = {f"p{percent}": ordered[(count * percent + 99) // 100 - 1] for percent in (50, 95, 99)}
    return dict(count=count, **points, maximum=ordered[-1])
