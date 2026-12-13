// ASCII g++ TAB4 LF
// AllAuthor: @dosconio, @ArinaMgk
// ModuTitle: [Service] Console - ELF32-C++ x86 Bare-Metal
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"

#include <cpp/Witch/Control/Control-Label.hpp>
#include <cpp/Witch/Control/Control-TextBox.hpp>

extern Spinlock scheduler_lock;
#include "../include/filesys.hpp"

#if !CONFIG_ENABLE_MMU
#define MemCopyP(a,b,c,d,e) MemCopyN(a,c,e)
#endif

#if 1 // ---- ---- TTY ---- ----

// vtty0: global_ground
// vtty1: form1...
Dchain ttys = { nullptr };// offs->ConT*, type->B/V
static void VTTY_Free(pureptr_t inp) {
	Letvar(nod, Dnode*, inp);
	// skip offs
	auto pblock = (vtty_type_t*)nod->type;
	DevFs::free_tty_id(pblock->id);
	if (pblock->innput_queue.offss) {
		delete[] pblock->innput_queue.offss;
		pblock->innput_queue.offss = nullptr;
	}
	if (pblock->output_queue.slice.address) {
		delete[] reinterpret_cast<byte*>(pblock->output_queue.slice.address);
	}
	delete pblock;
}
void RefreshConsoleBlockedStateUnlocked();
Dnode* VTTY_Append(Console_t* con) {
	// ploginfo("VTTY_Append called for console at %p", con);
	if (!con) {
		plogerro("%s: You may lose impl Console_t for con", __FUNCIDEN__);
		return nullptr;
	}
	// VTTY registration is console/TTY bookkeeping and does not need GUI tree ownership.
	const stduint SIZE_INN_BUF = 4096;
	const stduint SIZE_INN_CNT = SIZE_INN_BUF / sizeof(uni::Pair<byte, byte>);
	auto p_innbuf = new uni::Pair<byte, byte>[SIZE_INN_CNT];
	const stduint SIZE_OUT_BUF = 4096;// ring buffer for async TTY text output
	auto p_outbuf = new byte[SIZE_OUT_BUF];
	auto pblock = new vtty_type_t();
	if (!p_innbuf || !p_outbuf || !pblock) {
		delete[] p_innbuf;
		delete[] p_outbuf;
		delete pblock;
		return nullptr;
	}
	const int id = DevFs::allocate_tty_id();
	auto p = id >= 0 ? vttys.Append(con) : nullptr;
	if (!p) {
		if (id >= 0) DevFs::free_tty_id(id);
		delete[] p_innbuf;
		delete[] p_outbuf;
		delete pblock;
		return nullptr;
	}
	pblock->innput_queue = uni::Queue<uni::Pair<byte, byte>>(p_innbuf, SIZE_INN_CNT);
	pblock->output_queue = QueueLimited({_IMM(p_outbuf), SIZE_OUT_BUF});
	pblock->id = id;
	p->type = _IMM(pblock);

	if (Taskman::CurrentTB()) {
		pblock->master_pid = Taskman::CurrentPID();
	}
	else {
		pblock->master_pid = 0;
	}

	return p;
}

