#include "aaaaa.h"
#include "../include/distrib.hpp"
#include <c/consio.h>
#include <c/ustring.h>
#include <c/ISO_IEC_STD/errno.h>

#if CONFIG_ENABLE_DISTRIBUTED
static const char* SerialModeName(uint32 mode) {
	switch (static_cast<SerialType>(mode)) {
	case SerialType::Debug: return "Debug";
	case SerialType::Terminal: return "Terminal";
	case SerialType::Distributed: return "Distributed";
	case SerialType::Echo: return "Echo";
	case SerialType::Device: return "Device";
	default: return "Unknown";
	}
}
static bool ReceiveReply(DistribMsg expected, void* data, stduint length) {
	for (;;) {
		CommMsg msg{};
		msg.data.address = _IMM(data);
		msg.data.length = length;
		const auto result = static_cast<stdsint>(syscall(syscall_t::COMM, COMM_RECV, Task_Distrib, _IMM(&msg)));
		if (result == -EINTR) continue;
		if (result) {
			outsfmt("chserial: IPC receive failed (%d)\n", (int)result);
			return false;
		}
		if (msg.src == Task_Distrib && msg.type == _IMM(expected)) return true;
		outsfmt("chserial: unexpected IPC reply\n");
		return false;
	}
}
#endif

int main(int argc, char** argv) {
	const bool acquire = argc >= 2 && !StrCompare(argv[1], "distributed");
	const bool release = argc >= 2 && !StrCompare(argv[1], "release");
	const bool status = argc >= 2 && !StrCompare(argv[1], "status");
	const bool explicit_device = argc == 4 && !StrCompare(argv[2], "--device");
	if ((!status && !acquire && !release) || (release && !explicit_device) || (argc != 2 && !explicit_device)) {
		outsfmt("Usage: chserial distributed [--device /.dev/PATH]\n       chserial status [--device /.dev/PATH]\n       chserial release --device /.dev/PATH\n");
		return 1;
	}
#if CONFIG_ENABLE_DISTRIBUTED
	DistribSerialQuery query{};
	if (explicit_device) {
		query.path_address = _IMM(argv[3]);
		query.path_length = StrLength(argv[3]);
		if (!query.path_length || query.path_length >= DistribSerialPathCapacity || StrCompareN(argv[3], "/.dev/", 6)) {
			outsfmt("chserial: expected a /.dev/ path shorter than %u bytes\n", (unsigned)DistribSerialPathCapacity);
			return 1;
		}
	}

	CommMsg msg{};
	DistribMsg request = DistribMsg::QuerySerial;
	if (acquire) request = DistribMsg::AcquireSerial;
	if (release) request = DistribMsg::ReleaseSerial;
	msg.type = _IMM(request);
	msg.data.address = _IMM(&query);
	msg.data.length = sizeof(query);
	const auto sent = static_cast<stdsint>(syscall(syscall_t::COMM, COMM_SEND, Task_Distrib, _IMM(&msg)));
	if (sent) {
		outsfmt("chserial: IPC send failed (%d)\n", (int)sent);
		return 1;
	}

	if (release) {
		int32 result = -EIO;
		if (!ReceiveReply(DistribMsg::ReleaseSerialAck, &result, sizeof(result))) return 1;
		if (result == -ENOTCONN) outsfmt("chserial: port is not claimed\n");
		else if (result == -EPERM) outsfmt("chserial: releasing a port requires root\n");
		else if (result < 0) outsfmt("chserial: release failed (%d)\n", (int)result);
		else if (result > 0) outsfmt("chserial: port released, %u buffered output bytes unsent\n", (unsigned)result);
		else outsfmt("chserial: port released\n");
		return result < 0 ? 1 : 0;
	}

	DistribSerialInfo info{};
	if (!ReceiveReply(acquire ? DistribMsg::AcquireSerialAck : DistribMsg::QuerySerialAck, &info, sizeof(info))) return 1;
	if (info.status) {
		if (!explicit_device && info.status == -ENOTTY)
			outsfmt("chserial: current terminal is not a supported serial port; use --device /.dev/PATH\n");
		else if (info.status == -EBUSY)
			outsfmt("chserial: port already claimed by TID %[u]\n", info.requester_tid);
		else if (info.status == -ENODEV)
			outsfmt("chserial: port unavailable\n");
		else if (info.status == -ENOTSUP)
			outsfmt("chserial: takeover unsupported for this port or mode\n");
		else
			outsfmt("chserial: %s failed (%d)\n", acquire ? "takeover" : "serial query", (int)info.status);
		return 1;
	}
	if (acquire) {
		int32 ended = -EIO;
		if (!ReceiveReply(DistribMsg::SerialEnded, &ended, sizeof(ended))) return 1;
		if (ended < 0) outsfmt("chserial: takeover ended (%d)\n", (int)ended);
		else if (ended > 0) outsfmt("chserial: %u buffered output bytes unsent\n", (unsigned)ended);
		return ended < 0 ? 1 : 0;
	}
	info.name[sizeof(info.name) - 1] = '\0';
	outsfmt("port: %s\navailable: %s\nmode: %s\n", info.name, info.available ? "yes" : "no", SerialModeName(info.mode));
	if (info.has_vtty) outsfmt("vtty: %u\n", (unsigned)info.vtty_id);
	else outsfmt("vtty: none\n");
	if (info.mode == static_cast<uint32>(SerialType::Distributed)) {
		outsfmt("owner tid: %[u]\nrx bytes: %u\nrx dropped: %u\nold output dropped: %u\n",
			info.requester_tid, (unsigned)info.received_bytes, (unsigned)info.dropped_rx, (unsigned)info.dropped_output);
	}
	return 0;
#else
	outsfmt("chserial: distributed service disabled\n");
	return 1;
#endif
}
