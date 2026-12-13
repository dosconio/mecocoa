// ASCII g++ TAB4 LF
// AllAuthor: @ArinaMgk
// ModuTitle: [Service] Distributed System Module
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"

extern Mutex console_waiters_mutex;

#if CONFIG_ENABLE_DISTRIBUTED
namespace {
	constexpr stduint SerialRxCapacity = 1024;
	constexpr stduint SerialRxBatchSize = 64;
}

// Reserve a completion before changing a route so an IPC retry can outlive the RX buffer.
struct SerialReply {
	const stduint tid;
	const DistribMsg type;
	int32 result = 0;
	uni::UniquePtr<SerialReply> next;
	SerialReply(stduint tid, DistribMsg type) : tid(tid), type(type) {}
};

struct SerialChannel {
	SerialObject& serial;
	uni::UniquePtr<SerialReply> completion;
	bool cleared_default = false;
	char storage[SerialRxCapacity];
	QueueLimited input;
	Spinlock input_lock;
	bool rx_notified = false;
	uint32 received_bytes = 0, dropped_rx = 0;
	uni::Atomic<stduint> output_used{0};
	uni::Atomic<uint32> dropped_output{0};
	uni::UniquePtr<SerialChannel> next;
	SerialChannel(SerialObject& port, stduint tid) : serial(port), completion(uni::make_unique<SerialReply>(tid, DistribMsg::SerialEnded)), input({_IMM(storage), sizeof(storage)}) {}
};

namespace {
	// Only the service thread changes ownership. IRQs borrow the channel published by their port.
	uni::UniquePtr<SerialChannel> channels;
	uni::UniquePtr<SerialReply> pending_replies;
	stduint check_generation = 0, check_started = 0;
	bool check_armed = false;

	bool ArmOwnerCheck() {
		if (check_armed) return true;
		check_started = Systime::GetTick();
		check_armed = Systime::AppendDriverMessage(Systime::GetTickFrequency(), Task_Distrib,
			_IMM(DistribMsg::CheckSerialOwners), ++check_generation);
		return check_armed;
	}

	bool OwnerActive(stduint tid) {
		auto* process = ProcessBlock::AcquireActive(tid);
		if (!process) return false;
		ProcessBlock::Release(process);
		return true;
	}

	bool DeliverReply(const SerialReply& reply) {
		if (!syssend_async(reply.tid, &reply.result, sizeof(reply.result), _IMM(reply.type))) return true;
		return !OwnerActive(reply.tid);
	}

	void Complete(uni::UniquePtr<SerialReply>& reply, int32 result) {
		reply->result = result;
		if (!DeliverReply(*reply)) {
			reply->next.reset(pending_replies.release());
			pending_replies.reset(reply.release());
		}
	}

	int32 FinishSerial(uni::UniquePtr<SerialChannel>& link, bool notify_owner) {
		const auto result = link->serial.ReleaseDistributed(*link, link->cleared_default, link->output_used);
		if (result < 0) return static_cast<int32>(result);
		uni::UniquePtr<SerialChannel> finished(link.release());
		link.reset(finished->next.release());
		if (notify_owner) Complete(finished->completion, static_cast<int32>(result));
		return static_cast<int32>(result);
	}

	void CheckOwners(bool timer, stduint generation) {
		if (!check_armed && !channels && !pending_replies) return;
		if (timer) {
			if (!check_armed || generation != check_generation) return;
		}
		else if (Systime::GetTick() - check_started < Systime::GetTickFrequency()) return;
		// Any later IPC or RX wake also catches up if Devsman dropped a timer message.
		check_armed = false;
		for (auto* link = &channels; *link;) {
			if (OwnerActive((*link)->completion->tid) || FinishSerial(*link, false) < 0)
				link = &(*link)->next;
		}
		for (auto* link = &pending_replies; *link;) {
			if (DeliverReply(**link)) link->reset((*link)->next.release());
			else link = &(*link)->next;
		}
		if ((channels || pending_replies) && !ArmOwnerCheck())
			plogwarn("[Distrib] Cannot arm serial owner check");
	}

	void NotifyInput(SerialChannel& channel) {
		DeviceEvent event{};
		event.kind = _IMM(DeviceEventKind::Interrupt);
		event.device_handle = Task_Kernel;
		event.source = uint32(channel.completion->tid);
		event.count = 1;
		if (!device_event_proc(Task_Distrib, event)) {
			SpinlockLocal guard(&channel.input_lock);
			channel.rx_notified = false;
		}
	}

