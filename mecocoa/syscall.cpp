// ASCII g++ TAB4 LF
// AllAuthor: @dosconio, @ArinaMgk
// ModuTitle: Syscalls
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"
#include "../include/sysinfo.hpp"

#include <cpp/Device/UART>
#include <c/driver/timer.h>
#include <c/driver/keyboard.h>
#include <c/msgface.h>
#include <c/ustring.h>
#include <c/proctrl/IAx86_64.msr.h>
#include <c/API-POSIX/sys/mman.h>

#if CONFIG_ENABLE_MMU
namespace uni {
	bool PinMappedExecutableImage(ProcessBlock* process, vfs_file* file,
		bool& created);
	void UnpinMappedExecutableImage(ProcessBlock* process, vfs_inode* inode);
}
#endif

#if !CONFIG_ENABLE_MMU
#undef mglb
#define mglb(x) _IMM(x)// the syscall table holds handler addresses as plain numbers
#endif

#define DEFSYSC extern "C" stdsint

// Kernel Signal Functions
extern "C" stduint sys_sigaction(int, const struct _POSIX_sigaction*, struct _POSIX_sigaction*);
#if !defined(_MCU_STM32H7x)
stdsint DeliverProcessSignal(ProcessBlock*, int, stduint);
#endif
extern "C" stdsint sysc_SIGR(void* context);
extern "C" stdsint sysc_TNEW(stduint, stduint, stduint);
extern "C" stdsint sysc_TEXI(stduint, stduint, stduint);
extern "C" stdsint sysc_TJOI(stduint, stduint, stduint);
extern "C" stdsint sysc_TGET(stduint, stduint, stduint);
extern "C" stdsint sysc_TDET(stduint, stduint, stduint);
extern "C" stdsint sysc_TYLD(stduint, stduint, stduint);
extern "C" stdsint sysc_FUTX(stduint, stduint, stduint);
extern "C" stdsint sysc_SOCK(stduint, stduint, stduint);
extern "C" stdsint sysc_BIND(stduint, stduint, stduint);
extern "C" stdsint sysc_CONN(stduint, stduint, stduint);
extern "C" stdsint sysc_SEND(stduint, stduint, stduint);
extern "C" stdsint sysc_RECV(stduint, stduint, stduint);
extern "C" stdsint sysc_ROUT(stduint, stduint, stduint);
extern "C" stdsint sysc_FCTL(stduint, stduint, stduint);
extern "C" stdsint sysc_SADR(stduint, stduint, stduint);
extern "C" stdsint sysc_SOPT(stduint, stduint, stduint);
extern "C" stdsint sysc_POLL(stduint, stduint, stduint);
extern "C" stdsint sysc_LIST(stduint, stduint, stduint);
extern "C" stdsint sysc_ACPT(stduint, stduint, stduint);
extern "C" stdsint sysc_SCLS(stduint, stduint, stduint);
extern "C" stdsint sysc_IOCT(stduint, stduint, stduint);
extern "C" stdsint sysc_FILE(stduint, stduint, stduint);
extern "C" stdsint sysc_TEST(stduint, stduint, stduint);
extern "C" stdsint sysc_DBUG(stduint);
extern "C" void check_and_deliver_signals(void* context);

// Syscall Wrappers
constexpr stduint SyscallTableSize = _IMM(syscall_t::STAT) + 1;
extern stduint SYSCALL_TABLE[SyscallTableSize];

void Syscall::Initialize() {
	#if _MCCA == 0x8632
	IC[IRQ_SYSCALL].setModeRupt(mglb(Handint_INTCALL_Entry), SegCo32)->DPL = 3;

	#elif _MCCA == 0x8664
	constexpr uint64 EFER_SCE = uint64(1) << 0;
	setMSR(x86MSR::EFER, getMSR(x86MSR::EFER) | EFER_SCE);
	if (uni::EnablePagingNX())
		;// ploginfo("x64 NX enabled");
	else plogwarn("x64 NX is not supported or EFER.NXE could not be enabled");
	setMSR(x86MSR::LSTAR, mglb(Handint_SYSCALL_Entry));
	setMSR(x86MSR::STAR, (_IMM(SegCo64) << 32) | (_IMM(SegCo32 | _IMM(RING_U)) << 48));
	setMSR(x86MSR::FMASK, 0x700);// TF IF DF
	stduint percore_addr = PERCORE_VBASE + Taskman::getID() * PERCORE_STRIDE;
	setMSR(x86MSR::GS_BASE, percore_addr);
	setMSR(x86MSR::KERNEL_GS_BASE, 0);

	#elif defined(_ARCH_ARM_ProfileM)
	NVIC.setPriority(IRQ_SVCall, 15);// SVCall stays the lowest: the handler makes itself atomic with PRIMASK, see handler.cpp

	#elif defined(_ARCH_ARM_ProfileA) && __BITS__ == 32
	// main() may execute SVC while the bootstrap context is still active.
	// IRQ_Entry also uses this stack before the scheduler restores a task-owned SP_svc.
	// SRSDB in IRQ_Entry stores the interrupted return frame on the current SVC stack.
	// After a task switch, the task's own SP_svc is restored and becomes active.
	auto* percore = Taskman::PCU_CORES_PERCORE[Taskman::getID()];
	if (!percore || !percore->svc_stack || !percore->svc_stack_size) {
		plogerro("[SYSCALL] bootstrap SVC stack is not initialized");
		return;
	}
	stduint mode;
	_ASM volatile("mrs %0, cpsr" : "=r"(mode));
	if ((mode & 0x1Fu) != RING_M) {
		plogerro("[SYSCALL] startup mode is not System mode");
		return;
	}
	// Set the banked SVC stack and return to System mode.
	_ASM volatile(
		"cps #0x13\n\t"
		"mov sp, %0\n\t"
		"cps #0x1f\n\t"
		"isb"
		:: "l"(_IMM(percore->svc_stack + percore->svc_stack_size)) : "memory");

	#endif
}


bool IsPwcall(syscall_t callid);
stdsint HandlePwcall(syscall_t callid, stduint p1, stduint p2, stduint p3);

#if (_MCCA & 0xFF00) == 0x8600 || (_MCCA & 0xFF00) == 0x1000 || defined(_ARCH_ARM_ProfileM) || (defined(_ARCH_ARM_ProfileA) && __BITS__ == 32)

#if (_MCCA & 0xFF00) == 0x8600 || (_MCCA & 0xFF00) == 0x1000
__attribute__((optimize("O0")))
#endif
stduint syscall(syscall_t callid, stduint para1, stduint para2, stduint para3) {
	stduint ret;
	#if   (_MCCA & 0xFF00) == 0x8600
	#if   (_MCCA & 0xFF00) == 0x8600
	if (IsPwcall(callid)) {
		ret = HandlePwcall(callid, para1, para2, para3);
	}
	else if (callid == syscall_t::FILE) {
		ret = sysc_FILE(para1, para2, para3);
	}
	else if (_IMM(callid) >= numsof(SYSCALL_TABLE)) {
		plogerro("syscall: callid out of range: %u", callid);
		loop HALT();
	}
	else {
		ret = reinterpret_cast<stdsint(*)(stduint, stduint, stduint)>(SYSCALL_TABLE[_IMM(callid)])(para1, para2, para3);
	}
	#endif

	#elif (_MCCA & 0xFF00) == 0x1000
	void syscall_body(NormalTaskContext * cxt);
	auto th = Taskman::CurrentTB();
	th->context.a7 = _IMM(callid);
	th->context.a0 = para1;
	th->context.a1 = para2;
	th->context.a2 = para3;
	syscall_body(&th->context);
	ret = th->context.a0;

	#elif defined(_ARCH_ARM_ProfileA) && __BITS__ == 32
	if (callid == syscall_t::TEST) {
		ret = sysc_TEST(para1, para2, para3);
	}
	else if (callid == syscall_t::DBUG) {
		ret = sysc_DBUG(para1);
	}
	else if (callid == syscall_t::FILE) {
		ret = sysc_FILE(para1, para2, para3);
	}
	else if (_IMM(callid) >= numsof(SYSCALL_TABLE) || !SYSCALL_TABLE[_IMM(callid)]) {
		return stduint(-ENOSYS);
	}
	else {
		ret = reinterpret_cast<stdsint(*)(stduint, stduint, stduint)>(SYSCALL_TABLE[_IMM(callid)])(para1, para2, para3);
	}

	#elif defined(_ARCH_ARM_ProfileM)
	if (callid == syscall_t::TEST) {
		ret = sysc_TEST(para1, para2, para3);
	}
	else if (callid == syscall_t::DBUG) {
		ret = sysc_DBUG(para1);
	}
	else if (callid == syscall_t::FILE) {
		ret = sysc_FILE(para1, para2, para3);
	}
	else if (_IMM(callid) >= numsof(SYSCALL_TABLE) || !SYSCALL_TABLE[_IMM(callid)]) {
		plogerro("syscall: callid %u is not built for ARM", _IMM(callid));
		return ~_IMM0;
	} else {
		ret = reinterpret_cast<stdsint(*)(stduint, stduint, stduint)>(SYSCALL_TABLE[_IMM(callid)])(para1, para2, para3);
	}
	#endif
	return ret;
}

Mutex outc_mutex;// for con-io

DEFSYSC sysc_OUTC(stduint ch, stduint len) {
	// ploginfo("sysc_OUTC: ch = %[x], len = %[x]", ch, len);
	MutexLocal mutex(&outc_mutex);
	auto th = Taskman::CurrentTB();
	KASSERT(th != nullptr);
	if (auto pid = th->parent_process) {
		auto focus_tty = pid->focus_tty.Lock();
		if (auto con = *focus_tty ? (Console_t*)(*focus_tty)->offs : 0)
		{
			if (!len) con->OutChar(ch);
			else while (len) {
				stduint crt_len = 0x1000 - (ch & 0xFFF);
				if (len < crt_len) crt_len = len;
				#if CONFIG_ENABLE_MMU
				auto pa = pid->paging[ch];
				if (_IMM(pa) == ~_IMM0) {
					plogerro("OUTC");
					return -1;
				}
				#else
				auto pa = (void*)(stduint)ch;// without an MMU the user address is the physical one
				#endif
				con->out((rostr)pa, crt_len);
				ch += crt_len;
				len -= crt_len;
			}
			// con->OutChar(nil);
			return 0;
		}
		else plogerro("sysc_OUTC: pid = %u", pid->getID());
	}
	else plogerro("sysc_try: null task");
	return -1;
}

DEFSYSC sysc_INNC(stduint blocked, stduint usr_keycode, stduint usr_props) {
	usize ret = ~_IMM0;
	usize msgbuf[4];
	byte kc = 0;
	byte props = 0;
	// Read from its TTY, return -1 if the TTY is occupied
	auto th = Taskman::CurrentTB();
	KASSERT(th != nullptr);
	auto ppb = th->parent_process;
	if (blocked) {
		msgbuf[3] = ppb->getID();
		syssend(Task_Console, sliceof(msgbuf), _IMM(ConsoleMsg::INNC));//
		sysrecv(Task_Console, &ret, byteof(ret));// need Context
		if (ret != ~_IMM0) {
			kc = (byte)(ret >> 8);
			props = (kc && (ret & _VTTY_MASK_INN_UP)) ? 1 : 0;
			ret = kc ? (ret & _VTTY_MASK_INN_CH) : (ret & 0xFFU);
		}
	}
	else {
		auto focus_tty = ppb->focus_tty.Lock();
		uni::Queue<uni::Pair<byte, byte>>* q = *focus_tty ? VTTY_INNQ(*focus_tty) : nullptr;
		uni::Pair<byte, byte> pair;
		if (q && q->Dequeue(pair)) {
			kc = pair.second;
			props = (kc && (pair.first & _VTTY_MASK_INN_UP)) ? 1 : 0;
			ret = kc ? (pair.first & _VTTY_MASK_INN_CH) : pair.first;
		}
	}
	if (ret != ~_IMM0) {
		if (usr_keycode) MccaMemCopyP((void*)usr_keycode, ppb, false, &kc, nullptr, true, sizeof(kc));
		if (usr_props) MccaMemCopyP((void*)usr_props, ppb, false, &props, nullptr, true, sizeof(props));
	}
	return ret;
}

#endif

DEFSYSC sysc_EXIT(stduint code) {
	// IC.enInterrupt(false);
	Taskman::ExitCurrent(code);
	printlog(_LOG_FATAL, "sysc_EXIT unreachable");// unreachable
	return -1;
}

