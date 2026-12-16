#include "aaaaa.h"
#include <c/consio.h>

int main() {
	syscall_stat_memory_t stat{};
	const auto result = static_cast<stdsint>(syscall(
		syscall_t::STAT,
		static_cast<stduint>(syscall_stat_query_t::Memory),
		0, _IMM(&stat)));
	if (result) {
		outsfmt("free: memory query failed (%d)\n\r", (int)result);
		return 1;
	}

	outsfmt("Memory (KiB)\n\r");
	outsfmt("\ttotal\tused\tfree\n\r");
	outsfmt("Mem:\t%[u]\t%[u]\t%[u]\n\r",
		stat.total / 1024, stat.used / 1024, stat.free / 1024);
	return 0;
}