	void DrainInput(SerialChannel& channel) {
		byte data[SerialRxBatchSize];
		stduint count = 0;
		bool more;
		{
			SpinlockLocal guard(&channel.input_lock);
			while (count < sizeof(data) && !channel.input.is_empty()) data[count++] = byte(channel.input.inn());
			channel.received_bytes += uint32(count);
			more = !channel.input.is_empty();
			channel.rx_notified = more;
		}
		if (more) NotifyInput(channel);
	}

	void ReadChannelStatus(SerialChannel* channel, DistribSerialInfo& info) {
		if (!channel) return;
		SpinlockLocal guard(&channel->input_lock);
		info.requester_tid = channel->completion->tid;
		info.received_bytes = channel->received_bytes;
		info.dropped_rx = channel->dropped_rx;
		info.dropped_output = channel->dropped_output.load();
	}
}

void Distributed::Receive(SerialChannel& channel, const byte* data, stduint length) {
	bool notify;
	{
		SpinlockLocal guard(&channel.input_lock);
		const auto written = channel.input.out(reinterpret_cast<const char*>(data), length);
		channel.dropped_rx += uint32(length - written);
		notify = !channel.rx_notified;
		channel.rx_notified = true;
	}
	if (notify) NotifyInput(channel);
}

int Distributed::BufferTerminalOutput(SerialChannel& channel, uni::QueueLimited* queue, const char* data, stduint length) {
	const stduint capacity = queue && queue->slice.address ? queue->slice.length : 0;
	auto offset = channel.output_used.load();
	stduint count;
	do {
		count = minof(length, capacity - offset);
	} while (count && !channel.output_used.compare_exchange(offset, offset + count));
	// Each writer owns a disjoint prefix segment of the VTTY's output storage.
	if (count) MemCopyN(reinterpret_cast<char*>(queue->slice.address) + offset, data, count);
	if (count < length) channel.dropped_output.fetch_add(static_cast<uint32>(length - count));
	return count;
}
#endif

namespace {
	stdsint SelectSerial(DeviceNode* node, SerialObject*& serial, DistribSerialInfo& info) {
		serial = Devsman::GetSerialPort(node);
		if (!serial) return -ENOTTY;
		if (node->link.addr) StrCopyN(info.name, node->link.addr, sizeof(info.name) - 1);
		return 0;
	}