DEFSYSC sysc_TIME(stduint unit) {
	switch (unit) {
	case 0:// second
		return Systime::GetTick() / Systime::GetTickFrequency();// mecocoa_global->system_time.sec;
	case 1:// ms
		return stduint(Systime::TicksToMilliseconds(Systime::GetTick()));
	case 0x10: { // Date in BCD: 0xYYYYMMDD
		datime_t date{};
		if (!Systime::GetDateTime(date)) return stduint(-1);
		uint32 bcd_year = ((date.year / 1000) << 12) | (((date.year / 100) % 10) << 8) | (((date.year / 10) % 10) << 4) | (date.year % 10);
		uint32 bcd_mon = (((date.month + 1) / 10) << 4) | ((date.month + 1) % 10);
		uint32 bcd_mday = ((date.mday / 10) << 4) | (date.mday % 10);
		return (bcd_year << 16) | (bcd_mon << 8) | bcd_mday;
	}
	case 0x11: { // Time in BCD: 0x00HHMMSS
		datime_t date{};
		if (!Systime::GetDateTime(date)) return stduint(-1);
		uint32 bcd_hour = ((date.hour / 10) << 4) | (date.hour % 10);
		uint32 bcd_min = ((date.minute / 10) << 4) | (date.minute % 10);
		uint32 bcd_sec = ((date.second / 10) << 4) | (date.second % 10);
		return (bcd_hour << 16) | (bcd_min << 8) | bcd_sec;
	}
	case stduint(syscall_time_operation_t::GetSystemTime): {
		timeval_t value{};
		return Systime::GetSystemTime(value) ? stdsint(value.sec) : -1;
	}
	case stduint(syscall_time_operation_t::IsValid): {
		SystemTimeInfo info{};
		Systime::GetSystemTimeInfo(info);
		return info.valid ? 1 : 0;
	}
	case stduint(syscall_time_operation_t::GetUtcOffset): {
		SystemTimeInfo info{};
		Systime::GetSystemTimeInfo(info);
		return info.config.utc_offset_minutes;
	}
	default:
		plogwarn("Invalid time unit: %u", unit);
		return -1;
	}
}

#if (_MCCA & 0xFF00) == 0x8600 || (_MCCA & 0xFF00) == 0x1000 || defined(_ARCH_ARM_ProfileM) || (defined(_ARCH_ARM_ProfileA) && __BITS__ == 32)

DEFSYSC sysc_REST(stduint unit, stduint time) {
	if (time == 0) {
		Taskman::Schedule(true);
		return 0;
	}
	
	stduint timeout = 0;
	switch (unit) {
	case 0: // second
		timeout = time * CONFIG_SysTickFreq;
		break;
	case 1: // ms
		timeout = time * CONFIG_SysTickFreq / 1000;
		if (!timeout) timeout = 1; // At least 1 tick
		break;
	default:
		plogwarn("Invalid time unit: %u", unit);
		return -1;
	}

	auto th = Taskman::CurrentTB();
	bool state_rupt = IC.TryMaskInterrupt();

	th->Block(ThreadBlock::BlockReason::BR_Resting); // Block the thread to wait for timer
	if (!Systime::AppendThreadWake(timeout, th->tid)) {
		th->Unblock(ThreadBlock::BlockReason::BR_Resting);
		if (state_rupt) IC.enInterrupt(true);
		Taskman::Schedule(true);
		return -1;
	}
	if (state_rupt) IC.enInterrupt(true);
	
	Taskman::Schedule(true);
	if (_sigset_raw(&th->pending_signals) & ~_sigset_raw(&th->blocked_signals)) {
		return -4; // -EINTR
	}
	return 0;
}

DEFSYSC sysc_COMM(stduint op, stduint to, stduint msg) {
	auto th = Taskman::CurrentTB();
	bool msg_in_kernel = false;
	usize ret = 0;
	// ploginfo("sysc_COMM:[th%u] op = %x, to = %x, msg = %x", th->getID(), op, to, msg);
	if (op & (COMM_SEND | COMM_SEND_ASYNC)) { // SEND or ASYNC_SEND
		// ploginfo("%d --> %d: 0x%[x]", pb->getID(), to, msg);
		if ((ret = msg_send(th, to, (CommMsg*)msg, msg_in_kernel, (op & COMM_SEND_ASYNC) != 0))) return ret;
	}
	if (op & COMM_RECV) { // RECV
		// if (to && to != ~_IMM0) ploginfo("%d <-- %d", pb->getID(), to);
		ret = msg_recv(th, to, (CommMsg*)msg, msg_in_kernel);
	}
	if (op & (COMM_SEND | COMM_SEND_ASYNC | COMM_RECV)); else {
		plogerro("Invalid op %x", op);
		return 0xF0F0;
	}
	if (th->state == ThreadBlock::State::Pended) {
		Taskman::Schedule(true);
	}
	if (_sigset_raw(&th->pending_signals) & ~_sigset_raw(&th->blocked_signals)) {
		return -4; // -EINTR
	}
	return ret;
}

DEFSYSC sysc_FILE(stduint operation, stduint argument, stduint request) {
	if (operation > _IMM(SyscallExtendFile::RenameAt)) return -ENOSYS;
	stduint message[] = {operation, argument, request};
	const auto sent = stdsint(syssend(Task_FileSys, message, sizeof(message), _IMM(FilemanMsg::EXTEND)));
	if (sent) return sent < 0 ? sent : -EIO;
	stdsint status = -EIO;
	const auto received = stdsint(sysrecv(Task_FileSys, &status, sizeof(status)));
	return received ? (received < 0 ? received : -EIO) : status;
}

DEFSYSC sysc_OPEN(stduint usr_filepath, stduint flag, stduint mode)
{
	ThreadBlock* th = Taskman::CurrentTB();
	stdsint open_buf[1];
	ProcessBlock* pb = th->parent_process;
	struct { stduint flag;stduint pid;rostr usr_filepath; stduint mode; } open_msg;
	open_msg.flag = flag;
	open_msg.mode = mode;
	open_msg.pid = th->getID();
	open_msg.usr_filepath = (rostr)usr_filepath;
	syssend(Task_FileSys, &open_msg, sizeof(open_msg), _IMM(FilemanMsg::OPEN));
	sysrecv(Task_FileSys, open_buf, byteof(open_buf));
	return open_buf[0];
}

DEFSYSC sysc_CLOS(stduint fd) {
	ThreadBlock* th = Taskman::CurrentTB();
	stdsint open_buf[1];
	struct { stduint fd;stduint pid; } open_msg = { fd , th->parent_process->pid };
	syssend(Task_FileSys, &open_msg, sizeof(open_msg), 0x03);
	sysrecv(Task_FileSys, open_buf, byteof(open_buf));
	return open_buf[0];// 0 for success
}

DEFSYSC sysc_MANA(stduint func, stduint arg1, stduint arg2) {
	if (func > 1) return -EINVAL;
	auto* pb = Taskman::CurrentPB();
	if (!pb) return -ESRCH;
	if (!Userman::IsRoot(*pb)) return -EPERM;
	switch (func)
	{
	case 0:// shutdown
		#if (_MCCA & 0xFF00) == 0x8600 || (_MCCA & 0xFF00) == 0x1000
		Coreman::Shutdown();
		#endif
		break;
	case 1:// reboot
		#if (_MCCA & 0xFF00) == 0x8600 || (_MCCA & 0xFF00) == 0x1000
		Coreman::Reboot();
		#endif
		break;

	default:
		break;
	}
	return 0;
}

DEFSYSC sysc_DUP2(stduint oldfd, stduint newfd) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th->parent_process;
	return pb->Dup2((int)oldfd, (int)newfd);
}

DEFSYSC sysc_PIPE(stduint usr_pipefd) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th->parent_process;
	return pb->Pipe((int*)usr_pipefd);
}

static stdsint CopySocketAddressFromUser(byte* buffer, stduint capacity, stduint usr_addr, stduint addr_length, ProcessBlock* pb) {
	if (!buffer || !pb || !usr_addr || addr_length < sizeof(uni::Network::SocketAddress)) return -1;
	uni::Network::SocketAddress head{};
	MccaMemCopyP(&head, nullptr, true, (const void*)usr_addr, pb, false, sizeof(head));
	if (head.length < sizeof(head) || addr_length < head.length || head.length > capacity) return -1;
	MccaMemCopyP(buffer, nullptr, true, (const void*)usr_addr, pb, false, head.length);
	return head.length;
}

DEFSYSC sysc_SOCK(stduint domain, stduint type, stduint protocol) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th->parent_process;
	return pb ? pb->Socket(domain, type, protocol) : -1;
}

DEFSYSC sysc_BIND(stduint fd, stduint usr_addr, stduint addr_length) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th->parent_process;
	if (!pb) return -1;
	byte address_buffer[sizeof(uni::Network::SocketAddressIPv6)] = {};
	const stdsint copied = CopySocketAddressFromUser(address_buffer, sizeof(address_buffer), usr_addr, addr_length, pb);
	if (copied < 0) return -1;
	return pb->BindSocket((int)fd,
		reinterpret_cast<const uni::Network::SocketAddress*>(address_buffer), stduint(copied));
}

DEFSYSC sysc_CONN(stduint fd, stduint usr_addr, stduint addr_length) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th->parent_process;
	if (!pb) return -1;
	byte address_buffer[sizeof(uni::Network::SocketAddressIPv6)] = {};
	const stdsint copied = CopySocketAddressFromUser(address_buffer, sizeof(address_buffer), usr_addr, addr_length, pb);
	if (copied < 0) return -1;
	return pb->ConnectSocket((int)fd,
		reinterpret_cast<const uni::Network::SocketAddress*>(address_buffer), stduint(copied));
}

DEFSYSC sysc_SEND(stduint fd, stduint usr_req, stduint flags) {
	(void)flags;
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th->parent_process;
	if (!pb || !usr_req) return -1;
	syscall_net_send_t req{};
	MccaMemCopyP(&req, nullptr, true, (const void*)usr_req, pb, false, sizeof(req));
	if (req.length && !req.payload) return -1;
	byte address_buffer[sizeof(uni::Network::SocketAddressIPv6)] = {};
	const uni::Network::SocketAddress* address = nullptr;
	if (req.address || req.address_length) {
		const stdsint copied = CopySocketAddressFromUser(address_buffer, sizeof(address_buffer),
			(stduint)req.address, req.address_length, pb);
		if (copied < 0) return -1;
		address = reinterpret_cast<const uni::Network::SocketAddress*>(address_buffer);
	}
	byte* payload_buffer = nullptr;
	if (req.length) {
		payload_buffer = new byte[req.length];
		if (!payload_buffer) return -1;
		MccaMemCopyP(payload_buffer, nullptr, true, req.payload, pb, false, req.length);
	}
	const stdsint ret = pb->SendSocket((int)fd, payload_buffer, req.length, address);
	delete[] payload_buffer;
	return ret;
}

DEFSYSC sysc_RECV(stduint fd, stduint usr_req, stduint flags) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th->parent_process;
	if (!pb || !usr_req) return -1;
	syscall_net_recv_t req{};
	MccaMemCopyP(&req, nullptr, true, (const void*)usr_req, pb, false, sizeof(req));
	if (req.capacity && !req.payload) return -1;
	byte* payload_buffer = nullptr;
	if (req.capacity) {
		payload_buffer = new byte[req.capacity];
		if (!payload_buffer) return -1;
	}
	uni::Network::SocketAddressIPv6 address_buffer{};
	stduint address_length = req.address && req.address_length ? sizeof(address_buffer) : 0;
	const stduint io_flags = (flags & syscall_net_msg_flag_dontwait) ? 0 : syscall_net_io_flag_wait;
	const stdsint ret = pb->RecvSocket((int)fd, payload_buffer, req.capacity,
		address_length ? reinterpret_cast<uni::Network::SocketAddress*>(&address_buffer) : nullptr,
		address_length ? &address_length : nullptr, io_flags);
	if (ret > 0 && req.payload) {
		MccaMemCopyP(req.payload, pb, false, payload_buffer, nullptr, true, stduint(ret));
	}
	if (ret >= 0 && req.address && req.address_length) {
		stduint user_length = 0;
		MccaMemCopyP(&user_length, nullptr, true, req.address_length, pb, false, sizeof(user_length));
		if (user_length >= address_length && address_length) {
			MccaMemCopyP(req.address, pb, false, &address_buffer, nullptr, true, address_length);
			MccaMemCopyP(req.address_length, pb, false, &address_length, nullptr, true, sizeof(address_length));
		}
	}
	delete[] payload_buffer;
	return ret;
}

DEFSYSC sysc_FCTL(stduint fd, stduint cmd, stduint arg) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th ? th->parent_process : nullptr;
	if (!pb) return -1;
	return pb->Fcntl((int)fd, (int)cmd, arg);
}

DEFSYSC sysc_SADR(stduint fd, stduint usr_req, stduint func) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th ? th->parent_process : nullptr;
	if (!pb || !usr_req) return -1;

	syscall_net_socket_address_t req{};
	MccaMemCopyP(&req, nullptr, true, (const void*)usr_req, pb, false, sizeof(req));
	if (!req.address || !req.address_length) return -1;

	stduint user_length = 0;
	MccaMemCopyP(&user_length, nullptr, true, req.address_length, pb, false, sizeof(user_length));
	if (user_length < sizeof(uni::Network::SocketAddressIPv4)) return -1;

	uni::Network::SocketAddressIPv6 address_buffer{};
	stduint address_length = sizeof(address_buffer);
	bool peer = false;
	switch (syscall_net_socket_address_func_t(func)) {
	case syscall_net_socket_address_func_t::Local:
		break;
	case syscall_net_socket_address_func_t::Peer:
		peer = true;
		break;
	default:
		return -1;
	}
	const stdsint ret = pb->GetSocketAddress((int)fd, peer,
		reinterpret_cast<uni::Network::SocketAddress*>(&address_buffer), &address_length);
	if (ret < 0) return ret;
	if (user_length < address_length) return -1;
	MccaMemCopyP(req.address, pb, false, &address_buffer, nullptr, true, address_length);
	MccaMemCopyP(req.address_length, pb, false, &address_length, nullptr, true, sizeof(address_length));
	return 0;
}