ProcessBlock* VTTY_EnsureTerminalShell(Dnode* tty_node, uni::Atomic<pureptr_t>* cache_slot) {
	if (!tty_node || !tty_node->type || !cache_slot) return nullptr;
	auto* cached = static_cast<ProcessBlock*>(cache_slot->load(uni::MemoryOrder_Acquire));
	if (cached) return cached;

	auto is_regular_file = [](const char* path) {
		vfs_file* file = nullptr;
		if (Filesys::Open(path, O_RDONLY, &file) < 0) return false;
		const bool regular = file && file->f_inode &&
			(file->f_inode->i_mode & I_TYPE_MASK) == I_REGULAR;
		if (file) Filesys::Close(file);
		return regular;
	};
	String runtime_path;
	const char* image_path = nullptr;
	#if (_MCCA & 0xFF00) == 0x1000
	image_path = "/md0/lpa.elf";
	if (!is_regular_file(image_path)) return nullptr;
	#elif defined(_MCU_STM32H7x) || (_MCCA & 0xFF00) == 0x8600
	if (is_regular_file("/md0/cot")) image_path = "/md0/cot";
	else {
		const auto& root = Filesys::GetSystemRuntimeRootPath();
		if (!root.getByteCount()) return nullptr;
		runtime_path = String::newFormat("%s/apps/cot", root.reference());
		if (!is_regular_file(runtime_path.reference())) return nullptr;
		image_path = runtime_path.reference();
	}
	#else
	return nullptr;
	#endif

	ProcessBlock* process = Taskman::CreateFile(image_path, RING_U, Task_Kernel, nullptr, false);
	if (!process) return nullptr;
	bool standards_ready;
	{
		auto focus_tty = process->focus_tty.Lock();
		*focus_tty = tty_node;
		const stdsint stdin_fd = process->Open("/dev/tty", O_RDWR);
		const stdsint stdout_fd = process->Open("/dev/tty", O_RDWR);
		const stdsint stderr_fd = process->Open("/dev/tty", O_RDWR);
		standards_ready = stdin_fd == 0 && stdout_fd == 1 && stderr_fd == 2;
	}
	if (!standards_ready || !process->BindReference(cache_slot)) {
		Taskman::DiscardUnstartedProcess(process);
		return nullptr;
	}
	Taskman::Append(process);
	auto* terminal = (vtty_type_t*)tty_node->type;
	terminal->master_pid = process->pid;
	terminal->proc_group.Append(process->pid);
	// Publish the runnable thread only after the cache and terminal ownership are ready.
	Taskman::AppendThread(process->main_thread);
	return process;
}

Dchain vttys = { VTTY_Free };// offs->ConT*, type->vtty_type_t
Dnode* default_vtty = nullptr; // This must never point to a Distributed SerialObject's VTTY.

#endif

#include <cpp/atomic>
Vector<stduint> blocked_vtty_pid;


Vector<BlockedFormMsg> blocked_form_msgs;
Mutex console_waiters_mutex;
#if CONFIG_ENABLE_DISTRIBUTED
// Console waiters can hold their mutex across hardware I/O; selecting the default must stay independent.
Mutex default_vtty_mutex;
#endif

Dnode* DefaultVTTY() {
	#if CONFIG_ENABLE_DISTRIBUTED
	MutexLocal guard(&default_vtty_mutex);
	#endif
	return default_vtty;
}

#if CONFIG_ENABLE_DISTRIBUTED
void outtxt(const char* data, stduint length) {
	Distributed::CaptureSystemOutput(data, length);
	auto* target = con0_out;
	if (auto* serial = SerialObject::FromOutput(target)) serial->WriteLog(data, length);
	else if (target) target->out(data, length);
}

void outerr(const char* data, stduint length) { outtxt(data, length); }
#endif

static Atomic<byte> console_has_blocked_waiters = 0;
static Atomic<byte> console_wake_pending = 0;
static Atomic<stduint> console_interrupt_tty = 0;

void RefreshConsoleBlockedStateUnlocked() {
	byte has_waiters = blocked_vtty_pid.Count() || blocked_form_msgs.Count();
	console_has_blocked_waiters.store(has_waiters, MemoryOrder_Release);
}

void Consman::WakeBlockedWaiters() {
	if (!console_has_blocked_waiters.load(MemoryOrder_Acquire)) return;
	syssend_async(Task_Console, nullptr, 0, (stduint)ConsoleMsg::TEST);
}

void Consman::WakeBlockedWaitersDeferred() {
	if (!console_has_blocked_waiters.load(MemoryOrder_Acquire)) return;
	if (console_wake_pending.exchange(1, MemoryOrder_Acq_Rel)) return;
	DeviceEvent event = {};
	event.kind = _IMM(DeviceEventKind::ConsoleWake);
	event.count = 1;
	if (!device_event_proc(Task_Devsman, event)) {
		console_wake_pending.store(0, MemoryOrder_Release);
	}
}

