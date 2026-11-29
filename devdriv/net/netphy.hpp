// ASCII CPP-ISO11 TAB4 LF
// ModuTitle: Ethernet PHY driver interface
// Copyright: Dosconio Mecocoa, BSD 3-Clause License

#ifndef MECOCOA_DEVDRIV_NET_NETPHY_HPP_
#define MECOCOA_DEVDRIV_NET_NETPHY_HPP_

#include <c/stdinc.h>
#include <cpp/System/Network/Layer/Link.hpp>

struct EthernetPhyIO {
	void* Context = nullptr;
	bool (*Read)(void*, byte address, byte reg, uint16& value) = nullptr;
	bool (*Write)(void*, byte address, byte reg, uint16 value) = nullptr;
	uint64 (*Tick)(void*) = nullptr;
};

struct EthernetPhyLinkInfo {
	uni::Network::LinkState State = uni::Network::LinkState::Unknown;
	uint32 SpeedMbps = 0;
	bool FullDuplex = false;
};

struct EthernetPhyDriver {
	const char* NodeName;
	const char* DriverName;
	bool (*Initialize)(const EthernetPhyIO& io, byte address);
	bool (*GetLinkInfo)(EthernetPhyLinkInfo& info);
	stdsint (*GetError)();
	void* (*GetDevice)();
};

extern const EthernetPhyDriver EthernetPhyYT8512;

#endif
