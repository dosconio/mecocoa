// ASCII g++ TAB4 LF
// AllAuthor: @ArinaMgk
// ModuTitle: [Service] Distributed System Module
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"
#include "../include/sysinfo.hpp"

extern Mutex console_waiters_mutex;
extern Spinlock mempool_lock;

#if CONFIG_ENABLE_DISTRIBUTED
namespace {
	constexpr stduint SerialRxCapacity = 1024;
	constexpr stduint SerialRxBatchSize = 64;
	constexpr stduint HandshakeTimeoutSeconds = 60;
	constexpr char HandshakeToken[] = "PHINA.NET";
	constexpr stduint MaxRemoteCots = 4;
	constexpr stduint LogChunkCount = 8;
	constexpr stduint OutputFlushDelayTicks = 1;

	enum class ProtocolState { WaitingHello, WaitingReady, Ready, Closing };

	struct RemoteTerminal : Console_t {
		stduint tid = 0;
		Dnode* tty = nullptr;
		uni::Atomic<pureptr_t> cot{nullptr};
		bool log = false, closing = false;
		uni::UniquePtr<RemoteTerminal> next;
		int out(const char* data, stduint length) override;
		int inn() override { return -1; }
	};

	struct LogChunk {
		uni::Atomic<stduint> sequence{0};
		stduint length = 0;
		char data[DistribPayloadCapacity];
	};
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
	ProtocolState protocol_state = ProtocolState::WaitingHello;
	stduint handshake_started = 0;
	char frame[DistribFrameCapacity], transmit[DistribFrameCapacity];
	stduint frame_used = 0;
	const char* discard_reason = nullptr;
	bool bye_ack = false;
	int32 end_status = 0;
	#if CONFIG_DEBUG_CPUSUSAGE
	// Only the service thread advances this bounded, per-connection report.
	struct CpuReport {
		stduint request_id = 0;
		stduint core_count = 0;
		stduint next_core = 0;
		stduint reported_count = 0;
		bool active = false;
	} cpu_report;
	#endif
	uni::UniquePtr<RemoteTerminal> terminals;
	uni::UniquePtr<SerialReply> release_reply;
	char storage[SerialRxCapacity];
	QueueLimited input;
	Spinlock input_lock;
	bool rx_notified = false, input_desynced = false, reset_parser = false;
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
	uni::Atomic<byte> output_wake_pending{0};
	uni::Atomic<bool> log_enabled{false}, log_committed{false};
	uni::Atomic<stduint> log_users{0}, log_write{0};
	uni::Atomic<uint32> log_dropped{0};
	LogChunk log_chunks[LogChunkCount];
	stduint log_read = 0;
	uni::Atomic<byte> log_staging_busy{0};
	char log_staging[DistribPayloadCapacity];
	stduint log_staging_used = 0;

	void ServiceChannels(bool check_exits, bool flush_output = false);
	void ConsumeProtocolBytes(SerialChannel& channel, const byte* data, stduint length);
	bool SendProtocolFrame(SerialChannel& channel, const char* opcode, stduint target, const char* data = nullptr, stduint length = 0);

	void WakeOutput() {
		if (output_wake_pending.exchange(1)) return;
		// One tick merges adjacent formatter writes while still flushing prompts without a newline.
		if (!Systime::AppendDriverMessage(OutputFlushDelayTicks, Task_Distrib, _IMM(DistribMsg::FlushOutput)))
			output_wake_pending.store(0);
	}

	int RemoteTerminal::out(const char* data, stduint length) {
		// Task_Console holds console_waiters_mutex across this call and terminal validation.
		if (closing) return static_cast<int>(length);
		auto* queue = VTTY_OUTQ(tty);
		const int written = queue ? queue->out(data, length) : 0;
		if (written) WakeOutput();
		return written;
	}

	bool PublishLogStaging() {
		if (!log_staging_used) return true;
		const auto position = log_write.load();
		auto& chunk = log_chunks[position % LogChunkCount];
		const bool available = chunk.sequence.load(uni::MemoryOrder_Acquire) == position;
		if (available) {
			chunk.length = log_staging_used;
			MemCopyN(chunk.data, log_staging, log_staging_used);
			log_write.store(position + 1);
			chunk.sequence.store(position + 1, uni::MemoryOrder_Release);
		}
		else log_dropped.fetch_add(uint32(log_staging_used));
		log_staging_used = 0;
		return available;
	}

