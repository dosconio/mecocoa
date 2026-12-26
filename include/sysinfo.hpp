#ifndef SYSINFO_HPP_
#define SYSINFO_HPP_

void kernel_fail(void* serious, ...);

#if CONFIG_DEBUG_CPUSUSAGE
struct CpuUsageInterruptState;
#endif

class Sysinfo {
public:
	static bool echo_applife_trace();
public:
	// Pass to application as $HOST
	static auto GetHostName() -> String;
public:
	static bool GetMemoryUsage(syscall_stat_memory_t& stat);

	static bool GetCoreTemperature(stduint core_id, stdsint& milli_celsius);

	static bool GetCpuUsage(stduint core_id, syscall_stat_cpu_t& stat);
	#if CONFIG_DEBUG_CPUSUSAGE
	static void RecordCpuCoreOnline(stduint core_id, bool idle);
	// Call with scheduler_lock held, or in the single-core Cortex-M switch commit.
	static void RecordCpuSwitch(stduint core_id, bool idle);
	static bool RecordCpuInterruptEnter();
	static void RecordCpuInterruptLeave();
	// Suspend under scheduler_lock before switching; resume on the saved scheduler stack.
	static CpuUsageInterruptState SuspendCpuInterrupts(stduint core_id);
	static void ResumeCpuInterrupts(const CpuUsageInterruptState& saved);
	class CpuInterruptGuard {
		bool active;
	public:
		explicit CpuInterruptGuard(bool enabled = true) : active(enabled && RecordCpuInterruptEnter()) {}
		~CpuInterruptGuard() { if (active) RecordCpuInterruptLeave(); }
		CpuInterruptGuard(const CpuInterruptGuard&) = delete;
		CpuInterruptGuard& operator=(const CpuInterruptGuard&) = delete;
	};
	#endif
	
};

#endif
