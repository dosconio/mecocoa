#ifndef SYSINFO_HPP_
#define SYSINFO_HPP_

void kernel_fail(void* serious, ...);


class Sysinfo {
public:
	static bool echo_applife_trace();
public:
	// Pass to application as $HOST
	static auto GetHostName() -> String;
public:
	static bool GetMemoryUsage(syscall_stat_memory_t& stat);
	static bool GetCoreTemperature(stduint core_id, stdsint& milli_celsius);
};

#endif
