// ASCII g++ TAB4 LF
// AllAuthor: @ArinaMgk
// ModuTitle: [Service] Distributed System Module
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"

extern Mutex console_waiters_mutex;

namespace {
	SerialObject* SerialFromNode(DeviceNode* node) {
		if (!node || DeviceNodeType(node->fields.node_type) != DeviceNodeType::PlatformDevice) return nullptr;
		const auto& binding = node->fields.binding;
		// Only the built-in x86 UART registration publishes SerialObject as driver_data.
		if (!binding.driver_name || StrCompare(binding.driver_name, "uart-8250")) return nullptr;
		return static_cast<SerialObject*>(binding.driver_data);
	}

	stdsint ReadSerialInfo(DeviceNode* node, DistribSerialInfo& info) {
		auto* serial = SerialFromNode(node);
		if (!serial) return -ENOTTY;
		info.mode = static_cast<uint32>(serial->GetType());
		info.available = serial->IsAvailable();
		if (node->link.addr) StrCopyN(info.name, node->link.addr, sizeof(info.name) - 1);

		MutexLocal guard(&console_waiters_mutex);
		for (auto* tty = vttys.Root(); tty; tty = tty->next) {
			if (tty != serial->GetVTTY() || !tty->type) continue;
			info.has_vtty = 1;
			info.vtty_id = reinterpret_cast<vtty_type_t*>(tty->type)->id;
			break;
		}
		return 0;
	}

	DeviceNode* CurrentSerialNode(ProcessBlock& caller) {
		auto tty = caller.focus_tty.Lock();
		if (!*tty) return nullptr;
		MutexLocal guard(&console_waiters_mutex);
		for (auto* node = vttys.Root(); node; node = node->next) {
			if (node == *tty && node->type)
				return reinterpret_cast<vtty_type_t*>(node->type)->device_node;
		}
		return nullptr;
	}

	stdsint QuerySerial(ProcessBlock& caller, const DistribSerialQuery& query, DistribSerialInfo& info) {
		if (!query.path_length) {
			if (query.path_address) return -EINVAL;
			// The VTTY reverse link avoids walking USB nodes that another service may remove.
			return ReadSerialInfo(CurrentSerialNode(caller), info);
		}
		if (query.path_length >= DistribSerialPathCapacity) return -ENAMETOOLONG;
		if (!query.path_address || query.path_address > ~stduint(0) - query.path_length) return -EFAULT;

		auto path = uni::make_unique<char[]>(query.path_length + 1);
		if (!path) return -ENOMEM;
		const bool kernel = caller.ring == RING_M;
		if (MccaMemCopyP(path.get(), nullptr, true, (void*)query.path_address, kernel ? nullptr : &caller,
			kernel, query.path_length) != query.path_length) return -EFAULT;
		path[query.path_length] = '\0';
		if (StrLength(path.get()) != query.path_length || StrCompareN(path.get(), "/.dev/", 6)) return -EINVAL;

		const auto credentials = Userman::GetCredentials(caller);
		vfs_file* file = nullptr;
		const auto status = Filesys::Open(path.get(), O_RDONLY, &file, nullptr, &credentials);
		if (status) return status;
		// The returned node is borrowed; this query supports static built-in UART nodes.
		const auto result = ReadSerialInfo(Filesys::GetDeviceTreeNode(file), info);
		Filesys::Close(file);
		return result;
	}
}

void serv_dist_loop() {
	for (;;) {
		DistribSerialQuery query{};
		stduint type = 0, source = 0;
		if (sysrecv(ANYPROC, &query, sizeof(query), &type, &source)) continue;
		if (type == _IMM(DistribMsg::Probe)) {
			// Reply to the sending thread even if it has not entered receive yet.
			if (syssend_async(source, nullptr, 0, _IMM(DistribMsg::ProbeAck)))
				plogwarn("[Distrib] Cannot reply to TID %u", (unsigned)source);
		}
		else if (type == _IMM(DistribMsg::QuerySerial)) {
			DistribSerialInfo info{};
			auto* caller = ProcessBlock::AcquireActive(source);
			info.status = caller ? QuerySerial(*caller, query, info) : -ESRCH;
			if (caller) ProcessBlock::Release(caller);
			if (syssend_async(source, &info, sizeof(info), _IMM(DistribMsg::QuerySerialAck)))
				plogwarn("[Distrib] Cannot reply to TID %u", (unsigned)source);
		}
	}
}