	void CommitCapturedLog() {
		log_users.fetch_add(1);
		byte idle = 0;
		if (log_enabled.load() && log_staging_busy.compare_exchange(idle, 1)) {
			PublishLogStaging();
			log_staging_busy.store(0);
		}
		log_users.fetch_sub(1);
	}

	void UpdateLogCapture() {
		bool subscribed = false;
		for (auto* channel = channels.get(); channel; channel = channel->next.get()) {
			for (auto* terminal = channel->terminals.get(); terminal; terminal = terminal->next.get())
				subscribed = subscribed || (terminal->log && !terminal->closing);
		}
		if (subscribed && !log_enabled.load()) {
			while (log_users.load()) Taskman::Schedule(true);
			log_read = 0;
			log_staging_used = 0;
			log_write.store(0);
			log_dropped.store(0);
			log_committed.store(false);
			for (stduint index = 0; index < LogChunkCount; ++index) log_chunks[index].sequence.store(index);
		}
		log_enabled.store(subscribed);
	}

	void BeginRemoteCleanup(SerialChannel& channel, int32 status, bool bye = false) {
		if (channel.protocol_state == ProtocolState::Closing) {
			if (status) { channel.end_status = status; channel.bye_ack = false; }
			return;
		}
		channel.protocol_state = ProtocolState::Closing;
		#if CONFIG_DEBUG_CPUSUSAGE
		channel.cpu_report.active = false;
		#endif
		channel.end_status = status;
		channel.bye_ack = bye;
		{
			MutexLocal guard(&console_waiters_mutex);
			for (auto* terminal = channel.terminals.get(); terminal; terminal = terminal->next.get()) terminal->closing = true;
		}
		UpdateLogCapture();
	}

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
		if (link->bye_ack) SendProtocolFrame(*link, "BYE_ACK", 0);
		const auto result = link->serial.ReleaseDistributed(*link, link->cleared_default, link->output_used);
		if (result < 0) return static_cast<int32>(result);
		uni::UniquePtr<SerialChannel> finished(link.release());
		link.reset(finished->next.release());
		if (notify_owner) Complete(finished->completion, finished->end_status ? finished->end_status : static_cast<int32>(result));
		if (finished->release_reply) Complete(finished->release_reply, static_cast<int32>(result));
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
		output_wake_pending.store(0);
		for (auto* channel = channels.get(); channel; channel = channel->next.get()) {
			if (!OwnerActive(channel->completion->tid)) BeginRemoteCleanup(*channel, 0);
			if ((channel->protocol_state == ProtocolState::WaitingHello || channel->protocol_state == ProtocolState::WaitingReady) &&
				Systime::GetTick() - channel->handshake_started >= Systime::GetTickFrequency() * HandshakeTimeoutSeconds)
				BeginRemoteCleanup(*channel, -ETIMEDOUT);
		}
		ServiceChannels(true);
		for (auto* link = &pending_replies; *link;) {
			if (DeliverReply(**link)) link->reset((*link)->next.release());
			else link = &(*link)->next;
		}
		if ((channels || pending_replies) && !ArmOwnerCheck())
			plogwarn("[Distrib] Cannot arm serial owner check");
	}

	// The caller holds input_lock; the service resets its parser before consuming more bytes.
	void DiscardSerialInput(SerialChannel& channel) {
		channel.dropped_rx += uint32(channel.input.get_number_innable());
		channel.input.clear();
		channel.input_desynced = true;
		channel.reset_parser = true;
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
		bool more, reset;
		{
			SpinlockLocal guard(&channel.input_lock);
			while (count < sizeof(data) && !channel.input.is_empty()) data[count++] = byte(channel.input.inn());
			channel.received_bytes += uint32(count);
			reset = channel.reset_parser;
			channel.reset_parser = false;
			more = !channel.input.is_empty();
			channel.rx_notified = more;
		}
		if (reset) { channel.frame_used = 0; channel.discard_reason = nullptr; }
		if (count) ConsumeProtocolBytes(channel, data, count);
		if (more && channel.protocol_state != ProtocolState::Closing) NotifyInput(channel);
	}

	bool SendProtocolFrame(SerialChannel& channel, const char* opcode, stduint target, const char* data, stduint length) {
		if (length > DistribPayloadCapacity) return false;
		stduint used = 0;
		auto append = [&](char value) {
			if (used >= sizeof(channel.transmit)) return false;
			channel.transmit[used++] = value;
			return true;
		};
		const char* prefix = "AW1 ";
		while (*prefix) append(*prefix++);
		while (*opcode) {
			if (!append(*opcode++)) return false;
		}
		append(' ');
		char number[3 * sizeof(stduint)];
		stduint digits = 0;
		do {
			number[digits++] = '0' + target % 10;
			target /= 10;
		} while (target);
		while (digits) append(number[--digits]);
		if (data) {
			append(' ');
			append('"');
			const char* hex = "0123456789ABCDEF";
			for (stduint index = 0; index < length; ++index) {
				const byte value = byte(data[index]);
				switch (value) {
				case '\n': append('\\'); append('n'); break;
				case '\r': append('\\'); append('r'); break;
				case '\t': append('\\'); append('t'); break;
				case '\\': case '"': append('\\'); append(char(value)); break;
				default:
					if (value < ' ' || value == 127) {
						append('\\'); append('x'); append(hex[value >> 4]); append(hex[value & 15]);
					}
					else append(char(value));
					break;
				}
			}
			append('"');
		}
		if (!append('\n')) return false;
		// A failed partial write ends the link; another frame must never complete its prefix.
		const auto written = channel.serial.WriteDistributed(reinterpret_cast<const byte*>(channel.transmit), used);
		if (written != static_cast<stdsint>(used)) {
			BeginRemoteCleanup(channel, -EIO);
			return false;
		}
		return true;
	}

	void ProtocolError(SerialChannel& channel, stduint target, const char* reason) {
		SendProtocolFrame(channel, "ERR", target, reason, StrLength(reason));
	}

	struct ProtocolFrame {
		char* opcode = nullptr;
		stduint target = 0;
		char* data = nullptr;
		stduint length = 0;
	};

	int HexDigit(char value) {
		if (value >= '0' && value <= '9') return value - '0';
		if (value >= 'A' && value <= 'F') return value - 'A' + 10;
		if (value >= 'a' && value <= 'f') return value - 'a' + 10;
		return -1;
	}

	bool ParseProtocolFrame(char* text, ProtocolFrame& frame) {
		if (StrCompareN(text, "AW1 ", 4)) return false;
		char* cursor = text + 4;
		frame.opcode = cursor;
		while (*cursor && *cursor != ' ') ++cursor;
		if (cursor == frame.opcode || !*cursor) return false;
		*cursor++ = '\0';
		if (*cursor < '0' || *cursor > '9') return false;
		while (*cursor >= '0' && *cursor <= '9') {
			const stduint digit = *cursor++ - '0';
			if (frame.target > (~stduint(0) - digit) / 10) return false;
			frame.target = frame.target * 10 + digit;
		}
		if (!*cursor) return true;
		if (*cursor++ != ' ' || *cursor++ != '"') return false;
		frame.data = cursor;
		char* decoded = cursor;
		while (*cursor && *cursor != '"') {
			byte value = byte(*cursor++);
			if (value == '\\') {
				switch (*cursor++) {
				case 'n': value = '\n'; break;
				case 'r': value = '\r'; break;
				case 't': value = '\t'; break;
				case '\\': value = '\\'; break;
				case '"': value = '"'; break;
				case 'x': {
					if (!cursor[0] || !cursor[1]) return false;
					const int high = HexDigit(cursor[0]), low = HexDigit(cursor[1]);
					if (high < 0 || low < 0) return false;
					value = byte((high << 4) | low);
					cursor += 2;
					break;
				}
				default: return false;
				}
			}
			else if (value < ' ' || value == 127) return false;
			if (frame.length >= DistribPayloadCapacity) return false;
			*decoded++ = char(value);
			++frame.length;
		}
		if (*cursor != '"' || cursor[1]) return false;
		return true;
	}

	RemoteTerminal* FindTerminal(SerialChannel& channel, stduint target, bool log) {
		for (auto* terminal = channel.terminals.get(); terminal; terminal = terminal->next.get()) {
			if (terminal->log == log && (log ? reinterpret_cast<vtty_type_t*>(terminal->tty->type)->id : terminal->tid) == target)
				return terminal;
		}
		return nullptr;
	}

	bool FlushTerminal(SerialChannel& channel, RemoteTerminal& terminal) {
		byte data[DistribPayloadCapacity];
		stduint count = 0;
		bool more;
		{
			MutexLocal guard(&console_waiters_mutex);
			auto* queue = VTTY_OUTQ(terminal.tty);
			while (count < sizeof(data) && queue && !queue->is_empty()) data[count++] = byte(queue->inn());
			more = queue && !queue->is_empty();
		}
		if (count && !channel.end_status) {
			const stduint target = terminal.log ? reinterpret_cast<vtty_type_t*>(terminal.tty->type)->id : terminal.tid;
			SendProtocolFrame(channel, terminal.log ? "LOG_DATA" : "COT_DATA", target, reinterpret_cast<const char*>(data), count);
		}
		if (more) WakeOutput();
		return !more;
	}

	void OpenRemoteTerminal(SerialChannel& channel, bool log) {
		stduint cots = 0;
		for (auto* terminal = channel.terminals.get(); terminal; terminal = terminal->next.get()) {
			if (terminal->log && log) {
				ProtocolError(channel, 0, "LOG_ALREADY_OPEN");
				return;
			}
			if (!terminal->log) ++cots;
		}
		if (!log && cots >= MaxRemoteCots) {
			ProtocolError(channel, 0, "COT_LIMIT");
			return;
		}
		auto terminal = uni::make_unique<RemoteTerminal>();
		if (!terminal) {
			ProtocolError(channel, 0, "NO_MEMORY");
			return;
		}
		terminal->log = log;
		bool ready = false;
		stduint target = 0;
		{
			MutexLocal guard(&console_waiters_mutex);
			terminal->tty = VTTY_Append(terminal.get());
			if (terminal->tty) {
				auto* tty = reinterpret_cast<vtty_type_t*>(terminal->tty->type);
				if (log) {
					tty->master_pid = 0;
					target = tty->id;
					ready = true;
				}
				else {
					// Holding the TTY mutex keeps membership and master_pid stable if cot exits immediately.
					ready = VTTY_EnsureTerminalShell(terminal->tty, &terminal->cot) != nullptr;
					terminal->tid = tty->master_pid;
					target = terminal->tid; // Main-thread TIDs are assigned the process ID by AppendThread.
				}
				if (!ready) {
					vttys.Remove(terminal->tty);
					terminal->tty = nullptr;
				}
			}
		}
		if (!ready) {
			ProtocolError(channel, 0, "CREATE_FAILED");
			return;
		}
		terminal->next.reset(channel.terminals.release());
		channel.terminals.reset(terminal.release());
		if (log) UpdateLogCapture();
		SendProtocolFrame(channel, log ? "LOG_OPENED" : "COT_OPENED", target);
	}

	void WriteRemoteCot(SerialChannel& channel, const ProtocolFrame& frame) {
		auto* terminal = FindTerminal(channel, frame.target, false);
		if (!terminal || terminal->closing || !terminal->cot.load()) {
			ProtocolError(channel, frame.target, "NO_SUCH_COT");
			return;
		}
		stduint accepted = 0;
		bool interrupt = false;
		{
			MutexLocal guard(&console_waiters_mutex);
			auto* queue = VTTY_INNQ(terminal->tty);
			while (accepted < frame.length) {
				byte value = byte(frame.data[accepted]);
				if (value == 0x03) interrupt = true;
				else {
					if (value == '\r') value = '\n';
					else if (value == 127) value = '\b';
					if (!queue || queue->isFull() || !queue->Enqueue({value, 0})) break;
				}
				++accepted;
			}
		}
		// Process exit detaches TTY membership under console_waiters_mutex, so interrupt outside that lock.
		if (interrupt) Consman::InterruptForeground(terminal->tty, false);
		Consman::WakeBlockedWaiters();
		char number[3 * sizeof(stduint)];
		String(number, sizeof(number)).Format("%u", unsigned(accepted));
		SendProtocolFrame(channel, "COT_WRITTEN", frame.target, number, StrLength(number));
	}

	void CloseLog(SerialChannel& channel, stduint target) {
		auto* link = &channel.terminals;
		while (*link && (!(*link)->log || reinterpret_cast<vtty_type_t*>((*link)->tty->type)->id != target))
			link = &(*link)->next;
		if (!*link) {
			ProtocolError(channel, target, "NO_SUCH_LOG");
			return;
		}
		uni::UniquePtr<RemoteTerminal> terminal(link->release());
		link->reset(terminal->next.release());
		UpdateLogCapture();
		{
			MutexLocal guard(&console_waiters_mutex);
			vttys.Remove(terminal->tty);
			terminal->tty = nullptr;
		}
		SendProtocolFrame(channel, "LOG_CLOSED", target);
	}

	void SendSystemStatus(SerialChannel& channel) {
		syscall_stat_memory_t stat{};
		bool memory_available;
		{
			// Allocation and release mutate the slice lists traversed by this snapshot.
			SpinlockLocal guard(&mempool_lock);
			memory_available = Sysinfo::GetMemoryUsage(stat);
		}
		char storage[DistribPayloadCapacity + 1] = {};
		String payload(storage, sizeof(storage));
		// AW1 status v1 uses decimal bytes; a dash means an unavailable metric.
		if (memory_available && stat.total && stat.used <= stat.total && stat.free == stat.total - stat.used)
			payload.Format("1 %[u] %[u] %[u] - -", stat.total, stat.used, stat.free);
		else payload.Format("1 - - - - -");
		SendProtocolFrame(channel, "SYS_STATUS", 0, payload.reference(), payload.getByteCount());
	}

	void StartCpuReport(SerialChannel& channel, stduint request_id) {
		#if CONFIG_DEBUG_CPUSUSAGE
		auto& report = channel.cpu_report;
		if (report.active) {
			ProtocolError(channel, request_id, "BAD_OPERATION");
			return;
		}
		report.request_id = request_id;
		report.core_count = minof(Taskman::PCU_CORES, stduint(PCU_CORES_MAX));
		report.next_core = 0;
		report.reported_count = 0;
		report.active = true;
		WakeOutput();
		#else
		ProtocolError(channel, request_id, "BAD_OPERATION");
		#endif
	}

	#if CONFIG_DEBUG_CPUSUSAGE
	void PumpCpuReport(SerialChannel& channel) {
		auto& report = channel.cpu_report;
		if (!report.active || channel.protocol_state != ProtocolState::Ready) return;

		char storage[DistribPayloadCapacity + 1] = {};
		String payload(storage, sizeof(storage));
		// Emit at most one available core per flush so RX and heartbeats can run between batches.
		while (report.next_core < report.core_count) {
			const stduint core_id = report.next_core++;
			syscall_stat_cpu_t stat{};
			if (!Sysinfo::GetCpuUsage(core_id, stat)) continue;

			// GetCpuUsage releases scheduler_lock before formatting or serial transmission.
			payload.Format("1 %u %llu %llu", unsigned(core_id),
				static_cast<unsigned long long>(stat.busy_ticks), static_cast<unsigned long long>(stat.idle_ticks));
			if (!SendProtocolFrame(channel, "CPU_CORE", report.request_id, payload.reference(), payload.getByteCount())) return;
			++report.reported_count;
			WakeOutput();
			return;
		}

		payload.Format("1 %u %u", unsigned(report.core_count), unsigned(report.reported_count));
		report.active = false;
		SendProtocolFrame(channel, "CPU_END", report.request_id, payload.reference(), payload.getByteCount());
	}
	#endif

	void HandleProtocolFrame(SerialChannel& channel, char* text) {
		ProtocolFrame frame;
		if (!ParseProtocolFrame(text, frame)) {
			ProtocolError(channel, 0, "BAD_FRAME");
			return;
		}
		const bool no_data = !frame.data || !frame.length;
		if (!StrCompare(frame.opcode, "BYE") && !frame.target && no_data) {
			BeginRemoteCleanup(channel, 0, true);
			return;
		}
		if (!StrCompare(frame.opcode, "HELLO") && !frame.target &&
			(channel.protocol_state == ProtocolState::WaitingHello || channel.protocol_state == ProtocolState::WaitingReady)) {
			if (!frame.data || frame.length != sizeof(HandshakeToken) - 1 ||
				StrCompareN(frame.data, HandshakeToken, sizeof(HandshakeToken) - 1)) {
				ProtocolError(channel, 0, "BAD_TOKEN");
				return;
			}
			channel.handshake_started = Systime::GetTick();
			channel.protocol_state = ProtocolState::WaitingReady;
			SendProtocolFrame(channel, "WELCOME", 0, frame.data, frame.length);
			return;
		}
		if (!StrCompare(frame.opcode, "READY") && !frame.target && no_data &&
			(channel.protocol_state == ProtocolState::WaitingReady || channel.protocol_state == ProtocolState::Ready)) {
			channel.protocol_state = ProtocolState::Ready;
			auto hostname = Sysinfo::GetHostName();
			const auto length = hostname.getByteCount();
			if (length && length <= DistribPayloadCapacity)
				SendProtocolFrame(channel, "READY_ACK", 0, hostname.reference(), length);
			else SendProtocolFrame(channel, "READY_ACK", 0);
			return;
		}
		if (channel.protocol_state != ProtocolState::Ready) {
			ProtocolError(channel, frame.target, "NOT_READY");
			return;
		}
		if (!StrCompare(frame.opcode, "PING") && !frame.target && no_data)
			SendProtocolFrame(channel, "PONG", 0);
		else if (!StrCompare(frame.opcode, "COT_OPEN") && !frame.target && no_data)
			OpenRemoteTerminal(channel, false);
		else if (!StrCompare(frame.opcode, "COT_WRITE") && frame.data)
			WriteRemoteCot(channel, frame);
		else if (!StrCompare(frame.opcode, "COT_CLOSE") && no_data) {
			auto* terminal = FindTerminal(channel, frame.target, false);
			if (!terminal) ProtocolError(channel, frame.target, "NO_SUCH_COT");
			else {
				MutexLocal guard(&console_waiters_mutex);
				terminal->closing = true;
			}
		}
		else if (!StrCompare(frame.opcode, "LOG_OPEN") && !frame.target && no_data)
			OpenRemoteTerminal(channel, true);
		else if (!StrCompare(frame.opcode, "LOG_CLOSE") && no_data)
			CloseLog(channel, frame.target);
		else if (!StrCompare(frame.opcode, "SYS_GET") && !frame.target && !frame.data)
			SendSystemStatus(channel);
		else if (!StrCompare(frame.opcode, "CPU_GET") && !frame.data && frame.target == stduint(uint32(frame.target)))
			StartCpuReport(channel, frame.target);
		else ProtocolError(channel, frame.target, "BAD_OPERATION");
	}

	void ConsumeProtocolBytes(SerialChannel& channel, const byte* data, stduint length) {
		for (stduint index = 0; index < length && channel.protocol_state != ProtocolState::Closing; ++index) {
			const byte value = data[index];
			if (value == '\n') {
				if (channel.discard_reason) ProtocolError(channel, 0, channel.discard_reason);
				else {
					if (channel.frame_used && channel.frame[channel.frame_used - 1] == '\r') --channel.frame_used;
					channel.frame[channel.frame_used] = '\0';
					if (channel.frame_used) HandleProtocolFrame(channel, channel.frame);
				}
				channel.frame_used = 0;
				channel.discard_reason = nullptr;
			}
			else if (channel.frame_used >= sizeof(channel.frame) - 1) channel.discard_reason = "FRAME_TOO_LONG";
			else if (!channel.discard_reason) {
				// A raw NUL cannot appear in the textual envelope; payload NUL uses \x00.
				if (!value) channel.discard_reason = "BAD_FRAME";
				else channel.frame[channel.frame_used++] = char(value);
			}
		}
	}

	void FlushCapturedLog(bool periodic) {
		if (!log_enabled.load() || (!periodic && !log_committed.exchange(false))) return;
		CommitCapturedLog();
		const uint32 dropped = log_dropped.exchange(0);
		if (dropped) {
			char number[3 * sizeof(uint32)];
			String(number, sizeof(number)).Format("%u", unsigned(dropped));
			for (auto* channel = channels.get(); channel; channel = channel->next.get()) {
				for (auto* terminal = channel->terminals.get(); terminal; terminal = terminal->next.get()) {
					if (terminal->log && !terminal->closing)
						SendProtocolFrame(*channel, "LOG_DROPPED", reinterpret_cast<vtty_type_t*>(terminal->tty->type)->id, number, StrLength(number));
				}
			}
		}
		for (stduint index = 0; index < LogChunkCount; ++index) {
			auto& chunk = log_chunks[log_read % LogChunkCount];
			if (chunk.sequence.load(uni::MemoryOrder_Acquire) != log_read + 1) break;
			for (auto* channel = channels.get(); channel; channel = channel->next.get()) {
				for (auto* terminal = channel->terminals.get(); terminal; terminal = terminal->next.get()) {
					if (terminal->log && !terminal->closing)
						SendProtocolFrame(*channel, "LOG_DATA", reinterpret_cast<vtty_type_t*>(terminal->tty->type)->id, chunk.data, chunk.length);
				}
			}
			chunk.sequence.store(log_read + LogChunkCount, uni::MemoryOrder_Release);
			++log_read;
		}
	}

	#if defined(_ARCH_ARM_ProfileM) && !CONFIG_ENABLE_MMU
	void TerminateRemoteProcesses(RemoteTerminal& terminal) {
		stduint attempts;
		{
			MutexLocal guard(&console_waiters_mutex);
			auto* tty = reinterpret_cast<vtty_type_t*>(terminal.tty->type);
			attempts = tty->proc_group.Count() + 1;
		}
		// Bound each cleanup pass even if another group member creates children during teardown.
		while (attempts--) {
			stduint pid = 0;
			{
				MutexLocal guard(&console_waiters_mutex);
				auto* tty = reinterpret_cast<vtty_type_t*>(terminal.tty->type);
				if (terminal.cot.load() && terminal.tid >= TaskCount) pid = terminal.tid;
				else for (stduint index = tty->proc_group.Count(); index > 0; --index) {
					const auto candidate_pid = tty->proc_group[index - 1];
					if (candidate_pid < TaskCount) continue;
					auto* process = Taskman::Locate(candidate_pid);
					if (process && process->state == ProcessBlock::State::Active) {
						pid = candidate_pid;
						break;
					}
				}
			}
			if (pid < TaskCount) break;
			// H7 has no signal delivery yet; Exit needs the TTY mutex free and no caller-owned process reference.
			if (!Taskman::Exit(Taskman::Locate(pid), 128 + SIGKILL)) break;
		}
	}
	#endif

	void CheckRemoteCots(SerialChannel& channel, bool check_exits, bool flush_output) {
		for (auto* link = &channel.terminals; *link;) {
			auto* terminal = link->get();
			if (!terminal->log) {
				if (check_exits && !terminal->cot.load()) {
					MutexLocal guard(&console_waiters_mutex);
					terminal->closing = true;
				}
				if (terminal->closing) {
					#if defined(_ARCH_ARM_ProfileM) && !CONFIG_ENABLE_MMU
					TerminateRemoteProcesses(*terminal);
					#endif
					bool detached;
					{
						MutexLocal guard(&console_waiters_mutex);
						auto* tty = reinterpret_cast<vtty_type_t*>(terminal->tty->type);
						#if !defined(_ARCH_ARM_ProfileM) || CONFIG_ENABLE_MMU
						// Kill the existing TTY group before releasing storage still reachable by its members.
						if (terminal->cot.load() && terminal->tid >= TaskCount) sys_kill(terminal->tid, SIGKILL, 0);
						for (stduint index = 0; index < tty->proc_group.Count(); ++index) {
							const auto pid = tty->proc_group[index];
							if (pid >= TaskCount) sys_kill(pid, SIGKILL, 0);
						}
						#endif
						detached = !terminal->cot.load() && !tty->proc_group.Count();
					}
					if (!detached) {
						link = &terminal->next;
						continue;
					}
				}
			}
			const bool drained = (!flush_output && !terminal->closing) || FlushTerminal(channel, *terminal);
			if (terminal->closing && !drained) {
				link = &terminal->next;
				continue;
			}
			if (terminal->closing) {
				if (!terminal->log && channel.protocol_state != ProtocolState::Closing)
					SendProtocolFrame(channel, "COT_EXIT", terminal->tid);
				uni::UniquePtr<RemoteTerminal> finished(link->release());
				link->reset(finished->next.release());
				MutexLocal guard(&console_waiters_mutex);
				vttys.Remove(finished->tty);
				finished->tty = nullptr;
			}
			else link = &terminal->next;
		}
	}

	void ServiceChannels(bool check_exits, bool flush_output) {
		if (check_exits) {
			// Periodic catch-up also drains bytes whose IRQ wake could not be queued.
			for (auto* channel = channels.get(); channel; channel = channel->next.get())
				if (channel->protocol_state != ProtocolState::Closing) DrainInput(*channel);
		}
		FlushCapturedLog(check_exits);
		for (auto* link = &channels; *link;) {
			auto& channel = **link;
			CheckRemoteCots(channel, check_exits, flush_output || check_exits);
			#if CONFIG_DEBUG_CPUSUSAGE
			if (flush_output || check_exits) PumpCpuReport(channel);
			#endif
			if (channel.protocol_state == ProtocolState::Closing && !channel.terminals) {
				if (FinishSerial(*link, true) < 0) link = &channel.next;
			}
			else link = &channel.next;
		}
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

void Distributed::CaptureSystemOutput(const char* data, stduint length) {
	if (!log_enabled.load(uni::MemoryOrder_Acquire) || !length) return;
	log_users.fetch_add(1);
	if (log_enabled.load(uni::MemoryOrder_Acquire)) {
		byte idle = 0;
		if (log_staging_busy.compare_exchange(idle, 1)) {
			stduint copied = 0;
			while (copied < length) {
				const auto count = minof(length - copied, DistribPayloadCapacity - log_staging_used);
				MemCopyN(log_staging + log_staging_used, data + copied, count);
				log_staging_used += count;
				copied += count;
				if (log_staging_used == DistribPayloadCapacity && !PublishLogStaging()) {
					log_dropped.fetch_add(uint32(length - copied));
					break;
				}
			}
			log_staging_busy.store(0);
		}
		else log_dropped.fetch_add(uint32(length));
	}
	log_users.fetch_sub(1);
}

void Distributed::CommitLogOutput() {
	// Publishing is nonblocking; a timer retries if another output writer owns the staging area.
	if (!log_enabled.load()) return;
	CommitCapturedLog();
	log_committed.store(true);
}

void Distributed::Receive(SerialChannel& channel, const byte* data, stduint length) {
	bool notify;
	{
		SpinlockLocal guard(&channel.input_lock);
		stduint skipped = 0;
		if (channel.input_desynced) {
			while (skipped < length && data[skipped++] != '\n') {}
			if (skipped && data[skipped - 1] == '\n') channel.input_desynced = false;
			channel.dropped_rx += uint32(skipped);
		}
		const auto written = channel.input.out(reinterpret_cast<const char*>(data + skipped), length - skipped);
		if (static_cast<stduint>(written) < length - skipped) {
			channel.dropped_rx += uint32(length - skipped - written);
			DiscardSerialInput(channel);
		}
		notify = !channel.rx_notified;
		channel.rx_notified = true;
	}
	if (notify) NotifyInput(channel);
}

void Distributed::ReportReceiveLoss(SerialChannel& channel) {
	bool notify;
	{
		SpinlockLocal guard(&channel.input_lock);
		DiscardSerialInput(channel);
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
			if (!*link) result = -ENOTCONN;
			else if ((*link)->release_reply) result = -EBUSY;
			else {
				(*link)->release_reply.reset(reply.release());
				BeginRemoteCleanup(**link, 0);
				ServiceChannels(true);
				return;
			}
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
			prepared->handshake_started = Systime::GetTick();
			prepared->next.reset(channels.release());
			channels.reset(prepared.release());
			SendProtocolFrame(*channels, "WAIT", 0);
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
		if (type == _IMM(DistribMsg::FlushOutput)) {
			if (source == Task_Devsman) {
				output_wake_pending.store(0);
				ServiceChannels(false, true);
			}
			continue;
		}
		if (type == _IMM(KernelMsg::DeviceEvent) && source == Task_Kernel) {
			DeviceEvent event{};
			MemCopyN(&event, message, sizeof(event));
			if (event.version == DeviceEventProtocolVersion && event.kind == _IMM(DeviceEventKind::Interrupt)) {
				// Messages are wake hints; several ports can belong to the same requester.
				for (auto* channel = channels.get(); channel; channel = channel->next.get()) {
					if (uint32(channel->completion->tid) == event.source && channel->protocol_state != ProtocolState::Closing) DrainInput(*channel);
				}
			}
			ServiceChannels(false);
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
