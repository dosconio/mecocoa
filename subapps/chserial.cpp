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
#endif

int main(int argc, char** argv) {
	const bool probe = argc == 2 && !StrCompare(argv[1], "distributed");
	const bool current = argc == 2 && !StrCompare(argv[1], "status");
	const bool explicit_device = argc == 4 && !StrCompare(argv[1], "status") && !StrCompare(argv[2], "--device");
	if (!probe && !current && !explicit_device) {
		outsfmt("Usage: chserial distributed\n       chserial status [--device /.dev/PATH]\n");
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
	msg.type = _IMM(probe ? DistribMsg::Probe : DistribMsg::QuerySerial);
	if (!probe) {
		msg.data.address = _IMM(&query);
		msg.data.length = sizeof(query);
	}
	const auto sent = static_cast<stdsint>(syscall(syscall_t::COMM, COMM_SEND, Task_Distrib, _IMM(&msg)));
	if (sent) {
		outsfmt("chserial: IPC send failed (%d)\n", (int)sent);
		return 1;
	}

	DistribSerialInfo info{};
	msg.data.address = probe ? 0 : _IMM(&info);
	msg.data.length = probe ? 0 : sizeof(info);
	const auto received = static_cast<stdsint>(syscall(syscall_t::COMM, COMM_RECV, Task_Distrib, _IMM(&msg)));
	if (received) {
		outsfmt("chserial: IPC receive failed (%d)\n", (int)received);
		return 1;
	}
	const auto expected = probe ? DistribMsg::ProbeAck : DistribMsg::QuerySerialAck;
	if (msg.src != Task_Distrib || msg.type != _IMM(expected)) {
		outsfmt("chserial: unexpected IPC reply\n");
		return 1;
	}
	if (probe) {
		outsfmt("chserial: Task_Distrib replied\n");
		return 0;
	}
	if (info.status) {
		if (current && info.status == -ENOTTY)
			outsfmt("chserial: current terminal is not a supported serial port; use --device /.dev/PATH\n");
		else
			outsfmt("chserial: serial query failed (%d)\n", (int)info.status);
		return 1;
	}
	info.name[sizeof(info.name) - 1] = '\0';
	outsfmt("port: %s\navailable: %s\nmode: %s\n", info.name, info.available ? "yes" : "no", SerialModeName(info.mode));
	if (info.has_vtty) outsfmt("vtty: %u\n", (unsigned)info.vtty_id);
	else outsfmt("vtty: none\n");
	return 0;
#else
	outsfmt("chserial: distributed service disabled\n");
	return 1;
#endif
}
