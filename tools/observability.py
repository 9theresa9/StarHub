"""从一次 OBSERVE 响应生成 JSON 或 Prometheus 0.0.4 文本。"""
import json
import re

OUTCOMES = ("tx", "tx_fail", "blocked", "rejected", "unmatched", "observed", "bad_length")
PORT_FIELDS = ("sent", "errors", "inhibited", "usable")
PLATFORM = ("kernel_lost", "forwarded_copies", "reply_peak", "storage_peak", "log_peak")


def pairs(text):
	"""@brief 解析一行键值，重复或残缺字段不能覆盖已读取的计数。"""
	result = {}
	for token in text.split():
		key, sep, value = token.partition("=")
		if not sep or not key or not value or key in result:
			raise ValueError("invalid snapshot field")
		result[key] = value
	return result


def number(row, key):
	"""@brief 仅允许完整无符号整数，缺失的观测不能补零。"""
	value = row.get(key, "")
	if not re.fullmatch(r"[0-9]{1,20}", value) or int(value) >= 1 << 64:
		raise ValueError(f"invalid counter: {key}")
	return int(value)


def diagnostics(pdu):
	"""@brief 解码 Dcm 的 59 02 响应，保留历史故障和三字节码的前导零。"""
	if not re.fullmatch(r"5902[0-9A-F]{2}(?:[0-9A-F]{8})*", pdu):
		raise ValueError("invalid DTC response")
	mask = int(pdu[4:6], 16)
	codes = {}
	for offset in range(6, len(pdu), 8):
		code = pdu[offset:offset + 6]
		status = int(pdu[offset + 6:offset + 8], 16)
		if code in codes or not status or status & ~mask:
			raise ValueError("invalid DTC status or duplicate code")
		codes[code] = dict(code=code, status=status, active=bool(status & 1), history=bool(status & 32))
	return dict(available_mask=mask, codes=[codes[key] for key in sorted(codes)])


def snapshot(lines, *, service=False):
	"""@brief 严格读取一次组合响应，跳过异步上报和其他回放输出。
	@param[in] lines 文本行迭代器，每包一行
	@param[in] service 常驻服务必须同时返回平台指标
	@return 同一事件边界的计数、通道、队列及 DTC 结构
	"""
	rows = {}
	for line in lines:
		name, _, body = line.rstrip("\r\n").partition(" ")
		if name not in ("STATUS", "OUTBOX", "BUSES", "DTC_LIST", "METRICS"):
			continue
		if name in rows:
			raise ValueError("multiple snapshots or duplicate rows")
		rows[name] = body
	if not {"STATUS", "OUTBOX", "BUSES", "DTC_LIST"} <= rows.keys() or (service and "METRICS" not in rows):
		raise ValueError("incomplete OBSERVE response")

	status = pairs(rows["STATUS"])
	frames = {key: number(status, key) for key in ("rx", *OUTCOMES, "collected", "decode_errors")}
	if frames["rx"] != sum(frames[key] for key in OUTCOMES):
		raise ValueError("inconsistent frame count")
	frames["dropped"] = sum(frames[key] for key in ("blocked", "rejected", "unmatched", "bad_length"))

	ports = pairs(rows["BUSES"])
	buses = {}
	for bus in sorted(key for key in ports if re.fullmatch("[A-Z]", key)):
		buses[bus] = {key: number(ports, key + "_" + bus) for key in PORT_FIELDS}
		buses[bus]["state"] = ports[bus]
		if buses[bus]["usable"] > 1:
			raise ValueError("invalid bus availability")
	if any(key.startswith(("sent_", "errors_", "inhibited_", "usable_")) and
		   key.rsplit("_", 1)[1] not in buses for key in ports):
		raise ValueError("missing bus state")
	frames["sent_copies"] = sum(port["sent"] for port in buses.values())

	queue = {key: number(status, key) for key in ("depth", "queued", "dropped", "uploads", "acked", "timeouts")}
	outbox = pairs(rows["OUTBOX"])
	queue.update({key: number(outbox, key) for key in ("peak", "capacity", "in_flight", "retries")})
	if (not queue["in_flight"] <= queue["depth"] <= queue["peak"] <= queue["capacity"]
			or queue["in_flight"] > 1 or (queue["retries"] and not queue["in_flight"])):
		raise ValueError("inconsistent outbox")
	platform = None
	if "METRICS" in rows:
		metrics = pairs(rows["METRICS"])
		platform = {key: number(metrics, key) for key in PLATFORM}
	return dict(schema=1, ms=number(status, "ms"), frames=frames, buses=buses, outbox=queue,
				dtc=diagnostics(rows["DTC_LIST"]), platform=platform)


def escape(text):
	"""@brief 按文本暴露格式转义 HELP 及标签共有的反斜杠和换行。"""
	return text.replace("\\", "\\\\").replace("\n", "\\n")


def prometheus(data):
	"""@brief 固定指标名，按族连续写入元数据和唯一的标签组合，末行以 LF 结束。"""
	lines = []

	def family(name, help_text, samples, counter=False):
		"""@brief 仅对有值的指标族输出一次 HELP 与 TYPE，标签值单独转义。"""
		if not samples:
			return
		metric = "starhub_" + name + ("_total" if counter else "")
		kind = "counter" if counter else "gauge"
		lines.extend([f"# HELP {metric} {escape(help_text)}", f"# TYPE {metric} {kind}"])
		for labels, value in samples:
			tags = []
			for key, text in sorted(labels.items()):
				quoted = escape(text).replace('"', '\\"')
				tags.append(f'{key}="{quoted}"')
			suffix = "{" + ",".join(tags) + "}" if tags else ""
			lines.append(f"{metric}{suffix} {int(value)}")

	for key, value in data["frames"].items():
		family("frames_" + key, "Gateway frame count: " + key + ".", [({}, value)], True)
	for key, value in data["outbox"].items():
		family("outbox_" + key, "Outbox " + key + ".", [({}, value)],
			   key in ("queued", "dropped", "uploads", "acked", "timeouts"))
	for key, value in (data["platform"] or {}).items():
		family("platform_" + key, "Linux measurement: " + key + ".", [({}, value)],
			   key in ("kernel_lost", "forwarded_copies"))
	for key in PORT_FIELDS:
		family("bus_" + key, "CAN outlet " + key + ".",
			   [({"bus": bus}, port[key]) for bus, port in data["buses"].items()], key != "usable")
	family("bus_state", "Current controller state.",
		   [({"bus": bus, "state": port["state"]}, 1) for bus, port in data["buses"].items()])
	codes = data["dtc"]["codes"]
	family("dtc_count", "Current or stored diagnostic trouble codes.", [({}, len(codes))])
	for key in ("status", "active", "history"):
		family("dtc_" + key, "UDS trouble code " + key + ".",
			   [({"code": item["code"]}, item[key]) for item in codes])
	return "\n".join(lines) + "\n"


def render(data, format_name):
	"""@brief 生成单份完整文档，调用者负责写入标准输出。"""
	if format_name == "json":
		return json.dumps(data, sort_keys=True, allow_nan=False) + "\n"
	if format_name == "prometheus":
		return prometheus(data)
	raise ValueError("unknown output format")
