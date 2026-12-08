// ASCII CPP-ISO11 TAB4 LF
// ModuTitle: Audio codec driver descriptors
// Copyright: Dosconio Mecocoa, BSD 3-Clause License

#ifndef MECOCOA_DEVDRIV_AUDIO_AUCODER_HPP_
#define MECOCOA_DEVDRIV_AUDIO_AUCODER_HPP_

#include <c/stdinc.h>

namespace uni {
	class IIC_t;
	class AudioDeviceInterface;
}

enum class AudioCodecControlMode : byte {
	None,
	I2CProbe,
};

struct AudioI2cCodecProbe {
	const char* NodeName;
	const char* DriverName;
	uni::AudioDeviceInterface* (*ProbeInitialize)(uni::IIC_t& bus, byte address);
};

struct AudioI2cCodecCandidate {
	const AudioI2cCodecProbe* Probe;
	byte Address;
};

extern const AudioI2cCodecProbe AudioCodecES8388;
extern const AudioI2cCodecProbe AudioCodecWM8978;

#endif