void Consman::InterruptForeground(Dnode* tty, bool deferred) {
	if (!tty) return;
	if (deferred) {
		console_interrupt_tty.store(_IMM(tty), MemoryOrder_Release);
		if (console_wake_pending.exchange(1, MemoryOrder_Acq_Rel)) return;
		DeviceEvent event = {};
		event.kind = _IMM(DeviceEventKind::ConsoleWake);
		event.count = 1;
		if (!device_event_proc(Task_Devsman, event)) {
			console_wake_pending.store(0, MemoryOrder_Release);
			console_interrupt_tty.store(0, MemoryOrder_Release);
		}
		return;
	}
	if (!tty->type) return;
	auto* terminal = reinterpret_cast<vtty_type_t*>(tty->type);
	for (stduint index = terminal->proc_group.Count(); index > 0; index--) {
		const stduint pid = terminal->proc_group[index - 1];
		if (pid < TaskCount || pid == terminal->master_pid) continue;
		#if defined(_ARCH_ARM_ProfileM) && !CONFIG_ENABLE_MMU
		// M-profile NoMMU cannot construct a user signal frame yet, so apply SIGINT's default action here.
		Taskman::Exit(Taskman::Locate(pid), 128 + SIGINT);
		#else
		sys_kill(pid, SIGINT, 0);
		#endif
	}
}

void Consman::DispatchDeferredWake() {
	console_wake_pending.store(0, MemoryOrder_Release);
	Dnode* tty = (Dnode*)console_interrupt_tty.exchange(0, MemoryOrder_Acq_Rel);
	if (tty) InterruptForeground(tty, false);
	if (!console_has_blocked_waiters.load(MemoryOrder_Acquire)) return;
	(void)syssend_async(Task_Console, nullptr, 0, (stduint)ConsoleMsg::TEST);
}




//// ---- ---- DYNAMIC CORE ---- ---- ////

static bool ifContainBlockedTTY(ProcessBlock* ppb) {
	if (!ppb) return false;
	MutexLocal waiters_guard(&console_waiters_mutex);
	for0(i, blocked_vtty_pid.Count()) {
		ProcessBlock* p = ProcessBlock::AcquireActiveByPID(blocked_vtty_pid[i]);
		if (p) {
			bool match = false;
			if (p == ppb) {
				match = true;
			} else {
				if ((stduint)p < (stduint)ppb) {
					auto lock1 = p->focus_tty.Lock();
					auto lock2 = ppb->focus_tty.Lock();
					match = (*lock1 == *lock2);
				} else {
					auto lock1 = ppb->focus_tty.Lock();
					auto lock2 = p->focus_tty.Lock();
					match = (*lock1 == *lock2);
				}
			}
			ProcessBlock::Release(p);
			if (match) {
				return true;
			}
		}
	}
	return false;
}// To OPTIMIZE

static stdsint ConsoleMsg_RDWR(const FMT_ConsoleMsg_RDWR* data, bool wr_type) {
	ProcessBlock* pb = ProcessBlock::AcquireActiveByPID(data->pid);
	if (!pb) return 0;
	const stduint rw_buffer_size = 0x8000;
	byte* rw_buffer = (byte*)malloc(rw_buffer_size);
	if (!rw_buffer) {
		ProcessBlock::Release(pb);
		return 0;
	}

	stduint total_bytes = 0;
	stduint bytes_left = data->len;
	stduint curr_addr = data->usr_addr;
	Dnode* tty_node = nullptr;
	{
		// Resolve the current foreground TTY inside Task_Console so fileman
		// does not carry focus_tty ownership across the actual tty I/O.
		auto focus_tty = pb->focus_tty.Lock();
		tty_node = *focus_tty;
	}
	if (!tty_node) {
		ProcessBlock::Release(pb);
		free(rw_buffer);
		return 0;
	}

	// Hold console_waiters_mutex across validation AND I/O to prevent
	// Graphic thread from destroying the TTY node via FCLEANPROC concurrently.
	MutexLocal vttys_guard(&console_waiters_mutex);
	{
		extern Dchain vttys;
		bool found = false;
		for (auto nod = vttys.Root(); nod; nod = nod->next) {
			if (nod == tty_node) { found = true; break; }
		}
		if (!found) {
			ProcessBlock::Release(pb);
			free(rw_buffer);
			return 0;
		}
	}

	while (bytes_left > 0) {
		stduint chunk = minof(bytes_left, rw_buffer_size);
		stdsint bytes_processed = 0;

		if (wr_type) {
			if (MccaMemCopyP(rw_buffer, nullptr, true,
				(void*)curr_addr, pb, false, chunk) != chunk) break;
			bytes_processed = (stdsint)global_devfs.writfl(tty_node, Slice64{ 0, chunk }, rw_buffer);
		}
		else {
			bytes_processed = (stdsint)global_devfs.readfl(tty_node, Slice64{ 0, chunk }, rw_buffer);
			if (bytes_processed > 0) {
				if (MccaMemCopyP((void*)curr_addr, pb, false,
					rw_buffer, nullptr, true, bytes_processed) !=
					stduint(bytes_processed)) break;
			}
		}

		if (bytes_processed <= 0) {
			break;
		}

		total_bytes += (stduint)bytes_processed;
		curr_addr += (stduint)bytes_processed;
		bytes_left -= (stduint)bytes_processed;
		if ((stduint)bytes_processed < chunk) {
			break;
		}
	}

	free(rw_buffer);
	ProcessBlock::Release(pb);
	return total_bytes;
}