DEFSYSC sysc_SOPT(stduint fd, stduint usr_req, stduint func) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th ? th->parent_process : nullptr;
	if (!pb || !usr_req) return -1;

	syscall_net_socket_option_t req{};
	MccaMemCopyP(&req, nullptr, true, (const void*)usr_req, pb, false, sizeof(req));
	if (!req.option_value) return -1;

	switch (syscall_net_socket_option_func_t(func)) {
	case syscall_net_socket_option_func_t::Set: {
		if (req.option_length < sizeof(int)) return -1;
		int value = 0;
		if ((req.option_name == syscall_net_socket_option_receive_timeout ||
			req.option_name == syscall_net_socket_option_send_timeout) &&
			req.option_length >= sizeof(syscall_timeval_t)) {
			syscall_timeval_t timeout{};
			MccaMemCopyP(&timeout, nullptr, true, req.option_value, pb, false, sizeof(timeout));
			value = int(timeout.tv_sec * 1000 + (timeout.tv_usec + 999) / 1000);
		}
		else {
			MccaMemCopyP(&value, nullptr, true, req.option_value, pb, false, sizeof(value));
		}
		return pb->SetSocketOption((int)fd, req.level, req.option_name, value);
	}
	case syscall_net_socket_option_func_t::Get: {
		if (!req.result_length || req.option_length < sizeof(int)) return -1;
		int value = 0;
		const stdsint ret = pb->GetSocketOption((int)fd, req.level, req.option_name, &value);
		if (ret < 0) return ret;
		stduint length = sizeof(value);
		if ((req.option_name == syscall_net_socket_option_receive_timeout ||
			req.option_name == syscall_net_socket_option_send_timeout) &&
			req.option_length >= sizeof(syscall_timeval_t)) {
			syscall_timeval_t timeout{};
			timeout.tv_sec = stduint(value / 1000);
			timeout.tv_usec = stduint(value % 1000) * 1000;
			length = sizeof(timeout);
			MccaMemCopyP(req.option_value, pb, false, &timeout, nullptr, true, length);
		}
		else {
			MccaMemCopyP(req.option_value, pb, false, &value, nullptr, true, length);
		}
		MccaMemCopyP(req.result_length, pb, false, &length, nullptr, true, sizeof(length));
		return 0;
	}
	default:
		return -1;
	}
}

DEFSYSC sysc_POLL(stduint usr_fds, stduint nfds, stduint timeout) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th ? th->parent_process : nullptr;
	if (!pb || nfds > 64) return -1;
	if (!nfds) return pb->Poll(nullptr, 0, (stdsint)timeout);
	if (!usr_fds) return -1;
	syscall_pollfd_t* fds = new syscall_pollfd_t[nfds];
	if (!fds) return -1;
	MccaMemCopyP(fds, nullptr, true, (const void*)usr_fds, pb, false, sizeof(syscall_pollfd_t) * nfds);
	const stdsint ret = pb->Poll(fds, nfds, (stdsint)timeout);
	if (ret >= 0) {
		MccaMemCopyP((void*)usr_fds, pb, false, fds, nullptr, true, sizeof(syscall_pollfd_t) * nfds);
	}
	delete[] fds;
	return ret;
}

DEFSYSC sysc_LIST(stduint fd, stduint backlog, stduint) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th ? th->parent_process : nullptr;
	if (!pb) return -1;
	return pb->ListenSocket((int)fd, backlog);
}

DEFSYSC sysc_ACPT(stduint fd, stduint usr_addr, stduint usr_addr_length) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th ? th->parent_process : nullptr;
	if (!pb) return -1;

	uni::Network::SocketAddressIPv6 address_buffer{};
	stduint address_length = sizeof(address_buffer);
	uni::Network::SocketAddress* address = nullptr;
	stduint* address_length_ptr = nullptr;
	if (usr_addr || usr_addr_length) {
		if (!usr_addr || !usr_addr_length) return -1;
		stduint user_length = 0;
		MccaMemCopyP(&user_length, nullptr, true, (const void*)usr_addr_length, pb, false, sizeof(user_length));
		if (user_length < sizeof(uni::Network::SocketAddressIPv4)) return -1;
		address = reinterpret_cast<uni::Network::SocketAddress*>(&address_buffer);
		address_length_ptr = &address_length;
	}

	const stdsint new_fd = pb->AcceptSocket((int)fd, address, address_length_ptr);
	if (new_fd < 0) return new_fd;
	if (new_fd >= 0 && address && address_length_ptr) {
		MccaMemCopyP((void*)usr_addr, pb, false, address, nullptr, true, *address_length_ptr);
		MccaMemCopyP((void*)usr_addr_length, pb, false, address_length_ptr, nullptr, true, sizeof(*address_length_ptr));
	}
	return new_fd;
}

DEFSYSC sysc_SCLS(stduint fd, stduint how, stduint) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th ? th->parent_process : nullptr;
	if (!pb) return -1;
	return pb->ShutdownSocket((int)fd, how);
}

DEFSYSC sysc_SEEK(stduint fd, stduint address, stduint whence) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th ? th->parent_process : nullptr;
	if (!pb) return -ESRCH;
	file_seek_request_t request{};
	const bool kernel = pb->ring == RING_M;
	if (!address ||
		MccaMemCopyP(&request, nullptr, true, (const void*)address, kernel ? nullptr : pb, kernel, sizeof(request)) != sizeof(request)) return -EFAULT;
	if (!kernel && !PrepareUserBuffer(pb, address, sizeof(request), true)) return -EFAULT;
	request.result = pb->Seek((int)fd, request.offset, (int)whence);
	if (request.result < 0) return stdsint(request.result);
	return MccaMemCopyP((void*)address, kernel ? nullptr : pb, kernel, &request, nullptr, true, sizeof(request)) == sizeof(request) ? 0 : -EFAULT;
}

