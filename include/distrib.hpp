#ifndef DISTRIB_HPP_
#define DISTRIB_HPP_

#include <c/stdinc.h>

enum class DistribMsg : stduint {
	Probe,
	ProbeAck,
	QuerySerial,
	QuerySerialAck,
};

constexpr stduint DistribSerialPathCapacity = 256;
constexpr stduint DistribSerialNameCapacity = 16; // Includes the terminating NUL.

struct DistribSerialQuery {
	// An empty path selects the sender's focus_tty.
	stduint path_address = 0;
	stduint path_length = 0;
};

struct DistribSerialInfo {
	int32 status = 0;
	uint32 mode = 0;
	uint32 available = 0;
	uint32 has_vtty = 0;
	uint32 vtty_id = 0;
	char name[DistribSerialNameCapacity] = {};
};

class Distributed {
public:
	
};

#endif
