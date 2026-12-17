#ifndef DISTRIB_HPP_
#define DISTRIB_HPP_

#include <c/stdinc.h>

enum class DistribMsg : stduint {
	Probe, // Check whether Task_Distrib responds.
	ProbeAck, // Reply to the service probe.
	QuerySerial, // Query the serial port selected by the current TTY or device path.
	QuerySerialAck, // Return serial status or a query error.
	AcquireSerial, // Request exclusive distributed access to a serial port.
	AcquireSerialAck, // Report acceptance or rejection before the I/O switch.
	SerialEnded, // Notify the requester that takeover ended, including switch failure.
	ReleaseSerial, // Release the serial port selected by an explicit device path.
	ReleaseSerialAck, // Return the result to the thread requesting release.
	CheckSerialOwners, // Wake the service to check claimants and retry completion messages.
	FlushOutput, // Ask the service to flush pending remote terminal output.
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
	stduint requester_tid = 0;
	uint32 received_bytes = 0;
	uint32 dropped_rx = 0;
	uint32 dropped_output = 0;
};

#if CONFIG_ENABLE_DISTRIBUTED
constexpr stduint DistribFrameCapacity = 512;
constexpr stduint DistribPayloadCapacity = 96;

struct SerialChannel;
namespace uni { class QueueLimited; }

class Distributed {
public:
	static void CaptureSystemOutput(const char* data, stduint length);
	static void CommitLogOutput();
	static void Receive(SerialChannel& channel, const byte* data, stduint length);
	static void ReportReceiveLoss(SerialChannel& channel);
	static int BufferTerminalOutput(SerialChannel& channel, uni::QueueLimited* queue, const char* data, stduint length);
};
#endif

#endif