DEFSYSC sysc_ROUT(stduint func, stduint p1, stduint p2) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th ? th->parent_process : nullptr;
	if (!pb || !p1) return -1;
	switch (syscall_net_route_func_t(func)) {
	case syscall_net_route_func_t::IPv4Default: {
		syscall_net_route_ipv4_t route{};
		if (p2 < sizeof(route)) return -1;
		#if CONFIG_ENABLE_NETWORK
		if (!Devsman::GetDefaultIPv4Route(&route, sizeof(route))) return -1;
		MccaMemCopyP((void*)p1, pb, false, &route, nullptr, true, sizeof(route));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::IPv4InterfaceCount: {
		if (p2 < sizeof(stduint)) return -1;
		#if CONFIG_ENABLE_NETWORK
		const stduint count = Devsman::LinkDeviceCount();
		MccaMemCopyP((void*)p1, pb, false, &count, nullptr, true, sizeof(count));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::IPv4Interface: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_interface_ipv4_t iface{};
		if (p2 < sizeof(iface)) return -1;
		MccaMemCopyP(&iface, nullptr, true, (void*)p1, pb, false, sizeof(iface));
		const stduint index = iface.link_index;
		if (!Devsman::GetIPv4Interface(index, &iface, sizeof(iface))) return -1;
		MccaMemCopyP((void*)p1, pb, false, &iface, nullptr, true, sizeof(iface));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::IPv4ApplyConfig: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_config_ipv4_t config{};
		if (p2 < sizeof(config)) return -1;
		MccaMemCopyP(&config, nullptr, true, (void*)p1, pb, false, sizeof(config));
		return Devsman::ApplyIPv4Config(&config, sizeof(config)) ? 0 : -1;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::IPv4ArpCacheCount: {
		if (p2 < sizeof(stduint)) return -1;
		#if CONFIG_ENABLE_NETWORK
		const stduint count = Devsman::IPv4ArpCacheCount();
		MccaMemCopyP((void*)p1, pb, false, &count, nullptr, true, sizeof(count));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::IPv4ArpCacheEntry: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_arp_ipv4_t entry{};
		if (p2 < sizeof(entry)) return -1;
		MccaMemCopyP(&entry, nullptr, true, (void*)p1, pb, false, sizeof(entry));
		const stduint index = entry.entry_index;
		if (!Devsman::GetIPv4ArpCacheEntry(index, &entry, sizeof(entry))) return -1;
		MccaMemCopyP((void*)p1, pb, false, &entry, nullptr, true, sizeof(entry));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::TCPListenerCount: {
		if (p2 < sizeof(stduint)) return -1;
		#if CONFIG_ENABLE_NETWORK
		const stduint count = Devsman::TcpListenerCount();
		MccaMemCopyP((void*)p1, pb, false, &count, nullptr, true, sizeof(count));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::TCPListenerEntry: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_tcp_listener_t entry{};
		if (p2 < sizeof(entry)) return -1;
		MccaMemCopyP(&entry, nullptr, true, (void*)p1, pb, false, sizeof(entry));
		const stduint index = entry.entry_index;
		if (!Devsman::GetTcpListenerEntry(index, &entry, sizeof(entry))) return -1;
		MccaMemCopyP((void*)p1, pb, false, &entry, nullptr, true, sizeof(entry));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::TCPConnectionCount: {
		if (p2 < sizeof(stduint)) return -1;
		#if CONFIG_ENABLE_NETWORK
		const stduint count = Devsman::TcpConnectionCount();
		MccaMemCopyP((void*)p1, pb, false, &count, nullptr, true, sizeof(count));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::TCPConnectionEntry: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_tcp_connection_t entry{};
		if (p2 < sizeof(entry)) return -1;
		MccaMemCopyP(&entry, nullptr, true, (void*)p1, pb, false, sizeof(entry));
		const stduint index = entry.entry_index;
		if (!Devsman::GetTcpConnectionEntry(index, &entry, sizeof(entry))) return -1;
		MccaMemCopyP((void*)p1, pb, false, &entry, nullptr, true, sizeof(entry));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::NetStats: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_stats_t stats{};
		if (p2 < sizeof(stats)) return -1;
		if (!Devsman::GetNetStats(&stats, sizeof(stats))) return -1;
		MccaMemCopyP((void*)p1, pb, false, &stats, nullptr, true, sizeof(stats));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::DHCPRenew: {
		#if CONFIG_ENABLE_NETWORK
		return Devsman::RenewDhcp() ? 0 : -1;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::DHCPRelease: {
		#if CONFIG_ENABLE_NETWORK
		return Devsman::ReleaseDhcp() ? 0 : -1;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::UDPInboxCount: {
		if (p2 < sizeof(stduint)) return -1;
		#if CONFIG_ENABLE_NETWORK
		const stduint count = Devsman::UdpInboxCount();
		MccaMemCopyP((void*)p1, pb, false, &count, nullptr, true, sizeof(count));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::UDPInboxEntry: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_udp_inbox_t entry{};
		if (p2 < sizeof(entry)) return -1;
		MccaMemCopyP(&entry, nullptr, true, (void*)p1, pb, false, sizeof(entry));
		const stduint index = entry.entry_index;
		if (!Devsman::GetUdpInboxEntry(index, &entry, sizeof(entry))) return -1;
		MccaMemCopyP((void*)p1, pb, false, &entry, nullptr, true, sizeof(entry));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::UDPPendingCount: {
		if (p2 < sizeof(stduint)) return -1;
		#if CONFIG_ENABLE_NETWORK
		const stduint count = Devsman::PendingUdpCount();
		MccaMemCopyP((void*)p1, pb, false, &count, nullptr, true, sizeof(count));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::UDPPendingEntry: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_pending_udp_t entry{};
		if (p2 < sizeof(entry)) return -1;
		MccaMemCopyP(&entry, nullptr, true, (void*)p1, pb, false, sizeof(entry));
		const stduint index = entry.entry_index;
		if (!Devsman::GetPendingUdpEntry(index, &entry, sizeof(entry))) return -1;
		MccaMemCopyP((void*)p1, pb, false, &entry, nullptr, true, sizeof(entry));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::DNSCacheCount: {
		if (p2 < sizeof(stduint)) return -1;
		#if CONFIG_ENABLE_NETWORK
		const stduint count = Devsman::DnsCacheCount();
		MccaMemCopyP((void*)p1, pb, false, &count, nullptr, true, sizeof(count));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::DNSCacheEntry: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_dns_cache_t entry{};
		if (p2 < sizeof(entry)) return -1;
		MccaMemCopyP(&entry, nullptr, true, (void*)p1, pb, false, sizeof(entry));
		const stduint index = entry.entry_index;
		if (!Devsman::GetDnsCacheEntry(index, &entry, sizeof(entry))) return -1;
		MccaMemCopyP((void*)p1, pb, false, &entry, nullptr, true, sizeof(entry));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::DNSCacheStore: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_dns_cache_t entry{};
		if (p2 < sizeof(entry)) return -1;
		MccaMemCopyP(&entry, nullptr, true, (void*)p1, pb, false, sizeof(entry));
		return Devsman::StoreDnsCacheEntry(&entry, sizeof(entry)) ? 0 : -1;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::DNSCacheClear: {
		#if CONFIG_ENABLE_NETWORK
		if (p1 && p2 >= sizeof(syscall_net_dns_cache_t)) {
			syscall_net_dns_cache_t entry{};
			MccaMemCopyP(&entry, nullptr, true, (void*)p1, pb, false, sizeof(entry));
			return Devsman::ClearDnsCache(entry.host) ? 0 : -1;
		}
		return Devsman::ClearDnsCache() ? 0 : -1;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::DNSSetServer: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_dns_server_t server{};
		if (p2 < sizeof(server.address)) return -1;
		const stduint copy_length = p2 < sizeof(server) ? p2 : sizeof(server);
		MccaMemCopyP(&server, nullptr, true, (void*)p1, pb, false, copy_length);
		uni::Network::IPv4Address addresses[syscall_net_dns_server_capacity]{};
		stduint count = server.count;
		if (count > syscall_net_dns_server_capacity) count = syscall_net_dns_server_capacity;
		if (!count) {
			bool legacy_address = false;
			for0(i, uni::Network::IPv4AddressLength) legacy_address |= server.address[i] != 0;
			if (legacy_address) {
				for0(i, uni::Network::IPv4AddressLength) addresses[0].octet[i] = server.address[i];
				count = 1;
			}
		}
		else {
			for0(a, count) for0(i, uni::Network::IPv4AddressLength) {
				addresses[a].octet[i] = server.addresses[a][i];
			}
		}
		return Devsman::SetDnsServers(addresses, count) ? 0 : -1;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::DNSGetServers: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_dns_server_t server{};
		if (p2 < sizeof(server)) return -1;
		uni::Network::IPv4Address addresses[syscall_net_dns_server_capacity]{};
		const stduint count = Devsman::GetDnsServers(addresses, numsof(addresses));
		server.count = uint16(count);
		if (count) {
			for0(i, uni::Network::IPv4AddressLength) server.address[i] = addresses[0].octet[i];
		}
		for0(a, count) for0(i, uni::Network::IPv4AddressLength) {
			server.addresses[a][i] = addresses[a].octet[i];
		}
		MccaMemCopyP((void*)p1, pb, false, &server, nullptr, true, sizeof(server));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::FaultGet: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_fault_t state{};
		if (p2 < sizeof(state)) return -1;
		if (!Devsman::GetNetFault(&state, sizeof(state))) return -1;
		MccaMemCopyP((void*)p1, pb, false, &state, nullptr, true, sizeof(state));
		return 0;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::FaultSet: {
		#if CONFIG_ENABLE_NETWORK
		syscall_net_fault_t config{};
		if (p2 < sizeof(config)) return -1;
		MccaMemCopyP(&config, nullptr, true, (void*)p1, pb, false, sizeof(config));
		return Devsman::SetNetFault(&config, sizeof(config)) ? 0 : -1;
		#else
		return -1;
		#endif
	}
	case syscall_net_route_func_t::FaultReset: {
		#if CONFIG_ENABLE_NETWORK
		return Devsman::ResetNetFault() ? 0 : -1;
		#else
		return -1;
		#endif
	}
	default:
		return -1;
	}
}

DEFSYSC sysc_READ(stduint fd, stduint addr, stduint len) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th->parent_process;
	bool is_named_pipe = false;
	bool is_tty = false;

	// Intercept named pipes to bypass Task_FileSys server and execute in current thread's context to avoid deadlocks.
	{
		auto files = pb->fileman.Lock();
		if (fd < files->pfiles.Count() &&
			files->pfiles[fd] &&
			files->pfiles[fd]->vfile &&
			files->pfiles[fd]->vfile->f_inode &&
			(files->pfiles[fd]->vfile->f_inode->i_mode & I_TYPE_MASK) == I_NAMED_PIPE) {
			is_named_pipe = true;
		}
		if (fd < files->pfiles.Count() &&
			files->pfiles[fd] &&
			asrtand(files->pfiles[fd])->vfile &&
			files->pfiles[fd]->vfile->f_inode &&
			(files->pfiles[fd]->vfile->f_inode->i_mode & I_TYPE_MASK) == I_CHAR_SPECIAL) {
			// DeviceNode character devices return zero as EOF; only TTY handlers wait for console input.
			is_tty = !DevFs::GetDeviceNode(
				files->pfiles[fd]->vfile->f_inode->internal_handler);
		}
	}
	if (is_named_pipe) {
		return pb->Rdwt(false, fd, uni::Slice{ addr, len });
	}

	// TTY device
	if (is_tty) {
		// char device, read blockedly
		stduint total_read = 0;
		while (total_read < len) {
			stduint open_buf[4]{ fd, addr + total_read, len - total_read, th->getID() };
			syssend(Task_FileSys, open_buf, byteof(open_buf), _IMM(FilemanMsg::READ));
			stduint r1 = sysrecv(Task_FileSys, open_buf, byteof(open_buf[0]));
			if ((stdsint)r1 < 0) return r1; // Return -EINTR if interrupted

			stdsint bytes_read = stdsint(open_buf[0]);
			if (bytes_read < 0) return total_read ? stdsint(total_read) : bytes_read;
			if (bytes_read == 0) {
				syssend(Task_Console, 0, 0, _IMM(ConsoleMsg::INNC));
				stduint ret;
				stduint r2 = sysrecv(Task_Console, &ret, byteof(ret));
				if ((stdsint)r2 < 0) return r2; // Return -EINTR if interrupted
				if (ret == ~_IMM0) break;

				// Identify the specific vtty device for echo
				stduint tty_idx = (stduint)~0;
				{
					auto files = pb->fileman.Lock();
					if (fd < files->pfiles.Count() && files->pfiles[fd] && files->pfiles[fd]->vfile &&
						files->pfiles[fd]->vfile->f_inode) {
						tty_idx = (stduint)files->pfiles[fd]->vfile->f_inode->internal_handler;
					}
				}
				Console_t* con = nullptr;
				auto focus_tty = pb->focus_tty.Lock();
				if (tty_idx == (stduint)~0) {
					if (*focus_tty) con = (Console_t*)(*focus_tty)->offs;
				} else if (tty_idx < vttys.Count()) {
					con = (Console_t*)vttys[tty_idx]->offs;
				}

				// Handle the character "consumed" by Task_Console service
				byte ch = (byte)ret;
				byte ch_keycode = (byte)(ret >> 8);
				if (ch == 0) continue;
				if (ch_keycode && (ch & _VTTY_MASK_INN_UP)) continue; // release event of a keyed input
				if (ch_keycode) ch &= _VTTY_MASK_INN_CH;
				if (ch == 0x04) { // Ctrl+D (EOF)
					break;
				}
				if (ch == '\b' || ch == 0x7F) {
					if (total_read > 0) {
						total_read--;
						if (con) con->out("\b \b", 3);
					}
					continue;
				}
				// Store in user buffer and provide visual echo
				MccaMemCopyP(
					(void*)(addr + total_read), pb, false,
					& ch, NULL, true,
					1);
				total_read++;
				if (con) con->OutChar(ch);

				if (ch == '\n') {
					if (con) con->OutChar('\r');
					break;
				}
				continue;
			}

			total_read += bytes_read;

			if (total_read > 0) {
				byte last_char;
				MccaMemCopyP(
					&last_char, NULL, true,
					(void*)(addr + total_read - 1), pb, false,
					1);
				if (last_char == '\n') {
					break;
				}
			}
		}
		return total_read;
	}
	else {
		stduint open_buf[4]{ fd, addr, len, th->getID() };
		syssend(Task_FileSys, open_buf, byteof(open_buf), _IMM(FilemanMsg::READ));
		sysrecv(Task_FileSys, open_buf, byteof(open_buf[0]));
		return open_buf[0];
	}
}
DEFSYSC sysc_WRIT(stduint fd, stduint addr, stduint len) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th->parent_process;
	bool is_named_pipe = false;

	// Intercept named pipes to bypass Task_FileSys server and execute in current thread's context to avoid deadlocks.
	{
		auto files = pb->fileman.Lock();
		if (fd < files->pfiles.Count() &&
			files->pfiles[fd] &&
			files->pfiles[fd]->vfile &&
			files->pfiles[fd]->vfile->f_inode &&
			(files->pfiles[fd]->vfile->f_inode->i_mode & I_TYPE_MASK) == I_NAMED_PIPE) {
			is_named_pipe = true;
		}
	}
	if (is_named_pipe) {
		return pb->Rdwt(true, fd, uni::Slice{ addr, len });
	}

	stduint open_buf[4]{ fd, addr, len, th->getID() };
	syssend(Task_FileSys, open_buf, byteof(open_buf), _IMM(FilemanMsg::WRITE));
	sysrecv(Task_FileSys, open_buf, byteof(open_buf[0]));
	return open_buf[0];
}

// Directory removal uses negative errno while operation zero preserves the legacy unlink ABI.
DEFSYSC sysc_DELF(stduint usr_filepath, stduint operation) {
	const bool legacy = operation == _IMM(file_remove_operation_t::Unlink);
	if (!legacy && operation != _IMM(file_remove_operation_t::RemoveDirectory) &&
		operation != _IMM(file_remove_operation_t::UnlinkStatus)) return -EINVAL;
	stduint request[2] = { usr_filepath, operation };
	const auto sent = stdsint(syssend(Task_FileSys, request, sizeof(request), _IMM(FilemanMsg::REMOVE)));
	if (sent) return legacy ? 0 : (sent < 0 ? sent : -EIO);
	stdsint status = legacy ? 0 : -EIO;
	const auto received = stdsint(sysrecv(Task_FileSys, &status, sizeof(status)));
	return received ? (legacy ? 0 : (received < 0 ? received : -EIO)) : status;
}

// MOVE selects rename (zero), symlink or hard-link creation; Fileman copies both strings before locking VFS.
DEFSYSC sysc_MOVE(stduint oldpath, stduint newpath, stduint operation) {
	if (operation != _IMM(file_move_operation_t::Rename) && operation != _IMM(file_move_operation_t::CreateSymlink) &&
		operation != _IMM(file_move_operation_t::CreateHardlink)) return -EINVAL;
	stduint request[2] = { oldpath, newpath };
	const auto message = operation == _IMM(file_move_operation_t::Rename) ? FilemanMsg::RENAME :
		operation == _IMM(file_move_operation_t::CreateSymlink) ? FilemanMsg::SYMLINK : FilemanMsg::LINK;
	const auto sent = stdsint(syssend(Task_FileSys, request, sizeof(request), _IMM(message)));
	if (sent) return sent < 0 ? sent : -EIO;
	stdsint status = -EIO;
	const auto received = stdsint(sysrecv(Task_FileSys, &status, sizeof(status)));
	return received ? (received < 0 ? received : -EIO) : status;
}

// PROP keeps the old result size for query zero and uses retained inode snapshots for extended queries.
DEFSYSC sysc_PROP(stduint object, stduint usr_proper, stduint query) {
	auto* th = Taskman::CurrentTB();
	auto* pb = th ? th->parent_process : nullptr;
	if (!pb) return -ESRCH;
	const auto type = file_property_query_t(query);
	if (type == file_property_query_t::ReadLink) {
		file_readlink_request_t request{};
		const bool kernel_input = pb->ring == RING_M;
		if (!usr_proper || usr_proper > ~_IMM0 - sizeof(request) ||
			MccaMemCopyP(&request, nullptr, true, (void*)usr_proper, kernel_input ? nullptr : pb, kernel_input, sizeof(request)) != sizeof(request)) return -EFAULT;
		if (!request.capacity || request.capacity > (~stduint(0) >> 1)) return -EINVAL;
		if (!request.buffer || _IMM(request.buffer) > ~_IMM0 - request.capacity) return -EFAULT;
		stduint message[3] = {object, _IMM(request.buffer), request.capacity};
		const auto sent = stdsint(syssend(Task_FileSys, message, sizeof(message), _IMM(FilemanMsg::READLINK)));
		if (sent) return sent < 0 ? sent : -EIO;
		stdsint status = -EIO;
		const auto received = stdsint(sysrecv(Task_FileSys, &status, sizeof(status)));
		return received ? (received < 0 ? received : -EIO) : status;
	}
	if (type == file_property_query_t::ReadDirectoryEntries || type == file_property_query_t::ControlDirectoryPosition) {
		const bool kernel_input = pb->ring == RING_M;
		stdsint status = -EIO;
		if (type == file_property_query_t::ReadDirectoryEntries) {
			directory_read_request_t request{};
			if (!usr_proper || usr_proper > ~_IMM0 - sizeof(request) ||
				MccaMemCopyP(&request, nullptr, true, (void*)usr_proper, kernel_input ? nullptr : pb, kernel_input, sizeof(request)) != sizeof(request)) return -EFAULT;
			if (request.capacity > (~stduint(0) >> 1) || request.capacity > ~_IMM0 / sizeof(directory_entry_full_t)) return -EINVAL;
			const stduint bytes = request.capacity * sizeof(directory_entry_full_t);
			if (bytes && (!request.entries || _IMM(request.entries) > ~_IMM0 - bytes)) return -EFAULT;
			stduint message[5] = {object, _IMM(request.entries), request.capacity, th->getID(), query};
			const auto sent = stdsint(syssend(Task_FileSys, message, sizeof(message), _IMM(FilemanMsg::ENUMER)));
			if (sent) return sent < 0 ? sent : -EIO;
		}
		else {
			directory_position_request_t request{};
			if (!usr_proper || usr_proper > ~_IMM0 - sizeof(request) ||
				MccaMemCopyP(&request, nullptr, true, (void*)usr_proper, kernel_input ? nullptr : pb, kernel_input, sizeof(request)) != sizeof(request)) return -EFAULT;
			if (request.operation != directory_position_operation_t::Get && request.operation != directory_position_operation_t::Set) return -EINVAL;
			stduint message[6] = {th->getID(), object, _IMM(request.operation),
				stduint(uint32(request.cookie)), stduint(uint32(request.cookie >> 32)), usr_proper};
			const auto sent = stdsint(syssend(Task_FileSys, message, sizeof(message), _IMM(FilemanMsg::DIRECTORY_POSITION)));
			if (sent) return sent < 0 ? sent : -EIO;
		}
		const auto received = stdsint(sysrecv(Task_FileSys, &status, sizeof(status)));
		return received ? (received < 0 ? received : -EIO) : status;
	}
	const bool mode_change = type == file_property_query_t::SetModeDescriptor || type == file_property_query_t::SetModePath;
	const bool owner_change = type == file_property_query_t::SetOwnerDescriptor || type == file_property_query_t::SetOwnerPath;
	if (mode_change || owner_change) {
		file_permission_request_t change;
		const bool kernel_input = pb->ring == RING_M;
		if (!usr_proper || usr_proper > ~_IMM0 - sizeof(change) ||
			MccaMemCopyP(&change, nullptr, true, (void*)usr_proper,
				kernel_input ? nullptr : pb, kernel_input, sizeof(change)) != sizeof(change)) return -EFAULT;
		if (type == file_property_query_t::SetModePath || type == file_property_query_t::SetOwnerPath) {
			// Carry values in the IPC payload so an interrupted caller cannot leave Fileman with a stack pointer.
			stduint message[6] = { th->getID(), object, stduint(mode_change), change.mode, stduint(change.uid), stduint(change.gid) };
			const auto sent = stdsint(syssend(Task_FileSys, message, sizeof(message), _IMM(FilemanMsg::PERMIT)));
			if (sent) return sent < 0 ? sent : -EIO;
			stdsint status = -EIO;
			const auto received = stdsint(sysrecv(Task_FileSys, &status, sizeof(status)));
			return received ? (received < 0 ? received : -EIO) : status;
		}
		uni::SharedPtr<uni::vfs_inode> inode;
		{
			auto files = pb->fileman.Lock();
			if (object >= files->pfiles.Count() || !files->pfiles[object] || !files->pfiles[object]->vfile) return -EBADF;
			inode = files->pfiles[object]->vfile->f_inode;
		}
		const auto credentials = Userman::GetCredentials(*pb);
		const int status = Filesys::SetPermissionsInode(inode, credentials, change, mode_change);
		Filesys::ReleaseInode(inode);
		return status;
	}
	const bool full = type == file_property_query_t::ReadPathAt || type == file_property_query_t::ReadDescriptorFull || type == file_property_query_t::ReadPathFull ||
		type == file_property_query_t::ReadPathNoFollowFull;
	const bool links = type == file_property_query_t::ReadDescriptorLinks || type == file_property_query_t::ReadPathLinks ||
		type == file_property_query_t::ReadPathNoFollowLinks;
	if (!links && !full && type != file_property_query_t::ReadDescriptorLegacy &&
		type != file_property_query_t::ReadDescriptor && type != file_property_query_t::ReadPath && type != file_property_query_t::ReadPathNoFollow) return -EINVAL;
	if (!usr_proper) return -EFAULT;
	if (type == file_property_query_t::ReadPath || type == file_property_query_t::ReadPathNoFollow ||
		type == file_property_query_t::ReadPathLinks || type == file_property_query_t::ReadPathNoFollowLinks ||
		type == file_property_query_t::ReadPathFull || type == file_property_query_t::ReadPathNoFollowFull || type == file_property_query_t::ReadPathAt) {
		stduint request[4] = { th->getID(), object, usr_proper, query };
		const auto sent = stdsint(syssend(Task_FileSys, request, sizeof(request), _IMM(FilemanMsg::STAT)));
		if (sent) return sent < 0 ? sent : -EIO;
		stdsint status = -EIO;
		const auto received = stdsint(sysrecv(Task_FileSys, &status, sizeof(status)));
		return received ? (received < 0 ? received : -EIO) : status;
	}
	uni::SharedPtr<uni::vfs_inode> inode;
	{
		auto files = pb->fileman.Lock();
		// Retain the inode before another thread can close or reuse this descriptor.
		if (object >= files->pfiles.Count() || !files->pfiles[object] ||
			!files->pfiles[object]->vfile || !files->pfiles[object]->vfile->f_inode) return -EBADF;
		inode = files->pfiles[object]->vfile->f_inode;
	}
	uni::UniquePtr<file_status_full_t> result;
	if (full) result = uni::make_unique<file_status_full_t>();
	if (full && !result) { Filesys::ReleaseInode(inode); return -ENOMEM; }
	file_status_links_t legacy{};
	const int status = full ? Filesys::StatInode(inode, *result) : Filesys::StatInode(inode, legacy);
	Filesys::ReleaseInode(inode);
	if (status < 0) return status;
	const stduint size = type == file_property_query_t::ReadDescriptorLegacy ?
		sizeof(file_proper_t) : full ? sizeof(file_status_full_t) : links ? sizeof(file_status_links_t) : sizeof(file_status_t);
	if (usr_proper > ~_IMM0 - size) return -EFAULT;
	const bool kernel_output = pb->ring == RING_M;
	// User output may fault through a file mapping, so copy after releasing fileman and VFS.
	return MccaMemCopyP((void*)usr_proper, kernel_output ? nullptr : pb, kernel_output,
		full ? static_cast<void*>(result.get()) : static_cast<void*>(&legacy), nullptr, true, size) == size ? 0 : -EFAULT;
}

DEFSYSC sysc_IOCT(stduint fd, stduint cmd, stduint usr_arg) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th ? th->parent_process : nullptr;
	if (!pb || !usr_arg) return -1;

	union {
		stduint scalar;
		uint64 wide;
	} result{};
	stduint result_size = 0;
	stdsint status = -1;
	{
		auto files = pb->fileman.Lock();
		if (fd >= files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) return -1;
		auto* file = files->pfiles[fd]->vfile;
		switch (DeviceCtrlCommand(cmd)) {
		case DeviceCtrlCommand::GetBlockSize:
		case DeviceCtrlCommand::GetUnitCount:
			status = uni::Filesys::Ctrl(file, cmd, &result.scalar);
			result_size = sizeof(result.scalar);
			break;
		case DeviceCtrlCommand::GetByteSize:
			status = uni::Filesys::Ctrl(file, cmd, &result.wide);
			result_size = sizeof(result.wide);
			break;
		default:
			return -1;
		}
	}
	if (status != 0) return status;
	MccaMemCopyP((void*)usr_arg, pb, false, &result, nullptr, true, result_size);
	return 0;
}

DEFSYSC sysc_ENUM(stduint fd, stduint addr, stduint count) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th->parent_process;

	// Check if fd is valid
	{
		auto files = pb->fileman.Lock();
		if (fd >= files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) {
			return -1; // Invalid file descriptor
		}
	}

	stduint open_buf[4]{ fd, addr, count, th->getID() };
	syssend(Task_FileSys, open_buf, byteof(open_buf), _IMM(FilemanMsg::ENUMER));
	sysrecv(Task_FileSys, open_buf, byteof(open_buf[0]));
	return open_buf[0];
}

DEFSYSC sysc_SETD(stduint usr_path) {
	ThreadBlock* th = Taskman::CurrentTB();
	stdsint open_buf[2]{ (stdsint)usr_path, (stdsint)th->getID() };
	syssend(Task_FileSys, open_buf, byteof(open_buf), _IMM(FilemanMsg::SETD));
	sysrecv(Task_FileSys, open_buf, byteof(open_buf[0]));
	return open_buf[0];
}

DEFSYSC sysc_GETD(stduint usr_buf, stduint size) {
	ThreadBlock* th = Taskman::CurrentTB();
	stdsint open_buf[3]{ (stdsint)usr_buf, (stdsint)size, (stdsint)th->getID() };
	syssend(Task_FileSys, open_buf, byteof(open_buf), _IMM(FilemanMsg::GETD));
	sysrecv(Task_FileSys, open_buf, byteof(open_buf[0]));
	return open_buf[0];
}

DEFSYSC sysc_WAIT(stduint pid, stduint usr_status) {

	// ploginfo("syscall wait");
	auto tb = Taskman::CurrentTB();
	stduint open_buf[3]{ tb->parent_process->getID(), pid, usr_status };
	syssend(Task_TaskMan, sliceof(open_buf), _IMM(TaskmanMsg::WAIT));
	stduint r = sysrecv(Task_TaskMan, sliceof(open_buf));// (pid, state)
	if ((stdsint)r < 0) return r; // Return -EINTR if interrupted
	stdsint ret = open_buf[0];// pid
	if (ret && usr_status) {
		auto pb = tb->parent_process;
		MccaMemCopyP(
			(void*)usr_status, pb, false,
			&open_buf[1], NULL, true,
			byteof(stduint));
	}
	return ret;
}

DEFSYSC sysx_FORK(CallgateFrame* phyzik_frame) {
	stduint msgbuf[2] = { Taskman::CurrentPID(), _IMM(phyzik_frame) };
	syssend(Task_TaskMan, sliceof(msgbuf), _IMM(TaskmanMsg::FORK));
	sysrecv(Task_TaskMan, &msgbuf, byteof(msgbuf[0]));
	return msgbuf[0];
}
DEFSYSC sysc_TMSG() {
	auto th = Taskman::CurrentTB();
	return _IMM(th->queue_send_queuehead) || th->async_messages.Count() ||
		(th->device_events && th->device_events->HasPending()) || th->wait_rupt_no;
}

DEFSYSC sysc_EXEC(stduint path, stduint argv, stduint envp) {
	stduint msgbuf[4] = { Taskman::CurrentPID(), path, argv, envp };
	syssend(Task_TaskMan, sliceof(msgbuf), _IMM(TaskmanMsg::EXEC));
	sysrecv(Task_TaskMan, &msgbuf, byteof(msgbuf[0]));
	return msgbuf[0];
}
DEFSYSC sysc_EXET(stduint path, stduint argv, stduint envp) {
	#if !CONFIG_ENABLE_MMU
	// Taskman does not handle image replacement or spawn requests on the flat-image path yet.
	return -ENOSYS;
	#else
	stduint msgbuf[4] = { Taskman::CurrentPID(), path, argv, envp };
	syssend(Task_TaskMan, sliceof(msgbuf), _IMM(TaskmanMsg::EXET));
	sysrecv(Task_TaskMan, &msgbuf, byteof(msgbuf[0]));
	return msgbuf[0];
	#endif
}


DEFSYSC sysc_GETI(stduint type, stduint, stduint) {
	const auto id_type = syscall_id_type_t(type);
	if (id_type == syscall_id_type_t::Core) {
		#if (_MCCA & 0xFF00) == 0x1000
		return getMHARTID();
		#else
		return Taskman::getID();
		#endif
	}

	auto* th = Taskman::CurrentTB();
	auto* pb = th ? th->parent_process : nullptr;
	switch (id_type) {
	case syscall_id_type_t::Process:
		return pb ? stdsint(pb->pid) : -ESRCH;
	case syscall_id_type_t::Thread:
		return th ? stdsint(th->tid) : -ESRCH;
	case syscall_id_type_t::User:
		return pb ? stdsint(Userman::GetCredentials(*pb).real.uid) : -ESRCH;
	case syscall_id_type_t::EffectiveUser:
		return pb ? stdsint(Userman::GetCredentials(*pb).efct.uid) : -ESRCH;
	case syscall_id_type_t::UserGroup:
		return pb ? stdsint(Userman::GetCredentials(*pb).real.gid) : -ESRCH;
	case syscall_id_type_t::EffectiveUserGroup:
		return pb ? stdsint(Userman::GetCredentials(*pb).efct.gid) : -ESRCH;
	default:
		return -EINVAL;
	}
}

DEFSYSC sysc_SETI(stduint type, stduint id, stduint) {
	auto* pb = Taskman::CurrentPB();
	if (!pb) return -ESRCH;
	// Validate the full syscall word before narrowing it on 64-bit targets.
	const auto id_type = syscall_id_type_t(type);
	const uint32 maximum = id_type == syscall_id_type_t::UserGroup || id_type == syscall_id_type_t::EffectiveUserGroup ? GID_MAX : UID_MAX;
	if (id > maximum) return -EINVAL;
	switch (syscall_id_type_t(type)) {
	case syscall_id_type_t::User:
		return Userman::SetUserID(*pb, uint32(id));
	case syscall_id_type_t::UserGroup:
		return Userman::SetGroupID(*pb, uint32(id));
	case syscall_id_type_t::EffectiveUser:
		return Userman::SetEffectiveUserID(*pb, uint32(id));
	case syscall_id_type_t::EffectiveUserGroup:
		return Userman::SetEffectiveGroupID(*pb, uint32(id));
	case syscall_id_type_t::Core:
	case syscall_id_type_t::Process:
	case syscall_id_type_t::Thread:
		return -EPERM;
	default:
		return -EINVAL;
	}
}

// POSIX umask replaces only the current process creation mask.
DEFSYSC sysc_UMSK(stduint mask, stduint, stduint) {
	auto* process = Taskman::CurrentPB();
	return process ? stdsint(Userman::ExchangeCreationMask(*process, uint32(mask & 0777))) : -ESRCH;
}

DEFSYSC sysc_STAT(stduint query, stduint selector, stduint argument) {
	auto* pb = Taskman::CurrentPB();
	if (!pb) return -ESRCH;
	if (!argument) return -EFAULT;
	const bool kernel = pb->ring == RING_M;
	auto copy_result = [&](const void* result, stduint size) -> stdsint {
		if (argument > ~stduint(0) - size) return -EFAULT;
		return MccaMemCopyP((void*)argument, kernel ? nullptr : pb, kernel,
			result, nullptr, true, size) == size ? 0 : -EFAULT;
	};

	switch (syscall_stat_query_t(query)) {
	case syscall_stat_query_t::Memory: {
		syscall_stat_memory_t stat{};
		if (!Sysinfo::GetMemoryUsage(stat)) return -EIO;
		return copy_result(&stat, sizeof(stat));
	}
	case syscall_stat_query_t::Temperature: {
		syscall_stat_temperature_t stat{};
		if (!Sysinfo::GetCoreTemperature(selector, stat.milli_celsius)) return -ENOTSUP;
		return copy_result(&stat, sizeof(stat));
	}
	case syscall_stat_query_t::CPU: {
		#if CONFIG_DEBUG_CPUSUSAGE
		if (selector >= Taskman::PCU_CORES || selector >= PCU_CORES_MAX) return -EINVAL;
		syscall_stat_cpu_t stat{};
		if (!Sysinfo::GetCpuUsage(selector, stat)) return -ENODEV;
		return copy_result(&stat, sizeof(stat));
		#else
		return -ENOTSUP;
		#endif
	}
	default:
		return -EINVAL;
	}
}

// Snapshot ownership remains with the caller; copy native-width ABI GIDs without holding identity locks.
static stdsint CopySupplementaryGroups(ProcessBlock& process, const uni::SharedPtr<const SupplementaryGroups>& groups, stduint capacity, stduint address) {
	const stduint count = groups ? groups->Count() : 0;
	if (!capacity) return count;
	if (capacity < count) return -EINVAL;
	if (!count) return 0;
	if (!address || count > ~stduint(0) / sizeof(stdsint) || address > ~stduint(0) - count * sizeof(stdsint)) return -EFAULT;
	auto output = uni::make_unique<stdsint[]>(count);
	if (!output) return -ENOMEM;
	for (stduint i = 0; i < count; i++) output[i] = groups->At(i);
	const bool kernel = process.ring == RING_M;
	const stduint bytes = count * sizeof(stdsint);
	return MccaMemCopyP((void*)address, kernel ? nullptr : &process, kernel, output.get(), nullptr, true, bytes) == bytes ? stdsint(count) : -EFAULT;
}

// Copy public account data after releasing all identity locks; no kernel pointers cross the ABI.
DEFSYSC sysc_USER(stduint operation, stduint key, stduint argument) {
	auto* pb = Taskman::CurrentPB();
	if (!pb) return -ESRCH;
	const auto query = syscall_user_query_t(operation);
	if (query == syscall_user_query_t::GetGroups) {
		if (key > 0x7FFFFFFFu) return -EINVAL;
		const auto credentials = Userman::GetCredentials(*pb);
		return CopySupplementaryGroups(*pb, credentials.groups, key, argument);
	}
	if (query == syscall_user_query_t::SetGroups) {
		if (!Userman::IsRoot(*pb)) return -EPERM;
		if (key > 0x7FFFFFFFu || key > ~stduint(0) / sizeof(stdsint)) return -EINVAL;
		if (!key) return Userman::SetGroups(*pb, nullptr, 0);
		const stduint bytes = key * sizeof(stdsint);
		if (!argument || argument > ~stduint(0) - bytes) return -EFAULT;
		auto input = uni::make_unique<stdsint[]>(key);
		if (!input) return -ENOMEM;
		const bool kernel = pb->ring == RING_M;
		if (MccaMemCopyP(input.get(), nullptr, true, (void*)argument, kernel ? nullptr : pb, kernel, bytes) != bytes) return -EFAULT;
		return Userman::SetGroups(*pb, input.get(), key);
	}
	char name[32]{};
	stdsint error = -EFAULT;
	if (query == syscall_user_query_t::UserByName || query == syscall_user_query_t::GroupByName || query == syscall_user_query_t::GroupByNameMembers || query == syscall_user_query_t::AccountGroups || query == syscall_user_query_t::Login) {
		if (!MccaStrCopyP(name, sizeof(name), (const char*)key, pb, nullptr, &error)) return error;
	}
	if (query == syscall_user_query_t::AccountGroups) {
		syscall_group_list_t request{};
		const bool kernel = pb->ring == RING_M;
		if (!argument || argument > ~stduint(0) - sizeof(request) || MccaMemCopyP(&request, nullptr, true, (void*)argument, kernel ? nullptr : pb, kernel, sizeof(request)) != sizeof(request)) return -EFAULT;
		uni::SharedPtr<const SupplementaryGroups> groups;
		const int status = Userman::AccountGroups(name, request.base, groups);
		if (status) return status;
		request.count = groups->Count();
		if (MccaMemCopyP((void*)argument, kernel ? nullptr : pb, kernel, &request, nullptr, true, sizeof(request)) != sizeof(request)) return -EFAULT;
		if (request.size < request.count) return -ERANGE;
		const auto copied = CopySupplementaryGroups(*pb, groups, request.size, (stduint)request.data);
		return copied < 0 ? copied : 0;
	}
	if (query == syscall_user_query_t::Login) {
		char password[3]{};
		if (!Userman::IsRoot(*pb) && !MccaStrCopyP(password, sizeof(password), (const char*)argument, pb, nullptr, &error)) return error == -ENAMETOOLONG ? -EACCES : error;
		const int status = Userman::Login(*pb, name, password);
		// Do not leave the prototype password in the syscall stack after the credential commit.
		for (volatile char* p = password; p != password + sizeof(password); ++p) *p = 0;
		return status;
	}
	const UserRecord* user = nullptr;
	const GroupRecord* group = nullptr;
	switch (query) {
	case syscall_user_query_t::UserByName: user = Userman::FindUser(name); break;
	case syscall_user_query_t::GroupByName:
	case syscall_user_query_t::GroupByNameMembers: group = Userman::FindGroup(name); break;
	case syscall_user_query_t::UserByID:
		if (key > UID_MAX) return -EINVAL;
		user = Userman::FindUser(uint32(key));
		break;
	case syscall_user_query_t::GroupByIDMembers:
	case syscall_user_query_t::GroupByID:
		if (key > GID_MAX) return -EINVAL;
		group = Userman::FindGroup(uint32(key));
		break;
	default: return -EINVAL;
	}
	if (!user && !group) return -ENOENT;
	syscall_account_buffer_t output{};
	const bool kernel = pb->ring == RING_M;
	if (!argument || argument > ~_IMM0 - sizeof(output) || MccaMemCopyP(&output, nullptr, true, (void*)argument, kernel ? nullptr : pb, kernel, sizeof(output)) != sizeof(output)) return -EFAULT;
	const char* strings[] = { user ? user->name : group->name, "x", "", user ? user->home : "", user ? user->shell : "" };
	const bool members = query == syscall_user_query_t::GroupByNameMembers || query == syscall_user_query_t::GroupByIDMembers;
	if (members && group->member_count > ~stduint(0) - 2) return -EOVERFLOW;
	const stduint count = user ? numsof(strings) : members ? 2 + group->member_count : 2;
	auto field = [&](stduint index) -> const char* {
		if (!members || index < 2) return strings[index];
		const auto* member = Userman::FindUser(group->members[index - 2]);
		return member ? member->name : nullptr;
	};
	stduint required = 0;
	for (stduint i = 0; i < count; i++) {
		const char* value = field(i);
		if (!value) return -EIO;
		const stduint size = StrLength(value) + 1;
		if (size > ~stduint(0) - required) return -EOVERFLOW;
		required += size;
	}
	const stduint capacity = output.size;
	output.size = required;
	output.uid = user ? user->uid : 0;
	output.gid = user ? user->gid : group->gid;
	if (MccaMemCopyP((void*)argument, kernel ? nullptr : pb, kernel, &output, nullptr, true, sizeof(output)) != sizeof(output)) return -EFAULT;
	if (capacity < required) return -ERANGE;
	if (!output.data || (stduint)output.data > ~_IMM0 - required) return -EFAULT;
	stduint offset = 0;
	for (stduint i = 0; i < count; i++) {
		const char* value = field(i);
		const stduint size = StrLength(value) + 1;
		if (MccaMemCopyP(output.data + offset, kernel ? nullptr : pb, kernel, value, nullptr, true, size) != size) return -EFAULT;
		offset += size;
	}
	return 0;
}

DEFSYSC sysc_TEST(stduint t, stduint e, stduint s) {
	ThreadBlock* caller_th = Taskman::CurrentTB();
	ProcessBlock* pb = caller_th->parent_process;
	if (t == 'T' && e == 'E' && s == 'S') {
		rostr test_msg = "Syscalls Test OK!";
		Console.OutFormat("[Mecocoa] PID");
		Console.OutInteger(pb->pid, +10);
		Console.OutFormat(": %s\n\r", test_msg);
	}
	else if (t == 'T' && e == 'F') {
		ProcessBlock* service = nullptr;
		switch (s) {
		case TestFeature_Audio:
			#if CONFIG_ENABLE_AUDIOSYS
			service = Taskman::Locate(Task_Audio_Serv);
			#endif
			break;
		case TestFeature_Network:
			#if CONFIG_ENABLE_NETWORK
			service = Taskman::Locate(Task_Net_Serv);
			#endif
			break;
		default:
			break;
		}
		return service && service->state == ProcessBlock::State::Active ? 1 : 0;
	}
	else {
		rostr test_msg = "[Mecocoa] Syscalls Test FAIL!";
		Console.OutFormat("%s %x %x %x\n\r", test_msg, t, e, s);
	}
	return pb->pid;
}

void sysinfo_classic(OstreamTrait& com1, byte func);

DEFSYSC sysc_DBUG(stduint func) {
	auto th = Taskman::CurrentTB();
	if (th && th->parent_process) {
		ProcessBlock* pb = th->parent_process;
		struct DbugStream : public OstreamTrait {
			ProcessBlock* pb;
			DbugStream(ProcessBlock* pb) : pb(pb) {}
			virtual int out(const char* str, stduint len) override {
				if (pb && len) {
					auto files = pb->fileman.Lock();
					if (1 < files->pfiles.Count() && files->pfiles[1] && files->pfiles[1]->vfile) {
						FileDescriptor* fd_entry = files->pfiles[1];
						// Debug output bypasses Fileman, so enforce the descriptor's write access here.
						if ((fd_entry->vfile->f_mode & O_ACCMODE) == O_RDONLY) return len;
						auto retained_file = fd_entry->owner;
						vfs_file* file = retained_file.get();
						const bool is_magic_tty = file->f_inode &&
							(file->f_inode->i_mode & I_TYPE_MASK) == I_CHAR_SPECIAL &&
							(stduint)file->f_inode->internal_handler == (stduint)~0;
						if (is_magic_tty) {
							auto focus_tty = pb->focus_tty.Lock();
							if (*focus_tty && (*focus_tty)->offs) {
								Console_t* con = (Console_t*)(*focus_tty)->offs;
								con->out(str, len);
							}
							files.Unlock();
						} else {
							files.Unlock();
							MutexLocal position_guard(&file->position_lock);
							Filesys::Write(file, str, len);
						}
					} else {
						files.Unlock();
					}
				}
				return len;
			}
		} stream(pb);
		sysinfo_classic(stream, (byte)func);
		// sysinfo_classic(*(Console_t*)vttys[1]->offs, (byte)func);
		return 0;
	}
	return -1;
}


DEFSYSC sysc_SIGA(stduint sig, stduint act, stduint oact) {
	auto pb = Taskman::CurrentPB();
	(void)pb;

	#if CONFIG_ENABLE_MMU
	stduint phys_act = act ? (stduint)pb->paging[act] : 0;
	stduint phys_oact = oact ? (stduint)pb->paging[oact] : 0;
	#else
	stduint phys_act = act;// without an MMU the user address is the physical one
	stduint phys_oact = oact;
	#endif
	
	const struct _POSIX_sigaction* p_act = act ? (const struct _POSIX_sigaction*)(phys_act) : nullptr;
	struct _POSIX_sigaction* p_oact = oact ? (struct _POSIX_sigaction*)(phys_oact) : nullptr;
	
	if (oact && _IMM(phys_oact) == ~_IMM0) {
		plogerro("sysc_SIGA: oact address 0x%[x] not mapped in user page table!", oact);
		return -1;
	}
	
	return (stdsint)sys_sigaction((int)sig, p_act, p_oact);
}

DEFSYSC sysc_KILL(stduint pid, stduint sig, stduint tid) {
	if (sig >= _NSIG) return -EINVAL;
	auto* caller = Taskman::CurrentPB();
	if (!caller) return -ESRCH;
	auto* target = ProcessBlock::AcquireByPID(pid);
	if (!target) return -ESRCH;

	// PID 0 is the bootstrap kernel process on every target.
	const bool kernel_caller = caller->pid == Task_Kernel || caller->ring == RING_M;
	const bool protected_target = target->pid == Task_Kernel || target->ring != RING_U;
	stdsint result = 0;
	if (!kernel_caller &&
		((target != caller && protected_target) ||
		 !Userman::MayControl(*caller, *target))) {
		result = -EPERM;
	}
	else if (sig != 0) {
		if (target->state != ProcessBlock::State::Active) result = -ESRCH;
		else {
			#if defined(_MCU_STM32H7x)
			result = -ENOSYS;
			#else
			result = DeliverProcessSignal(target, (int)sig, tid);
			#endif
		}
	}
	ProcessBlock::Release(target);
	return result;
}

#if CONFIG_ENABLE_MMU
DEFSYSC sysc_MMAP(stduint len, stduint flag, stduint fd) {
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th->parent_process;
	if (&pb->paging == &kernel_paging) {
		return ~_IMM0; // Reject kernel page table
	}
	uint64 offset = 0;
	stduint requested_prot = PROT_NONE;
	VirtualMemoryAreaMode requested_mode = VirtualMemoryAreaMode::Shared;
	stduint requested_address = 0;
	bool fixed = false;
	bool anonymous = false;
	bool reservation = false;
	if (flag == ~_IMM0) {
		const stduint usr_req = fd;
		if (usr_req < 0x1000 ||
			!PrepareUserBuffer(pb, usr_req, sizeof(syscall_mmap_request_t), false))
			return ~_IMM0;
		syscall_mmap_request_t req;
		if (MccaMemCopyP(&req, nullptr, true, (const void*)usr_req, pb, false,
			sizeof(req)) != sizeof(req)) return ~_IMM0;
		const stduint allowed_map_flags = MAP_SHARED | MAP_PRIVATE |
			MAP_FIXED | MAP_ANONYMOUS;
		const stduint mode = req.flags & (MAP_SHARED | MAP_PRIVATE);
		if ((req.prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) ||
			(req.prot && !(req.prot & PROT_READ)) ||
			(req.flags & ~allowed_map_flags) ||
			(mode != MAP_SHARED && mode != MAP_PRIVATE) ||
			((req.flags & MAP_ANONYMOUS) && mode != MAP_PRIVATE) ||
			(req.flags & MAP_FIXED ?
				(!req.address || (req.address & 0xFFF)) : !!req.address) ||
			(req.flags & MAP_ANONYMOUS ?
				(req.fd != -1 || req.offset) : req.fd < 0) ||
			req.offset < 0 ||
			(req.offset & 0xFFF)) return ~_IMM0;
		requested_mode = mode == MAP_PRIVATE ?
			VirtualMemoryAreaMode::Private : VirtualMemoryAreaMode::Shared;
		fixed = !!(req.flags & MAP_FIXED);
		anonymous = !!(req.flags & MAP_ANONYMOUS);
		reservation = anonymous && !fixed && req.prot == PROT_NONE;
		requested_address = req.address;
		requested_prot = req.prot;
		flag = req.prot ? PGPROP_present | PGPROP_user_access : 0;
		if (req.prot & PROT_WRITE) flag |= PGPROP_writable;
		#if _MCCA != 0x8632
		if (req.prot && !(req.prot & PROT_EXEC))
			flag |= PGPROP_nonexecutable;
		#endif
		#if _MCCA == 0x8664
		if (req.prot && !(req.prot & PROT_EXEC) &&
			!uni::PagingNXEnabled()) return ~_IMM0;
		#endif
		fd = (stduint)req.fd;
		offset = uint64(req.offset);
	}
	else {
		stduint allowed = PGPROP_present | PGPROP_writable | PGPROP_user_access;
		#if _MCCA != 0x8632
		allowed |= PGPROP_nonexecutable;
		#endif
		if ((flag & ~allowed) || !(flag & PGPROP_present) ||
			!(flag & PGPROP_user_access)) return ~_IMM0;
		requested_prot = PROT_READ;
		if (flag & PGPROP_writable) requested_prot |= PROT_WRITE;
		if (!(flag & PGPROP_nonexecutable)) requested_prot |= PROT_EXEC;
	}
	if (!len || len > ~_IMM0 - 0xFFF) return ~_IMM0;
	len = (len + 0xFFF) & ~_IMM(0xFFF); // Align to 4KB page size
	if (offset > uint64(INT64_MAX) - len) return ~_IMM0;
	#if _MCCA == 0x8664
	const stduint user_end = 0x0000800000000000ull;
	#else
	const stduint user_end = 0x80000000;
	#endif
	if (fixed && (requested_address < 0x1000 ||
		requested_address >= user_end || len > user_end - requested_address))
		return ~_IMM0;
	MutexLocal mapping_guard(&pb->mutex_mapping);
	VirtualMemoryArea vma(0, 0, flag);
	vma.vm_reservation = reservation;
	vma.vm_prot = requested_prot;
	if (fd != ~_IMM0) {
		int open_mode;
		{
			auto files = pb->fileman.Lock();
			if (fd >= files->pfiles.Count() || !files->pfiles[fd] ||
				!files->pfiles[fd]->vfile) return ~_IMM0;
			open_mode = files->pfiles[fd]->vfile->f_mode;
			MutexLocal position_guard(&files->pfiles[fd]->vfile->position_lock);
			vma.vfile = new uni::vfs_file(*files->pfiles[fd]->vfile);
			if (!vma.vfile) return ~_IMM0;
			vma.vfile->f_mode = open_mode;
		}
		// Retain the file before dropping fileman, then query VFS without holding a spinlock.
		const int status = Filesys::GetMappingPermissions(vma.vfile, open_mode,
			requested_mode == VirtualMemoryAreaMode::Shared, vma.vm_max_prot);
		if (status < 0 || (requested_prot & ~vma.vm_max_prot)) {
			Filesys::Close(vma.vfile);
			return ~_IMM0;
		}
		#if _MCCA == 0x8632
		// This page-table format cannot prevent execution of a present noexec file mapping.
		if (requested_prot && !(vma.vm_max_prot & PROT_EXEC)) {
			Filesys::Close(vma.vfile);
			return ~_IMM0;
		}
		#endif
		vma.vm_type = VirtualMemoryAreaType::File;
		vma.vm_mode = requested_mode;
		vma.file_offset = offset;
	}
	// Preserve legacy writable shared mappings; loader images use MAP_PRIVATE.
	const bool executable_file = vma.vfile && (requested_prot & PROT_EXEC) &&
		!(requested_mode == VirtualMemoryAreaMode::Shared && (requested_prot & PROT_WRITE));
	bool mapped_pin_added = false;
	if (executable_file &&
		!uni::PinMappedExecutableImage(pb, vma.vfile, mapped_pin_added)) {
		Filesys::Close(vma.vfile);
		return ~_IMM0;
	}
	stduint addr = requested_address;
	bool appended = false;
	uni::UniquePtr<uni::Vector<uni::VFSFileMapping>> prepared_mapping;
	{
		MutexLocal file_guard(&uni::vfs_lock);
		bool available = fixed;
		if (!fixed) {
			SpinlockLocal guard(&pb->vma_lock);
			available = pb->FindFreeVmaRange(len, addr);
		}
		vma.vm_start = addr;
		vma.vm_end = addr + len;
		if (available && vma.vfile)
			available = uni::PrepareFileMapping(vma.vfile->f_inode.get(),
				uni::VFSFileMapping { pb, addr, addr + len, offset }, prepared_mapping);
		if (available && fixed) {
			appended = pb->ReplaceReservedVmaRange(vma);
		}
		else if (available) {
			SpinlockLocal guard(&pb->vma_lock);
			appended = pb->InsertVmaSorted(vma);
			if (appended) pb->heaptop = maxof(pb->heaptop, addr + len);
		}
		if (appended && prepared_mapping)
			uni::CommitFileMapping(vma.vfile->f_inode.get(), prepared_mapping);
	}
	if (!appended) {
		if (mapped_pin_added)
			uni::UnpinMappedExecutableImage(pb, vma.vfile->f_inode.get());
		if (vma.vm_type == VirtualMemoryAreaType::File && vma.vfile) {
			Filesys::Close(vma.vfile);
		}
		return ~_IMM0;
	}
	return addr;
}

DEFSYSC sysc_SMAP(stduint addr, stduint len, stduint prot) {
	if (addr < 0x1000 || (addr & 0xFFF) || !len ||
		len > ~_IMM0 - 0xFFF ||
		(prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) ||
		(prot && !(prot & PROT_READ))) return ~_IMM0;
	len = (len + 0xFFF) & ~_IMM(0xFFF);
	#if _MCCA == 0x8664
	const stduint user_end = 0x0000800000000000ull;
	if (prot && !(prot & PROT_EXEC) && !uni::PagingNXEnabled())
		return ~_IMM0;
	#else
	const stduint user_end = 0x80000000;
	#endif
	if (addr >= user_end || len > user_end - addr) return ~_IMM0;
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th->parent_process;
	if (&pb->paging == &kernel_paging) return ~_IMM0;
	stduint flags = prot ? PGPROP_present | PGPROP_user_access : 0;
	if (prot & PROT_WRITE) flags |= PGPROP_writable;
	#if _MCCA != 0x8632
	if (prot && !(prot & PROT_EXEC)) flags |= PGPROP_nonexecutable;
	#endif
	MutexLocal mapping_guard(&pb->mutex_mapping);
	if (!pb->CanProtectVmaRange(addr, len, prot)) return ~_IMM0;
	struct ExecutableFilePinPlan {
		uni::vfs_file* file = nullptr;
		bool created = false;
	};
	if ((prot & PROT_EXEC) && len / PAGE_SIZE >
		~_IMM0 / sizeof(ExecutableFilePinPlan)) return ~_IMM0;
	auto pins = (prot & PROT_EXEC) ?
		uni::make_unique<ExecutableFilePinPlan[]>(len / PAGE_SIZE) :
		uni::UniquePtr<ExecutableFilePinPlan[]>();
	if ((prot & PROT_EXEC) && !pins) return ~_IMM0;
	stduint pin_count = 0;
	if (prot & PROT_EXEC) {
		SpinlockLocal guard(&pb->vma_lock);
		for (stduint i = 0; i < pb->vmas.Count(); i++) {
			const auto& vma = pb->vmas[i];
			if (vma.vm_end <= addr || vma.vm_start >= addr + len ||
				vma.vm_type != VirtualMemoryAreaType::File) continue;
			if ((prot & PROT_WRITE) &&
				vma.vm_mode == VirtualMemoryAreaMode::Shared) continue;
			if (pin_count >= len / PAGE_SIZE) return ~_IMM0;
			pins[pin_count++].file = vma.vfile;
		}
	}
	for (stduint i = 0; i < pin_count; i++) {
		if (pins[i].file && uni::PinMappedExecutableImage(pb,
			pins[i].file, pins[i].created)) continue;
		for (stduint j = 0; j < i; j++)
			if (pins[j].created)
				uni::UnpinMappedExecutableImage(pb,
					pins[j].file->f_inode.get());
		return ~_IMM0;
	}
	const bool protected_range = pb->ProtectVmaRange(addr, len, flags, prot);
	if (!protected_range)
		for (stduint i = 0; i < pin_count; i++)
			if (pins[i].created)
				uni::UnpinMappedExecutableImage(pb,
					pins[i].file->f_inode.get());
	return protected_range ? 0 : ~_IMM0;
}
#else
DEFSYSC sysc_MMAP(stduint len, stduint flag, stduint fd) {
	// NoMMU only serves the legacy anonymous RW heap request; file and structured mappings are unsupported.
	const stduint heap_flags = PGPROP_present | PGPROP_writable | PGPROP_user_access;
	if (fd != ~_IMM0 || flag != heap_flags) return ~_IMM0;
	auto* th = Taskman::CurrentTB();
	ProcessBlock* pb = th ? th->parent_process : nullptr;
	if (!pb || !len || len > ~_IMM0 - 0xFFF) return ~_IMM0;
	len = (len + 0xFFF) & ~_IMM(0xFFF);
	const stduint block_btm = pb->load_slices[0].address;
	if (pb->load_slices[0].length > ~_IMM0 - block_btm) return ~_IMM0;
	const stduint block_end = block_btm + pb->load_slices[0].length;
	if (!block_btm || pb->heaptop < block_btm || pb->heaptop > block_end || len > block_end - pb->heaptop) {
		plogerro("%s: bad user heap at %[x] in [%[x], %[x])", __FUNCIDEN__, pb->heaptop, block_btm, block_end);
		return ~_IMM0;
	}
	const stduint addr = pb->heaptop;
	pb->heaptop += len;
	return addr;
}
DEFSYSC sysc_SMAP(stduint addr, stduint len, stduint prot) {
	(void)addr; (void)len; (void)prot;
	return ~_IMM0;
}
#endif

#if CONFIG_ENABLE_MMU
DEFSYSC sysc_UMAP(stduint addr, stduint len) {
	if (!len || (addr & 0xFFF) || (len & 0xFFF) || len > ~_IMM0 - addr) {
		return ~_IMM0; // Address and length must be 4KB aligned
	}
	ThreadBlock* th = Taskman::CurrentTB();
	ProcessBlock* pb = th->parent_process;
	if (&pb->paging == &kernel_paging) {
		return ~_IMM0; // Reject kernel page table
	}
	MutexLocal mapping_guard(&pb->mutex_mapping);
	return pb->UnmapVmaRange(addr, len) ? len : ~_IMM0;
}
#else
DEFSYSC sysc_UMAP(stduint addr, stduint len) {
	(void)addr; (void)len;
	return ~_IMM0;// no MMU: nothing to unmap
}
#endif


#endif

#if (_MCCA & 0xFF00) == 0x8600 || (_MCCA & 0xFF00) == 0x1000 || defined(_ARCH_ARM_ProfileM) || (defined(_ARCH_ARM_ProfileA) && __BITS__ == 32)
stduint SYSCALL_TABLE[] = {
	mglb(sysc_OUTC),
	mglb(sysc_INNC),
	mglb(sysc_EXIT),
	mglb(sysc_TIME),
	mglb(sysc_REST),
	mglb(sysc_COMM),
	mglb(sysc_OPEN),
	mglb(sysc_CLOS),
	mglb(sysc_READ),
	mglb(sysc_WRIT),
	mglb(sysc_DELF),
	mglb(sysc_MOVE),
	mglb(sysc_PROP),
	mglb(sysc_ENUM),// U-only
	mglb(sysc_WAIT),
	mglb(sysx_FORK) & 0,// Fork need frame, process it other way
	mglb(sysc_TMSG),
	mglb(sysc_EXEC),
	mglb(sysc_EXET),
	0, // PFUN
	mglb(sysc_SIGA),
	mglb(sysc_KILL),
	0, // SIGR is handled manually to pass the context frame
	mglb(sysc_SETD),
	mglb(sysc_GETD),
	mglb(sysc_MMAP),
	mglb(sysc_UMAP),
	mglb(sysc_SMAP),
	mglb(sysc_DUP2),
	mglb(sysc_PIPE),
	mglb(sysc_SEEK),
	mglb(sysc_GETI),
	mglb(sysc_SETI),
	mglb(sysc_MANA),
	mglb(sysc_TNEW),
	mglb(sysc_TEXI),
	mglb(sysc_TJOI),
	mglb(sysc_TGET),
	mglb(sysc_TDET),
	mglb(sysc_TYLD),
	mglb(sysc_FUTX),
	mglb(sysc_SOCK),
	mglb(sysc_BIND),
	mglb(sysc_CONN),
	mglb(sysc_SEND),
	mglb(sysc_RECV),
	mglb(sysc_ROUT),
	mglb(sysc_FCTL),
	mglb(sysc_SADR),
	mglb(sysc_SOPT),
	mglb(sysc_POLL),
	mglb(sysc_LIST),
	mglb(sysc_ACPT),
	mglb(sysc_SCLS),
	mglb(sysc_IOCT),
	mglb(sysc_USER),
	mglb(sysc_UMSK),
	mglb(sysc_STAT),
};
#endif

#if (_MCCA & 0xFF00) == 0x1000

void syscall_body(NormalTaskContext* cxt)
{
	auto syscall_num = (syscall_t)cxt->a7;

	switch (syscall_num) {
	case syscall_t::OUTC:
		cxt->a0 = sysc_OUTC(cxt->a0, cxt->a1);
		break;
	case syscall_t::INNC:
		cxt->a0 = sysc_INNC(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::EXIT:
		sysc_EXIT(cxt->a0); loop;
		break;
	case syscall_t::REST://{TEMP} (half)
		clint.MSIP(getMHARTID(), MSIP_Type::SofRupt);
		break;
	case syscall_t::COMM:
		cxt->a0 = sysc_COMM(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::TMSG:
		cxt->a0 = sysc_TMSG();
		break;
	case syscall_t::GETI:
		cxt->a0 = sysc_GETI(cxt->a0, 0, 0);
		break;
	case syscall_t::FILE:
		cxt->a0 = sysc_FILE(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::OPEN:
		cxt->a0 = sysc_OPEN(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::CLOS:
		cxt->a0 = sysc_CLOS(cxt->a0);
		break;
	case syscall_t::READ:
		cxt->a0 = sysc_READ(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::WRIT:
		cxt->a0 = sysc_WRIT(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::DELF:
		cxt->a0 = sysc_DELF(cxt->a0, cxt->a1);
		break;
	case syscall_t::MOVE:
		cxt->a0 = sysc_MOVE(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::UMSK:
		cxt->a0 = sysc_UMSK(cxt->a0, 0, 0);
		break;
	case syscall_t::USER:
		cxt->a0 = sysc_USER(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::MANA:
		cxt->a0 = sysc_MANA(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::STAT:
		cxt->a0 = sysc_STAT(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::SETI:
		cxt->a0 = sysc_SETI(cxt->a0, cxt->a1, 0);
		break;
	case syscall_t::SIGA:
		cxt->a0 = sysc_SIGA(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::KILL:
		cxt->a0 = sysc_KILL(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::SIGR:
		cxt->a0 = sysc_SIGR(cxt);
		break;
	case syscall_t::SETD:
		cxt->a0 = sysc_SETD(cxt->a0);
		break;
	case syscall_t::GETD:
		cxt->a0 = sysc_GETD(cxt->a0, cxt->a1);
		break;
	case syscall_t::PROP:
		cxt->a0 = sysc_PROP(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::ENUM:
		cxt->a0 = sysc_ENUM(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::DUP2:
		cxt->a0 = sysc_DUP2(cxt->a0, cxt->a1);
		break;
	case syscall_t::PIPE:
		cxt->a0 = sysc_PIPE(cxt->a0);
		break;
	case syscall_t::FCTL:
		cxt->a0 = sysc_FCTL(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::SADR:
		cxt->a0 = sysc_SADR(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::SOPT:
		cxt->a0 = sysc_SOPT(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::POLL:
		cxt->a0 = sysc_POLL(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::LIST:
		cxt->a0 = sysc_LIST(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::ACPT:
		cxt->a0 = sysc_ACPT(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::SCLS:
		cxt->a0 = sysc_SCLS(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::IOCT:
		cxt->a0 = sysc_IOCT(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::SEEK:
		cxt->a0 = sysc_SEEK(cxt->a0, cxt->a1, cxt->a2);
		break;
	case syscall_t::MMAP:
		#if CONFIG_ENABLE_MMU
		cxt->a0 = sysc_MMAP(cxt->a0, cxt->a1, cxt->a2);
		#else
		cxt->a0 = ~_IMM0;
		#endif
		break;
	case syscall_t::SMAP:
		#if CONFIG_ENABLE_MMU
		cxt->a0 = sysc_SMAP(cxt->a0, cxt->a1, cxt->a2);
		#else
		cxt->a0 = ~_IMM0;
		#endif
		break;
	case syscall_t::UMAP:
		#if CONFIG_ENABLE_MMU
		cxt->a0 = sysc_UMAP(cxt->a0, cxt->a1);
		#else
		cxt->a0 = ~_IMM0;
		#endif
		break;

	default:
		plogerro("Unknown syscall no: %d", syscall_num);
		loop HALT();
		cxt->a0 = -1;
	}
	check_and_deliver_signals(cxt);
	return;
}

#endif
#if (_MCCA & 0xFF00) == 0x8600
extern "C" void check_and_deliver_signals_syscall(CallgateFrame* frame);

#if _MCCA == 0x8664
static_assert(offsetof(CallgateFrame, ax) == 112, "x64 syscall return value offset changed");
static_assert(offsetof(CallgateFrame, sp0) == 120, "x64 syscall stack pointer offset changed");
static_assert(offsetof(CallgateFrame, return_to_ring1) == 128, "x64 syscall return flag offset changed");
static_assert(offsetof(CallgateFrame, caller_cr3) == 136, "x64 syscall CR3 offset changed");
static_assert(sizeof(CallgateFrame) == 144, "x64 syscall frame size changed");
extern "C" const stduint x64_syscall_ring1_cs = _IMM(SegCoR1) | _IMM(RING_S);
extern "C" const stduint x64_syscall_ring1_ss = _IMM(SegDaR1) | _IMM(RING_S);
#endif


__attribute__((optimize("O0")))
stduint Handint_SYSCALL(CallgateFrame* frame) {
	auto crt_th = Taskman::CurrentTB();
	bool was_pinned = false;
	const stduint entry_cpu_id = Taskman::getID();
	if (crt_th) {
		#if _MCCA == 0x8632
		if (entry_cpu_id != 0) {
			if (crt_th->ring_coreid != CORE_ID_INVALID) {
				was_pinned = true;
			} else {
				crt_th->ring_coreid = entry_cpu_id;
			}
		}
		#endif
	}
	auto pb = Taskman::CurrentPB();
	#if _MCCA == 0x8632
	CallgateFrame frame_copy = *frame;
	CallgateFrame* active_frame = &frame_copy;
	auto callid = (syscall_t)active_frame->ax;
	stduint para[4] = { active_frame->cx, active_frame->dx, active_frame->bx };
	#elif _MCCA == 0x8664
	// frame is now always on the real kernel stack, no need to translate it via user page table
	frame->return_to_ring1 = pb && pb->ring == RING_S;
	auto callid = (syscall_t)(frame->ax & 0x7FFFFFFFu);
	stduint para[4] = { frame->di, frame->si, frame->dx };
	#endif
	#if CONFIG_DEBUG_STACKSIZE
	if (crt_th) {
		#if _MCCA == 0x8632
		crt_th->ObserveStackPointer(active_frame->sp0, true);
		#elif _MCCA == 0x8664
		crt_th->ObserveStackPointer(frame->sp0, true);
		#endif
	}
	#endif

	stduint ret_val = -1;
	if (IsPwcall(callid)) {
		ret_val = HandlePwcall(callid, para[0], para[1], para[2]);
	}
	else if (_IMM(callid) < numsof(SYSCALL_TABLE) && SYSCALL_TABLE[_IMM(callid)]) {
		ret_val = (reinterpret_cast<stdsint(*)(stduint, stduint, stduint)>(SYSCALL_TABLE[_IMM(callid)]))(para[0], para[1], para[2]);
	}
	else switch (callid) {
	case syscall_t::FORK:
		#if _MCCA == 0x8632
		ret_val = sysx_FORK(active_frame);
		#else
		ret_val = sysx_FORK(frame);
		#endif
		break;
	case syscall_t::SIGR:
		#if _MCCA == 0x8632
		ret_val = sysc_SIGR(active_frame);
		#else
		ret_val = sysc_SIGR(frame);
		#endif
		break;
	case syscall_t::FILE: ret_val = sysc_FILE(para[0], para[1], para[2]); break;
	case syscall_t::TEST: ret_val = sysc_TEST(para[0], para[1], para[2]); break;
	case syscall_t::DBUG: ret_val = sysc_DBUG(para[0]); break;
	
	default:
		printlog(_LOG_ERROR, "Unimplemented syscall: 0x%[32H]", _IMM(callid));
		break;
	}

	#if _MCCA == 0x8632
	// Is these useful?
	if (callid == syscall_t::EXET && ret_val == 0) {
		auto th = crt_th ? crt_th : Taskman::CurrentTB();

		if (th) {
			active_frame->ip = th->context.IP;
			active_frame->sp0 = th->context.SP;
			active_frame->cs = th->context.CS;
			active_frame->ss0 = th->context.SS;
			active_frame->flags = th->context.FLAG | 0x200;

			active_frame->cr3 = th->context.CR3;

			active_frame->ds = th->context.DS;
			active_frame->es = th->context.ES;
			active_frame->fs = th->context.FS;
			active_frame->gs = th->context.GS;
		}
	}

	active_frame->ax = ret_val;
	check_and_deliver_signals_syscall(active_frame);
	//
	auto resume_th = Taskman::CurrentTB();
	const stduint resume_cpu_id = resume_th ? resume_th->processor_id : Taskman::getID();
	if (resume_cpu_id < PCU_CORES_MAX) {
		active_frame->percore_ptr = _IMM(Taskman::PCU_CORES_PERCORE[resume_cpu_id]);
	}
	//
	*frame = frame_copy;
	#else
	frame->ax = ret_val;
	check_and_deliver_signals_syscall(frame);
	if (!frame->return_to_ring1 && frame->ip >= 0x0000800000000000ull) {
		Taskman::ExitCurrent(128 + SIGSEGV);
		__builtin_trap();
	}
	#endif
	if (crt_th && !was_pinned) {
		crt_th->ring_coreid = CORE_ID_INVALID;
	}
	return frame->ax;
}
#endif