void _Comment(R1) serv_cons_loop()
{
	volatile stduint sig_type = 0, sig_src, ret;
	volatile stduint to_args[4];
	int ch;

	Filesys::MountFilesys(&global_devfs, nullptr, "/dev");
	// ploginfo("[DevFs] Mounted to /dev");
	while (true) {
		bool skip_waiter_maintenance = false;
		// Block here to wait for messages or wake notifications
		sysrecv(ANYPROC, (void*)to_args, byteof(to_args), (usize*)&sig_type, (usize*)&sig_src);
		ProcessBlock* safe_pb = ProcessBlock::Acquire(sig_src);
		if (safe_pb) {
			switch (ConsoleMsg(sig_type)) {
			case ConsoleMsg::TEST: break;

			case ConsoleMsg::READ:
				ret = ConsoleMsg_RDWR((FMT_ConsoleMsg_RDWR*)to_args, false);
				syssend_async(sig_src, (void*)&ret, sizeof(ret));
				// Keep tty read/write isolated from blocked waiter maintenance.
				skip_waiter_maintenance = true;
				break;
			case ConsoleMsg::WRIT:
				ret = ConsoleMsg_RDWR((FMT_ConsoleMsg_RDWR*)to_args, true);
				syssend_async(sig_src, (void*)&ret, sizeof(ret));
				skip_waiter_maintenance = true;
				break;

			case ConsoleMsg::INNC:// ReadChar(ASCII): normal \n \r ...
				if (!ifContainBlockedTTY(safe_pb)) {
					MutexLocal waiters_guard(&console_waiters_mutex);
					blocked_vtty_pid.Append(safe_pb->getID());
					RefreshConsoleBlockedStateUnlocked();
					// ploginfo("Blocked TTY %u by %u", pb->focus_tty, pb->getID());
				}
				else {
					ret = ~_IMM0;
					syssend_async(sig_src, (void*)&ret, sizeof(ret), 0);
				}
				break;

			default:
				plogerro("Unknown consmsg type %u", sig_type);
				break;
			}
			ProcessBlock::Release(safe_pb);
		}
		if (skip_waiter_maintenance) {
			continue;
		}

		{
			MutexLocal waiters_guard(&console_waiters_mutex);
			for (stduint i = 0; i < blocked_vtty_pid.Count(); i++) {
				stduint pid = blocked_vtty_pid[i];
				if (!pid) continue;

				ProcessBlock* ppb = ProcessBlock::AcquireActiveByPID(pid);
				// Identify and clean up processes that are no longer accessible for active resource use.
				if (!ppb) {
					blocked_vtty_pid.Remove(i--);
					continue;
				}

				auto focus_tty = ppb->focus_tty.Lock();
				Dnode* tty_nod = *focus_tty;
				// Verify the TTY node is still alive before accessing its innput_queue.
				// Graphic thread may destroy it concurrently via FCLEANPROC.
				// (console_waiters_mutex already held by outer scope)
				uni::Queue<uni::Pair<byte, byte>>* q = nullptr;
				uni::Pair<byte, byte> pair;
				if (tty_nod) {
					extern Dchain vttys;
					for (auto nod = vttys.Root(); nod; nod = nod->next) {
						if (nod == tty_nod) { q = VTTY_INNQ(tty_nod); break; }
					}
				}
				if (q && q->Dequeue(pair)) {
					stdsint val = (stdsint)((stduint)pair.first | ((stduint)pair.second << 8));
					blocked_vtty_pid.Remove(i--);
					syssend_async(pid, &val, byteof(val));
				}
				ProcessBlock::Release(ppb);
			}
			RefreshConsoleBlockedStateUnlocked();
		}
	}
}
