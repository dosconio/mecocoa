#include "aaaaa.h"
#include <c/consio.h>

static stdsint ReadCpuUsage(stduint core_id, syscall_stat_cpu_t& stat) {
	return stdsint(syscall(syscall_t::STAT,
		stduint(syscall_stat_query_t::CPU), core_id, _IMM(&stat)));
}

int main() {
	syscall_stat_cpu_t first{};
	const stdsint first_result = ReadCpuUsage(0, first);
	if (first_result) {
		outsfmt("top: CPU usage unavailable (%d)\n\r", int(first_result));
		return 1;
	}
	if (!first.core_count || first.core_count > 256) {
		outsfmt("top: invalid core count %u\n\r", (unsigned)first.core_count);
		return 1;
	}

	auto* previous = static_cast<syscall_stat_cpu_t*>(
		malloc(first.core_count * sizeof(syscall_stat_cpu_t)));
	if (!previous) {
		outsfmt("top: cannot allocate CPU snapshot\n\r");
		return 1;
	}
	previous[0] = first;
	for (stduint core_id = 1; core_id < first.core_count; core_id++) {
		if (ReadCpuUsage(core_id, previous[core_id])) previous[core_id] = {};
	}

	outsfmt("top: per-core CPU busy/idle, 1-second interval (Ctrl+C to exit)\n\r");
	for (;;) {
		sysrest(0, 1);
		for (stduint core_id = 0; core_id < first.core_count; core_id++) {
			syscall_stat_cpu_t current{};
			const stdsint result = ReadCpuUsage(core_id, current);
			if (result) {
				outsfmt("CPU%u: offline or unavailable (%d)\n\r",
					(unsigned)core_id, int(result));
				continue;
			}
			if (!previous[core_id].core_count) {
				previous[core_id] = current;
				outsfmt("CPU%u: sampling...\n\r", (unsigned)core_id);
				continue;
			}
			const stduint busy = stduint(current.busy_ticks - previous[core_id].busy_ticks);
			const stduint idle = stduint(current.idle_ticks - previous[core_id].idle_ticks);
			const stduint total = busy + idle;
			const unsigned busy_percent = total ? (unsigned)(busy * 100 / total) : 0;
			const unsigned idle_percent = total ? (unsigned)(idle * 100 / total) : 0;
			outsfmt("CPU%u: busy %u%%, idle %u%%\n\r",
				(unsigned)core_id, busy_percent, idle_percent);
			previous[core_id] = current;
		}
	}
}
