"""用继承的 Unix 数据报端点演示自定义传输与 DBC 路由，无需网卡或特权。"""
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
DBC = ROOT / "tests/fixtures/whitelist.dbc"
POLICY = ROOT / "examples/pair_gateway/whitelist.routes.in"


def exercise(binary, template, expected=None, *, error=None):
	"""@brief 启动独立网关，按输入顺序核对唯一出口及终止时的分类计数。
	@param[in] binary CMake 构建的示例程序
	@param[in] template 只替换本次套接字编号的路由模板
	@param[in] expected 正常启动时唯一允许的 TX 数据报
	@param[in] error 拒绝启动时预期的错误原因
	"""
	source, ingress = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
	with source, ingress, tempfile.TemporaryDirectory() as folder:
		egress, sink = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
		with egress, sink:
			ingress.setblocking(False)
			egress.setblocking(False)
			source.settimeout(3)
			sink.settimeout(5)
			fds = (ingress.fileno(), egress.fileno())
			policy = Path(folder) / "pair.routes"
			policy.write_text(template.format(source=fds[0], sink=fds[1]))
			command = [binary, DBC, policy]
			if error is not None:
				result = subprocess.run(command, pass_fds=fds, capture_output=True, text=True, timeout=5)
				if result.returncode != 1 or "VCAN READY" in result.stdout or result.stderr.strip() != error:
					raise AssertionError(result)
				return

			# 最后一帧获准转发。收到它时同一入口的前序数据报已全部消费。
			for packet in (b"321#0000000000000000FF", b"323#FF", b"321#00", b"322#01", b"321#100EFFF6"):
				source.sendall(packet)
			with subprocess.Popen(command, pass_fds=fds, stdout=subprocess.PIPE,
								  stderr=subprocess.PIPE, text=True) as child:
				try:
					packet = sink.recv(128)
				except TimeoutError:
					packet = None
				finally:
					child.terminate()
					try:
						output, errors = child.communicate(timeout=4)
					except subprocess.TimeoutExpired:
						child.kill()
						child.wait()
						raise
				if child.returncode or errors or packet != expected:
					raise AssertionError((child.returncode, errors, packet, output))
			sink.setblocking(False)
			try:
				extra = sink.recv(128)
			except BlockingIOError:
				pass
			else:
				raise AssertionError(("unexpected additional output", extra))
			status, = (line for line in output.splitlines() if line.startswith("STATUS "))
			counts = dict(item.split("=") for item in status.split()[1:])
			for key, value in dict(rx=4, unmatched=1, observed=1, bad_length=1, tx=1, tx_fail=0,
								   collected=2, decode_errors=1).items():
				if int(counts[key]) != value:
					raise AssertionError(status)
			if "port_invalid_A=1" not in output.split():
				raise AssertionError(output)
			print(packet.decode("ascii"))
			print(status)


def main(binary):
	"""@brief 用同一驱动验证白名单、目标改写和启动拒绝，无需修改网关代码。"""
	template = POLICY.read_text()
	guide = (ROOT / "docs/interfaces/gateway-extensions.md").read_text()
	if "```text\n" + template + "```" not in guide:
		raise AssertionError("documented route template differs from the example")
	exercise(binary, template, b"TX B 331#100EFFF6")
	exercise(binary, template.replace("TO=331", "TO=441"), b"TX B 441#100EFFF6")
	exercise(binary, template.replace("@Motion", "@Missing"), error="unknown or invalid DBC frame in gateway policy")
	exercise(binary, template.replace("{sink}", "{sink} RX"), error="invalid gateway policy")
	exercise(binary, template.replace("{sink}", "{sink} FD"), error="incompatible frame port")


if __name__ == "__main__":
	main(sys.argv[1])
