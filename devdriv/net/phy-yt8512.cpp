// ASCII CPP-ISO11 TAB4 LF
// ModuTitle: YT8512 Ethernet PHY backend
// Copyright: Dosconio Mecocoa, BSD 3-Clause License

#include "netphy.hpp"

#if defined(_MCU_STM32H7x)
#include <cpp/Device/Network/Physical/YT8512.hpp>

namespace {
	uni::YT8512_t phy;

	bool Initialize(const EthernetPhyIO& io, byte address) {
		uni::YT8512Config_t config{};
		config.address = address;
		config.io.context = io.Context;
		config.io.handler_read = io.Read;
		config.io.handler_write = io.Write;
		config.io.handler_tick = io.Tick;
		return phy.setMode(config);
	}

	bool GetLinkInfo(EthernetPhyLinkInfo& info) {
		uni::YT8512LinkInfo link{};
		if (!phy.getLinkInfo(link)) return false;
		info.State = link.state;
		info.SpeedMbps = link.speed_mbps;
		info.FullDuplex = link.full_duplex;
		return true;
	}

	stdsint GetError() {
		return phy.getError();
	}

	void* GetDevice() {
		return &phy;
	}
}

const EthernetPhyDriver EthernetPhyYT8512{
	"YT8512",
	"yt8512",
	Initialize,
	GetLinkInfo,
	GetError,
	GetDevice,
};
#endif
