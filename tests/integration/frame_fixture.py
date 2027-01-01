"""慢盘测试与故障注入共用的虚拟帧端口，仅在隔离命名空间使用 vCAN。"""
from contextlib import contextmanager
import socket
import struct


def can_frame(identifier, data):
	"""@brief 按实际载荷长度编码经典 SocketCAN 数据帧。"""
	assert len(data) <= 8
	return struct.pack("=IB3x8s", identifier, len(data), data)


@contextmanager
def frame_pair(folder, vcan):
	"""@brief 创建 A 端发送和 B 端接收套接字，退出上下文时关闭。
	@param[in] folder 调用方持有的临时目录，保存回环路由表
	@param[in] vcan 仅在隔离的虚拟 CAN 命名空间中启用
	@return 源端、接收端和启动服务所需的路由配置
	"""
	if vcan:
		with socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as source, \
			socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as sink:
			source.bind(("vcan0",))
			sink.bind(("vcan1",))
			yield source, sink, {}
		return
	with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as source, \
		socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sink:
		policy = folder / "loopback.routes"
		with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as a, \
			socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as b:
			for sock in (a, b, source, sink):
				sock.bind(("127.0.0.1", 0))
			source.connect(a.getsockname())
			sink.connect(b.getsockname())
			policy.write_text(f"UDP A {a.getsockname()[1]} {source.getsockname()[1]} RAW\n"
							f"UDP B {b.getsockname()[1]} {sink.getsockname()[1]} RAW\n"
							"COLLECT A\nROUTE A 125 2 BODY B\nROUTE A 123 2 DRIVE B\n")
		yield source, sink, dict(NCU_ROUTES=str(policy))


def encode_frame(vcan, identifier, data):
	"""@brief 为当前台架选择经典 CAN 或 UDP RAW 封装。"""
	if vcan:
		return can_frame(identifier, data)
	return struct.pack("!HBB", identifier, 0, len(data)) + data