	void ReadSerialInfo(SerialObject& serial, DistribSerialInfo& info) {
		info.mode = static_cast<uint32>(serial.GetType());
		info.available = serial.IsAvailable();
		#if CONFIG_ENABLE_DISTRIBUTED
		ReadChannelStatus(serial.GetChannel(), info);
		#endif

		MutexLocal guard(&console_waiters_mutex);
		for (auto* tty = vttys.Root(); tty; tty = tty->next) {
			if (tty != serial.GetVTTY() || !tty->type) continue;
			info.has_vtty = 1;
			info.vtty_id = reinterpret_cast<vtty_type_t*>(tty->type)->id;
			break;
		}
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

	stdsint ResolveSerial(ProcessBlock& caller, const DistribSerialQuery& query, SerialObject*& serial, DistribSerialInfo& info) {
		if (!query.path_length) {
			if (query.path_address) return -EINVAL;
			// The VTTY reverse link avoids walking USB nodes that another service may remove.
			return SelectSerial(CurrentSerialNode(caller), serial, info);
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
		const auto result = SelectSerial(Filesys::GetDeviceTreeNode(file), serial, info);
		Filesys::Close(file);
		return result;
	}

	#if CONFIG_ENABLE_DISTRIBUTED
	void HandleRelease(stduint source, const DistribSerialQuery& query) {
		auto reply = uni::make_unique<SerialReply>(source, DistribMsg::ReleaseSerialAck);
		if (!reply) {
			const int32 result = -ENOMEM;
			(void)syssend_async(source, &result, sizeof(result), _IMM(DistribMsg::ReleaseSerialAck));
			return;
		}
		SerialObject* serial = nullptr;
		DistribSerialInfo info{};
		int32 result = -ESRCH;
		if (auto* caller = ProcessBlock::AcquireActive(source)) {
			if (!Userman::IsRoot(*caller)) result = -EPERM;
			else if (!query.path_length) result = -EINVAL;
			else result = ResolveSerial(*caller, query, serial, info);
			ProcessBlock::Release(caller);
		}
		if (!result) {
			auto* link = &channels;
			while (*link && &(*link)->serial != serial) link = &(*link)->next;
			result = *link ? FinishSerial(*link, true) : -ENOTCONN;
		}
		Complete(reply, result);
		if (pending_replies) ArmOwnerCheck();
	}
	#endif

	void HandleSerialRequest(stduint source, const DistribSerialQuery& query, bool acquire, bool events_ready) {
		SerialObject* serial = nullptr;
		DistribSerialInfo info{};
		auto* caller = ProcessBlock::AcquireActive(source);
		info.status = caller ? ResolveSerial(*caller, query, serial, info) : -ESRCH;
		if (caller) ProcessBlock::Release(caller);
		if (!info.status && !acquire) ReadSerialInfo(*serial, info);

		#if CONFIG_ENABLE_DISTRIBUTED
		uni::UniquePtr<SerialChannel> prepared;
		if (acquire && !info.status) {
			info.status = serial->CheckDistributed();
			if (info.status == -EBUSY) ReadChannelStatus(serial->GetChannel(), info);
			if (!info.status && !events_ready) info.status = -ENOMEM;
			if (!info.status) {
				prepared = uni::make_unique<SerialChannel>(*serial, source);
				if (!prepared || !prepared->completion || !ArmOwnerCheck()) info.status = -ENOMEM;
			}
		}
		#else
		if (acquire && !info.status) info.status = -ENOTSUP;
		#endif
		const auto reply = acquire ? DistribMsg::AcquireSerialAck : DistribMsg::QuerySerialAck;
		if (syssend_async(source, &info, sizeof(info), _IMM(reply))) {
			plogwarn("[Distrib] Cannot reply to TID %u", (unsigned)source);
			return;
		}
		#if CONFIG_ENABLE_DISTRIBUTED
		if (info.status || !prepared) return;
		// Acceptance lets chserial wait for SerialEnded without printing on the target UART.
		if (!OwnerActive(source)) return;
		const int32 status = serial->ClaimDistributed(*prepared, prepared->cleared_default);
		if (!status) {
			prepared->next.reset(channels.release());
			channels.reset(prepared.release());
		}
		else Complete(prepared->completion, status);
		#endif
	}
}

void serv_dist_loop() {
	#if CONFIG_ENABLE_DISTRIBUTED
	const bool events_ready = device_event_prepare(Taskman::CurrentTB());
	#else
	const bool events_ready = false;
	#endif
	for (;;) {
		byte message[maxof(sizeof(DistribSerialQuery), sizeof(DeviceEvent))];
		// COMM does not report short ordinary messages; omitted path fields must fail validation.
		MemSet(message, 0xFF, sizeof(message));
		stduint type = 0, source = 0;
		if (sysrecv(ANYPROC, message, sizeof(message), &type, &source)) continue;
		#if CONFIG_ENABLE_DISTRIBUTED
		if (type == _IMM(DistribMsg::CheckSerialOwners)) {
			if (source == Task_Devsman) {
				stduint generation;
				MemCopyN(&generation, message, sizeof(generation));
				CheckOwners(true, generation);
			}
			continue;
		}
		CheckOwners(false, 0);
		if (type == _IMM(KernelMsg::DeviceEvent) && source == Task_Kernel) {
			DeviceEvent event{};
			MemCopyN(&event, message, sizeof(event));
			if (event.version == DeviceEventProtocolVersion && event.kind == _IMM(DeviceEventKind::Interrupt)) {
				// Messages are wake hints; several ports can belong to the same requester.
				for (auto* channel = channels.get(); channel; channel = channel->next.get()) {
					if (uint32(channel->completion->tid) == event.source) DrainInput(*channel);
				}
			}
			continue;
		}
		#endif
		if (type == _IMM(DistribMsg::ReleaseSerial)) {
			#if CONFIG_ENABLE_DISTRIBUTED
			DistribSerialQuery query;
			MemCopyN(&query, message, sizeof(query));
			HandleRelease(source, query);
			#else
			const int32 result = -ENOTSUP;
			(void)syssend_async(source, &result, sizeof(result), _IMM(DistribMsg::ReleaseSerialAck));
			#endif
		}
		else if (type == _IMM(DistribMsg::Probe)) {
			// Reply to the sending thread even if it has not entered receive yet.
			if (syssend_async(source, nullptr, 0, _IMM(DistribMsg::ProbeAck)))
				plogwarn("[Distrib] Cannot reply to TID %u", (unsigned)source);
		}
		else if (type == _IMM(DistribMsg::QuerySerial) || type == _IMM(DistribMsg::AcquireSerial)) {
			DistribSerialQuery query;
			MemCopyN(&query, message, sizeof(query));
			HandleSerialRequest(source, query, type == _IMM(DistribMsg::AcquireSerial), events_ready);
		}
	}
}
