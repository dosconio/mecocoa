// ASCII g++ TAB4 LF
// ModuTitle: [Service] Device Management - Network
// Copyright: Dosconio Mecocoa, BSD 3-Clause License

#include "../include/mecocoa.hpp"
#include <cpp/System/Network/Layer/Link.hpp>
#include <cpp/System/Network/Layer/Link/Ethernet.hpp>
#include <cpp/System/Network/Layer/Application/DHCP.hpp>
#include <cpp/System/Network/Layer/Network/ARP.hpp>
#include <cpp/System/Network/Layer/Network/IPv4.hpp>
#include <cpp/System/Network/Layer/Network/IPv4/ICMP.hpp>
#include <cpp/System/Network/Layer/Transport/TCP.hpp>
#include <cpp/System/Network/Layer/Transport/UDP.hpp>

#if defined(_MCU_STM32H7x)
bool EthernetPollLink();
bool EthernetRegisterLinkDevice();
bool EthernetResetBusReady();
#endif

#if CONFIG_ENABLE_NETWORK

#ifndef NET_IPV4_PENDING_CAPACITY
#define NET_IPV4_PENDING_CAPACITY 32U
#endif
#define NET_MILLISECONDS_PER_SECOND 1000ULL

namespace {
	Mutex net_ipv4_mutex;
	uni::Atomic<stduint> net_ipv4_owner = 0;

	// A sleeping mutex permits driver IPC; the owner may reenter through local delivery.
	class NetIPv4Guard {
		bool acquired_;
	public:
		NetIPv4Guard() : acquired_(net_ipv4_owner.load() != Taskman::CurrentThreadId() + 1) {
			if (acquired_) {
				net_ipv4_mutex.Acquire();
				net_ipv4_owner.store(Taskman::CurrentThreadId() + 1);
			}
		}
		~NetIPv4Guard() {
			if (acquired_) { net_ipv4_owner.store(0); net_ipv4_mutex.Release(); }
		}
	};

	uni::Network::IPv4Object net_ipv4;
	uni::Network::NetworkConfigSnapshot net_ipv4_snapshot{};
	bool net_ipv4_ready = false;
	bool net_ipv4_polling = false;
	bool EnsurePublicIPv4();
	void CancelTcpIPv4Packets(struct NetTcpConnection& connection);
	constexpr stduint NetLinkDeviceCapacity = 8;
	constexpr stduint NetFrameBufferSize = 2048;
	constexpr stduint NetUdpPortCapacity = 8;
	constexpr stduint NetUdpInboxPortCapacity = 4;
	constexpr stduint NetUdpInboxDepth = 4;
	constexpr stduint NetUdpInboxWaiterCapacity = 4;
	constexpr stduint NetUdpInboxPayloadSize = 512;
	constexpr stduint NetUdpErrorCapacity = 8;
	constexpr stduint NetDnsCacheCapacity = 8;
	constexpr stduint NetDnsCacheFailureTtlSeconds = 3;
	constexpr stduint NetTcpConnectErrorCapacity = 8;
	constexpr stduint NetTcpListenCapacity = 4;
	constexpr stduint NetTcpConnectionCapacity = 8;
	constexpr stduint NetTcpAcceptQueueDepth = 4;
	constexpr stduint NetTcpAcceptWaiterCapacity = 4;
	constexpr stduint NetTcpConnectRetryLimit = 3;
	constexpr stduint NetTcpControlRetryLimit = 3;
	constexpr stduint NetTcpRxWaiterCapacity = 2;
	constexpr stduint NetTcpTxPendingCapacity = NETWORK_TCP_TRANSMIT_CAPACITY;
	constexpr stduint NetTcpTxPayloadSize = NETWORK_TCP_TRANSMIT_PAYLOAD;
	constexpr stduint NetTcpTxRetryLimit = 3;
	constexpr stduint NetTcpInitialRtoTicks = CONFIG_SysTickFreq;
	constexpr stduint NetTcpMinimumRtoTicks = CONFIG_SysTickFreq;
	constexpr stduint NetTcpMaximumRtoTicks = 60 * CONFIG_SysTickFreq;
	constexpr stduint NetTcpTimeWaitTicks = 2 * CONFIG_SysTickFreq;
	constexpr stduint NetTcpResetHoldTicks = 2 * CONFIG_SysTickFreq;
	constexpr stduint NetTcpFinWait2Ticks = 30 * CONFIG_SysTickFreq;
	constexpr stduint NetTcpKeepAliveDefaultTicks = 30 * CONFIG_SysTickFreq;
	constexpr stduint NetTcpKeepAliveRetryDefaultTicks = CONFIG_SysTickFreq;
	constexpr stduint NetTcpKeepAliveRetryDefaultLimit = 3;
// RFC 5227 probing and announcements; all deadlines below are milliseconds.
#define NET_DHCP_LINK_POLL_MS 250ULL
#define NET_DHCP_PROBE_WAIT_MS 1000ULL
#define NET_DHCP_PROBE_MIN_MS 1000ULL
#define NET_DHCP_PROBE_MAX_MS 2000ULL
#define NET_DHCP_PROBE_COUNT 3U
#define NET_DHCP_ANNOUNCE_WAIT_MS 2000ULL
#define NET_DHCP_ANNOUNCE_INTERVAL_MS 2000ULL
#define NET_DHCP_ANNOUNCE_COUNT 2U
#define NET_DHCP_SEND_RETRY_MS 100ULL
	constexpr uint16 NetTcpWindowSize = 4096;
	constexpr int NetErrConnectionReset = 104;
	constexpr int NetErrConnectionRefused = 111;
	constexpr int NetErrNetworkUnreachable = 114;
	constexpr int NetErrTimedOut = 116;
	constexpr int NetErrHostUnreachable = 118;
	constexpr int NetErrAddressInUse = 112;
	constexpr int NetErrNoBuffer = 105;
	constexpr int NetErrDestinationRequired = 121;
	constexpr int NetErrAgain = 11;
	constexpr int NetErrBrokenPipe = 32;
	constexpr uint16 NetUdpEchoPort = 7;
	constexpr uint16 NetUdpEphemeralPortBegin = 49152;
	constexpr uint16 NetUdpEphemeralPortEnd = 65535;
	constexpr stduint NetDnsServerCapacity = syscall_net_dns_server_capacity;
	const uni::Network::IPv4Address NetStaticIPv4Address = {{ 10, 0, 2, 15 }};
	const uni::Network::IPv4Address NetStaticIPv4Netmask = {{ 255, 255, 255, 0 }};
	const uni::Network::IPv4Address NetStaticIPv4Gateway = {{ 10, 0, 2, 1 }};
	uni::Network::LinkDevice* net_link_devices[NetLinkDeviceCapacity]{};
	stduint net_link_device_count = 0;
	uni::Network::LinkDevice* net_previous_default_link = nullptr;
	stduint net_link_poll_deadline = 0;
	bool net_local_eth_registration_attempted = false;
	bool net_eth_bus_retry_armed = false;

enum class NetIPv4ConfigSource : uint8 {
	Static,
	DhcpOffered,
	DhcpBound,
	DhcpNak,
	DhcpFailed,
	Temporary,
};

	struct NetInterfaceConfig {
		uni::Network::IPv4Address ipv4_address;
		uni::Network::IPv4Address ipv4_netmask;
		uni::Network::IPv4Address ipv4_gateway;
		uni::Network::IPv4Address dhcp_server;
		uni::Network::IPv4Address dns_server;
		uni::Network::IPv4Address dns_servers[NetDnsServerCapacity];
		stduint dns_server_count;
		uint32 dhcp_lease_time;
		NetIPv4ConfigSource source;
		NetIPv4ConfigSource dns_source;
		NetIPv4ConfigSource route_source;
		bool default_route_up;
	};

	NetInterfaceConfig net_config{
		.ipv4_address = NetStaticIPv4Address,
		.ipv4_netmask = NetStaticIPv4Netmask,
		.ipv4_gateway = NetStaticIPv4Gateway,
		.dhcp_server = {},
		.dns_server = {},
		.dns_servers = {},
		.dns_server_count = 0,
		.dhcp_lease_time = 0,
		.source = NetIPv4ConfigSource::Static,
		.dns_source = NetIPv4ConfigSource::Static,
		.route_source = NetIPv4ConfigSource::Static,
		.default_route_up = true,
	};

	struct NetServiceBuffers {
		uint8* rx;
		uint8* tx;
		uint8* udp_tx;
		uint8* tcp_tx;
		FMT_NetworkMsg_DRV_FRAME* driver_frame;

		bool IsReady() const {
			return rx && tx && driver_frame;
		}

		bool IsUdpTxReady() const {
			return udp_tx != nullptr;
		}

		bool IsTcpTxReady() const {
			return tcp_tx != nullptr;
		}
	};

	NetServiceBuffers net_buffers{};
	uint16 net_ipv4_identification = 1;
	syscall_net_stats_t net_stats{};

	struct NetUdpPacket {
		const uni::Network::EthernetFrameView* ethernet;
		const uni::Network::IPv4PacketView* ipv4;
		const uni::Network::UDPDatagramView* udp;
		uni::Network::UDPDatagramContext context;
	};

	struct NetUdpError {
		uni::Network::IPv4Address remote_ip;
		uint16 local_port;
		uint16 remote_port;
		int error;
		bool valid;
	};

	struct NetTcpConnectError {
		uni::Network::IPv4Address local_ip;
		uni::Network::IPv4Address remote_ip;
		uint16 local_port;
		uint16 remote_port;
		int error;
		bool valid;
	};

	struct NetDnsCacheEntry {
		uni::Network::IPv4Address address;
		uni::Network::IPv4Address addresses[syscall_net_dns_cache_address_capacity];
		stduint created_tick;
		stduint expire_tick;
		stduint ttl_seconds;
		stduint answer_count;
		stduint address_count;
		char host[64];
		char status[24];
		char cname_target[64];
		bool negative;
		bool valid;
	};

	using NetUdpPortHandler = bool (*)(uni::Network::LinkDevice& dev, const NetUdpPacket& packet);

	struct NetUdpPortBinding {
		uint16 port;
		NetUdpPortHandler handler;
	};

	struct NetTcpListener {
		uni::Network::IPv4Address local_address;
		uint16 port;
		stduint backlog;
		uni::Network::TCPObject* tcp;
		uni::Network::TCPConnectionContext pending[NetTcpAcceptQueueDepth];
		ThreadBlock* accept_waiters[NetTcpAcceptWaiterCapacity];
		stduint accept_waiter_count;
	};

	using NetTcpTxPending = uni::Network::TCPTransmitRecord;

	enum class NetTcpClosePhase : uint8 {
		None,
		FinWait1,
		FinWait2,
		Closing,
		TimeWait,
		Reset,
		Closed,
	};

	struct NetTcpConnection {
		stduint syn_request_id, synack_request_id, fin_request_id, keepalive_request_id;
		uni::Network::TCPObject* tcp;
		ThreadBlock* rx_waiters[NetTcpRxWaiterCapacity];
		stduint rx_waiter_count;
		stduint connect_started_tick;
		stduint last_syn_tick;
		stduint syn_retry_count;
		stduint last_synack_tick;
		stduint synack_retry_count;
		stduint last_fin_tick;
		stduint fin_retry_count;
		stduint rto_ticks;
		stduint srtt_ticks_x8;
		stduint rttvar_ticks_x4;
		stduint last_rx_tick;
		stduint last_tx_tick;
		stduint last_keepalive_tick;
		stduint keepalive_probe_count;
		stduint keepalive_idle_ticks;
		stduint keepalive_interval_ticks;
		stduint keepalive_probe_limit;
		stduint time_wait_tick;
		stduint close_phase_tick;
		NetTcpClosePhase close_phase;
		int connect_error;
		uint16 local_mss;
		uint16 peer_mss;
		uint16 peer_window;
		uint16 tx_retransmit;
		bool active_open;
		bool local_fin_acknowledged;
		bool reset_received;
		bool arp_resolved;
		bool syn_sent;
		bool rx_shutdown;
		bool tx_shutdown;
		bool tx_fin_pending;
		bool peer_fin_received;
		bool orphaned;
		bool keepalive_enabled;
		bool keepalive_timeout;
		bool rtt_initialized;
		bool valid;
	};

	struct NetUdpInbox {
		stduint id;
		uni::Network::IPv4Address local_address;
		uint16 port;
		bool reuse_address;
		uni::Network::UDPDatagramContext* entries;
		uint8* payloads;
		uni::Network::UDPDatagramQueue queue;
		ThreadBlock* read_waiters[NetUdpInboxWaiterCapacity];
		stduint read_waiter_count;

		bool IsReady() const {
			return queue.getCapacity() != 0;
		}
	};

	NetUdpPortBinding net_udp_ports[NetUdpPortCapacity]{};
	stduint net_udp_port_count = 0;
	NetUdpInbox net_udp_inboxes[NetUdpInboxPortCapacity]{};
	stduint net_udp_inbox_count = 0;
	stduint net_udp_inbox_next_id = 1;
	NetUdpError net_udp_errors[NetUdpErrorCapacity]{};
	stduint net_udp_error_next = 0;
	NetTcpConnectError net_tcp_connect_errors[NetTcpConnectErrorCapacity]{};
	stduint net_tcp_connect_error_next = 0;
	stduint net_tcp_connect_last_tick = 0;
	NetDnsCacheEntry net_dns_cache[NetDnsCacheCapacity]{};
	stduint net_dns_cache_next = 0;
	NetTcpListener net_tcp_listeners[NetTcpListenCapacity]{};
	NetTcpConnection net_tcp_connections[NetTcpConnectionCapacity]{};
	Spinlock net_socket_wait_lock;
	uint32 net_tcp_next_sequence = 0x10000000u;
	uint64 net_tcp_sequence_ms = 0;
	constexpr uint32 NetTcpSequenceUnitsPerMillisecond = 250U;

	// DHCP keeps a zero default source while ordinary traffic can use the OS static fallback.
	class NetDhcpNetwork : public uni::Network::NetworkInterface {
	public:
		uni::Network::NetworkAddress getAddress() const override {
			return uni::Network::NetworkAddressIPv4(uni::Network::IPv4Address{});
		}
		stduint getPayloadMtu() const override;
		stdsint SendPacket(const uni::Network::NetworkPacketContext& packet) override;
	};
	struct NetDhcpStorage {
		uni::Network::DHCPClientObject client;
		uni::Network::UDPObject transport{};
		NetDhcpNetwork network;
		alignas(32) uint8 packet[NETWORK_DHCP_PACKET_CAPACITY + uni::Network::UDPHeaderLength];
		alignas(32) uint8 arp[uni::Network::EthernetHeaderLength + uni::Network::ArpEthernetIPv4Length];
		uni::Network::IPv4Address candidate;
		uni::Network::MacAddress hardware;
		uint64 next_ms;
		uint32 random;
		unsigned phase, probes, announcements;
	};
	struct NetDhcpRuntime {
		uni::Network::DHCPClientObject* client;
		NetDhcpStorage* storage;
		uni::Network::LinkDevice* device;
		uint32 generation;
		uni::Network::DHCPClientState reported;
		bool enabled, suppress_config;
	};
	NetDhcpRuntime net_dhcp{};
	void ApplyDhcpConfig(const uni::Network::DHCPClientConfig* lease);
	bool CheckDhcpAddress(const uni::Network::IPv4Address& address);
	void ProcessDhcpRuntime();
	uint64 NetMilliseconds();

	struct NetFaultHeldFrame {
		uni::Network::LinkDevice* dev;
		uint8* data;
		stduint length;
		stduint release_tick;
		bool valid;
	};

	struct NetFaultRuntime {
		syscall_net_fault_t state;
		uint8* rx_work;
		uint8* tx_work;
		NetFaultHeldFrame rx_held;
		NetFaultHeldFrame tx_held;
	};

	NetFaultRuntime net_fault{};
	stduint net_timer_generation = 0;
	stduint net_timer_deadline = 0;
	bool net_timer_armed = false;

	uint16 NetTcpLocalMss();
	stduint NetTcpSendMss(const NetTcpConnection& connection);
	stduint TcpBackoffRto(const NetTcpConnection& connection, stduint retry_count);
	uint16 TcpReceiveWindow(const NetTcpConnection& connection);
	bool PrepareTcpTransmit(NetTcpConnection& connection);
	bool SendTcpControl(NetTcpConnection& connection, uint8 flags, uint32 sequence, uint32 acknowledgment);
	void MarkTcpPeerFinReceived(NetTcpConnection& connection);
	void MarkTcpActiveFinReceived(NetTcpConnection& connection);
	void MarkTcpRemoteError(NetTcpConnection& connection, int error);
	void DispatchEthernetFrame(uni::Network::LinkDevice& dev, const uni::Network::EthernetFrameView& frame);
	void DispatchLinkFrameRaw(uni::Network::LinkDevice& dev, const void* data, stduint length);
	stdsint SendLinkFrameWithFault(uni::Network::LinkDevice& dev,
		const uni::Network::LinkFrameView& frame);
	void RequestNetTimerRefresh();

	struct NetRemoteLinkState {
		stduint owner_tid = 0;
		stduint dev_handle = 0;
		uint32 caps = 0;
		uint32 mtu = 0;
		uni::Network::MacAddress mac{};
		uni::Network::LinkState state = uni::Network::LinkState::Down;
		char name[NetworkDriverNameCapacity]{};
		bool registered = false;
	};

	NetRemoteLinkState net_remote_link{};

	void DispatchLinkFrame(uni::Network::LinkDevice& dev, const void* data, stduint length);
	void PollLinkDevices();

	class NetRemoteLinkDevice : public uni::Network::LinkDevice {
	public:
		virtual const char* getName() const override {
			return net_remote_link.name[0] ? net_remote_link.name : "e1000";
		}

		virtual uni::Network::LinkMedium getMedium() const override {
			return uni::Network::LinkMedium::Ethernet;
		}

		virtual uni::Network::LinkState getLinkState() const override {
			return net_remote_link.state;
		}

		virtual uni::Network::MacAddress getAddress() const override {
			return net_remote_link.mac;
		}

		virtual stduint getMtu() const override {
			return net_remote_link.mtu ? net_remote_link.mtu : 1500;
		}

		virtual stdsint Send(const uni::Network::LinkFrameView& frame) override {
			if (!net_remote_link.owner_tid || !frame.data || !frame.length || frame.length > NetworkDriverFrameCapacity) {
				return -1;
			}
			FMT_NetworkMsg_DRV_FRAME req{};
			req.length = uint32(frame.length);
			req.capacity = NetworkDriverFrameCapacity;
			MemCopyN(req.data, frame.data, frame.length);
			if (syssend(net_remote_link.owner_tid, &req, sizeof(req), _IMM(NetworkMsg::DRV_SEND))) return -1;
			while (true) {
				FMT_NetworkMsg_DRV_FRAME reply{};
				stduint type = 0;
				if (sysrecv(net_remote_link.owner_tid, &reply, sizeof(reply), &type)) return -1;
				switch (NetworkMsg(type)) {
				case NetworkMsg::DRV_SEND:
					if (reply.status > 0) net_stats.tx_frames++;
					return reply.status;
				case NetworkMsg::DRV_RX:
					if (reply.length <= NetworkDriverFrameCapacity) {
						DispatchLinkFrame(*this, reply.data, reply.length);
					}
					break;
				default:
					break;
				}
			}
		}

		virtual stdsint Receive(uni::Network::LinkMutableFrameView& frame) override {
			(void)frame;
			return -1;
		}

		virtual stdsint Control(stduint command, void* args) override {
			(void)command;
			(void)args;
			return -1;
		}

		virtual void getStatistics(uni::Network::LinkStatistics& statistics) const override {
			MemSet(&statistics, 0, sizeof(statistics));
		}
	};

	NetRemoteLinkDevice net_remote_link_device;

	bool EnsureNetServiceBuffers() {
		if (!net_buffers.rx) net_buffers.rx = (uint8*)mempool.allocate(NetFrameBufferSize, 12);
		if (!net_buffers.tx) net_buffers.tx = (uint8*)mempool.allocate(NetFrameBufferSize, 12);
		if (!net_buffers.driver_frame) {
			net_buffers.driver_frame = (FMT_NetworkMsg_DRV_FRAME*)mempool.allocate(sizeof(FMT_NetworkMsg_DRV_FRAME), 4);
		}
		return net_buffers.IsReady();
	}

	bool EnsureUdpTxBuffer() {
		if (!net_buffers.udp_tx) net_buffers.udp_tx = (uint8*)mempool.allocate(NetFrameBufferSize, 12);
		return net_buffers.IsUdpTxReady();
	}

	bool EnsureTcpTxBuffer() {
		if (!net_buffers.tcp_tx) net_buffers.tcp_tx = (uint8*)mempool.allocate(NetFrameBufferSize, 12);
		return net_buffers.IsTcpTxReady();
	}

	bool FaultRuleMatches(uint32 every, uint32 sequence) {
		if (!every || sequence <= net_fault.state.start_after) return false;
		return ((sequence - net_fault.state.start_after) % every) == 0;
	}

	bool FaultFrameMatches(const void* data, stduint length) {
		if (!net_fault.state.ether_type && !net_fault.state.ipv4_protocol &&
			!net_fault.state.source_port && !net_fault.state.destination_port) return true;
		uni::Network::LinkFrameView raw{ data, length };
		uni::Network::EthernetFrameView ethernet{};
		if (!uni::Network::ParseEthernetFrame(raw, ethernet)) return false;
		if (net_fault.state.ether_type && ethernet.type != net_fault.state.ether_type) return false;
		if (!net_fault.state.ipv4_protocol && !net_fault.state.source_port &&
			!net_fault.state.destination_port) return true;
		if (ethernet.type != uint16(uni::Network::EthernetType::IPv4)) return false;
		uni::Network::IPv4PacketView ipv4{};
		if (!uni::Network::ParseIPv4Packet(ethernet, ipv4)) return false;
		if (net_fault.state.ipv4_protocol && ipv4.protocol != net_fault.state.ipv4_protocol) return false;
		if (!net_fault.state.source_port && !net_fault.state.destination_port) return true;
		if (ipv4.protocol != uint8(uni::Network::IPv4Protocol::TCP) &&
			ipv4.protocol != uint8(uni::Network::IPv4Protocol::UDP)) return false;
		if (!ipv4.payload || ipv4.payload_length < 4) return false;
		const uint16 source_port = uni::Network::EthernetRead16(ipv4.payload);
		const uint16 destination_port = uni::Network::EthernetRead16(ipv4.payload + 2);
		if (net_fault.state.source_port && source_port != net_fault.state.source_port) return false;
		if (net_fault.state.destination_port && destination_port != net_fault.state.destination_port) return false;
		return true;
	}

	bool EnsureFaultBuffer(uint8*& buffer) {
		if (!buffer) buffer = (uint8*)mempool.allocate(NetworkDriverFrameCapacity, 12);
		return buffer != nullptr;
	}

	bool PrepareFaultFrame(bool receive, const void* data, stduint length,
		const uint8*& output, stduint& output_length) {
		const uint32 sequence = receive ? net_fault.state.rx_seen : net_fault.state.tx_seen;
		const bool corrupt = FaultRuleMatches(net_fault.state.corrupt_every, sequence);
		const bool truncate = FaultRuleMatches(net_fault.state.truncate_every, sequence) &&
			net_fault.state.truncate_length < length;
		output = reinterpret_cast<const uint8*>(data);
		output_length = length;
		if (!corrupt && !truncate) return true;
		uint8*& work = receive ? net_fault.rx_work : net_fault.tx_work;
		if (!EnsureFaultBuffer(work)) return false;
		MemCopyN(work, data, length);
		output = work;
		if (truncate) {
			output_length = net_fault.state.truncate_length;
			if (receive) net_fault.state.rx_truncated++;
			else net_fault.state.tx_truncated++;
		}
		if (corrupt && output_length) {
			work[output_length - 1] ^= 0x01u;
			if (receive) net_fault.state.rx_corrupted++;
			else net_fault.state.tx_corrupted++;
		}
		return true;
	}

	bool HoldFaultFrame(NetFaultHeldFrame& held, uni::Network::LinkDevice& dev,
		const uint8* data, stduint length) {
		if (!EnsureFaultBuffer(held.data)) return false;
		MemCopyN(held.data, data, length);
		held.dev = &dev;
		held.length = length;
		held.release_tick = net_fault.state.reorder_delay_ticks ?
			tick + net_fault.state.reorder_delay_ticks : 0;
		held.valid = true;
		RequestNetTimerRefresh();
		return true;
	}

	void ReleaseFaultRxFrame() {
		if (!net_fault.rx_held.valid || !net_fault.rx_held.dev) return;
		auto held = net_fault.rx_held;
		net_fault.rx_held.valid = false;
		DispatchLinkFrameRaw(*held.dev, held.data, held.length);
	}

	void ReleaseFaultTxFrame() {
		if (!net_fault.tx_held.valid || !net_fault.tx_held.dev) return;
		auto held = net_fault.tx_held;
		net_fault.tx_held.valid = false;
		uni::Network::LinkFrameView frame{ held.data, held.length };
		(void)held.dev->Send(frame);
	}

	void ProcessFaultTimers() {
		if (net_fault.rx_held.valid && net_fault.rx_held.release_tick &&
			tick >= net_fault.rx_held.release_tick) ReleaseFaultRxFrame();
		if (net_fault.tx_held.valid && net_fault.tx_held.release_tick &&
			tick >= net_fault.tx_held.release_tick) ReleaseFaultTxFrame();
	}

	stdsint SendLinkFrameWithFault(uni::Network::LinkDevice& dev,
		const uni::Network::LinkFrameView& frame) {
		if (!frame.data || !frame.length || frame.length > NetworkDriverFrameCapacity) return -1;
		if (!(net_fault.state.flags & syscall_net_fault_tx) ||
			!FaultFrameMatches(frame.data, frame.length)) return dev.Send(frame);
		const uint32 sequence = ++net_fault.state.tx_seen;
		if (FaultRuleMatches(net_fault.state.drop_every, sequence)) {
			net_fault.state.tx_dropped++;
			return stdsint(frame.length);
		}
		const uint8* data = nullptr;
		stduint length = 0;
		if (!PrepareFaultFrame(false, frame.data, frame.length, data, length)) return -1;
		uni::Network::LinkFrameView current{ data, length };
		if (net_fault.tx_held.valid) {
			const stdsint sent = dev.Send(current);
			ReleaseFaultTxFrame();
			if (FaultRuleMatches(net_fault.state.duplicate_every, sequence)) {
				net_fault.state.tx_duplicated++;
				(void)dev.Send(current);
			}
			return sent;
		}
		if (FaultRuleMatches(net_fault.state.reorder_every, sequence) &&
			HoldFaultFrame(net_fault.tx_held, dev, data, length)) {
			net_fault.state.tx_reordered++;
			return stdsint(frame.length);
		}
		const stdsint sent = dev.Send(current);
		if (sent > 0 && FaultRuleMatches(net_fault.state.duplicate_every, sequence)) {
			net_fault.state.tx_duplicated++;
			(void)dev.Send(current);
		}
		return sent;
	}

	uni::Network::LinkDevice* FindDefaultLinkDevice();
	bool EnsureDhcpClientObject() {
		auto* device = FindDefaultLinkDevice();
		if (!device) return false;
		const auto hardware = device->getAddress();
		bool same = net_dhcp.storage != nullptr;
		if (same) for0(i, uni::Network::EthernetAddressLength)
			if (hardware.octet[i] != net_dhcp.storage->hardware.octet[i]) same = false;
		if (net_dhcp.client && net_dhcp.device == device && same) return true;
		if (net_dhcp.storage) {
			net_dhcp.client->Stop();
			net_dhcp.storage->~NetDhcpStorage();
			mempool.deallocate(net_dhcp.storage);
			net_dhcp.storage = nullptr; net_dhcp.client = nullptr;
		}
		void* memory = mempool.allocate(sizeof(NetDhcpStorage), 5);
		if (!memory) return false;
		auto* work = new (memory) NetDhcpStorage{};
		work->hardware = hardware;
		work->transport.setNetwork(&work->network);
		work->transport.setPacketBuffer(work->packet, sizeof(work->packet));
		work->client.handler_config = ApplyDhcpConfig;
		work->client.handler_check = CheckDhcpAddress;
		net_dhcp.storage = work; net_dhcp.client = &work->client; net_dhcp.device = device;
		const bool ok = work->transport.Bind({uni::Network::NetworkAddressIPv4(uni::Network::IPv4Address{}),
			uni::Network::DHCPClientPort}) >= 0 && work->client.Initialize(work->transport, mempool, device->getAddress());
		if (!ok) {
			work->~NetDhcpStorage(); mempool.deallocate(work);
			net_dhcp.storage = nullptr; net_dhcp.client = nullptr; net_dhcp.device = nullptr;
		}
		return ok;
	}

	void ResetDhcpClient() {
		net_dhcp.enabled = false;
		net_dhcp.suppress_config = true;
		if (net_dhcp.client) net_dhcp.client->Stop();
		if (net_dhcp.storage) net_dhcp.storage->phase = 0;
		net_dhcp.suppress_config = false;
	}

	bool StartDhcpDiscovery() {
		NetIPv4Guard ipv4_guard;
		net_dhcp.enabled = true;
		if (!EnsureDhcpClientObject()) {
			net_config.source = NetIPv4ConfigSource::DhcpFailed;
			RequestNetTimerRefresh();
			return false;
		}
		uint32 xid = 0x4D434341U ^ uint32(NetMilliseconds()) ^ ++net_dhcp.generation;
		if (!xid) xid = uni::Network::DHCPMagicCookie;
		net_dhcp.storage->random = xid;
		const bool started = net_dhcp.client->Start(xid, NetMilliseconds());
		net_dhcp.storage->phase = 0;
		RequestNetTimerRefresh();
		return started;
	}

	void ApplyStaticIPv4Config(bool reset_dhcp = true) {
		net_config.ipv4_address = NetStaticIPv4Address;
		net_config.ipv4_netmask = NetStaticIPv4Netmask;
		net_config.ipv4_gateway = NetStaticIPv4Gateway;
		net_config.dhcp_server = {};
		net_config.dns_server = {};
		for0(i, NetDnsServerCapacity) net_config.dns_servers[i] = {};
		net_config.dns_server_count = 0;
		net_config.dhcp_lease_time = 0;
		net_config.source = NetIPv4ConfigSource::Static;
		net_config.dns_source = NetIPv4ConfigSource::Static;
		net_config.route_source = NetIPv4ConfigSource::Static;
		net_config.default_route_up = true;
		if (reset_dhcp) ResetDhcpClient();
	}

	uni::Network::LinkDevice* FindDefaultLinkDevice() {
		if (net_remote_link.owner_tid &&
			net_remote_link.registered &&
			net_remote_link.state == uni::Network::LinkState::Up) {
			return &net_remote_link_device;
		}
		for0(i, net_link_device_count) {
			auto* dev = net_link_devices[i];
			if (dev && dev->getLinkState() == uni::Network::LinkState::Up) return dev;
		}
		return nullptr;
	}

	stduint FindLinkDeviceIndex(const uni::Network::LinkDevice* target) {
		for0(i, net_link_device_count) if (net_link_devices[i] == target) return i;
		return stduint(-1);
	}

	stduint NetStringLength(const char* text, stduint capacity) {
		if (!text) return 0;
		stduint length = 0;
		while (length < capacity && text[length]) length++;
		return length;
	}

	bool NetStringEqual(const char* lhs, const char* rhs) {
		if (!lhs || !rhs) return false;
		stduint i = 0;
		while (lhs[i] && rhs[i]) {
			if (lhs[i] != rhs[i]) return false;
			i++;
		}
		return lhs[i] == rhs[i];
	}

	void NetStringCopy(char* output, stduint capacity, const char* input) {
		if (!output || !capacity) return;
		stduint i = 0;
		if (input) {
			for(; i + 1 < capacity && input[i]; i++) output[i] = input[i];
		}
		output[i] = 0;
	}

	bool IsDnsCacheEntryActive(const NetDnsCacheEntry& entry) {
		if (!entry.valid || !entry.host[0] || !entry.expire_tick) return false;
		return tick < entry.expire_tick;
	}

	void ExpireDnsCache() {
		for0(i, NetDnsCacheCapacity) {
			auto& entry = net_dns_cache[i];
			if (entry.valid && !IsDnsCacheEntryActive(entry)) entry.valid = false;
		}
	}

	NetDnsCacheEntry* FindDnsCacheEntry(const char* host) {
		if (!host || !host[0]) return nullptr;
		ExpireDnsCache();
		for0(i, NetDnsCacheCapacity) {
			auto& entry = net_dns_cache[i];
			if (entry.valid && NetStringEqual(entry.host, host)) return &entry;
		}
		return nullptr;
	}

	uint16 DhcpStateCode() {
		if (!net_dhcp.client) return syscall_net_dhcp_state_none;
		switch (net_dhcp.client->getState()) {
		case uni::Network::DHCPClientState::Init:
			return syscall_net_dhcp_state_init;
		case uni::Network::DHCPClientState::Discovering:
			return syscall_net_dhcp_state_discovering;
		case uni::Network::DHCPClientState::Offered:
			return syscall_net_dhcp_state_offered;
		case uni::Network::DHCPClientState::Checking:
		case uni::Network::DHCPClientState::Requesting:
			return syscall_net_dhcp_state_requesting;
		case uni::Network::DHCPClientState::Renewing:
		case uni::Network::DHCPClientState::Rebinding:
		case uni::Network::DHCPClientState::Releasing:
		case uni::Network::DHCPClientState::Bound:
			return syscall_net_dhcp_state_bound;
		case uni::Network::DHCPClientState::Nak:
			return syscall_net_dhcp_state_nak;
		default:
			return syscall_net_dhcp_state_none;
		}
	}

	uint16 ConfigSourceCode(NetIPv4ConfigSource source) {
		switch (source) {
		case NetIPv4ConfigSource::DhcpOffered:
			return syscall_net_config_source_dhcp_offered;
		case NetIPv4ConfigSource::DhcpBound:
			return syscall_net_config_source_dhcp_bound;
		case NetIPv4ConfigSource::DhcpNak:
			return syscall_net_config_source_dhcp_nak;
		case NetIPv4ConfigSource::DhcpFailed:
			return syscall_net_config_source_dhcp_failed;
		case NetIPv4ConfigSource::Temporary:
			return syscall_net_config_source_temporary;
		default:
			return syscall_net_config_source_static;
		}
	}

	bool ConfigSourceFromCode(uint16 code, NetIPv4ConfigSource& source) {
		switch (code) {
		case syscall_net_config_source_static:
			source = NetIPv4ConfigSource::Static;
			return true;
		case syscall_net_config_source_dhcp_offered:
			source = NetIPv4ConfigSource::DhcpOffered;
			return true;
		case syscall_net_config_source_dhcp_bound:
			source = NetIPv4ConfigSource::DhcpBound;
			return true;
		case syscall_net_config_source_dhcp_nak:
			source = NetIPv4ConfigSource::DhcpNak;
			return true;
		case syscall_net_config_source_dhcp_failed:
			source = NetIPv4ConfigSource::DhcpFailed;
			return true;
		case syscall_net_config_source_temporary:
			source = NetIPv4ConfigSource::Temporary;
			return true;
		default:
			return false;
		}
	}

	bool IsDhcpConfigSource(NetIPv4ConfigSource source) {
		return source == NetIPv4ConfigSource::DhcpBound;
	}

	bool IsApplicableConfigSource(NetIPv4ConfigSource source) {
		return source == NetIPv4ConfigSource::Static ||
			source == NetIPv4ConfigSource::Temporary || IsDhcpConfigSource(source);
	}

	bool IsIPv4NetmaskValid(const uni::Network::IPv4Address& netmask) {
		bool saw_zero = false;
		for0(i, uni::Network::IPv4AddressLength) {
			for (uint8 bit = 0x80u; bit; bit >>= 1) {
				const bool one = (netmask.octet[i] & bit) != 0;
				if (one && saw_zero) return false;
				if (!one) saw_zero = true;
			}
		}
		return true;
	}

	bool FillIPv4Interface(stduint index, syscall_net_interface_ipv4_t& output) {
		auto* dev = Devsman::GetLinkDevice(index);
		if (!dev) return false;
		output = {};
		for0(i, uni::Network::IPv4AddressLength) {
			output.address[i] = net_config.ipv4_address.octet[i];
			output.netmask[i] = net_config.ipv4_netmask.octet[i];
			output.gateway[i] = net_config.ipv4_gateway.octet[i];
			output.dhcp_server[i] = net_config.dhcp_server.octet[i];
			output.dns[i] = net_config.dns_server.octet[i];
		}
		const auto mac = dev->getAddress();
		for0(i, numsof(output.hardware)) output.hardware[i] = mac.octet[i];
		if (dev->getLinkState() == uni::Network::LinkState::Up) output.flags |= syscall_net_route_flag_up;
		output.mtu = uint16(dev->getMtu());
		output.link_index = uint16(index);
		output.link_state = uint16(dev->getLinkState());
		output.config_source = ConfigSourceCode(net_config.source);
		output.dns_source = ConfigSourceCode(net_config.dns_source);
		output.route_source = ConfigSourceCode(net_config.route_source);
		output.dhcp_lease_time = net_config.dhcp_lease_time;
		uint32 age = 0, renewal = 0, rebinding = 0;
		if (net_dhcp.client) net_dhcp.client->getLeaseTiming(NetMilliseconds(), age, renewal, rebinding);
		output.dhcp_bound_age = age;
		output.dhcp_t1_time = renewal;
		output.dhcp_t2_time = rebinding;
		output.dhcp_renew_in = renewal > age ? renewal - age : 0;
		output.dhcp_xid = net_dhcp.client ? net_dhcp.client->getTransactionId() : 0;
		output.dhcp_state = DhcpStateCode();
		output.dhcp_retry_count = uint16(net_dhcp.client ? net_dhcp.client->getRetryCount() : 0);
		const char* name = dev->getName();
		if (name) {
			for0(i, numsof(output.name) - 1) {
				if (!name[i]) break;
				output.name[i] = name[i];
			}
		}
		return true;
	}

	void ApplyIPv4Config(const uni::Network::IPv4Address& address,
		const uni::Network::IPv4Address& netmask,
		const uni::Network::IPv4Address& gateway,
		NetIPv4ConfigSource source) {
		NetIPv4Guard ipv4_guard;
		if (!address.isZero()) net_config.ipv4_address = address;
		if (!netmask.isZero()) net_config.ipv4_netmask = netmask;
		net_config.ipv4_gateway = gateway;
		net_config.source = source;
		net_config.route_source = source;
		net_config.default_route_up = !gateway.isZero();
		if (EnsurePublicIPv4()) net_ipv4.ApplyConfig(net_ipv4_snapshot);
		RequestNetTimerRefresh();
	}

	void ApplyDhcpMetadata(const uni::Network::DHCPClientConfig& config) {
		net_config.dhcp_server = config.has_server ? config.server : uni::Network::IPv4Address{};
		net_config.dns_server = config.has_dns ? config.dns : uni::Network::IPv4Address{};
		net_config.dns_server_count = config.dns_count;
		if (net_config.dns_server_count > NetDnsServerCapacity) {
			net_config.dns_server_count = NetDnsServerCapacity;
		}
		for0(i, NetDnsServerCapacity) {
			net_config.dns_servers[i] = i < net_config.dns_server_count ?
				config.dns_servers[i] : uni::Network::IPv4Address{};
		}
		net_config.dns_source = config.has_dns ? NetIPv4ConfigSource::DhcpBound : net_config.source;
		net_config.dhcp_lease_time = config.has_lease_time ? config.lease_time : 0;
	}

	bool IsSameIPv4Subnet(const uni::Network::IPv4Address& lhs, const uni::Network::IPv4Address& rhs,
		const uni::Network::IPv4Address& mask) {
		for0(i, uni::Network::IPv4AddressLength) {
			if ((lhs.octet[i] & mask.octet[i]) != (rhs.octet[i] & mask.octet[i])) return false;
		}
		return true;
	}

	bool IsIPv4Loopback(const uni::Network::IPv4Address& address) {
		return address.octet[0] == 127;
	}

	uni::Network::IPv4Address IPv4LoopbackAddress() {
		uni::Network::IPv4Address address{};
		address.octet[0] = 127;
		address.octet[3] = 1;
		return address;
	}

	bool IsIPv4LimitedBroadcast(const uni::Network::IPv4Address& address) {
		for0(i, uni::Network::IPv4AddressLength) if (address.octet[i] != 0xFFu) return false;
		return true;
	}

	uni::Network::IPv4Address IPv4LimitedBroadcastAddress() {
		uni::Network::IPv4Address address{};
		for0(i, uni::Network::IPv4AddressLength) address.octet[i] = 0xFFu;
		return address;
	}

	bool IsIPv4SubnetBroadcast(const uni::Network::IPv4Address& address) {
		for0(i, uni::Network::IPv4AddressLength) {
			const uint8 broadcast_octet = uint8(net_config.ipv4_address.octet[i] |
				uint8(~net_config.ipv4_netmask.octet[i]));
			if (address.octet[i] != broadcast_octet) return false;
		}
		return true;
	}

	bool IsIPv4Broadcast(const uni::Network::IPv4Address& address) {
		return IsIPv4LimitedBroadcast(address) || IsIPv4SubnetBroadcast(address);
	}

	bool IsIPv4LocalAddress(const uni::Network::IPv4Address& address) {
		return address == net_config.ipv4_address || IsIPv4Loopback(address);
	}

	uni::Network::MacAddress EthernetBroadcastAddress() {
		uni::Network::MacAddress mac{};
		for0(i, numsof(mac.octet)) mac.octet[i] = 0xFFu;
		return mac;
	}

	class NetIPv4LinkDevice : public uni::Network::LinkDevice {
	public:
		uni::Network::LinkDevice* device = nullptr;
		const char* getName() const override { return device->getName(); }
		uni::Network::LinkMedium getMedium() const override { return device->getMedium(); }
		uni::Network::LinkState getLinkState() const override { return device->getLinkState(); }
		uni::Network::MacAddress getAddress() const override { return device->getAddress(); }
		stduint getMtu() const override { return device->getMtu(); }
		stdsint Send(const uni::Network::LinkFrameView& frame) override {
			const stdsint sent = SendLinkFrameWithFault(*device, frame);
			if (sent == stdsint(frame.length)) {
				uni::Network::EthernetFrameView view{};
				if (uni::Network::ParseEthernetFrame(frame, view) &&
					view.type == uint16(uni::Network::EthernetType::ARP)) ++net_stats.tx_arp;
			}
			return sent;
		}
		stdsint Receive(uni::Network::LinkMutableFrameView& frame) override { return device->Receive(frame); }
		stdsint Control(stduint command, void* args) override { return device->Control(command, args); }
		void getStatistics(uni::Network::LinkStatistics& stats) const override { device->getStatistics(stats); }
	};

	NetIPv4LinkDevice net_ipv4_link;
	void NetIPv4Transmitted(const uni::Network::NetworkPacketContext&, uint64);
	void NetIPv4Failed(const uni::Network::NetworkPacketContext&, uni::Network::NetworkError);

	bool NetIPv4Input(const uni::Network::EthernetFrameView& frame) {
		if (!net_ipv4_link.device) return false;
		++net_stats.tx_frames;
		DispatchEthernetFrame(*net_ipv4_link.device, frame);
		return true;
	}

	uni::Network::NetworkConfigSource PublicConfigSource(NetIPv4ConfigSource source) {
		using uni::Network::NetworkConfigSource;
		switch (source) {
		case NetIPv4ConfigSource::Static: return NetworkConfigSource::Static;
		case NetIPv4ConfigSource::DhcpOffered:
		case NetIPv4ConfigSource::DhcpBound: return NetworkConfigSource::DHCP;
		case NetIPv4ConfigSource::Temporary: return NetworkConfigSource::Temporary;
		default: return NetworkConfigSource::Failed;
		}
	}

	bool EnsurePublicIPv4() {
		auto* device = FindDefaultLinkDevice();
		if (!device || !Systime::GetTickFrequency()) return false;
		const stduint index = FindLinkDeviceIndex(device);
		if (index == stduint(-1)) return false;
		auto& config = net_ipv4_snapshot;
		config.ipv4.address = net_config.ipv4_address;
		config.ipv4.netmask = net_config.ipv4_netmask;
		config.ipv4.gateway = net_config.ipv4_gateway;
		config.ipv4.dns = net_config.dns_server;
		config.ipv4.source = PublicConfigSource(net_config.source);
		config.ipv4.dns_source = PublicConfigSource(net_config.dns_source);
		config.ipv4.dns_count = net_config.dns_server_count;
		if (config.ipv4.dns_count > uni::Network::NetworkConfigDNSServerCapacity)
			config.ipv4.dns_count = uni::Network::NetworkConfigDNSServerCapacity;
		for0(i, config.ipv4.dns_count) config.ipv4.dns_servers[i] = net_config.dns_servers[i];
		config.ipv4.lease_seconds = net_config.dhcp_lease_time;
		config.interface_index = uint16(index);
		config.default_route.interface_index = uint16(index);
		config.default_route.gateway = net_config.ipv4_gateway;
		config.default_route.source = PublicConfigSource(net_config.route_source);
		config.default_route.up = net_config.default_route_up;
		if (net_ipv4_ready && net_ipv4_link.device == device) {
			if (net_ipv4_polling || net_ipv4.ApplyConfig(config) >= 0) return true;
			net_ipv4.Reset();
			net_ipv4_ready = false;
			return false;
		}
		net_ipv4.Reset();
		net_ipv4_ready = false;
		net_ipv4_link.device = device;
		net_ipv4.handler_milliseconds = NetMilliseconds;
		net_ipv4.handler_transmit = NetIPv4Transmitted;
		net_ipv4.handler_error = NetIPv4Failed;
		net_ipv4.handler_input = NetIPv4Input;
		net_ipv4_ready = net_ipv4.Initialize(net_ipv4_link, config, mempool,
			NETWORK_ARP_NEIGHBOR_CAPACITY, NET_IPV4_PENDING_CAPACITY);
		return net_ipv4_ready;
	}

	void PollPublicIPv4() {
		if (net_ipv4_polling) return;
		// Poll the previous binding after detach too, so link loss completes its queued packets.
		if (!EnsurePublicIPv4() && !net_ipv4_ready) return;
		net_ipv4_polling = true;
		net_ipv4.Poll();
		net_ipv4_polling = false;
	}

	struct NetIPv4Route {
		uni::Network::LinkDevice* dev;
		uni::Network::IPv4Address source;
		uni::Network::IPv4Address next_hop;
		stduint link_index;
		bool gateway;
		bool local;
		bool broadcast;
	};

	bool ResolveIPv4Route(const uni::Network::IPv4Address& target_ip, NetIPv4Route& route) {
		NetIPv4Guard ipv4_guard;
		if (!EnsurePublicIPv4()) return false;
		uni::Network::IPv4Route resolved{};
		if (!net_ipv4.ResolveRoute(target_ip, resolved)) return false;
		route = {};
		route.dev = FindDefaultLinkDevice();
		route.link_index = FindLinkDeviceIndex(route.dev);
		route.source = resolved.source;
		route.next_hop = resolved.next_hop;
		route.local = resolved.local;
		route.broadcast = resolved.broadcast;
		route.gateway = resolved.gateway;
		return true;
	}

	bool IsArpNeighborUsable(const uni::Network::ArpNeighborEntry& entry) {
		using uni::Network::ArpNeighborState;
		return entry.valid && !entry.hardware.isZero() && (entry.state == ArpNeighborState::Reachable ||
			entry.state == ArpNeighborState::Stale || entry.state == ArpNeighborState::Probe);
	}

	uint64 NetMilliseconds() {
		static stduint previous = 0;
		static uint64 milliseconds = 0, remainder = 0;
		const stduint current = Systime::GetTick();
		const stduint frequency = Systime::GetTickFrequency();
		const stduint delta = current - previous;
		previous = current;
		if (!frequency) return milliseconds;
		milliseconds += uint64(delta / frequency) * NET_MILLISECONDS_PER_SECOND;
		remainder += uint64(delta % frequency) * NET_MILLISECONDS_PER_SECOND;
		milliseconds += remainder / frequency;
		remainder %= frequency;
		return milliseconds;
	}
	// RFC 9293 3.4.1: advance the sequence clock in 4-us units; caller holds NetIPv4Guard.
	uint32 AllocateTcpInitialSequence() {
		const uint64 now_ms = NetMilliseconds();
		net_tcp_next_sequence += uint32((now_ms - net_tcp_sequence_ms) * NetTcpSequenceUnitsPerMillisecond);
		net_tcp_sequence_ms = now_ms;
		return net_tcp_next_sequence++;
	}


	void ExpireArpCache() {
		NetIPv4Guard ipv4_guard;
		if (EnsurePublicIPv4()) net_ipv4.getNeighborCache().Poll(NetMilliseconds());
	}

	bool LookupArpCache(const uni::Network::IPv4Address& protocol, uni::Network::MacAddress& hardware) {
		NetIPv4Guard ipv4_guard;
		return EnsurePublicIPv4() && net_ipv4.getNeighborCache().Lookup(protocol, hardware, NetMilliseconds());
	}

	void LearnArpCache(const uni::Network::IPv4Address& protocol, const uni::Network::MacAddress& hardware) {
		NetIPv4Guard ipv4_guard;
		if (protocol == net_config.ipv4_address ||
			!IsSameIPv4Subnet(net_config.ipv4_address, protocol, net_config.ipv4_netmask)) return;
		if (EnsurePublicIPv4()) net_ipv4.getNeighborCache().Learn(protocol, hardware, NetMilliseconds());
	}

	void InvalidateArpCache(const uni::Network::IPv4Address& protocol) {
		NetIPv4Guard ipv4_guard;
		if (EnsurePublicIPv4()) net_ipv4.getNeighborCache().Invalidate(protocol);
	}

	bool RegisterUdpPortHandler(uint16 port, NetUdpPortHandler handler) {
		if (!port || !handler) return false;
		for0(i, net_udp_port_count) {
			if (net_udp_ports[i].port == port) {
				net_udp_ports[i].handler = handler;
				return true;
			}
		}
		if (net_udp_port_count >= NetUdpPortCapacity) return false;
		net_udp_ports[net_udp_port_count++] = { port, handler };
		return true;
	}

	bool UnregisterUdpPortHandler(uint16 port, NetUdpPortHandler handler) {
		for0(i, net_udp_port_count) {
			if (net_udp_ports[i].port != port) continue;
			if (handler && net_udp_ports[i].handler != handler) return false;
			net_udp_ports[i] = net_udp_ports[net_udp_port_count - 1];
			net_udp_ports[net_udp_port_count - 1] = {};
			--net_udp_port_count;
			return true;
		}
		return false;
	}

	NetUdpPortHandler FindUdpPortHandler(uint16 port) {
		for0(i, net_udp_port_count) {
			if (net_udp_ports[i].port == port) return net_udp_ports[i].handler;
		}
		return nullptr;
	}

	bool IPv4BindAddressMatches(const uni::Network::IPv4Address& bound,
		const uni::Network::IPv4Address& local) {
		return bound.isZero() || bound == local;
	}

	bool IPv4BindAddressOverlaps(const uni::Network::IPv4Address& lhs,
		const uni::Network::IPv4Address& rhs) {
		return lhs.isZero() || rhs.isZero() || lhs == rhs;
	}

	NetTcpListener* FindTcpListener(const uni::Network::IPv4Address& local_address, uint16 port) {
		if (!port) return nullptr;
		for0(i, NetTcpListenCapacity) {
			if (net_tcp_listeners[i].port != port) continue;
			if (!IPv4BindAddressMatches(net_tcp_listeners[i].local_address, local_address)) continue;
			return &net_tcp_listeners[i];
		}
		return nullptr;
	}

	NetTcpListener* FindTcpListener(uint16 port) {
		if (!port) return nullptr;
		for0(i, NetTcpListenCapacity) {
			if (net_tcp_listeners[i].port == port) return &net_tcp_listeners[i];
		}
		return nullptr;
	}

	bool EnsureTcpListenerObject(NetTcpListener& listener, stduint backlog) {
		if (!listener.tcp) {
			auto* storage = mempool.allocate(sizeof(uni::Network::TCPObject), 4);
			if (!storage) return false;
			listener.tcp = new (storage) uni::Network::TCPObject();
		}
		listener.tcp->Reset();
		listener.tcp->setAcceptQueue(listener.pending, NetTcpAcceptQueueDepth);
		return listener.tcp->Listen(backlog) == 0;
	}

	stduint TcpListenerBacklogLimit(const NetTcpListener& listener) {
		if (!listener.backlog) return 1;
		return listener.backlog < NetTcpAcceptQueueDepth ? listener.backlog : NetTcpAcceptQueueDepth;
	}

	bool IsTcpAcceptBacklogFull(const NetTcpListener& listener) {
		if (!listener.tcp) return false;
		return listener.tcp->getPendingAcceptCount() >= TcpListenerBacklogLimit(listener);
	}

	NetTcpConnection* FindTcpConnection(const uni::Network::IPv4Address& local_ip, uint16 local_port,
		const uni::Network::IPv4Address& remote_ip, uint16 remote_port) {
		for0(i, NetTcpConnectionCapacity) {
			auto& connection = net_tcp_connections[i];
			if (!connection.valid || !connection.tcp) continue;
			const auto& context = connection.tcp->getControl().context;
			if (context.local.port != local_port || context.remote.port != remote_port) continue;
			if (!(context.local.address == local_ip) || !(context.remote.address == remote_ip)) continue;
			return &connection;
		}
		return nullptr;
	}

	bool EnsureTcpObject(NetTcpConnection& connection) {
		if (!connection.tcp) {
			auto* storage = mempool.allocate(sizeof(uni::Network::TCPObject), 4);
			if (!storage) return false;
			connection.tcp = new (storage) uni::Network::TCPObject();
		}
		connection.tcp->Reset();
		if (!connection.tcp->InitializeReceive(mempool) || !connection.tcp->InitializeTransmit(mempool)) return false;
		connection.tcp->setWindow(TcpReceiveWindow(connection));
		return true;
	}

	NetTcpConnection* AllocateTcpConnection(const uni::Network::IPv4Address& local_ip, uint16 local_port,
		const uni::Network::IPv4Address& remote_ip, uint16 remote_port) {
		for0(i, NetTcpConnectionCapacity) {
			auto& connection = net_tcp_connections[i];
			if (connection.valid) continue;
			auto* tcp = connection.tcp;

			connection = {};
			connection.tcp = tcp;

			if (!EnsureTcpObject(connection)) return nullptr;
			connection.tcp->Bind({ uni::Network::NetworkAddressIPv4(local_ip), local_port });
			connection.tcp->Connect({ uni::Network::NetworkAddressIPv4(remote_ip), remote_port });
			connection.rx_waiter_count = 0;
			connection.connect_started_tick = 0;
			connection.last_syn_tick = 0;
			connection.syn_retry_count = 0;
			connection.last_synack_tick = 0;
			connection.synack_retry_count = 0;
			connection.last_fin_tick = 0;
			connection.fin_retry_count = 0;
			connection.rto_ticks = NetTcpInitialRtoTicks;
			connection.srtt_ticks_x8 = 0;
			connection.rttvar_ticks_x4 = 0;
			connection.last_rx_tick = tick;
			connection.last_tx_tick = tick;
			connection.last_keepalive_tick = 0;
			connection.keepalive_probe_count = 0;
			connection.keepalive_idle_ticks = NetTcpKeepAliveDefaultTicks;
			connection.keepalive_interval_ticks = NetTcpKeepAliveRetryDefaultTicks;
			connection.keepalive_probe_limit = NetTcpKeepAliveRetryDefaultLimit;
			connection.time_wait_tick = 0;
			connection.close_phase_tick = 0;
			connection.close_phase = NetTcpClosePhase::None;
			connection.local_mss = NetTcpLocalMss();
			connection.peer_mss = 0;
			connection.peer_window = NetTcpWindowSize;
			connection.active_open = false;
			connection.local_fin_acknowledged = false;
			connection.tx_shutdown = false;
			connection.tx_fin_pending = false;
			connection.peer_fin_received = false;
			connection.orphaned = false;
			connection.keepalive_enabled = false;
			connection.keepalive_timeout = false;
			connection.rtt_initialized = false;
			connection.valid = true;
			return &connection;
		}
		return nullptr;
	}

	bool IsTcpLocalPortAvailable(const uni::Network::IPv4Address& local_address, uint16 port) {
		if (!port) return false;
		for0(i, NetTcpListenCapacity) {
			const auto& listener = net_tcp_listeners[i];
			if (!listener.port || listener.port != port) continue;
			if (IPv4BindAddressOverlaps(listener.local_address, local_address)) return false;
		}
		for0(i, NetTcpConnectionCapacity) {
			if (!net_tcp_connections[i].valid || !net_tcp_connections[i].tcp) continue;
			const auto& local = net_tcp_connections[i].tcp->getControl().context.local;
			if (local.port == port && IPv4BindAddressOverlaps(local.address, local_address)) return false;
		}
		return true;
	}

	bool IsTcpLocalPortAvailable(uint16 port) {
		uni::Network::IPv4Address any{};
		return IsTcpLocalPortAvailable(any, port);
	}

	bool AllocateTcpEphemeralPort(const uni::Network::IPv4Address& local_address, uint16& port) {
		if (port) return IsTcpLocalPortAvailable(local_address, port);
		for (uint32 candidate = NetUdpEphemeralPortBegin; candidate <= NetUdpEphemeralPortEnd; candidate++) {
			const uint16 trial = uint16(candidate);
			if (!IsTcpLocalPortAvailable(local_address, trial)) continue;
			port = trial;
			return true;
		}
		return false;
	}

	bool AllocateTcpEphemeralPort(uint16& port) {
		uni::Network::IPv4Address any{};
		return AllocateTcpEphemeralPort(any, port);
	}

	void WakeTcpAcceptWaiters(NetTcpListener& listener) {
		ThreadBlock* wake_list[NetTcpAcceptWaiterCapacity]{};
		stduint wake_count = 0;
		bool old_if = net_socket_wait_lock.Acquire();
		for0(i, listener.accept_waiter_count) {
			if (listener.accept_waiters[i]) {
				wake_list[wake_count++] = listener.accept_waiters[i];
				listener.accept_waiters[i] = nullptr;
			}
		}
		listener.accept_waiter_count = 0;
		net_socket_wait_lock.Release(old_if);
		for0(i, wake_count) wake_list[i]->Unblock(ThreadBlock::BlockReason::BR_RecvSock);
	}

	bool IsTcpConnectReady(const NetTcpConnection& connection) {
		return connection.tcp &&
			connection.tcp->getControl().state == uni::Network::TCPConnectionState::Established;
	}

	bool AddTcpAcceptWaiter(NetTcpListener& listener, ThreadBlock* th) {
		if (!th) return false;
		bool old_if = net_socket_wait_lock.Acquire();
		for0(i, listener.accept_waiter_count) if (listener.accept_waiters[i] == th) {
			net_socket_wait_lock.Release(old_if);
			return true;
		}
		if (listener.accept_waiter_count >= NetTcpAcceptWaiterCapacity) {
			net_socket_wait_lock.Release(old_if);
			return false;
		}
		listener.accept_waiters[listener.accept_waiter_count++] = th;
		net_socket_wait_lock.Release(old_if);
		return true;
	}

	bool EnqueueTcpAccept(NetTcpListener& listener, const NetTcpConnection& connection) {
		if (!connection.tcp || !listener.tcp) return false;
		if (IsTcpAcceptBacklogFull(listener)) return false;
		if (!listener.tcp->EnqueueAccept(connection.tcp->getControl().context)) return false;
		WakeTcpAcceptWaiters(listener);
		return true;
	}

	bool DequeueTcpAccept(NetTcpListener& listener, uni::Network::TCPConnectionContext& context) {
		return listener.tcp && listener.tcp->Accept(context);
	}

	void WakeTcpRxReaders(NetTcpConnection& connection);
	void ReleaseTcpConnectionsByLocalPort(const uni::Network::IPv4Address& local_address, uint16 port);

	void ReleaseTcpConnectionsByLocalPort(uint16 port) {
		uni::Network::IPv4Address any{};
		ReleaseTcpConnectionsByLocalPort(any, port);
	}

	void ReleaseTcpConnectionsByLocalPort(const uni::Network::IPv4Address& local_address, uint16 port) {
		NetIPv4Guard ipv4_guard;
		for0(i, NetTcpConnectionCapacity) {
			if (!net_tcp_connections[i].valid || !net_tcp_connections[i].tcp) continue;
			const auto& local = net_tcp_connections[i].tcp->getControl().context.local;
			if (local.port == port && IPv4BindAddressMatches(local_address, local.address)) {
				WakeTcpRxReaders(net_tcp_connections[i]);
				auto* tcp = net_tcp_connections[i].tcp;

				CancelTcpIPv4Packets(net_tcp_connections[i]);
				net_tcp_connections[i] = {};
				net_tcp_connections[i].tcp = tcp;
				net_tcp_connections[i].tcp->Reset();

			}
		}
	}

	bool ReleaseTcpConnection(const uni::Network::TCPConnectionContext& context) {
		NetIPv4Guard ipv4_guard;
		auto* connection = FindTcpConnection(context.local.address, context.local.port,
			context.remote.address, context.remote.port);
		if (!connection) return false;
		WakeTcpRxReaders(*connection);
		auto* tcp = connection->tcp;

		CancelTcpIPv4Packets(*connection);
		// A reused tuple must start beyond data and FIN sequence space consumed by its previous incarnation.
		const uint32 next_sequence = tcp->getControl().local_next_sequence + 1;
		if (uni::Network::TCPSequenceAfter(next_sequence, net_tcp_next_sequence))
			net_tcp_next_sequence = next_sequence;
		*connection = {};
		connection->tcp = tcp;
		connection->tcp->Reset();

		return true;
	}




	void WakeTcpRxReaders(NetTcpConnection& connection) {
		ThreadBlock* wake_list[NetTcpRxWaiterCapacity]{};
		stduint wake_count = 0;
		bool old_if = net_socket_wait_lock.Acquire();
		for0(i, connection.rx_waiter_count) {
			if (connection.rx_waiters[i]) {
				wake_list[wake_count++] = connection.rx_waiters[i];
				connection.rx_waiters[i] = nullptr;
			}
		}
		connection.rx_waiter_count = 0;
		net_socket_wait_lock.Release(old_if);
		for0(i, wake_count) wake_list[i]->Unblock(ThreadBlock::BlockReason::BR_RecvSock);
	}

	bool AddTcpRxReader(NetTcpConnection& connection, ThreadBlock* th) {
		if (!th) return false;
		bool old_if = net_socket_wait_lock.Acquire();
		for0(i, connection.rx_waiter_count) if (connection.rx_waiters[i] == th) {
			net_socket_wait_lock.Release(old_if);
			return true;
		}
		if (connection.rx_waiter_count >= NetTcpRxWaiterCapacity) {
			net_socket_wait_lock.Release(old_if);
			return false;
		}
		connection.rx_waiters[connection.rx_waiter_count++] = th;
		net_socket_wait_lock.Release(old_if);
		return true;
	}

	bool IsTcpPeerFinClosed(const NetTcpConnection& connection) {
		if (!connection.tcp) return true;
		if (connection.close_phase == NetTcpClosePhase::Closing ||
			connection.close_phase == NetTcpClosePhase::TimeWait ||
			connection.close_phase == NetTcpClosePhase::Closed) return true;
		if (connection.peer_fin_received) return true;
		return connection.tcp->getControl().state == uni::Network::TCPConnectionState::CloseWait;
	}

	uint16 TcpCloseReasonCode(const NetTcpConnection& connection) {
		if (connection.reset_received || connection.close_phase == NetTcpClosePhase::Reset) return 5;
		if (connection.keepalive_timeout) return 8;
		if (connection.tx_fin_pending) return 9;
		if (connection.tcp->getTransmitCount()) {
			const auto& pending = (*connection.tcp->getTransmitRecord(connection.tcp->getTransmitHead()));
			if (pending.valid && pending.length && pending.retry_count >= NetTcpTxRetryLimit) return 6;
		}
		if (connection.connect_error) return 7;
		if (connection.close_phase == NetTcpClosePhase::TimeWait) return 4;
		if (connection.local_fin_acknowledged) return 3;
		if (connection.peer_fin_received) return 1;
		if (connection.close_phase == NetTcpClosePhase::FinWait1 ||
			connection.close_phase == NetTcpClosePhase::FinWait2 ||
			connection.close_phase == NetTcpClosePhase::Closing) return 2;
		if (connection.tcp &&
			connection.tcp->getControl().state == uni::Network::TCPConnectionState::CloseWait) return 1;
		if (connection.tx_shutdown || (connection.tcp &&
			connection.tcp->getControl().state == uni::Network::TCPConnectionState::LastAck)) return 2;
		return 0;
	}

	stduint TcpCloseRemainingTicks(const NetTcpConnection& connection) {
		if (!connection.tcp) return 0;
		if (connection.close_phase == NetTcpClosePhase::Closed) return 0;
		if (connection.close_phase == NetTcpClosePhase::TimeWait) {
			const stduint age = tick - connection.time_wait_tick;
			return age >= NetTcpTimeWaitTicks ? 0 : NetTcpTimeWaitTicks - age;
		}
		if (connection.close_phase == NetTcpClosePhase::FinWait2) {
			const stduint age = tick - connection.close_phase_tick;
			return age >= NetTcpFinWait2Ticks ? 0 : NetTcpFinWait2Ticks - age;
		}
		const auto state = connection.tcp->getControl().state;
		if (connection.close_phase != NetTcpClosePhase::FinWait1 &&
			connection.close_phase != NetTcpClosePhase::Closing &&
			state != uni::Network::TCPConnectionState::LastAck) return 0;
		if (connection.fin_retry_count > NetTcpControlRetryLimit) return 0;
		const stduint elapsed = connection.last_fin_tick ? tick - connection.last_fin_tick : 0;
		const stduint retry_index = connection.fin_retry_count ? connection.fin_retry_count - 1 : 0;
		const stduint interval = TcpBackoffRto(connection, retry_index);
		stduint remaining = elapsed >= interval ? 0 : interval - elapsed;
		for (stduint retry = connection.fin_retry_count;
			retry < NetTcpControlRetryLimit; retry++) {
			remaining += TcpBackoffRto(connection, retry);
		}
		return remaining;
	}

	bool TcpSequenceBefore(uint32 lhs, uint32 rhs) {
		return uni::Network::TCPSequenceBefore(lhs, rhs);
	}

	bool TcpSequenceAfter(uint32 lhs, uint32 rhs) {
		return uni::Network::TCPSequenceAfter(lhs, rhs);
	}

	bool TcpSequenceInWindow(uint32 sequence, uint32 first, uint16 window) {
		return uni::Network::TCPSequenceInWindow(sequence, first, window);
	}

	bool IsTcpSegmentSequenceAcceptable(const NetTcpConnection& connection,
		const uni::Network::TCPSegmentView& tcp) {
		return connection.tcp && uni::Network::TCPSequenceAcceptable(
			connection.tcp->getControl().remote_next_sequence, TcpReceiveWindow(connection), tcp);
	}

	bool ConsumePendingTcpFin(NetTcpConnection& connection) {
		if (!connection.tcp || !connection.tcp->isReceiveClosed() || connection.peer_fin_received) return false;
		MarkTcpPeerFinReceived(connection);
		if (connection.active_open && connection.close_phase != NetTcpClosePhase::None)
			MarkTcpActiveFinReceived(connection);
		return true;
	}

	bool ConsumeOrQueueTcpFin(NetTcpConnection& connection,
		const uni::Network::TCPSegmentView& tcp) {
		if (!connection.tcp) return false;
		(void)connection.tcp->ConsumeReceiveFin(tcp);
		return ConsumePendingTcpFin(connection);
	}

	bool IsTcpReceiveReady(const NetTcpConnection& connection) {
		if ((connection.tcp ? connection.tcp->getReceiveSize() : 0)) return true;
		if (!connection.tcp) return false;
		if (connection.reset_received) return true;
		if (connection.keepalive_timeout) return true;
		return IsTcpPeerFinClosed(connection);
	}

	uint16 TcpReceiveWindow(const NetTcpConnection& connection) {
		if (!connection.tcp) return 0;
		const uint16 available = connection.tcp->getReceiveWindow();
		return available < NetTcpWindowSize ? available : NetTcpWindowSize;
	}


	void ClearTcpReceiveBuffers(NetTcpConnection& connection) {
		if (connection.tcp) connection.tcp->ShutdownReceive();
		WakeTcpRxReaders(connection);
	}




	bool ConsumeTcpPayload(NetTcpConnection& connection, const uni::Network::TCPSegmentView& tcp) {
		if (!connection.tcp) return false;
		const bool accepted = connection.tcp->ConsumePayload(tcp);
		(void)ConsumePendingTcpFin(connection);
		if (connection.tcp->getReceiveSize() || connection.peer_fin_received) WakeTcpRxReaders(connection);
		return accepted;
	}

	void NotifyTcpReceiveWindow(NetTcpConnection& connection, uint16 previous_window, uint32 previous_sequence) {
		if (!connection.tcp || !connection.tcp->DrainReceive()) return;
		(void)ConsumePendingTcpFin(connection);
		if (!connection.tcp) return;
		const uint16 current_window = TcpReceiveWindow(connection);
		auto& control = connection.tcp->getControl();
		const bool advanced = previous_sequence != control.remote_next_sequence;
		if (!advanced && previous_window && current_window <= previous_window) return;
		if (!advanced && !current_window) return;
		if (control.state != uni::Network::TCPConnectionState::Established &&
			control.state != uni::Network::TCPConnectionState::CloseWait) return;
		(void)SendTcpControl(connection, uni::Network::TCPFlagACK,
			control.local_next_sequence, control.remote_next_sequence);
	}

	stdsint DequeueTcpRx(NetTcpConnection& connection, void* payload, stduint capacity) {
		if (!connection.tcp) return -1;
		const uint16 previous_window = TcpReceiveWindow(connection);
		const uint32 previous_sequence = connection.tcp->getControl().remote_next_sequence;
		uni::Network::TransportMutablePayloadContext output{};
		output.payload = payload;
		output.capacity = capacity;
		const stdsint received = connection.tcp->Receive(output);
		(void)ConsumePendingTcpFin(connection);
		if (received > 0) NotifyTcpReceiveWindow(connection, previous_window, previous_sequence);
		// The syscall layer historically uses zero for a nonblocking empty stream.
		return received == stdsint(uni::Network::TransportError::WouldBlock) ? 0 : received;
	}

	NetUdpInbox* FindUdpInbox(uint16 port) {
		for0(i, net_udp_inbox_count) {
			if (net_udp_inboxes[i].port == port) return &net_udp_inboxes[i];
		}
		return nullptr;
	}

	NetUdpInbox* FindUdpInbox(uint16 port, stduint inbox_id) {
		for0(i, net_udp_inbox_count) {
			if (net_udp_inboxes[i].port == port && net_udp_inboxes[i].id == inbox_id) {
				return &net_udp_inboxes[i];
			}
		}
		return nullptr;
	}

	bool IsUdpPortAvailable(const uni::Network::IPv4Address& local_address, uint16 port) {
		if (!port || FindUdpPortHandler(port)) return false;
		for0(i, net_udp_inbox_count) {
			const auto& inbox = net_udp_inboxes[i];
			if (inbox.port == port && IPv4BindAddressOverlaps(inbox.local_address, local_address)) return false;
		}
		return true;
	}

	bool IsUdpPortAvailable(uint16 port) {
		uni::Network::IPv4Address any{};
		return IsUdpPortAvailable(any, port);
	}

	// The caller supplies allocated storage and holds net_socket_wait_lock while publishing.
	NetUdpInbox* AllocateUdpInbox(const uni::Network::IPv4Address& local_address,
		uint16 port, bool reuse_address, uni::Network::UDPDatagramContext* entries, uint8* payloads) {
		if (!port || net_udp_inbox_count >= NetUdpInboxPortCapacity) return nullptr;
		auto* inbox = &net_udp_inboxes[net_udp_inbox_count++];
		inbox->read_waiter_count = 0;
		inbox->id = net_udp_inbox_next_id++;
		if (!net_udp_inbox_next_id) net_udp_inbox_next_id = 1;
		inbox->local_address = local_address;
		inbox->port = port;
		inbox->reuse_address = reuse_address;
		inbox->entries = entries;
		inbox->payloads = payloads;
		inbox->queue.setBuffer(entries, NetUdpInboxDepth, payloads,
			NetUdpInboxPayloadSize * NetUdpInboxDepth);
		return inbox;
	}

	void WakeUdpInboxReaders(uint16 port) {
		for (stduint index = 0; index < NetUdpInboxPortCapacity; ++index) {
			ThreadBlock* wake_list[NetUdpInboxWaiterCapacity]{};
			stduint wake_count = 0;
			bool old_if = net_socket_wait_lock.Acquire();
			if (index >= net_udp_inbox_count) { net_socket_wait_lock.Release(old_if); break; }
			auto& inbox = net_udp_inboxes[index];
			if (inbox.port == port) {
				for0(i, inbox.read_waiter_count)
					if (inbox.read_waiters[i]) wake_list[wake_count++] = inbox.read_waiters[i];
				inbox.read_waiter_count = 0;
			}
			net_socket_wait_lock.Release(old_if);
			for0(i, wake_count) wake_list[i]->Unblock(ThreadBlock::BlockReason::BR_RecvSock);
		}
	}

	bool AddUdpInboxReader(uint16 port, stduint inbox_id, ThreadBlock* th) {
		if (!th) return false;
		bool old_if = net_socket_wait_lock.Acquire();
		auto* found = FindUdpInbox(port, inbox_id);
		if (!found) { net_socket_wait_lock.Release(old_if); return false; }
		auto& inbox = *found;
		for0(i, inbox.read_waiter_count) if (inbox.read_waiters[i] == th) {
			net_socket_wait_lock.Release(old_if);
			return true;
		}
		if (inbox.read_waiter_count >= NetUdpInboxWaiterCapacity) {
			net_socket_wait_lock.Release(old_if);
			return false;
		}
		inbox.read_waiters[inbox.read_waiter_count++] = th;
		net_socket_wait_lock.Release(old_if);
		return true;
	}

	template <stduint Capacity>
	void RemoveSocketWaiter(ThreadBlock* (&waiters)[Capacity], stduint& count, ThreadBlock* th) {
		stduint out = 0;
		for0(i, count) {
			if (waiters[i] && waiters[i] != th) waiters[out++] = waiters[i];
		}
		for (stduint i = out; i < count; i++) waiters[i] = nullptr;
		count = out;
	}

	bool SocketInterrupted(ThreadBlock* th) {
		return th && (_sigset_raw(&th->pending_signals) & ~_sigset_raw(&th->blocked_signals));
	}

	bool RecordUdpError(const uni::Network::IPv4Address& remote_ip,
		uint16 local_port, uint16 remote_port, int error) {
		if (!local_port || !remote_port || remote_ip.isZero()) return false;
		bool old_if = net_socket_wait_lock.Acquire();
		if (!FindUdpInbox(local_port)) { net_socket_wait_lock.Release(old_if); return false; }
		for0(i, NetUdpErrorCapacity) {
			auto& entry = net_udp_errors[i];
			if (!entry.valid) continue;
			if (entry.local_port == local_port && entry.remote_port == remote_port &&
				entry.remote_ip == remote_ip) {
				entry.error = error;
				net_socket_wait_lock.Release(old_if);
				return true;
			}
		}
		auto& entry = net_udp_errors[net_udp_error_next];
		entry.remote_ip = remote_ip;
		entry.local_port = local_port;
		entry.remote_port = remote_port;
		entry.error = error;
		entry.valid = true;
		net_udp_error_next = (net_udp_error_next + 1) % NetUdpErrorCapacity;
		net_socket_wait_lock.Release(old_if);
		return true;
	}

	void RecordTcpConnectError(const uni::Network::TCPConnectionContext& context, int error) {
		if (!context.local.port || !context.remote.port || !error) return;
		for0(i, uni::Network::IPv4AddressLength) {
			net_stats.tcp_connect_last_local_address[i] = context.local.address.octet[i];
			net_stats.tcp_connect_last_remote_address[i] = context.remote.address.octet[i];
		}
		net_stats.tcp_connect_last_local_port = context.local.port;
		net_stats.tcp_connect_last_remote_port = context.remote.port;
		net_stats.tcp_connect_last_error = uint16(error);
		net_tcp_connect_last_tick = tick;
		for0(i, NetTcpConnectErrorCapacity) {
			auto& entry = net_tcp_connect_errors[i];
			if (!entry.valid) continue;
			if (entry.local_port == context.local.port && entry.remote_port == context.remote.port &&
				entry.local_ip == context.local.address && entry.remote_ip == context.remote.address) {
				entry.error = error;
				return;
			}
		}
		auto& entry = net_tcp_connect_errors[net_tcp_connect_error_next];
		entry.local_ip = context.local.address;
		entry.remote_ip = context.remote.address;
		entry.local_port = context.local.port;
		entry.remote_port = context.remote.port;
		entry.error = error;
		entry.valid = true;
		net_tcp_connect_error_next = (net_tcp_connect_error_next + 1) % NetTcpConnectErrorCapacity;
	}

	void ClearTcpConnectError(const uni::Network::TCPConnectionContext& context) {
		for0(i, NetTcpConnectErrorCapacity) {
			auto& entry = net_tcp_connect_errors[i];
			if (!entry.valid) continue;
			if (entry.local_port == context.local.port && entry.remote_port == context.remote.port &&
				entry.local_ip == context.local.address && entry.remote_ip == context.remote.address) {
				entry = {};
			}
		}
		bool same_last = net_stats.tcp_connect_last_error &&
			net_stats.tcp_connect_last_local_port == context.local.port &&
			net_stats.tcp_connect_last_remote_port == context.remote.port;
		for0(i, uni::Network::IPv4AddressLength) {
			same_last = same_last &&
				net_stats.tcp_connect_last_local_address[i] == context.local.address.octet[i] &&
				net_stats.tcp_connect_last_remote_address[i] == context.remote.address.octet[i];
		}
		if (same_last) {
			for0(i, uni::Network::IPv4AddressLength) {
				net_stats.tcp_connect_last_local_address[i] = 0;
				net_stats.tcp_connect_last_remote_address[i] = 0;
			}
			net_stats.tcp_connect_last_local_port = 0;
			net_stats.tcp_connect_last_remote_port = 0;
			net_stats.tcp_connect_last_error = 0;
			net_tcp_connect_last_tick = 0;
		}
	}

	void NoteTcpConnectFailure(int error) {
		net_stats.tcp_connect_failed++;
		switch (error) {
		case NetErrConnectionRefused:
			net_stats.tcp_connect_refused++;
			break;
		case NetErrHostUnreachable:
			net_stats.tcp_connect_host_unreach++;
			break;
		case NetErrNetworkUnreachable:
			net_stats.tcp_connect_net_unreach++;
			break;
		case NetErrNoBuffer:
			net_stats.tcp_connect_no_buffer++;
			break;
		case NetErrAddressInUse:
			net_stats.tcp_connect_addr_in_use++;
			break;
		default:
			break;
		}
	}

	int ConsumeTcpConnectError(const uni::Network::TCPConnectionContext& context) {
		for0(i, NetTcpConnectErrorCapacity) {
			auto& entry = net_tcp_connect_errors[i];
			if (!entry.valid) continue;
			if (entry.local_port != context.local.port || entry.remote_port != context.remote.port) continue;
			if (!(entry.local_ip == context.local.address) || !(entry.remote_ip == context.remote.address)) continue;
			const int error = entry.error;
			entry = {};
			return error;
		}
		return 0;
	}

	bool HandleUdpInboxDatagram(uni::Network::LinkDevice& dev, const NetUdpPacket& packet);

	bool ReleaseUdpInbox(uint16 port, stduint inbox_id) {
		ThreadBlock* wake_list[NetUdpInboxWaiterCapacity]{};
		stduint wake_count = 0;
		uni::Network::UDPDatagramContext* entries = nullptr;
		uint8* payloads = nullptr;
		bool old_if = net_socket_wait_lock.Acquire();
		for0(i, net_udp_inbox_count) {
			auto& inbox = net_udp_inboxes[i];
			if (inbox.port != port || inbox.id != inbox_id) continue;
			entries = inbox.entries;
			payloads = inbox.payloads;
			for0(j, inbox.read_waiter_count)
				if (inbox.read_waiters[j]) wake_list[wake_count++] = inbox.read_waiters[j];
			// Queue storage is external: moving the last inbox does not invalidate its data.
			if (i + 1 != net_udp_inbox_count) inbox = net_udp_inboxes[net_udp_inbox_count - 1];
			auto& last = net_udp_inboxes[--net_udp_inbox_count];
			last.queue.setBuffer(nullptr, 0, nullptr, 0);
			last.entries = nullptr;
			last.payloads = nullptr;
			last.id = 0;
			last.port = 0;
			last.read_waiter_count = 0;
			if (!FindUdpInbox(port)) (void)UnregisterUdpPortHandler(port, HandleUdpInboxDatagram);
			break;
		}
		net_socket_wait_lock.Release(old_if);
		if (!entries) return false;
		mempool.deallocate(entries);
		mempool.deallocate(payloads);
		for0(i, wake_count) wake_list[i]->Unblock(ThreadBlock::BlockReason::BR_RecvSock);
		return true;
	}

	const char* EthernetTypeName(uint16 type) {
		switch (uni::Network::EthernetType(type)) {
		case uni::Network::EthernetType::ARP:
			return "arp";
		case uni::Network::EthernetType::IPv4:
			return "ipv4";
		case uni::Network::EthernetType::IPv6:
			return "ipv6";
		case uni::Network::EthernetType::Experiment:
			return "test";
		default:
			return "drop";
		}
	}

	void LogEthernetFrame(uni::Network::LinkDevice& dev, const uni::Network::EthernetFrameView& frame) {
		ploginfo("[Net] rx dev=%s dst=%[8H]:%[8H]:%[8H]:%[8H]:%[8H]:%[8H] src=%[8H]:%[8H]:%[8H]:%[8H]:%[8H]:%[8H] type=%[16H] %s payload=%u",
			dev.getName() ? dev.getName() : "(unnamed)",
			(stduint)frame.destination.octet[0], (stduint)frame.destination.octet[1],
			(stduint)frame.destination.octet[2], (stduint)frame.destination.octet[3],
			(stduint)frame.destination.octet[4], (stduint)frame.destination.octet[5],
			(stduint)frame.source.octet[0], (stduint)frame.source.octet[1],
			(stduint)frame.source.octet[2], (stduint)frame.source.octet[3],
			(stduint)frame.source.octet[4], (stduint)frame.source.octet[5],
			(stduint)frame.type, EthernetTypeName(frame.type), (unsigned)frame.payload_length);
	}

	void LogIPv4Address(const char* prefix, const uni::Network::IPv4Address& address) {
		ploginfo("%s%u.%u.%u.%u", prefix,
			(unsigned)address.octet[0], (unsigned)address.octet[1],
			(unsigned)address.octet[2], (unsigned)address.octet[3]);
	}


	stdsint SubmitPreparedIPv4(const uni::Network::LinkFrameView& frame);

	stdsint SendLinkFrameOrLoopback(uni::Network::LinkDevice& dev,
		const uni::Network::LinkFrameView& frame, const uni::Network::IPv4Address& destination) {
		(void)dev;
		(void)destination;
		return SubmitPreparedIPv4(frame);
	}

	enum class NetIPv4RequestKind : uint8 { Control, Syn, SynAck, Fin, KeepAlive, Data };
	struct NetIPv4Request {
		stduint id;
		NetTcpConnection* connection;
		NetTcpTxPending* pending;
		NetIPv4RequestKind kind;
	};
	NetIPv4Request* net_ipv4_requests = nullptr;

	void ClearIPv4Request(NetIPv4Request& request) {
		if (request.connection) {
			auto& connection = *request.connection;
			if (connection.syn_request_id == request.id) connection.syn_request_id = 0;
			if (connection.synack_request_id == request.id) connection.synack_request_id = 0;
			if (connection.fin_request_id == request.id) connection.fin_request_id = 0;
			if (connection.keepalive_request_id == request.id) connection.keepalive_request_id = 0;
			if (request.pending && request.pending->request_id == request.id) request.pending->request_id = 0;
		}
		request = {};
	}

	void CancelTcpIPv4Packets(NetTcpConnection& connection) {
		NetIPv4Guard ipv4_guard;
		if (!net_ipv4_requests) return;
		for0(i, NET_IPV4_PENDING_CAPACITY) {
			auto& request = net_ipv4_requests[i];
			if (!request.id || request.connection != &connection) continue;
			const stduint id = request.id;
			ClearIPv4Request(request);
			net_ipv4.CancelPacket(id);
		}
	}

	class NetIPv4Interface : public uni::Network::NetworkInterface {
	public:
		uni::Network::NetworkAddress getAddress() const override {
			return uni::Network::NetworkAddressIPv4(net_config.ipv4_address);
		}
		stduint getPayloadMtu() const override {
			auto* dev = FindDefaultLinkDevice();
			return dev && dev->getMtu() > uni::Network::IPv4MinHeaderLength ?
				dev->getMtu() - uni::Network::IPv4MinHeaderLength : 0;
		}
		stdsint SendPacket(const uni::Network::NetworkPacketContext& input) override {
			NetIPv4Guard ipv4_guard;
			if (!EnsurePublicIPv4()) return stdsint(uni::Network::NetworkError::NotReady);
			auto packet = input;
			NetIPv4Request* request = nullptr;
			stduint* request_id = nullptr;
			if (packet.protocol == uint8(uni::Network::IPv4Protocol::TCP)) {
				if (!packet.payload || packet.payload_length < uni::Network::TCPMinHeaderLength)
					return stdsint(uni::Network::NetworkError::InvalidArgument);
				const auto* header = (const uni::Network::TCPHeader*)packet.payload;
				uni::Network::IPv4Address source{}, destination{};
				uni::Network::NetworkReadIPv4Address(packet.source, source);
				uni::Network::NetworkReadIPv4Address(packet.destination, destination);
				auto* connection = FindTcpConnection(source, uni::Network::EthernetRead16(header->source_port),
					destination, uni::Network::EthernetRead16(header->destination_port));
				if (connection) {
					if (!net_ipv4_requests) {
						net_ipv4_requests = (NetIPv4Request*)mempool.allocate(
							NET_IPV4_PENDING_CAPACITY * sizeof(NetIPv4Request), NETWORK_IPV4_BUFFER_ALIGNMENT_SHIFT);
						if (!net_ipv4_requests) return 0;
						for0(i, NET_IPV4_PENDING_CAPACITY) net_ipv4_requests[i] = {};
					}
					for0(i, NET_IPV4_PENDING_CAPACITY) if (!net_ipv4_requests[i].id) { request = &net_ipv4_requests[i]; break; }
					if (!request) return 0;
					request->connection = connection;
					request->kind = NetIPv4RequestKind::Control;
					const uint32 sequence = uni::Network::TCPRead32(header->sequence);
					if (header->flags & uni::Network::TCPFlagSYN) {
						const bool ack = (header->flags & uni::Network::TCPFlagACK) != 0;
						request->kind = ack ? NetIPv4RequestKind::SynAck : NetIPv4RequestKind::Syn;
						request_id = ack ? &connection->synack_request_id : &connection->syn_request_id;
					} else if (header->flags & uni::Network::TCPFlagFIN) {
						request->kind = NetIPv4RequestKind::Fin;
						request_id = &connection->fin_request_id;
					} else if (packet.payload_length > stduint(header->data_offset_reserved >> 4) * 4) {
						for0(i, NetTcpTxPendingCapacity) {
							auto& pending = (*connection->tcp->getTransmitRecord(i));
							if (!pending.valid || pending.sequence != sequence) continue;
							request->kind = NetIPv4RequestKind::Data;
							pending.submitted_length = packet.payload_length - stduint(header->data_offset_reserved >> 4) * 4;
							request->pending = &pending;
							request_id = &pending.request_id;
							break;
						}
					} else if (connection->keepalive_enabled && connection->tcp &&
						sequence == connection->tcp->getControl().local_next_sequence - 1) {
						request->kind = NetIPv4RequestKind::KeepAlive;
						request_id = &connection->keepalive_request_id;
					}
					if (request_id && *request_id) { *request = {}; return 0; }
					request->id = net_ipv4.AllocateRequestID();
					if (!request->id) { *request = {}; return 0; }
					packet.request_id = request->id;
					if (request_id) *request_id = request->id;
				}
			}
			const stdsint result = net_ipv4.SendPacket(packet);
			if (result <= 0 && request) ClearIPv4Request(*request);
			if (result > 0) RequestNetTimerRefresh();
			return result;
		}

	};

	void NetIPv4Transmitted(const uni::Network::NetworkPacketContext& packet, uint64 accepted_ms) {
		(void)accepted_ms;
		if (packet.protocol == uint8(uni::Network::IPv4Protocol::UDP)) { ++net_stats.tx_udp; return; }
		if (packet.protocol != uint8(uni::Network::IPv4Protocol::TCP)) return;
		++net_stats.tx_tcp;
		if (!packet.request_id || !net_ipv4_requests) return;
		for0(i, NET_IPV4_PENDING_CAPACITY) {
			auto& request = net_ipv4_requests[i];
			if (request.id != packet.request_id) continue;
			auto* connection = request.connection;
			if (connection && connection->valid && connection->tcp) {
				const stduint accepted_tick = Systime::GetTick();
				connection->last_tx_tick = accepted_tick;
				switch (request.kind) {
				case NetIPv4RequestKind::Syn:
					connection->last_syn_tick = accepted_tick;
					++connection->syn_retry_count;
					connection->syn_sent = connection->arp_resolved = true;
					break;
				case NetIPv4RequestKind::SynAck:
					connection->last_synack_tick = accepted_tick; ++connection->synack_retry_count;
					break;
				case NetIPv4RequestKind::Fin:
					connection->last_fin_tick = accepted_tick; ++connection->fin_retry_count;
					break;
				case NetIPv4RequestKind::KeepAlive:
					connection->last_keepalive_tick = accepted_tick; ++connection->keepalive_probe_count;
					break;
				case NetIPv4RequestKind::Data:
					if (request.pending && request.pending->valid && request.pending->request_id == request.id) {
						const bool retransmission = request.pending->transmitted;
						if (connection->tcp->NotifyTransmit(request.id, accepted_ms) && retransmission) {
							++connection->tx_retransmit; ++net_stats.tcp_retransmit;
						}
					}
					break;
				default: break;
				}
			}
			ClearIPv4Request(request);
			return;
		}
	}

	void NetIPv4Failed(const uni::Network::NetworkPacketContext& packet, uni::Network::NetworkError error) {
		uni::Network::IPv4Address remote{};
		uni::Network::NetworkReadIPv4Address(packet.destination, remote);
		const int socket_error = error == uni::Network::NetworkError::ResolutionTimeout ?
			NetErrHostUnreachable : NetErrNetworkUnreachable;
		if (packet.protocol == uint8(uni::Network::IPv4Protocol::UDP) && packet.payload_length >= uni::Network::UDPHeaderLength) {
			const auto* udp = (const uni::Network::UDPHeader*)packet.payload;
			const uint16 source = uni::Network::EthernetRead16(udp->source_port);
			if (RecordUdpError(remote, source, uni::Network::EthernetRead16(udp->destination_port), socket_error))
				WakeUdpInboxReaders(source);
		}
		if (!packet.request_id || !net_ipv4_requests) return;
		for0(i, NET_IPV4_PENDING_CAPACITY) {
			auto& request = net_ipv4_requests[i];
			if (request.id != packet.request_id) continue;
			auto* connection = request.connection;
			ClearIPv4Request(request);
			if (connection && connection->valid)
				MarkTcpRemoteError(*connection, socket_error);
			return;
		}
	}

	NetIPv4Interface net_ipv4_interface;

	stduint NetDhcpNetwork::getPayloadMtu() const { return net_ipv4_interface.getPayloadMtu(); }
	stdsint NetDhcpNetwork::SendPacket(const uni::Network::NetworkPacketContext& packet) {
		const stdsint result = net_ipv4_interface.SendPacket(packet);
		if (result > 0 && packet.payload_length >= uni::Network::UDPHeaderLength + uni::Network::DHCPMinMessageLength) {
			uni::Network::DHCPMessageView message{};
			uni::Network::DHCPMessageType type{};
			if (uni::Network::ParseDHCPMessage((const uint8*)packet.payload + uni::Network::UDPHeaderLength,
				packet.payload_length - uni::Network::UDPHeaderLength, message) &&
				uni::Network::DHCPReadMessageType(message, type)) {
				if (type == uni::Network::DHCPMessageType::Discover) ++net_stats.dhcp_discover_tx;
				if (type == uni::Network::DHCPMessageType::Request) ++net_stats.dhcp_request_tx;
			}
		}
		return result;
	}

	bool DhcpSameMAC(const uni::Network::MacAddress& a, const uni::Network::MacAddress& b) {
		for0(i, uni::Network::EthernetAddressLength) if (a.octet[i] != b.octet[i]) return false;
		return true;
	}

	void ApplyDhcpConfig(const uni::Network::DHCPClientConfig* lease) {
		if (net_dhcp.suppress_config) return;
		if (!lease) {
			ApplyStaticIPv4Config(false);
			net_dhcp.storage->phase = 0;
			if (EnsurePublicIPv4()) net_ipv4.ApplyConfig(net_ipv4_snapshot);
			ploginfo("[Net] dhcp lease withdrawn; static fallback restored");
		} else {
			ApplyDhcpMetadata(*lease);
			ApplyIPv4Config(lease->address, lease->netmask, lease->router, NetIPv4ConfigSource::DhcpBound);
			auto& work = *net_dhcp.storage;
			if (work.phase == 1) {
				work.phase = 2; work.announcements = 0; work.next_ms = NetMilliseconds();
			}
			ploginfo("[Net] dhcp bound %u.%u.%u.%u lease=%u",
				(unsigned)lease->address.octet[0], (unsigned)lease->address.octet[1],
				(unsigned)lease->address.octet[2], (unsigned)lease->address.octet[3], (unsigned)lease->lease_time);
		}
		RequestNetTimerRefresh();
	}

	uint32 DhcpRandom() {
		auto& value = net_dhcp.storage->random;
		value ^= value << 13; value ^= value >> 17; value ^= value << 5;
		if (!value) value = uni::Network::DHCPMagicCookie;
		return value;
	}
	bool CheckDhcpAddress(const uni::Network::IPv4Address& address) {
		auto& work = *net_dhcp.storage;
		work.candidate = address; work.phase = 1; work.probes = 0;
		work.next_ms = NetMilliseconds() + DhcpRandom() % (NET_DHCP_PROBE_WAIT_MS + 1);
		return true;
	}

	// The network service owns protocol execution; timers and RX use the same reentrant IPv4 mutex.
	void ProcessDhcpRuntime() {
		using namespace uni::Network;
		const bool releasing = net_dhcp.client && net_dhcp.client->getState() == DHCPClientState::Releasing;
		if (!net_dhcp.enabled && !releasing) return;
		auto* device = FindDefaultLinkDevice();
		if (!device) {
			if (net_dhcp.client) net_dhcp.client->Stop();
			if (net_dhcp.storage) net_dhcp.storage->phase = 0;
			return;
		}
		if (releasing && net_dhcp.device != device) { net_dhcp.client->Stop(); return; }
		if (!net_dhcp.client || net_dhcp.device != device ||
			(net_dhcp.enabled && net_dhcp.client->getState() == DHCPClientState::Init)) {
			if (!StartDhcpDiscovery()) return;
		}
		const uint64 now = NetMilliseconds();
		net_dhcp.client->Poll(now);
		const auto state = net_dhcp.client->getState();
		if (state != net_dhcp.reported) {
			net_dhcp.reported = state;
			const char* name = "waiting";
			switch (state) {
			case DHCPClientState::Discovering: name = "discovering"; break;
			case DHCPClientState::Requesting: name = "requesting"; break;
			case DHCPClientState::Checking: name = "checking"; break;
			case DHCPClientState::Bound: name = "bound"; break;
			case DHCPClientState::Renewing: name = "renewing"; break;
			case DHCPClientState::Rebinding: name = "rebinding"; break;
			case DHCPClientState::Releasing: name = "releasing"; break;
			case DHCPClientState::Nak: name = "nak"; break;
			case DHCPClientState::Declining: name = "declining"; break;
			default: break;
			}
			ploginfo("[Net] dhcp %s error=%d", name, (int)net_dhcp.client->getError());
		}
		auto& work = *net_dhcp.storage;
		if (!work.phase || now < work.next_ms) return;
		if (work.phase == 1) {
			if (state != DHCPClientState::Checking) { work.phase = 0; return; }
			if (work.probes == NET_DHCP_PROBE_COUNT) net_dhcp.client->ConfirmAddress(true);
			else {
				const stduint length = BuildArpEthernetIPv4Request(work.arp, sizeof(work.arp),
					device->getAddress(), IPv4Address{}, work.candidate);
				if (SendLinkFrameWithFault(*device, {work.arp, length}) != stdsint(length)) {
					work.next_ms = now + NET_DHCP_SEND_RETRY_MS; return;
				}
				++work.probes;
				work.next_ms = now + (work.probes == NET_DHCP_PROBE_COUNT ? NET_DHCP_ANNOUNCE_WAIT_MS :
					NET_DHCP_PROBE_MIN_MS + DhcpRandom() % (NET_DHCP_PROBE_MAX_MS - NET_DHCP_PROBE_MIN_MS + 1));
				return;
			}
		}
		if (work.phase == 2) {
			const stduint length = BuildArpEthernetIPv4Request(work.arp, sizeof(work.arp),
				device->getAddress(), net_config.ipv4_address, net_config.ipv4_address);
			if (SendLinkFrameWithFault(*device, {work.arp, length}) == stdsint(length)) {
				if (++work.announcements >= NET_DHCP_ANNOUNCE_COUNT) work.phase = 0;
				work.next_ms = now + NET_DHCP_ANNOUNCE_INTERVAL_MS;
			} else work.next_ms = now + NET_DHCP_SEND_RETRY_MS;
		}
	}

	stdsint SubmitPreparedIPv4(const uni::Network::LinkFrameView& frame) {
		uni::Network::EthernetFrameView ethernet{};
		uni::Network::IPv4PacketView ipv4{};
		if (!uni::Network::ParseEthernetFrame(frame, ethernet) || !uni::Network::ParseIPv4Packet(ethernet, ipv4)) return -1;
		uni::Network::NetworkPacketContext packet{
			uni::Network::NetworkAddressIPv4(ipv4.source), uni::Network::NetworkAddressIPv4(ipv4.destination),
			ipv4.protocol, ipv4.payload, ipv4.payload_length,
			uni::Network::EthernetRead16(ipv4.header->identification), ipv4.header->ttl, 0
		};
		return net_ipv4_interface.SendPacket(packet);
	}

	uint16 NetTcpLocalMss() {
		const stduint payload_mtu = net_ipv4_interface.getPayloadMtu();
		if (payload_mtu <= uni::Network::TCPMinHeaderLength) return 0;
		stduint mss = payload_mtu - uni::Network::TCPMinHeaderLength;
		if (mss > 0xFFFFu) mss = 0xFFFFu;
		return uint16(mss);
	}

	stduint NetTcpSendMss(const NetTcpConnection& connection) {
		stduint mss = connection.local_mss ? connection.local_mss : NetTcpLocalMss();
		if (connection.peer_mss && (!mss || connection.peer_mss < mss)) mss = connection.peer_mss;
		if (!mss || mss > NetTcpTxPayloadSize) mss = NetTcpTxPayloadSize;
		return mss;
	}

	stduint ClampTcpRto(stduint value) {
		if (value < NetTcpMinimumRtoTicks) return NetTcpMinimumRtoTicks;
		if (value > NetTcpMaximumRtoTicks) return NetTcpMaximumRtoTicks;
		return value;
	}

	stduint TcpBackoffRto(const NetTcpConnection& connection, stduint retry_count) {
		stduint value = connection.rto_ticks ? connection.rto_ticks : NetTcpInitialRtoTicks;
		while (retry_count--) {
			if (value >= NetTcpMaximumRtoTicks / 2) return NetTcpMaximumRtoTicks;
			value *= 2;
		}
		return ClampTcpRto(value);
	}

	void UpdateTcpRtt(NetTcpConnection& connection, stduint sample_ticks) {
		if (!sample_ticks) sample_ticks = 1;
		if (!connection.rtt_initialized) {
			connection.srtt_ticks_x8 = sample_ticks * 8;
			connection.rttvar_ticks_x4 = sample_ticks * 2;
			connection.rtt_initialized = true;
		}
		else {
			const stduint srtt = connection.srtt_ticks_x8 / 8;
			const stduint difference = srtt > sample_ticks ?
				srtt - sample_ticks : sample_ticks - srtt;
			connection.rttvar_ticks_x4 =
				(3 * connection.rttvar_ticks_x4 + 4 * difference) / 4;
			connection.srtt_ticks_x8 =
				(7 * connection.srtt_ticks_x8 + 8 * sample_ticks) / 8;
		}
		const stduint variation = connection.rttvar_ticks_x4 ? connection.rttvar_ticks_x4 : 1;
		connection.rto_ticks = ClampTcpRto(connection.srtt_ticks_x8 / 8 + variation);
	}

	stduint TcpOutstandingBytes(const NetTcpConnection& connection) {
		stduint outstanding = 0;
		for0(i, connection.tcp->getTransmitCount()) {
			const stduint index = (connection.tcp->getTransmitHead() + i) % NetTcpTxPendingCapacity;
			if ((*connection.tcp->getTransmitRecord(index)).valid) outstanding += (*connection.tcp->getTransmitRecord(index)).length;
		}
		return outstanding;
	}

	stduint TcpPeerSendWindow(const NetTcpConnection& connection) {
		const stduint outstanding = TcpOutstandingBytes(connection);
		return connection.peer_window > outstanding ? connection.peer_window - outstanding : 0;
	}

	stduint TcpPendingWindowLimit(const NetTcpConnection& connection, stduint index) {
		if (index >= NetTcpTxPendingCapacity) return 0;
		const auto& pending = (*connection.tcp->getTransmitRecord(index));
		if (!pending.valid || !pending.length) return 0;
		stduint preceding = 0;
		for0(i, connection.tcp->getTransmitCount()) {
			const stduint current = (connection.tcp->getTransmitHead() + i) % NetTcpTxPendingCapacity;
			if (current == index) break;
			if ((*connection.tcp->getTransmitRecord(current)).valid) preceding += (*connection.tcp->getTransmitRecord(current)).length;
		}
		if (connection.peer_window <= preceding) return 0;
		stduint limit = connection.peer_window - preceding;
		if (limit > pending.length) limit = pending.length;
		return limit;
	}

	void UpdateTcpPeerWindow(NetTcpConnection& connection, const uni::Network::TCPSegmentView& tcp) {
		connection.peer_window = tcp.window;
	}

	// RFC 9293: share wire construction while retaining native request completion and retry accounting.
	bool SendTcpSyn(NetTcpConnection& connection) {
		NetIPv4Guard ipv4_guard;
		if (!connection.tcp) return false;
		const auto& control = connection.tcp->getControl();
		if (!control.context.local.port || !control.context.remote.port ||
			control.context.local.address.isZero() || control.context.remote.address.isZero() ||
			!control.local_next_sequence) return false;
		if (connection.syn_request_id) return true;
		if (!PrepareTcpTransmit(connection)) return false;
		const uint16 local_mss = connection.local_mss ? connection.local_mss : NetTcpLocalMss();
		const stdsint sent = connection.tcp->SendSegment(uni::Network::TCPFlagSYN,
			control.local_next_sequence - 1, 0, TcpReceiveWindow(connection), local_mss);
		if (sent < 0) connection.connect_error = NetErrNetworkUnreachable;
		return sent >= 0;
	}

	// Submission does not advance sequences; SYN/FIN, keepalive, and their timers remain owned by the caller.
	bool SendTcpControl(NetTcpConnection& connection, uint8 flags, uint32 sequence, uint32 acknowledgment) {
		NetIPv4Guard ipv4_guard;
		if (!PrepareTcpTransmit(connection)) return false;
		const uint16 local_mss = connection.local_mss ? connection.local_mss : NetTcpLocalMss();
		return connection.tcp->SendSegment(flags, sequence, acknowledgment,
			TcpReceiveWindow(connection), local_mss) > 0;
	}

	bool SendTcpSynAck(NetTcpConnection& connection) {
		if (connection.synack_request_id) return true;
		if (!connection.tcp) return false;
		const auto& control = connection.tcp->getControl();
		if (!control.local_next_sequence) return false;
		if (!SendTcpControl(connection, uni::Network::TCPFlagSYN | uni::Network::TCPFlagACK,
			control.local_next_sequence - 1, control.remote_next_sequence)) return false;
		return true;
	}

	bool SendTcpFin(NetTcpConnection& connection) {
		if (connection.fin_request_id) return true;
		if (!connection.tcp) return false;
		const auto& control = connection.tcp->getControl();
		if (!control.local_next_sequence) return false;
		if (!SendTcpControl(connection, uni::Network::TCPFlagFIN | uni::Network::TCPFlagACK,
			control.local_next_sequence - 1, control.remote_next_sequence)) return false;
		return true;
	}

	bool StartTcpWriteFin(NetTcpConnection& connection) {
		NetIPv4Guard ipv4_guard;
		if (!connection.tcp) return false;
		if (connection.tcp->getTransmitCount()) {
			connection.tx_fin_pending = true;
			return true;
		}
		if (!PrepareTcpTransmit(connection)) {
			plogwarn("[Net] close tcp tx buffer unavailable");
			MarkTcpRemoteError(connection, NetErrNoBuffer);
			return false;
		}
		const stdsint sent = connection.tcp->Close();
		if (sent <= 0) return false;
		connection.tx_fin_pending = false;
		connection.close_phase_tick = tick;
		if (connection.active_open && !connection.peer_fin_received &&
			connection.tcp->getControl().state != uni::Network::TCPConnectionState::CloseWait) {
			connection.close_phase = NetTcpClosePhase::FinWait1;
		}
		return true;
	}

	bool FlushTcpPendingFin(NetTcpConnection& connection) {
		if (!connection.tx_fin_pending || connection.tcp->getTransmitCount()) return true;
		if (!StartTcpWriteFin(connection) && connection.tcp) {
			if (connection.orphaned) {
				const auto context = connection.tcp->getControl().context;
				ReleaseTcpConnection(context);
			}
			return false;
		}
		return true;
	}

	bool SendTcpKeepAliveProbe(NetTcpConnection& connection) {
		if (connection.keepalive_request_id) return true;
		if (!connection.tcp) return false;
		const auto& control = connection.tcp->getControl();
		if (!control.local_next_sequence) return false;
		if (!SendTcpControl(connection, uni::Network::TCPFlagACK,
			control.local_next_sequence - 1, control.remote_next_sequence)) return false;
		return true;
	}

	uint8* GetTcpTxPayloadSlot(NetTcpConnection& connection, stduint index) {
		return connection.tcp ? connection.tcp->getTransmitPayload(index) : nullptr;
	}

	bool EnsureTcpTxStorage(NetTcpConnection& connection) {
		return connection.tcp && connection.tcp->InitializeTransmit(mempool);
	}

	bool HasTcpTxPendingSpace(NetTcpConnection& connection) {
		return connection.tcp->getTransmitCount() < NetTcpTxPendingCapacity && EnsureTcpTxStorage(connection);
	}

	void MarkTcpReset(NetTcpConnection& connection) {
		NetIPv4Guard ipv4_guard;
		if (connection.tcp) connection.tcp->NotifyReceiveError(uni::Network::TransportError::ConnectionReset);
		if (!connection.reset_received) {
			Devsman::RecordSocketError(Devsman::NetSocketErrorSource::Reset);
		}
		CancelTcpIPv4Packets(connection);
		connection.reset_received = true;
		connection.tx_shutdown = true;
		connection.tx_fin_pending = false;

		if (connection.active_open) {
			connection.connect_error = IsTcpConnectReady(connection) ?
				NetErrConnectionReset : NetErrConnectionRefused;
			if (connection.tcp && !IsTcpConnectReady(connection)) {
				RecordTcpConnectError(connection.tcp->getControl().context, connection.connect_error);
			}
		}
		connection.close_phase = NetTcpClosePhase::Reset;
		connection.close_phase_tick = tick;
		if (connection.tcp) connection.tcp->ResetTransmit();
		WakeTcpRxReaders(connection);
	}

	void MarkTcpTxTimeout(NetTcpConnection& connection) {
		NetIPv4Guard ipv4_guard;
		if (connection.tcp) connection.tcp->NotifyReceiveError(uni::Network::TransportError::TimedOut);
		if (connection.connect_error == NetErrTimedOut) return;
		Devsman::RecordSocketError(Devsman::NetSocketErrorSource::Timeout);
		CancelTcpIPv4Packets(connection);
		connection.connect_error = NetErrTimedOut;
		connection.tx_shutdown = true;
		connection.tx_fin_pending = false;

		connection.close_phase = NetTcpClosePhase::Reset;
		connection.close_phase_tick = tick;
		if (connection.tcp) connection.tcp->ResetTransmit();
		if (connection.tcp && connection.active_open && !IsTcpConnectReady(connection)) {
			RecordTcpConnectError(connection.tcp->getControl().context, NetErrTimedOut);
		}
		WakeTcpRxReaders(connection);
	}

	void MarkTcpKeepAliveTimeout(NetTcpConnection& connection) {
		NetIPv4Guard ipv4_guard;
		if (connection.tcp) connection.tcp->NotifyReceiveError(uni::Network::TransportError::TimedOut);

		if (connection.keepalive_timeout) return;
		Devsman::RecordSocketError(Devsman::NetSocketErrorSource::Timeout);
		connection.keepalive_timeout = true;
		CancelTcpIPv4Packets(connection);
		connection.connect_error = NetErrTimedOut;
		connection.tx_shutdown = true;
		connection.tx_fin_pending = false;
		connection.close_phase = NetTcpClosePhase::Reset;
		connection.close_phase_tick = tick;
		WakeTcpRxReaders(connection);
	}

	void MarkTcpRemoteError(NetTcpConnection& connection, int error) {
		NetIPv4Guard ipv4_guard;
		CancelTcpIPv4Packets(connection);
		if (!error) return;
		if (connection.tcp) connection.tcp->NotifyReceiveError(uni::Network::TransportError::Failure);
		connection.connect_error = error;
		connection.tx_shutdown = true;
		connection.tx_fin_pending = false;

		connection.close_phase = NetTcpClosePhase::Reset;
		connection.close_phase_tick = tick;
		if (connection.tcp) connection.tcp->ResetTransmit();
		if (connection.active_open && connection.tcp) {
			RecordTcpConnectError(connection.tcp->getControl().context, error);
		}
		WakeTcpRxReaders(connection);
	}



	bool IsTcpTxRetryExhausted(const NetTcpConnection& connection) {
		if (!connection.tcp->getTransmitCount()) return false;
		const auto& pending = (*connection.tcp->getTransmitRecord(connection.tcp->getTransmitHead()));
		return pending.valid && pending.length && pending.retry_count >= NetTcpTxRetryLimit;
	}

	void MarkTcpFinAcknowledged(NetTcpConnection& connection) {
		if (connection.fin_request_id && net_ipv4_requests) {
			for0(i, NET_IPV4_PENDING_CAPACITY) {
				auto& request = net_ipv4_requests[i];
				if (request.id != connection.fin_request_id) continue;
				const stduint id = request.id;
				ClearIPv4Request(request);
				net_ipv4.CancelPacket(id);
				break;
			}
		}
		connection.local_fin_acknowledged = true;
		connection.tx_fin_pending = false;
		if (connection.close_phase == NetTcpClosePhase::FinWait1) {
			connection.close_phase = NetTcpClosePhase::FinWait2;
			connection.close_phase_tick = tick;
		}
		else if (connection.close_phase == NetTcpClosePhase::Closing) {
			connection.close_phase = NetTcpClosePhase::TimeWait;
			connection.time_wait_tick = tick;
			connection.close_phase_tick = tick;
		}
	}

	void MarkTcpActiveFinReceived(NetTcpConnection& connection) {
		connection.peer_fin_received = true;
		if (connection.close_phase == NetTcpClosePhase::FinWait1 &&
			!connection.local_fin_acknowledged) {
			connection.close_phase = NetTcpClosePhase::Closing;
			connection.close_phase_tick = tick;
			return;
		}
		if (connection.close_phase == NetTcpClosePhase::FinWait2 ||
			connection.local_fin_acknowledged) {
			connection.close_phase = NetTcpClosePhase::TimeWait;
			connection.time_wait_tick = tick;
			connection.close_phase_tick = tick;
		}
	}

	void MarkTcpPeerFinReceived(NetTcpConnection& connection) {
		connection.peer_fin_received = true;
		connection.keepalive_probe_count = 0;
		connection.last_keepalive_tick = 0;
		WakeTcpRxReaders(connection);
	}

	bool ShouldReleaseTcpLastAck(NetTcpConnection& connection,
		const uni::Network::TCPSegmentView& segment) {
		if (!connection.tcp || !connection.tcp->AcceptCloseAck(segment)) return false;
		if (!connection.active_open) return true;
		return connection.peer_fin_received && connection.close_phase == NetTcpClosePhase::None;
	}

	bool EnqueueTcpTxPending(NetTcpConnection& connection,
		uint32 sequence, const void* payload, stduint length) {
		if (!length) return true;
		return EnsureTcpTxStorage(connection) && connection.tcp->QueueTransmit(sequence, payload, length, NetMilliseconds());
	}

	void CancelTcpNewestTxPending(NetTcpConnection& connection) {
		NetIPv4Guard ipv4_guard;
		if (connection.tcp) connection.tcp->CancelNewestTransmit();
	}

	void AcknowledgeTcpTxPending(NetTcpConnection& connection, uint32 acknowledgment) {
		NetIPv4Guard ipv4_guard;
		if (!connection.tcp || !connection.tcp->isTransmitAcknowledgmentValid(acknowledgment)) return;
		if (net_ipv4_requests) for0(i, NET_IPV4_PENDING_CAPACITY) {
			auto& request = net_ipv4_requests[i];
			if (!request.id || request.connection != &connection || !request.pending ||
				!TcpSequenceAfter(acknowledgment, request.pending->sequence)) continue;
			const stduint id = request.id;
			ClearIPv4Request(request);
			net_ipv4.CancelPacket(id);
		}
		uint64 sample_ms = 0;
		connection.tcp->AcknowledgeTransmit(acknowledgment, NetMilliseconds(), &sample_ms);
		if (sample_ms) {
			const uint64 sample_ticks = (sample_ms * Systime::GetTickFrequency() + NET_MILLISECONDS_PER_SECOND - 1) /
				NET_MILLISECONDS_PER_SECOND;
			UpdateTcpRtt(connection, stduint(sample_ticks > (~stduint(0) >> 1) ? (~stduint(0) >> 1) : sample_ticks));
		}
	}

	bool SendTcpPendingData(NetTcpConnection& connection, stduint index) {
		NetIPv4Guard ipv4_guard;
		if (!connection.tcp || index >= NetTcpTxPendingCapacity) return false;
		auto& pending = *connection.tcp->getTransmitRecord(index);
		if (!pending.valid || !pending.length) return false;
		if (pending.request_id) return true;
		const stduint send_length = TcpPendingWindowLimit(connection, index);
		if (!send_length || !PrepareTcpTransmit(connection)) return false;
		const auto& control = connection.tcp->getControl();
		return connection.tcp->SendSegment(uint8(uni::Network::TCPFlagACK | uni::Network::TCPFlagPSH),
			pending.sequence, control.remote_next_sequence, TcpReceiveWindow(connection), 0,
			GetTcpTxPayloadSlot(connection, index), send_length) > 0;
	}

	bool SendTcpWindowProbe(NetTcpConnection& connection) {
		NetIPv4Guard ipv4_guard;
		if (!connection.tcp || !connection.tcp->getTransmitCount()) return false;
		auto& pending = *connection.tcp->getTransmitRecord(connection.tcp->getTransmitHead());
		if (!pending.valid || !pending.length) return false;
		if (pending.request_id) return true;
		if (!PrepareTcpTransmit(connection)) return false;
		const auto& control = connection.tcp->getControl();
		return connection.tcp->SendSegment(uni::Network::TCPFlagACK, pending.sequence,
			control.remote_next_sequence, TcpReceiveWindow(connection), 0,
			GetTcpTxPayloadSlot(connection, connection.tcp->getTransmitHead()), 1) > 0;
	}

	bool IsTcpConnectExpired(const NetTcpConnection& connection) {
		if (connection.syn_retry_count < NetTcpConnectRetryLimit || !connection.last_syn_tick) return false;
		return tick - connection.last_syn_tick >=
			TcpBackoffRto(connection, connection.syn_retry_count - 1);
	}

	bool ShouldRetryTcpConnect(const NetTcpConnection& connection) {
		if (connection.syn_request_id || connection.syn_retry_count >= NetTcpConnectRetryLimit) return false;
		if (!connection.last_syn_tick) return true;
		const stduint backoff = connection.syn_retry_count ? connection.syn_retry_count - 1 : 0;
		return tick - connection.last_syn_tick >= TcpBackoffRto(connection, backoff);
	}

	void ProcessTcpConnectTimers() {
		NetIPv4Guard ipv4_guard;
		for0(i, NetTcpConnectionCapacity) {
			auto& connection = net_tcp_connections[i];
			if (!connection.valid || !connection.active_open || !connection.tcp) continue;
			if (connection.close_phase != NetTcpClosePhase::None) continue;
			if (connection.reset_received) {
				const auto context = connection.tcp->getControl().context;
				NoteTcpConnectFailure(connection.connect_error ? connection.connect_error : NetErrConnectionRefused);
				ReleaseTcpConnection(context);
				continue;
			}
			if (IsTcpConnectReady(connection)) continue;
			if (IsTcpConnectExpired(connection)) {
				const auto context = connection.tcp->getControl().context;
				if (!connection.connect_error) {
					connection.connect_error =
						(connection.syn_sent || connection.arp_resolved) ? NetErrTimedOut : NetErrHostUnreachable;
				}
				RecordTcpConnectError(context, connection.connect_error);
				net_stats.tcp_connect_timeout++;
				Devsman::RecordSocketError(Devsman::NetSocketErrorSource::Timeout);
				NoteTcpConnectFailure(connection.connect_error);
				ReleaseTcpConnection(context);
				continue;
			}
			if (ShouldRetryTcpConnect(connection)) {
				if (!SendTcpSyn(connection)) {
					const auto context = connection.tcp->getControl().context;
					const int error = connection.connect_error ?
						connection.connect_error : NetErrHostUnreachable;
					RecordTcpConnectError(context, error);
					NoteTcpConnectFailure(error);
					ReleaseTcpConnection(context);
				}
			}
		}
	}

	void ProcessTcpControlTimers() {
		NetIPv4Guard ipv4_guard;
		for0(i, NetTcpConnectionCapacity) {
			auto& connection = net_tcp_connections[i];
			if (!connection.valid || !connection.tcp) continue;
			const auto& control = connection.tcp->getControl();
			if (connection.orphaned && connection.close_phase == NetTcpClosePhase::Reset &&
				tick - connection.close_phase_tick >= NetTcpResetHoldTicks) {
				const auto context = control.context;
				ReleaseTcpConnection(context);
				continue;
			}
			if (connection.close_phase == NetTcpClosePhase::Reset) continue;
			if (connection.close_phase == NetTcpClosePhase::Closed) continue;
			if (connection.close_phase == NetTcpClosePhase::TimeWait &&
				tick - connection.time_wait_tick >= NetTcpTimeWaitTicks) {
				net_stats.tcp_timewait_expire++;
				if (connection.orphaned) {
					const auto context = control.context;
					ReleaseTcpConnection(context);
				}
				else {
					connection.close_phase = NetTcpClosePhase::Closed;
					connection.close_phase_tick = tick;
				}
				continue;
			}
			if (connection.orphaned && connection.close_phase == NetTcpClosePhase::FinWait2 &&
				tick - connection.close_phase_tick >= NetTcpFinWait2Ticks) {
				const auto context = control.context;
				ReleaseTcpConnection(context);
				continue;
			}
			if (connection.tcp->getTransmitCount()) {
				auto& pending = (*connection.tcp->getTransmitRecord(connection.tcp->getTransmitHead()));
				const stduint retry_ticks = TcpBackoffRto(connection, pending.retry_count);
				if (pending.valid && pending.length && !pending.request_id &&
					pending.retry_count < NetTcpTxRetryLimit &&
					(!pending.transmitted || NetMilliseconds() - pending.last_ms >= Systime::TicksToMilliseconds(retry_ticks))) {
					if (connection.peer_window) (void)SendTcpPendingData(connection, connection.tcp->getTransmitHead());
					else (void)SendTcpWindowProbe(connection);
					continue;
				}
				if (pending.valid && pending.length && !pending.request_id &&
					pending.retry_count >= NetTcpTxRetryLimit &&
					NetMilliseconds() - pending.last_ms >= Systime::TicksToMilliseconds(retry_ticks)) {
					MarkTcpTxTimeout(connection);
					continue;
				}
			}
			if (connection.tx_fin_pending && !connection.tcp->getTransmitCount()) {
				if (!StartTcpWriteFin(connection)) {
					if (connection.orphaned) {
						const auto context = control.context;
						ReleaseTcpConnection(context);
					}
				}
				continue;
			}
			if (connection.keepalive_enabled && !connection.keepalive_request_id &&
				!connection.tcp->getTransmitCount() &&
				!connection.tx_shutdown &&
				connection.close_phase == NetTcpClosePhase::None &&
				(control.state == uni::Network::TCPConnectionState::Established ||
					control.state == uni::Network::TCPConnectionState::CloseWait) &&
				connection.last_rx_tick &&
				tick - connection.last_rx_tick >= connection.keepalive_idle_ticks &&
				(!connection.last_tx_tick || tick - connection.last_tx_tick >= connection.keepalive_idle_ticks)) {
				if (connection.keepalive_probe_count >= connection.keepalive_probe_limit &&
					connection.last_keepalive_tick &&
					tick - connection.last_keepalive_tick >= connection.keepalive_interval_ticks) {
					MarkTcpKeepAliveTimeout(connection);
					continue;
				}
				if (connection.last_keepalive_tick &&
					tick - connection.last_keepalive_tick < connection.keepalive_interval_ticks) continue;
				(void)SendTcpKeepAliveProbe(connection);
				continue;
			}
			if (!connection.active_open &&
				control.state == uni::Network::TCPConnectionState::SynReceived &&
				connection.synack_retry_count >= NetTcpControlRetryLimit &&
				connection.last_synack_tick &&
				tick - connection.last_synack_tick >=
					TcpBackoffRto(connection, connection.synack_retry_count - 1)) {
				const auto context = control.context;
				ReleaseTcpConnection(context);
				continue;
			}
			if (!connection.active_open &&
				control.state == uni::Network::TCPConnectionState::SynReceived &&
				connection.synack_retry_count < NetTcpControlRetryLimit &&
				(!connection.last_synack_tick || tick - connection.last_synack_tick >=
					TcpBackoffRto(connection, connection.synack_retry_count ?
						connection.synack_retry_count - 1 : 0))) {
				(void)SendTcpSynAck(connection);
				continue;
			}
			if (connection.active_open &&
				(connection.close_phase == NetTcpClosePhase::FinWait1 ||
					connection.close_phase == NetTcpClosePhase::Closing) &&
				connection.fin_retry_count >= NetTcpControlRetryLimit &&
				connection.last_fin_tick &&
				tick - connection.last_fin_tick >=
					TcpBackoffRto(connection, connection.fin_retry_count - 1)) {
				if (connection.orphaned) {
					const auto context = control.context;
					ReleaseTcpConnection(context);
				}
				else MarkTcpTxTimeout(connection);
				continue;
			}
			if (connection.active_open &&
				(connection.close_phase == NetTcpClosePhase::FinWait1 ||
					connection.close_phase == NetTcpClosePhase::Closing) &&
				connection.fin_retry_count < NetTcpControlRetryLimit &&
				(!connection.last_fin_tick || tick - connection.last_fin_tick >=
					TcpBackoffRto(connection, connection.fin_retry_count ?
						connection.fin_retry_count - 1 : 0))) {
				(void)SendTcpFin(connection);
				continue;
			}
			if (control.state == uni::Network::TCPConnectionState::LastAck &&
				connection.fin_retry_count >= NetTcpControlRetryLimit &&
				connection.last_fin_tick &&
				tick - connection.last_fin_tick >=
					TcpBackoffRto(connection, connection.fin_retry_count - 1)) {
				if (connection.orphaned) {
					const auto context = control.context;
					ReleaseTcpConnection(context);
				}
				else MarkTcpTxTimeout(connection);
				continue;
			}
			if (control.state == uni::Network::TCPConnectionState::LastAck &&
				connection.fin_retry_count < NetTcpControlRetryLimit &&
				(!connection.last_fin_tick || tick - connection.last_fin_tick >=
					TcpBackoffRto(connection, connection.fin_retry_count ?
						connection.fin_retry_count - 1 : 0))) {
				(void)SendTcpFin(connection);
			}
		}
	}








	void ConsiderNetDeadline(bool& valid, stduint& deadline, stduint candidate) {
		const stduint now = Systime::GetTick();
		if (stdsint(candidate - now) <= 0) candidate = now;
		if (!valid || candidate - now < deadline - now) {
			valid = true;
			deadline = candidate;
		}
	}

	void ConsiderTcpDeadline(const NetTcpConnection& connection, bool& valid, stduint& deadline) {
		if (!connection.valid || !connection.tcp) return;
		const auto& control = connection.tcp->getControl();
		if (connection.close_phase == NetTcpClosePhase::Reset) {
			if (connection.orphaned) {
				ConsiderNetDeadline(valid, deadline, connection.close_phase_tick + NetTcpResetHoldTicks);
			}
			return;
		}
		if (connection.close_phase == NetTcpClosePhase::Closed) return;
		if (connection.active_open && connection.close_phase == NetTcpClosePhase::None &&
			!IsTcpConnectReady(connection) && !connection.syn_request_id) {
			const stduint backoff = connection.syn_retry_count ? connection.syn_retry_count - 1 : 0;
			ConsiderNetDeadline(valid, deadline, connection.last_syn_tick ?
				connection.last_syn_tick + TcpBackoffRto(connection, backoff) : tick.load());
		}
		if (!connection.active_open && control.state == uni::Network::TCPConnectionState::SynReceived && !connection.synack_request_id) {
			const stduint backoff = connection.synack_retry_count ? connection.synack_retry_count - 1 : 0;
			ConsiderNetDeadline(valid, deadline, connection.last_synack_tick ?
				connection.last_synack_tick + TcpBackoffRto(connection, backoff) : tick.load());
		}
		if (connection.tcp->getTransmitCount()) {
			const auto& pending = (*connection.tcp->getTransmitRecord(connection.tcp->getTransmitHead()));
			if (pending.valid && pending.length && !pending.request_id) {
				const uint64 now_ms = NetMilliseconds();
				const uint64 due_ms = pending.last_ms + Systime::TicksToMilliseconds(TcpBackoffRto(connection, pending.retry_count));
				const uint64 wait_ms = pending.transmitted && due_ms > now_ms ? due_ms - now_ms : 0;
				const uint64 wait_ticks = (wait_ms * Systime::GetTickFrequency() + NET_MILLISECONDS_PER_SECOND - 1) /
					NET_MILLISECONDS_PER_SECOND;
				ConsiderNetDeadline(valid, deadline, tick.load() +
					stduint(wait_ticks > (~stduint(0) >> 1) ? (~stduint(0) >> 1) : wait_ticks));
			}
		}
		if (connection.tx_fin_pending && !connection.tcp->getTransmitCount()) {
			ConsiderNetDeadline(valid, deadline, tick);
		}
		if (connection.active_open &&
			(connection.close_phase == NetTcpClosePhase::FinWait1 ||
				connection.close_phase == NetTcpClosePhase::Closing) && !connection.fin_request_id) {
			const stduint backoff = connection.fin_retry_count ? connection.fin_retry_count - 1 : 0;
			ConsiderNetDeadline(valid, deadline, connection.last_fin_tick ?
				connection.last_fin_tick + TcpBackoffRto(connection, backoff) : tick.load());
		}
		if (control.state == uni::Network::TCPConnectionState::LastAck && !connection.fin_request_id) {
			const stduint backoff = connection.fin_retry_count ? connection.fin_retry_count - 1 : 0;
			ConsiderNetDeadline(valid, deadline, connection.last_fin_tick ?
				connection.last_fin_tick + TcpBackoffRto(connection, backoff) : tick.load());
		}
		if (connection.orphaned && connection.close_phase == NetTcpClosePhase::FinWait2) {
			ConsiderNetDeadline(valid, deadline, connection.close_phase_tick + NetTcpFinWait2Ticks);
		}
		if (connection.close_phase == NetTcpClosePhase::TimeWait) {
			ConsiderNetDeadline(valid, deadline, connection.time_wait_tick + NetTcpTimeWaitTicks);
		}
		if (connection.keepalive_enabled && !connection.keepalive_request_id && !connection.tcp->getTransmitCount() && !connection.tx_shutdown &&
			connection.close_phase == NetTcpClosePhase::None && connection.last_rx_tick &&
			(control.state == uni::Network::TCPConnectionState::Established ||
				control.state == uni::Network::TCPConnectionState::CloseWait)) {
			stduint idle_deadline = connection.last_rx_tick + connection.keepalive_idle_ticks;
			if (connection.last_tx_tick + connection.keepalive_idle_ticks > idle_deadline) {
				idle_deadline = connection.last_tx_tick + connection.keepalive_idle_ticks;
			}
			if (idle_deadline <= tick && connection.last_keepalive_tick) {
				idle_deadline = connection.last_keepalive_tick + connection.keepalive_interval_ticks;
			}
			ConsiderNetDeadline(valid, deadline, idle_deadline);
		}
	}

	bool NextNetTimerDeadline(stduint& deadline) {
		NetIPv4Guard ipv4_guard;
		bool valid = false;
		deadline = 0;
		for0(i, NetTcpConnectionCapacity) ConsiderTcpDeadline(net_tcp_connections[i], valid, deadline);
		uint64 deadline_ms = 0;
		if (net_ipv4_ready && net_ipv4.getNextDeadline(deadline_ms)) {
			const uint64 now_ms = NetMilliseconds();
			const uint64 wait_ms = deadline_ms > now_ms ? deadline_ms - now_ms : 0;
			const uint64 frequency = Systime::GetTickFrequency();
			uint64 wait_ticks = wait_ms / NET_MILLISECONDS_PER_SECOND * frequency +
				(wait_ms % NET_MILLISECONDS_PER_SECOND * frequency + NET_MILLISECONDS_PER_SECOND - 1) /
				NET_MILLISECONDS_PER_SECOND;
			if (wait_ticks > (~stduint(0) >> 1)) wait_ticks = ~stduint(0) >> 1;
			ConsiderNetDeadline(valid, deadline, tick.load() + stduint(wait_ticks));
		}
		if (net_dhcp.enabled || (net_dhcp.client &&
			net_dhcp.client->getState() == uni::Network::DHCPClientState::Releasing)) {
			const uint64 now_ms = NetMilliseconds();
			uint64 wake_ms = now_ms + NET_DHCP_LINK_POLL_MS, protocol_ms = 0;
			if (net_dhcp.client && net_dhcp.client->getNextDeadline(protocol_ms) && protocol_ms < wake_ms) wake_ms = protocol_ms;
			if (net_dhcp.storage && net_dhcp.storage->phase && net_dhcp.storage->next_ms < wake_ms)
				wake_ms = net_dhcp.storage->next_ms;
			const uint64 wait_ms = wake_ms > now_ms ? wake_ms - now_ms : 0;
			const uint64 frequency = Systime::GetTickFrequency();
			const uint64 ticks = wait_ms / NET_MILLISECONDS_PER_SECOND * frequency +
				(wait_ms % NET_MILLISECONDS_PER_SECOND * frequency + NET_MILLISECONDS_PER_SECOND - 1) / NET_MILLISECONDS_PER_SECOND;
			ConsiderNetDeadline(valid, deadline, tick.load() + stduint(ticks));
		}
		if (net_fault.rx_held.valid && net_fault.rx_held.release_tick) {
			ConsiderNetDeadline(valid, deadline, net_fault.rx_held.release_tick);
		}
		if (net_fault.tx_held.valid && net_fault.tx_held.release_tick) {
			ConsiderNetDeadline(valid, deadline, net_fault.tx_held.release_tick);
		}
		if (net_link_device_count) {
			const stduint poll_deadline = net_link_poll_deadline ? net_link_poll_deadline : tick.load() + 1;
			ConsiderNetDeadline(valid, deadline, poll_deadline);
		}
		return valid;
	}

	void ProcessNetTimers() {
		NetIPv4Guard ipv4_guard;
		PollPublicIPv4();
		ProcessTcpConnectTimers();
		ProcessTcpControlTimers();

		ProcessDhcpRuntime();
		ProcessFaultTimers();
	}

	void ArmNetServiceTimer() {
		stduint deadline = 0;
		if (!NextNetTimerDeadline(deadline)) {
			if (net_timer_armed) net_timer_generation++;
			net_timer_armed = false;
			net_timer_deadline = 0;
			return;
		}
		const stduint now = Systime::GetTick();
		if (net_timer_armed && stdsint(net_timer_deadline - deadline) <= 0) return;
		const stduint delay = stdsint(deadline - now) > 0 ? deadline - now : 1;
		const stduint generation = ++net_timer_generation;
		if (!Systime::AppendDriverMessage(delay, Task_Net_Serv,
			_IMM(NetworkMsg::TIMER_EXPIRED), generation)) {
			net_timer_armed = false;
			net_timer_deadline = 0;
			plogwarn("[Net] timer arm failed deadline=%u", (unsigned)deadline);
			return;
		}
		net_timer_armed = true;
		net_timer_deadline = deadline;
	}

	void RequestNetTimerRefresh() {
		const stduint value = 0;
		if (!syssend_async(Task_Net_Serv, &value, sizeof(value),
			_IMM(NetworkMsg::TIMER_REFRESH))) return;
		(void)Systime::AppendDriverMessage(1, Task_Net_Serv,
			_IMM(NetworkMsg::TIMER_REFRESH), 0);
	}


	bool SendTcpAckForSegment(uni::Network::LinkDevice& dev,
		const uni::Network::EthernetFrameView& frame, const uni::Network::IPv4PacketView& ipv4,
		const uni::Network::TCPSegmentView& tcp, uint32 sequence, uint32 acknowledgment,
		const char* warning, uint16 window = NetTcpWindowSize) {
		const auto local_mac = dev.getAddress();
		const stduint ack_len = uni::Network::BuildTCPIPv4Ack(net_buffers.tx, NetFrameBufferSize,
			local_mac, frame.source, ipv4.destination, ipv4, tcp,
			sequence, acknowledgment, window, net_ipv4_identification++);
		if (!ack_len) {
			plogwarn("%s build failed", warning);
			return false;
		}
		uni::Network::LinkFrameView ack{
			net_buffers.tx,
			ack_len,
		};
		const stdsint sent = SendLinkFrameOrLoopback(dev, ack, ipv4.source);
		if (sent <= 0) {
			plogwarn("%s send failed", warning);
			return false;
		}

		return true;
	}

	bool SendTcpResetForSegment(uni::Network::LinkDevice& dev,
		const uni::Network::EthernetFrameView& frame, const uni::Network::IPv4PacketView& ipv4,
		const uni::Network::TCPSegmentView& tcp) {
		const auto local_mac = dev.getAddress();
		const stduint reset_len = uni::Network::BuildTCPIPv4Reset(net_buffers.tx, NetFrameBufferSize,
			local_mac, frame.source, ipv4.destination, ipv4, tcp, net_ipv4_identification++);
		if (!reset_len) {
			plogwarn("[Net] tcp reset build failed");
			return false;
		}
		uni::Network::LinkFrameView reset{
			net_buffers.tx,
			reset_len,
		};
		const stdsint sent = SendLinkFrameOrLoopback(dev, reset, ipv4.source);
		if (sent <= 0) {
			plogwarn("[Net] tcp reset send failed");
			return false;
		}

		net_stats.tcp_rst_tx++;
		return true;
	}

	enum class NetTcpResetAction : uint8 {
		Ignore,
		Challenge,
		Accept,
	};

	NetTcpResetAction ClassifyTcpReset(const NetTcpConnection& connection,
		const uni::Network::TCPSegmentView& tcp) {
		if (!connection.tcp || connection.close_phase == NetTcpClosePhase::TimeWait ||
			connection.close_phase == NetTcpClosePhase::Closed) {
			return NetTcpResetAction::Ignore;
		}
		const auto& control = connection.tcp->getControl();
		if (connection.active_open && !IsTcpConnectReady(connection)) {
			return (tcp.flags & uni::Network::TCPFlagACK) &&
				tcp.acknowledgment == control.local_next_sequence ?
				NetTcpResetAction::Accept : NetTcpResetAction::Ignore;
		}
		if (tcp.sequence == control.remote_next_sequence) return NetTcpResetAction::Accept;
		return TcpSequenceInWindow(tcp.sequence, control.remote_next_sequence,
			TcpReceiveWindow(connection)) ? NetTcpResetAction::Challenge : NetTcpResetAction::Ignore;
	}

	bool IsTcpAcknowledgmentInRange(const NetTcpConnection& connection,
		const uni::Network::TCPSegmentView& tcp) {
		if (!(tcp.flags & uni::Network::TCPFlagACK)) return true;
		if (!connection.tcp) return false;
		return !TcpSequenceAfter(tcp.acknowledgment,
			connection.tcp->getControl().local_next_sequence);
	}

	bool PrepareTcpTransmit(NetTcpConnection& connection) {
		if (!connection.tcp) return false;
		if (!EnsureTcpTxBuffer()) return false;
		connection.tcp->setNetwork(&net_ipv4_interface);
		connection.tcp->setPacketBuffer(net_buffers.tcp_tx, NetFrameBufferSize);
		connection.tcp->setIdentification(net_ipv4_identification++);
		connection.tcp->setWindow(TcpReceiveWindow(connection));
		return true;
	}

	stdsint SendUdpDatagram(uni::Network::NetworkInterface& network, uint8* buffer,
		const uni::Network::IPv4Address& source_ip, const uni::Network::IPv4Address& target_ip,
		uint16 source_port, uint16 destination_port,
		const void* payload, stduint length, uint16 identification) {
	NetIPv4Guard ipv4_guard;
		uni::Network::UDPObject udp(&network, buffer, NetFrameBufferSize);
		udp.setIdentification(identification);
		udp.Bind({ uni::Network::NetworkAddressIPv4(source_ip), source_port });
		udp.Connect({ uni::Network::NetworkAddressIPv4(target_ip), destination_port });
		uni::Network::TransportPayloadContext context{
			{
				{ uni::Network::NetworkAddressIPv4(source_ip), source_port },
				{ uni::Network::NetworkAddressIPv4(target_ip), destination_port },
			},
			payload,
			length,
		};
		const stdsint sent = udp.Send(context);
		return sent >= 0 ? stdsint(length) : sent;
	}






	bool HandleUdpInboxDatagram(uni::Network::LinkDevice& dev, const NetUdpPacket& packet) {
		(void)dev;
		bool matched = false;
		for (stduint i = 0; i < NetUdpInboxPortCapacity; ++i) {
			ThreadBlock* wake_list[NetUdpInboxWaiterCapacity]{};
			stduint wake_count = 0;
			bool old_if = net_socket_wait_lock.Acquire();
			if (i >= net_udp_inbox_count) { net_socket_wait_lock.Release(old_if); break; }
			auto& inbox = net_udp_inboxes[i];
			if (inbox.port == packet.context.destination.port &&
				IPv4BindAddressMatches(inbox.local_address, packet.context.destination.address)) {
				matched = true;
				const stdsint result = inbox.queue.Enqueue(packet.context);
				if (result < 0) ++net_stats.udp_drop;
				else {
					for0(j, inbox.read_waiter_count)
						if (inbox.read_waiters[j]) wake_list[wake_count++] = inbox.read_waiters[j];
					inbox.read_waiter_count = 0;
				}
			}
			net_socket_wait_lock.Release(old_if);
			for0(j, wake_count) wake_list[j]->Unblock(ThreadBlock::BlockReason::BR_RecvSock);
		}
		// A full inbox is still a bound port; do not send Port Unreachable for overload.
		return matched;
	}

	void HandleArpFrame(uni::Network::LinkDevice& dev, const uni::Network::EthernetFrameView& frame) {
		NetIPv4Guard ipv4_guard;
		if (FindDefaultLinkDevice() != &dev || !EnsurePublicIPv4()) return;
		uni::Network::ArpEthernetIPv4View arp{};
		if (!uni::Network::ParseArpEthernetIPv4(frame, arp)) { ++net_stats.rx_malformed; return; }
		++net_stats.rx_arp;
		if (net_dhcp.client && net_dhcp.device == &dev && net_dhcp.enabled &&
			!arp.sender_hardware.isZero() && !(arp.sender_hardware.octet[0] & 1U) &&
			DhcpSameMAC(arp.sender_hardware, frame.source) && !DhcpSameMAC(arp.sender_hardware, dev.getAddress()) &&
			(arp.operation == uint16(uni::Network::ArpOperation::Request) ||
			 arp.operation == uint16(uni::Network::ArpOperation::Reply))) {
			const bool probing = net_dhcp.client->getState() == uni::Network::DHCPClientState::Checking;
			const auto& candidate = probing ? net_dhcp.storage->candidate : net_config.ipv4_address;
			if ((probing || net_dhcp.client->isBound()) && (arp.sender_protocol == candidate ||
				(probing && arp.sender_protocol.isZero() && arp.target_protocol == candidate))) {
				net_dhcp.client->ConfirmAddress(false);
				net_dhcp.storage->phase = 0;
				RequestNetTimerRefresh();
				return;
			}
		}
		(void)net_ipv4.Input(frame);
	}

	int IcmpUnreachableError(uint8 code) {
		switch (code) {
		case 0:
			return NetErrNetworkUnreachable;
		case 1:
		case 6:
		case 7:
		case 8:
		case 10:
		case 13:
			return NetErrHostUnreachable;
		case 3:
			return NetErrConnectionRefused;
		default:
			return NetErrHostUnreachable;
		}
	}

	void HandleICMPv4Frame(uni::Network::LinkDevice& dev,
		const uni::Network::EthernetFrameView& frame, const uni::Network::IPv4PacketView& ipv4) {
		if (ipv4.protocol == uint8(uni::Network::IPv4Protocol::ICMP) &&
			ipv4.payload && ipv4.payload_length >= uni::Network::ICMPv4HeaderLength &&
			uni::Network::NetworkChecksum(ipv4.payload, ipv4.payload_length) == 0) {
			net_stats.rx_icmp++;
			const auto* icmp = reinterpret_cast<const uni::Network::ICMPv4Header*>(ipv4.payload);
			if (icmp->type == 3 &&
				ipv4.payload_length >= uni::Network::ICMPv4HeaderLength + uni::Network::IPv4MinHeaderLength) {
				net_stats.icmp_unreachable_rx++;
				const int remote_error = IcmpUnreachableError(icmp->code);
				const auto* quoted_bytes = ipv4.payload + uni::Network::ICMPv4HeaderLength;
				const auto* quoted_header = reinterpret_cast<const uni::Network::IPv4Header*>(quoted_bytes);
				const uint8 quoted_ihl = quoted_header->version_ihl & 0x0Fu;
				const stduint quoted_header_length = stduint(quoted_ihl) * 4;
				if ((quoted_header->version_ihl >> 4) == 4 &&
					quoted_header_length >= uni::Network::IPv4MinHeaderLength &&
					ipv4.payload_length >= uni::Network::ICMPv4HeaderLength + quoted_header_length + 8) {
					uni::Network::IPv4Address quoted_source{};
					uni::Network::IPv4Address quoted_destination{};
					uni::Network::IPv4CopyAddress(quoted_source, quoted_header->source);
					uni::Network::IPv4CopyAddress(quoted_destination, quoted_header->destination);
					const auto* transport = quoted_bytes + quoted_header_length;
					if (quoted_header->protocol == uint8(uni::Network::IPv4Protocol::UDP)) {
						const uint16 local_port = uni::Network::EthernetRead16(transport);
						const uint16 remote_port = uni::Network::EthernetRead16(transport + 2);
						if (RecordUdpError(quoted_destination, local_port, remote_port, remote_error)) {
							Devsman::RecordSocketError(Devsman::NetSocketErrorSource::Icmp);
						}
					}
					else if (quoted_header->protocol == uint8(uni::Network::IPv4Protocol::TCP)) {
						const uint16 local_port = uni::Network::EthernetRead16(transport);
						const uint16 remote_port = uni::Network::EthernetRead16(transport + 2);
						auto* connection = FindTcpConnection(quoted_source, local_port,
							quoted_destination, remote_port);
						if (connection) {
							MarkTcpRemoteError(*connection, remote_error);
							Devsman::RecordSocketError(Devsman::NetSocketErrorSource::Icmp);
						}
					}
				}
				return;
			}
		}
		uni::Network::ICMPv4EchoView echo{};
		if (!uni::Network::ParseICMPv4EchoRequest(ipv4, echo)) return;
		const auto local_mac = dev.getAddress();
		const stduint reply_len = uni::Network::BuildICMPv4EchoReply(net_buffers.tx, NetFrameBufferSize,
			local_mac, frame.source, ipv4.destination, ipv4);
		if (!reply_len) {
			plogwarn("[Net] icmp echo reply build failed");
			return;
		}
		uni::Network::LinkFrameView reply{
			net_buffers.tx,
			reply_len,
		};
		const stdsint sent = SendLinkFrameOrLoopback(dev, reply, ipv4.source);
		if (sent <= 0) {
			plogwarn("[Net] icmp echo reply send failed");
		}
		else {
			net_stats.tx_icmp++;
		}
		// if (sent > 0) LogIPv4Address("[Net] icmp echo reply ", ipv4.source);
	}

	void SendICMPv4PortUnreachable(uni::Network::LinkDevice& dev,
		const uni::Network::EthernetFrameView& frame, const uni::Network::IPv4PacketView& ipv4,
		const uni::Network::UDPDatagramView& udp) {
		// RFC 1122 section 3.2.2: suppress ICMP errors for broadcast, multicast and invalid sources.
		if ((frame.destination.octet[0] & 1u) || (frame.source.octet[0] & 1u) ||
			frame.source.isZero() || IsIPv4Broadcast(ipv4.destination) ||
			ipv4.destination.octet[0] >= 224 || !IsIPv4LocalAddress(ipv4.destination) ||
			!ipv4.source.octet[0] || ipv4.source.octet[0] >= 224 ||
			IsIPv4Broadcast(ipv4.source) ||
			(uni::Network::EthernetRead16(ipv4.header->flags_fragment) & 0x1FFFu)) return;
		// Only a validated local unicast destination can become the reply source.
		const auto reply_source = ipv4.destination;
		const stduint quoted_payload = minof(stduint(8), ipv4.payload_length);
		const stduint quoted_length = ipv4.header_length + quoted_payload;
		const stduint icmp_length = uni::Network::ICMPv4HeaderLength + quoted_length;
		const stduint ipv4_length = uni::Network::IPv4MinHeaderLength + icmp_length;
		const stduint frame_length = uni::Network::EthernetHeaderLength + ipv4_length;
		if (!net_buffers.tx || frame_length > NetFrameBufferSize) return;

		const auto local_mac = dev.getAddress();
		auto* ethernet = reinterpret_cast<uni::Network::EthernetHeader*>(net_buffers.tx);
		uni::Network::EthernetWriteAddress(ethernet->destination, frame.source);
		uni::Network::EthernetWriteAddress(ethernet->source, local_mac);
		uni::Network::EthernetWrite16(ethernet->type, uint16(uni::Network::EthernetType::IPv4));

		auto* response_ipv4 = reinterpret_cast<uni::Network::IPv4Header*>(
			net_buffers.tx + uni::Network::EthernetHeaderLength);
		uni::Network::BuildIPv4Header(*response_ipv4, reply_source, ipv4.source,
			uint8(uni::Network::IPv4Protocol::ICMP), uint16(ipv4_length), net_ipv4_identification++);

		auto* icmp = net_buffers.tx + uni::Network::EthernetHeaderLength + uni::Network::IPv4MinHeaderLength;
		auto* icmp_header = reinterpret_cast<uni::Network::ICMPv4Header*>(icmp);
		icmp_header->type = 3;
		icmp_header->code = 3;
		uni::Network::EthernetWrite16(icmp_header->checksum, 0);
		uni::Network::EthernetWrite16(icmp_header->identifier, 0);
		uni::Network::EthernetWrite16(icmp_header->sequence, 0);
		auto* quoted = icmp + uni::Network::ICMPv4HeaderLength;
		const auto* original = reinterpret_cast<const uint8*>(ipv4.header);
		for0(i, quoted_length) quoted[i] = original[i];
		uni::Network::EthernetWrite16(icmp_header->checksum,
			uni::Network::NetworkChecksum(icmp, icmp_length));

		uni::Network::LinkFrameView reply{
			net_buffers.tx,
			frame_length,
		};
		const stdsint sent = SendLinkFrameOrLoopback(dev, reply, ipv4.source);
		if (sent <= 0) {
			plogwarn("[Net] icmp port unreachable send failed result=%d UDP=%u.%u.%u.%u:%u -> %u.%u.%u.%u:%u",
				(int)sent, (unsigned)ipv4.source.octet[0], (unsigned)ipv4.source.octet[1],
				(unsigned)ipv4.source.octet[2], (unsigned)ipv4.source.octet[3], (unsigned)udp.source_port,
				(unsigned)ipv4.destination.octet[0], (unsigned)ipv4.destination.octet[1],
				(unsigned)ipv4.destination.octet[2], (unsigned)ipv4.destination.octet[3], (unsigned)udp.destination_port);
		}
		else {
			net_stats.tx_icmp++;
			net_stats.icmp_unreachable_tx++;
		}
	}

	bool HandleUdpEchoDatagram(uni::Network::LinkDevice& dev, const NetUdpPacket& packet) {
		(void)dev;
		const auto& frame = *packet.ethernet;
		const auto& ipv4 = *packet.ipv4;
		const auto& udp = *packet.udp;
		const uint16 identification = uni::Network::EthernetRead16(ipv4.header->identification);
		LearnArpCache(ipv4.source, frame.source);
		const stdsint sent = SendUdpDatagram(net_ipv4_interface, net_buffers.udp_tx,
			ipv4.destination, ipv4.source, NetUdpEchoPort, udp.source_port,
			packet.context.payload, packet.context.payload_length, identification);
		if (sent < 0) {
			plogwarn("[Net] udp echo reply send failed");
			return false;
		}
		// if (sent > 0) LogIPv4Address("[Net] udp echo reply ", ipv4.source);
		return true;
	}

	bool HandleDhcpClientDatagram(uni::Network::LinkDevice& dev, const NetUdpPacket& packet) {
		// Reserve port 68; DHCP input is handled before ordinary UDP dispatch.
		(void)dev; (void)packet;
		return true;
	}

	void DispatchUDPFrame(uni::Network::LinkDevice& dev,
		const uni::Network::EthernetFrameView& frame, const uni::Network::IPv4PacketView& ipv4) {
		uni::Network::UDPDatagramView udp{};
		if (!uni::Network::ParseUDPDatagram(ipv4, udp)) {
			net_stats.rx_malformed++;
			plogwarn("[Net] udp malformed");
			return;
		}
		if (!uni::Network::ValidateUDPIPv4Checksum(ipv4, udp)) {
			net_stats.rx_checksum_error++;
			plogwarn("[Net] udp checksum invalid");
			return;
		}
		net_stats.rx_udp++;
		auto handler = FindUdpPortHandler(udp.destination_port);
		if (!handler) {
			net_stats.udp_no_port++;
			SendICMPv4PortUnreachable(dev, frame, ipv4, udp);
			return;
		}
		NetUdpPacket packet{
			&frame,
			&ipv4,
			&udp,
			{
				{ ipv4.source, udp.source_port },
				{ ipv4.destination, udp.destination_port },
				udp.payload,
				udp.payload_length,
			},
		};
		if (!handler(dev, packet)) {
			net_stats.udp_no_port++;
			SendICMPv4PortUnreachable(dev, frame, ipv4, udp);
		}
	}

	void HandleTCPv4Frame(uni::Network::LinkDevice& dev,
		const uni::Network::EthernetFrameView& frame, const uni::Network::IPv4PacketView& ipv4) {
		NetIPv4Guard ipv4_guard;
		uni::Network::TCPSegmentView tcp{};
		if (!uni::Network::ParseTCPSegment(ipv4, tcp)) {
			net_stats.rx_malformed++;
			plogwarn("[Net] tcp malformed");
			return;
		}
		if (!uni::Network::ValidateTCPIPv4Checksum(ipv4, tcp)) {
			net_stats.rx_checksum_error++;
			plogwarn("[Net] tcp checksum invalid");
			return;
		}
		net_stats.rx_tcp++;
		auto* listener_for_port = FindTcpListener(ipv4.destination, tcp.destination_port);
		auto* connection = FindTcpConnection(ipv4.destination, tcp.destination_port,
			ipv4.source, tcp.source_port);
		LearnArpCache(ipv4.source, frame.source);
		if (tcp.flags & uni::Network::TCPFlagRST) {
			net_stats.tcp_rst_rx++;
			if (!connection) return;
			const auto action = ClassifyTcpReset(*connection, tcp);
			if (action == NetTcpResetAction::Challenge) {
				const auto& control = connection->tcp->getControl();
				(void)SendTcpAckForSegment(dev, frame, ipv4, tcp,
					control.local_next_sequence, control.remote_next_sequence,
					"[Net] tcp reset challenge ack", TcpReceiveWindow(*connection));
				return;
			}
			if (action == NetTcpResetAction::Accept) {
				if (!connection->active_open && connection->tcp &&
					connection->tcp->getControl().state == uni::Network::TCPConnectionState::SynReceived) {
					const auto context = connection->tcp->getControl().context;
					ReleaseTcpConnection(context);
				}
				else MarkTcpReset(*connection);
			}
			return;
		}
		if (connection && connection->close_phase == NetTcpClosePhase::Reset) {
			(void)SendTcpResetForSegment(dev, frame, ipv4, tcp);
			return;
		}
		if (connection && connection->close_phase == NetTcpClosePhase::Closed) {
			(void)SendTcpResetForSegment(dev, frame, ipv4, tcp);
			return;
		}
		const bool active_handshake = connection && connection->active_open &&
			!IsTcpConnectReady(*connection);
		const bool listener_syn = listener_for_port &&
			(tcp.flags & uni::Network::TCPFlagSYN) && !(tcp.flags & uni::Network::TCPFlagACK);
		if (connection && connection->close_phase != NetTcpClosePhase::TimeWait &&
			!active_handshake && !listener_syn && !IsTcpSegmentSequenceAcceptable(*connection, tcp)) {
			const auto& control = connection->tcp->getControl();
			(void)SendTcpAckForSegment(dev, frame, ipv4, tcp,
				control.local_next_sequence, control.remote_next_sequence,
				"[Net] tcp sequence challenge ack", TcpReceiveWindow(*connection));
			return;
		}
		if (connection && connection->close_phase == NetTcpClosePhase::TimeWait) {
			const auto& control = connection->tcp->getControl();
			if (connection->orphaned && listener_syn &&
				TcpSequenceAfter(tcp.sequence, control.remote_next_sequence)) {
				const auto context = control.context;
				ReleaseTcpConnection(context);
				connection = nullptr;
			}
			else {
				connection->last_rx_tick = tick;
				(void)SendTcpAckForSegment(dev, frame, ipv4, tcp,
					control.local_next_sequence, control.remote_next_sequence,
					"[Net] tcp time-wait ack", TcpReceiveWindow(*connection));
				if (tcp.flags & uni::Network::TCPFlagFIN) {
					connection->time_wait_tick = tick;
					connection->close_phase_tick = tick;
				}
				return;
			}
		}
		if (connection) UpdateTcpPeerWindow(*connection, tcp);
		if (connection && !IsTcpAcknowledgmentInRange(*connection, tcp)) {
			const auto& control = connection->tcp->getControl();
			(void)SendTcpAckForSegment(dev, frame, ipv4, tcp,
				control.local_next_sequence, control.remote_next_sequence,
				"[Net] tcp acknowledgment challenge ack", TcpReceiveWindow(*connection));
			return;
		}
		if (connection) {
			connection->last_rx_tick = tick;
			connection->last_keepalive_tick = 0;
			connection->keepalive_probe_count = 0;
		}
		if (connection && (tcp.flags & uni::Network::TCPFlagACK)) {
			AcknowledgeTcpTxPending(*connection, tcp.acknowledgment);
			if (!FlushTcpPendingFin(*connection)) return;
			if (connection->active_open &&
				connection->tcp->getControl().state == uni::Network::TCPConnectionState::LastAck &&
				tcp.acknowledgment == connection->tcp->getControl().local_next_sequence) {
				MarkTcpFinAcknowledged(*connection);
			}
		}
		if (connection && connection->active_open &&
			(tcp.flags & (uni::Network::TCPFlagSYN | uni::Network::TCPFlagACK)) ==
			(uni::Network::TCPFlagSYN | uni::Network::TCPFlagACK)) {
			auto& control = connection->tcp->getControl();
			if (tcp.acknowledgment != control.local_next_sequence) {
				plogwarn("[Net] tcp syn-ack invalid ack");
				return;
			}
			const uint16 peer_mss = uni::Network::TCPReadMSS(tcp);
			if (peer_mss) connection->peer_mss = peer_mss;
			if (connection->syn_retry_count == 1 && connection->last_syn_tick) {
				UpdateTcpRtt(*connection, tick - connection->last_syn_tick);
			}
			UpdateTcpPeerWindow(*connection, tcp);
			control.remote_next_sequence = tcp.sequence + 1;
			control.state = uni::Network::TCPConnectionState::Established;
			ClearTcpConnectError(control.context);
			SendTcpAckForSegment(dev, frame, ipv4, tcp,
				control.local_next_sequence, control.remote_next_sequence,
				"[Net] tcp connect ack", TcpReceiveWindow(*connection));
			return;
		}
		if (connection && (tcp.flags & uni::Network::TCPFlagSYN) && !listener_syn) {
			const auto& control = connection->tcp->getControl();
			(void)SendTcpAckForSegment(dev, frame, ipv4, tcp,
				control.local_next_sequence, control.remote_next_sequence,
				"[Net] tcp syn challenge ack", TcpReceiveWindow(*connection));
			return;
		}
		if (listener_for_port) {
			if ((tcp.flags & uni::Network::TCPFlagSYN) && !(tcp.flags & uni::Network::TCPFlagACK)) {
				bool new_connection = false;
				if (!connection) {
					if (IsTcpAcceptBacklogFull(*listener_for_port)) {
						SendTcpResetForSegment(dev, frame, ipv4, tcp);
						return;
					}
					connection = AllocateTcpConnection(ipv4.destination, tcp.destination_port,
						ipv4.source, tcp.source_port);
					new_connection = connection != nullptr;
				}
				if (!connection) {
					plogwarn("[Net] tcp connection table full");
					SendTcpResetForSegment(dev, frame, ipv4, tcp);
					return;
				}
				auto& control = connection->tcp->getControl();
				if (!new_connection && control.state == uni::Network::TCPConnectionState::Established) {
					const auto local_mac = dev.getAddress();
					const stduint ack_len = uni::Network::BuildTCPIPv4Ack(net_buffers.tx, NetFrameBufferSize,
						local_mac, frame.source, ipv4.destination, ipv4, tcp,
						control.local_next_sequence, control.remote_next_sequence,
						TcpReceiveWindow(*connection), net_ipv4_identification++);
					if (!ack_len) {
						plogwarn("[Net] tcp duplicate syn ack build failed");
						return;
					}
					uni::Network::LinkFrameView ack{
						net_buffers.tx,
						ack_len,
					};
					const stdsint sent = SendLinkFrameOrLoopback(dev, ack, ipv4.source);
					if (sent <= 0) plogwarn("[Net] tcp duplicate syn ack send failed");
					return;
				}
				if (control.state != uni::Network::TCPConnectionState::SynReceived) return;
				uint32 initial_sequence = control.local_next_sequence ?
					control.local_next_sequence - 1 : AllocateTcpInitialSequence();
				if (new_connection) {
					connection->tcp->BeginPassiveConnection(
						ipv4.destination, tcp.destination_port, ipv4.source, tcp.source_port,
						tcp, initial_sequence);
				}
				const uint16 peer_mss = uni::Network::TCPReadMSS(tcp);
				if (peer_mss) connection->peer_mss = peer_mss;
				UpdateTcpPeerWindow(*connection, tcp);
				if (!SendTcpSynAck(*connection)) {
					plogwarn("[Net] tcp syn-ack send failed");
				}
				return;
			}
			if (connection && tcp.payload_length) {
				auto& control = connection->tcp->getControl();
				if (!ConsumeTcpPayload(*connection, tcp)) {
					plogwarn("[Net] tcp rx queue full");
					SendTcpAckForSegment(dev, frame, ipv4, tcp,
						control.local_next_sequence, control.remote_next_sequence,
						"[Net] tcp rx full ack", TcpReceiveWindow(*connection));
					return;
				}
				(void)ConsumeOrQueueTcpFin(*connection, tcp);
				const auto local_mac = dev.getAddress();
				const stduint ack_len = uni::Network::BuildTCPIPv4Ack(net_buffers.tx, NetFrameBufferSize,
					local_mac, frame.source, ipv4.destination, ipv4, tcp,
					control.local_next_sequence, control.remote_next_sequence,
					TcpReceiveWindow(*connection), net_ipv4_identification++);
				if (!ack_len) {
					plogwarn("[Net] tcp data ack build failed");
					return;
				}
				uni::Network::LinkFrameView ack{
					net_buffers.tx,
					ack_len,
				};
				const stdsint sent = SendLinkFrameOrLoopback(dev, ack, ipv4.source);
				if (sent <= 0) plogwarn("[Net] tcp data ack send failed");
				return;
			}
			if (tcp.flags & uni::Network::TCPFlagFIN) {
				if (!connection) {
					(void)SendTcpResetForSegment(dev, frame, ipv4, tcp);
					return;
				}
				const auto local_mac = dev.getAddress();
				(void)ConsumeOrQueueTcpFin(*connection, tcp);
				const auto& control = connection->tcp->getControl();
				const stduint ack_len = uni::Network::BuildTCPIPv4Ack(net_buffers.tx, NetFrameBufferSize,
					local_mac, frame.source, ipv4.destination, ipv4, tcp,
					control.local_next_sequence, control.remote_next_sequence,
					TcpReceiveWindow(*connection), net_ipv4_identification++);
				if (!ack_len) {
					plogwarn("[Net] tcp ack build failed");
					return;
				}
				uni::Network::LinkFrameView ack{
					net_buffers.tx,
					ack_len,
				};
				const stdsint sent = SendLinkFrameOrLoopback(dev, ack, ipv4.source);
				if (sent <= 0) plogwarn("[Net] tcp ack send failed");
				if (ShouldReleaseTcpLastAck(*connection, tcp)) {
					const auto context = connection->tcp->getControl().context;
					ReleaseTcpConnection(context);
				}
				return;
			}
			if (connection && (tcp.flags & uni::Network::TCPFlagACK)) {
				if (connection->tcp->AcceptHandshakeAck(tcp)) {
					if (connection->synack_retry_count == 1 && connection->last_synack_tick) {
						UpdateTcpRtt(*connection, tick - connection->last_synack_tick);
					}
					const auto& local = connection->tcp->getControl().context.local;
					auto* listener = FindTcpListener(local.address, local.port);
					if (listener && !EnqueueTcpAccept(*listener, *connection)) {
						plogwarn("[Net] tcp accept queue full");
						SendTcpResetForSegment(dev, frame, ipv4, tcp);
						const auto context = connection->tcp->getControl().context;
						ReleaseTcpConnection(context);
					}
					return;
				}
				if (ShouldReleaseTcpLastAck(*connection, tcp)) {
					const auto context = connection->tcp->getControl().context;
					ReleaseTcpConnection(context);
					return;
				}
				if (connection->active_open &&
					connection->tcp->getControl().state == uni::Network::TCPConnectionState::LastAck &&
					tcp.acknowledgment == connection->tcp->getControl().local_next_sequence) {
					MarkTcpFinAcknowledged(*connection);
				}
				return;
			}
		}
		if (connection && tcp.payload_length) {
			auto& control = connection->tcp->getControl();
			if (!ConsumeTcpPayload(*connection, tcp)) {
				plogwarn("[Net] tcp rx queue full");
				SendTcpAckForSegment(dev, frame, ipv4, tcp,
					control.local_next_sequence, control.remote_next_sequence,
					"[Net] tcp rx full ack", TcpReceiveWindow(*connection));
				return;
			}
			(void)ConsumeOrQueueTcpFin(*connection, tcp);
			SendTcpAckForSegment(dev, frame, ipv4, tcp,
				control.local_next_sequence, control.remote_next_sequence,
				"[Net] tcp data ack", TcpReceiveWindow(*connection));
			return;
		}
		if (connection && (tcp.flags & uni::Network::TCPFlagFIN)) {
			(void)ConsumeOrQueueTcpFin(*connection, tcp);
			auto& control = connection->tcp->getControl();
			SendTcpAckForSegment(dev, frame, ipv4, tcp,
				control.local_next_sequence, control.remote_next_sequence,
				"[Net] tcp ack", TcpReceiveWindow(*connection));
			if (ShouldReleaseTcpLastAck(*connection, tcp)) {
				const auto context = connection->tcp->getControl().context;
				ReleaseTcpConnection(context);
			}
			return;
		}
		if (connection && (tcp.flags & uni::Network::TCPFlagACK)) {
			if (ShouldReleaseTcpLastAck(*connection, tcp)) {
				const auto context = connection->tcp->getControl().context;
				ReleaseTcpConnection(context);
				return;
			}
			if (connection->active_open &&
				connection->tcp->getControl().state == uni::Network::TCPConnectionState::LastAck &&
				tcp.acknowledgment == connection->tcp->getControl().local_next_sequence) {
				MarkTcpFinAcknowledged(*connection);
			}
			return;
		}
		SendTcpResetForSegment(dev, frame, ipv4, tcp);
	}

	bool IsDhcpClientIPv4Packet(const uni::Network::IPv4PacketView& ipv4) {
		if (ipv4.protocol != uint8(uni::Network::IPv4Protocol::UDP)) return false;
		if (!ipv4.payload || ipv4.payload_length < uni::Network::UDPHeaderLength) return false;
		const auto* udp = reinterpret_cast<const uni::Network::UDPHeader*>(ipv4.payload);
		return uni::Network::EthernetRead16(udp->destination_port) == uni::Network::DHCPClientPort;
	}

	void HandleIPv4FrameByProtocol(uni::Network::LinkDevice& dev, const uni::Network::EthernetFrameView& frame) {
		uni::Network::IPv4PacketView ipv4{};
		if (!uni::Network::ParseIPv4Packet(frame, ipv4)) {
			net_stats.rx_malformed++;
			plogwarn("[Net] ipv4 malformed");
			return;
		}
		net_stats.rx_ipv4++;
		if (IsDhcpClientIPv4Packet(ipv4)) {
			if (!frame.source.isZero() && !(frame.source.octet[0] & 1U) &&
				net_dhcp.enabled && net_dhcp.client && net_dhcp.device == &dev &&
				(frame.destination.isBroadcast() || DhcpSameMAC(frame.destination, dev.getAddress()))) {
				net_dhcp.client->Poll(NetMilliseconds());
				if (net_dhcp.client->Input(ipv4)) {
					const auto accepted = net_dhcp.client->getState();
					if (accepted == uni::Network::DHCPClientState::Requesting) ++net_stats.dhcp_offer_rx;
					if (accepted == uni::Network::DHCPClientState::Checking ||
						accepted == uni::Network::DHCPClientState::Bound) ++net_stats.dhcp_ack_rx;
					if (accepted == uni::Network::DHCPClientState::Nak) ++net_stats.dhcp_nak_rx;
					RequestNetTimerRefresh();
				}
			}
			return;
		}
		if (!IsIPv4LocalAddress(ipv4.destination) && !IsIPv4Broadcast(ipv4.destination) &&
			!IsDhcpClientIPv4Packet(ipv4)) return;
		switch (uni::Network::IPv4Protocol(ipv4.protocol)) {
		case uni::Network::IPv4Protocol::ICMP:
			HandleICMPv4Frame(dev, frame, ipv4);
			return;
		case uni::Network::IPv4Protocol::UDP:
			DispatchUDPFrame(dev, frame, ipv4);
			return;
		case uni::Network::IPv4Protocol::TCP:
			HandleTCPv4Frame(dev, frame, ipv4);
			return;
		default:
			return;
		}
	}

	void DispatchEthernetFrame(uni::Network::LinkDevice& dev, const uni::Network::EthernetFrameView& frame) {
		NetIPv4Guard ipv4_guard;
		// LogEthernetFrame(dev, frame);
		switch (uni::Network::EthernetType(frame.type)) {
		case uni::Network::EthernetType::ARP:
			HandleArpFrame(dev, frame);
			return;
		case uni::Network::EthernetType::IPv4:
			HandleIPv4FrameByProtocol(dev, frame);
			return;
		case uni::Network::EthernetType::Experiment:
			return;
		default:
			return;
		}
	}

	void DispatchLinkFrameRaw(uni::Network::LinkDevice& dev, const void* data, stduint length) {
		if (!data || !length) return;
		net_stats.rx_frames++;
		uni::Network::LinkFrameView raw_frame{
			data,
			length,
		};
		uni::Network::EthernetFrameView eth_frame{};
		if (!uni::Network::ParseEthernetFrame(raw_frame, eth_frame)) {
			net_stats.rx_malformed++;
			plogwarn("[Net] rx dev=%s malformed ethernet len=%u",
				dev.getName() ? dev.getName() : "(unnamed)",
				(unsigned)length);
			return;
		}
		DispatchEthernetFrame(dev, eth_frame);
	}

	void DispatchLinkFrame(uni::Network::LinkDevice& dev, const void* data, stduint length) {
		if (!data || !length || length > NetworkDriverFrameCapacity) return;
		if (!(net_fault.state.flags & syscall_net_fault_rx) || !FaultFrameMatches(data, length)) {
			DispatchLinkFrameRaw(dev, data, length);
			return;
		}
		const uint32 sequence = ++net_fault.state.rx_seen;
		if (FaultRuleMatches(net_fault.state.drop_every, sequence)) {
			net_fault.state.rx_dropped++;
			return;
		}
		const uint8* frame_data = nullptr;
		stduint frame_length = 0;
		if (!PrepareFaultFrame(true, data, length, frame_data, frame_length)) return;
		if (net_fault.rx_held.valid) {
			DispatchLinkFrameRaw(dev, frame_data, frame_length);
			ReleaseFaultRxFrame();
			if (FaultRuleMatches(net_fault.state.duplicate_every, sequence)) {
				net_fault.state.rx_duplicated++;
				DispatchLinkFrameRaw(dev, frame_data, frame_length);
			}
			return;
		}
		if (FaultRuleMatches(net_fault.state.reorder_every, sequence) &&
			HoldFaultFrame(net_fault.rx_held, dev, frame_data, frame_length)) {
			net_fault.state.rx_reordered++;
			return;
		}
		DispatchLinkFrameRaw(dev, frame_data, frame_length);
		if (FaultRuleMatches(net_fault.state.duplicate_every, sequence)) {
			net_fault.state.rx_duplicated++;
			DispatchLinkFrameRaw(dev, frame_data, frame_length);
		}
	}

	void PollLinkDevices() {
#if defined(_MCU_STM32H7x)
		(void)EthernetPollLink();
#endif
		auto* default_device = FindDefaultLinkDevice();
		if (default_device != net_previous_default_link) {
			net_previous_default_link = default_device;
			if (default_device && default_device != &net_remote_link_device)
				(void)StartDhcpDiscovery();
		}
		if (!net_buffers.rx) return;
		for0(device_index, net_link_device_count) {
			auto* device = net_link_devices[device_index];
			if (!device || device == &net_remote_link_device ||
				device->getLinkState() != uni::Network::LinkState::Up) continue;
			for (unsigned packet = 0; packet < 8; ++packet) {
				uni::Network::LinkMutableFrameView frame{net_buffers.rx, NetFrameBufferSize, 0};
				const stdsint received = device->Receive(frame);
				if (received <= 0) break;
				if (frame.length > NetFrameBufferSize) break;
				DispatchLinkFrame(*device, frame.data, frame.length);
			}
		}
	}

	void RegisterConfiguredEthernet() {
#if defined(_MCU_STM32H7x)
		if (net_local_eth_registration_attempted || !net_buffers.IsReady()) return;
		if (!EthernetResetBusReady()) {
			if (!net_eth_bus_retry_armed) {
				net_eth_bus_retry_armed = Systime::AppendDriverMessage(
					maxof(stduint(1), CONFIG_SysTickFreq / 4), Task_Net_Serv,
					_IMM(NetworkMsg::TIMER_REFRESH), 0);
			}
			return;
		}
		net_eth_bus_retry_armed = false;
		net_local_eth_registration_attempted = true;
		if (!EthernetRegisterLinkDevice()) plogwarn("[Net] ETH link-device registration failed");
#endif
	}

	void RegisterBuiltinUdpPorts() {
		if (!RegisterUdpPortHandler(NetUdpEchoPort, HandleUdpEchoDatagram)) {
			plogwarn("[Net] udp echo port registration failed");
		}
		if (!RegisterUdpPortHandler(uni::Network::DHCPClientPort, HandleDhcpClientDatagram)) {
			plogwarn("[Net] dhcp client port registration failed");
		}
	}

	bool NetServiceHandleAttach(stduint sig_src, const FMT_NetworkMsg_DRV_ATTACH& attach) {
		ProcessBlock* safe_pb = ProcessBlock::Acquire(sig_src);
		if (!safe_pb) return false;
		const bool allowed = safe_pb->ring == RING_S;
		ProcessBlock::Release(safe_pb);
		if (!allowed) return false;
		if (attach.version != NetworkDriverProtocolVersion || !attach.mtu) return false;

		net_remote_link.owner_tid = sig_src;
		net_remote_link.dev_handle = attach.dev_handle;
		net_remote_link.caps = attach.caps;
		net_remote_link.mtu = attach.mtu;
		for0(i, numsof(net_remote_link.mac.octet)) net_remote_link.mac.octet[i] = attach.mac[i];
		net_remote_link.state = attach.link_state ? uni::Network::LinkState::Up : uni::Network::LinkState::Down;
		MemSet(net_remote_link.name, 0, sizeof(net_remote_link.name));
		for0(i, NetworkDriverNameCapacity - 1) {
			net_remote_link.name[i] = attach.name[i];
			if (!attach.name[i]) break;
		}
		if (!net_remote_link.registered) {
			if (!Devsman::RegisterLinkDevice(&net_remote_link_device)) return false;
			net_remote_link.registered = true;
		}
		ploginfo("[Net] attached driver %s tid=%u mtu=%u",
			net_remote_link.name[0] ? net_remote_link.name : "(unnamed)",
			(unsigned)sig_src, (unsigned)attach.mtu);
		if (net_remote_link.state == uni::Network::LinkState::Up) {
			net_previous_default_link = &net_remote_link_device;
			(void)StartDhcpDiscovery();
		}
		return true;
	}

	void NetServiceHandleDetach(stduint sig_src) {
		NetIPv4Guard ipv4_guard;
		if (net_remote_link.owner_tid != sig_src) return;
		ApplyStaticIPv4Config();
		net_remote_link.owner_tid = 0;
		net_remote_link.dev_handle = 0;
		net_remote_link.caps = 0;
		net_remote_link.mtu = 0;
		net_remote_link.state = uni::Network::LinkState::Down;
		MemSet(&net_remote_link.mac, 0, sizeof(net_remote_link.mac));
		MemSet(net_remote_link.name, 0, sizeof(net_remote_link.name));
	}

	void NetServiceHandleMessage() {
		if (!EnsureNetServiceBuffers()) {
			plogwarn("[Net] frame buffer allocation failed");
			syscall(syscall_t::REST, 1, 10);
			return;
		}
		RegisterConfiguredEthernet();
		stduint sig_type = 0;
		stduint sig_src = 0;
		auto* msgbuf = net_buffers.driver_frame;
		if (sysrecv(ANYPROC, msgbuf, sizeof(*msgbuf), &sig_type, &sig_src)) return;
		stdsint ret = -1;
		switch (NetworkMsg(sig_type)) {
		case NetworkMsg::DRV_ATTACH:
			ret = NetServiceHandleAttach(sig_src, *reinterpret_cast<FMT_NetworkMsg_DRV_ATTACH*>(msgbuf)) ? 0 : -1;
			syssend_async(sig_src, &ret, sizeof(ret));
			ProcessNetTimers();
			ArmNetServiceTimer();
			return;
		case NetworkMsg::DRV_DETACH:
			NetServiceHandleDetach(sig_src);
			ret = 0;
			syssend_async(sig_src, &ret, sizeof(ret));
			ProcessNetTimers();
			ArmNetServiceTimer();
			return;
		case NetworkMsg::DRV_RX:
			if (sig_src == net_remote_link.owner_tid && msgbuf->length <= NetworkDriverFrameCapacity) {
				DispatchLinkFrame(net_remote_link_device, msgbuf->data, msgbuf->length);
			}
			else {
				plogwarn("[Net] driver rx rejected src=%u owner=%u len=%u",
					(unsigned)sig_src, (unsigned)net_remote_link.owner_tid, (unsigned)msgbuf->length);
			}
			ProcessNetTimers();
			ArmNetServiceTimer();
			return;
		case NetworkMsg::TIMER_REFRESH:
			net_eth_bus_retry_armed = false;
			RegisterConfiguredEthernet();
			ProcessNetTimers();
			ArmNetServiceTimer();
			return;
		case NetworkMsg::TIMER_EXPIRED: {
			stduint generation = 0;
			MemCopyN(&generation, msgbuf, sizeof(generation));
			if (net_timer_armed && generation == net_timer_generation) {
				net_timer_armed = false;
				net_timer_deadline = 0;
				ProcessNetTimers();
				RegisterConfiguredEthernet();
				PollLinkDevices();
				if (net_link_device_count)
					net_link_poll_deadline = tick.load() + maxof(stduint(1), Systime::GetTickFrequency() / 1000);
			}
			ArmNetServiceTimer();
			return;
		}
		default:
			syssend_async(sig_src, &ret, sizeof(ret));
			return;
		}
	}
}

bool Devsman::RegisterLinkDevice(uni::Network::LinkDevice* device) {
		NetIPv4Guard ipv4_guard;
	if (!device) return false;
	for0(i, net_link_device_count) {
		if (net_link_devices[i] == device) return true;
	}
	if (net_link_device_count >= NetLinkDeviceCapacity) return false;
	net_link_devices[net_link_device_count++] = device;
	if (!net_link_poll_deadline) {
		const stduint interval = maxof(stduint(1), Systime::GetTickFrequency() / 1000);
		net_link_poll_deadline = tick.load() + interval;
	}
	ploginfo("[Net] registered link device %s mtu=%u",
		device->getName() ? device->getName() : "(unnamed)",
		(unsigned)device->getMtu());
	return true;
}

void Devsman::CancelSocketWait(::ThreadBlock* th) {
	if (!th) return;
	bool old_if = net_socket_wait_lock.Acquire();
	for0(i, NetTcpListenCapacity) {
		RemoveSocketWaiter(net_tcp_listeners[i].accept_waiters,
			net_tcp_listeners[i].accept_waiter_count, th);
	}
	for0(i, NetTcpConnectionCapacity) {
		RemoveSocketWaiter(net_tcp_connections[i].rx_waiters,
			net_tcp_connections[i].rx_waiter_count, th);
	}
	for0(i, net_udp_inbox_count) {
		RemoveSocketWaiter(net_udp_inboxes[i].read_waiters,
			net_udp_inboxes[i].read_waiter_count, th);
	}
	net_socket_wait_lock.Release(old_if);
}

stduint Devsman::LinkDeviceCount() {
	return net_link_device_count;
}

uni::Network::LinkDevice* Devsman::GetLinkDevice(stduint index) {
	return index < net_link_device_count ? net_link_devices[index] : nullptr;
}

bool Devsman::OpenUdpPort(uint16 port) {
	if (!port) return false;
	bool old_if = net_socket_wait_lock.Acquire();
	auto handler = FindUdpPortHandler(port);
	const bool opened = handler == HandleUdpInboxDatagram && FindUdpInbox(port) != nullptr;
	net_socket_wait_lock.Release(old_if);
	if (handler) return opened;
	return BindUdpPort(port);
}

bool Devsman::BindUdpPort(uint16 port) {
	stduint inbox_id = stduint(-1);
	return BindUdpPort(port, false, inbox_id);
}

bool Devsman::BindUdpPort(uint16 port, bool reuse_address, stduint& inbox_id) {
	uni::Network::IPv4Address any{};
	return BindUdpPort(any, port, reuse_address, inbox_id);
}

bool Devsman::BindUdpPort(const uni::Network::IPv4Address& local_address,
	uint16 port, bool reuse_address, stduint& inbox_id) {
	inbox_id = stduint(-1);
	if (!port) return false;
	auto* entries = (uni::Network::UDPDatagramContext*)mempool.allocate(
		sizeof(uni::Network::UDPDatagramContext) * NetUdpInboxDepth, 4);
	auto* payloads = (uint8*)mempool.allocate(NetUdpInboxPayloadSize * NetUdpInboxDepth, 12);
	if (!entries || !payloads) {
		if (entries) mempool.deallocate(entries);
		if (payloads) mempool.deallocate(payloads);
		return false;
	}
	bool success = false;
	bool old_if = net_socket_wait_lock.Acquire();
	do {
		auto handler = FindUdpPortHandler(port);
		if (handler && handler != HandleUdpInboxDatagram) break;
		bool overlap = false;
		for0(i, net_udp_inbox_count) {
			const auto& existing = net_udp_inboxes[i];
			if (existing.port == port && IPv4BindAddressOverlaps(existing.local_address, local_address)) {
				if (!reuse_address || !existing.reuse_address) { overlap = true; break; }
			}
		}
		if (overlap) break;
		auto* inbox = AllocateUdpInbox(local_address, port, reuse_address, entries, payloads);
		if (!inbox) break;
		if (!handler && !RegisterUdpPortHandler(port, HandleUdpInboxDatagram)) {
			inbox->queue.setBuffer(nullptr, 0, nullptr, 0);
			inbox->entries = nullptr;
			inbox->payloads = nullptr;
			inbox->port = 0;
			--net_udp_inbox_count;
			break;
		}
		inbox_id = inbox->id;
		success = true;
	} while (false);
	net_socket_wait_lock.Release(old_if);
	if (!success) {
		mempool.deallocate(entries);
		mempool.deallocate(payloads);
	}
	return success;
}

bool Devsman::AllocateUdpPort(uint16& port) {
	stduint inbox_id = stduint(-1);
	return AllocateUdpPort(port, inbox_id);
}

bool Devsman::AllocateUdpPort(uint16& port, stduint& inbox_id) {
	uni::Network::IPv4Address any{};
	return AllocateUdpPort(any, port, inbox_id);
}

bool Devsman::AllocateUdpPort(const uni::Network::IPv4Address& local_address,
	uint16& port, stduint& inbox_id) {
	inbox_id = stduint(-1);
	if (port && !IsUdpPortAvailable(local_address, port)) return false;
	if (port) return BindUdpPort(local_address, port, false, inbox_id);
	for (uint32 candidate = NetUdpEphemeralPortBegin; candidate <= NetUdpEphemeralPortEnd; candidate++) {
		const uint16 trial = uint16(candidate);
		if (!IsUdpPortAvailable(local_address, trial)) continue;
		if (!BindUdpPort(local_address, trial, false, inbox_id)) continue;
		port = trial;
		return true;
	}
	return false;
}

bool Devsman::CloseUdpPort(uint16 port) {
	bool old_if = net_socket_wait_lock.Acquire();
	auto* inbox = FindUdpInbox(port);
	const stduint id = inbox ? inbox->id : 0;
	net_socket_wait_lock.Release(old_if);
	return id && ReleaseUdpInbox(port, id);
}

bool Devsman::CloseUdpPort(uint16 port, stduint inbox_id) {
	return port && ReleaseUdpInbox(port, inbox_id);
}

bool Devsman::ListenTcpPort(uint16 port, stduint backlog) {
	NetIPv4Guard ipv4_guard;
	uni::Network::IPv4Address any{};
	return ListenTcpPort(any, port, backlog);
}

bool Devsman::ListenTcpPort(const uni::Network::IPv4Address& local_address,
	uint16 port, stduint backlog) {
	NetIPv4Guard ipv4_guard;
	if (!port) return false;
	if (!IsTcpLocalPortAvailable(local_address, port)) return false;
	for0(i, NetTcpListenCapacity) {
		if (net_tcp_listeners[i].port) continue;
		auto* tcp = net_tcp_listeners[i].tcp;
		net_tcp_listeners[i] = {};
		net_tcp_listeners[i].tcp = tcp;
		net_tcp_listeners[i].local_address = local_address;
		net_tcp_listeners[i].port = port;
		net_tcp_listeners[i].backlog = backlog;
		if (EnsureTcpListenerObject(net_tcp_listeners[i], backlog)) return true;
		net_tcp_listeners[i].port = 0;
		return false;
	}
	return false;
}

bool Devsman::CloseTcpPort(uint16 port) {
	NetIPv4Guard ipv4_guard;
	uni::Network::IPv4Address any{};
	return CloseTcpPort(any, port);
}

bool Devsman::CloseTcpPort(const uni::Network::IPv4Address& local_address, uint16 port) {
	NetIPv4Guard ipv4_guard;
	for0(i, NetTcpListenCapacity) {
		if (net_tcp_listeners[i].port != port) continue;
		if (!(net_tcp_listeners[i].local_address == local_address)) continue;
		WakeTcpAcceptWaiters(net_tcp_listeners[i]);
		ReleaseTcpConnectionsByLocalPort(local_address, port);
		auto* tcp = net_tcp_listeners[i].tcp;
		net_tcp_listeners[i] = {};
		net_tcp_listeners[i].tcp = tcp;
		if (net_tcp_listeners[i].tcp) {
			net_tcp_listeners[i].tcp->Reset();
			net_tcp_listeners[i].tcp->setAcceptQueue(net_tcp_listeners[i].pending, NetTcpAcceptQueueDepth);
		}
		net_stats.tcp_listener_close++;
		return true;
	}
	return false;
}

bool Devsman::AllocateTcpPort(const uni::Network::IPv4Address& local_address, uint16& port) {
	return AllocateTcpEphemeralPort(local_address, port);
}

bool Devsman::IsTcpPortListening(uint16 port) {
	return FindTcpListener(port) != nullptr;
}

bool Devsman::IsTcpPortListening(const uni::Network::IPv4Address& local_address, uint16 port) {
	return FindTcpListener(local_address, port) != nullptr;
}

bool Devsman::WaitTcpAccept(uint16 port) {
	uni::Network::IPv4Address any{};
	return WaitTcpAccept(any, port);
}

bool Devsman::WaitTcpAccept(const uni::Network::IPv4Address& local_address, uint16 port) {
	auto* listener = FindTcpListener(local_address, port);
	if (!listener) return false;
	if (listener->tcp && listener->tcp->getPendingAcceptCount()) return true;
	auto* th = Taskman::CurrentTB();
	if (!th) return false;
	if (!AddTcpAcceptWaiter(*listener, th)) return false;
	if (listener->tcp && listener->tcp->getPendingAcceptCount()) {
		Devsman::CancelSocketWait(th);
		return true;
	}
	if (SocketInterrupted(th)) {
		Devsman::CancelSocketWait(th);
		return false;
	}
	th->Block(ThreadBlock::BlockReason::BR_RecvSock);
	if (th->state != ThreadBlock::State::Pended) {
		Devsman::CancelSocketWait(th);
		return true;
	}
	if (SocketInterrupted(th)) {
		Devsman::CancelSocketWait(th);
		th->Unblock(ThreadBlock::BlockReason::BR_RecvSock);
		return false;
	}
	Taskman::Schedule(true);
	listener = FindTcpListener(local_address, port);
	return listener && listener->tcp && listener->tcp->getPendingAcceptCount() != 0;
}

bool Devsman::HasTcpAccept(uint16 port) {
	uni::Network::IPv4Address any{};
	return HasTcpAccept(any, port);
}

bool Devsman::HasTcpAccept(const uni::Network::IPv4Address& local_address, uint16 port) {
	auto* listener = FindTcpListener(local_address, port);
	return listener && listener->tcp && listener->tcp->getPendingAcceptCount() != 0;
}

stdsint Devsman::AcceptTcpConnection(uint16 port, uni::Network::TCPConnectionContext& context) {
	uni::Network::IPv4Address any{};
	return AcceptTcpConnection(any, port, context);
}

stdsint Devsman::AcceptTcpConnection(const uni::Network::IPv4Address& local_address,
	uint16 port, uni::Network::TCPConnectionContext& context) {
	auto* listener = FindTcpListener(local_address, port);
	if (!listener) return -1;
	if (!DequeueTcpAccept(*listener, context)) return 0;
	net_stats.tcp_accept++;
	return 1;
}

stdsint Devsman::StartTcpConnect(const uni::Network::IPv4Address& target_ip,
	uint16 destination_port, uint16& source_port, uni::Network::TCPConnectionContext& context) {
	NetIPv4Guard ipv4_guard;
	return StartTcpConnect(net_config.ipv4_address, target_ip, destination_port, source_port, context);
}

stdsint Devsman::StartTcpConnect(const uni::Network::IPv4Address& local_ip,
	const uni::Network::IPv4Address& target_ip,
	uint16 destination_port, uint16& source_port, uni::Network::TCPConnectionContext& context) {
	NetIPv4Guard ipv4_guard;
	if (target_ip.isZero() || !destination_port) {
		NoteTcpConnectFailure(NetErrDestinationRequired);
		return -NetErrDestinationRequired;
	}
	const auto effective_local = local_ip.isZero() ? net_config.ipv4_address : local_ip;
	if (effective_local.isZero()) {
		NoteTcpConnectFailure(NetErrNetworkUnreachable);
		return -NetErrNetworkUnreachable;
	}
	if (!AllocateTcpEphemeralPort(effective_local, source_port)) {
		NoteTcpConnectFailure(NetErrAddressInUse);
		return -NetErrAddressInUse;
	}
	auto* connection = AllocateTcpConnection(effective_local, source_port,
		target_ip, destination_port);
	if (!connection || !connection->tcp) {
		NoteTcpConnectFailure(NetErrNoBuffer);
		return -NetErrNoBuffer;
	}
	connection->active_open = true;
	auto& control = connection->tcp->getControl();
	const uint32 initial_sequence = AllocateTcpInitialSequence();
	control.local_next_sequence = initial_sequence + 1;
	control.remote_next_sequence = 0;
	control.state = uni::Network::TCPConnectionState::SynReceived;
	connection->connect_started_tick = tick;
	context = control.context;
	if (!SendTcpSyn(*connection)) {
		const int error = connection->connect_error ? connection->connect_error : NetErrHostUnreachable;
		ReleaseTcpConnection(context);
		NoteTcpConnectFailure(error);
		return -error;
	}
	RequestNetTimerRefresh();
	return 1;
}

stdsint Devsman::CheckTcpConnect(const uni::Network::TCPConnectionContext& context) {
	NetIPv4Guard ipv4_guard;
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	if (!connection || !connection->tcp) {
		const int error = ConsumeTcpConnectError(context);
		if (error) return -error;
		NoteTcpConnectFailure(NetErrConnectionRefused);
		return -NetErrConnectionRefused;
	}
	if (IsTcpConnectReady(*connection)) return 1;
	if (connection->connect_error) {
		const int error = connection->connect_error;
		ReleaseTcpConnection(context);
		NoteTcpConnectFailure(error);
		return -error;
	}
	if (connection->reset_received) {
		const int error = connection->connect_error ? connection->connect_error : NetErrConnectionRefused;
		ReleaseTcpConnection(context);
		NoteTcpConnectFailure(error);
		return -error;
	}
	if (IsTcpConnectExpired(*connection)) {
		const int error = connection->connect_error ? connection->connect_error :
			((connection->syn_sent || connection->arp_resolved) ? NetErrTimedOut : NetErrHostUnreachable);
		RecordTcpConnectError(context, error);
		net_stats.tcp_connect_timeout++;
		ReleaseTcpConnection(context);
		NoteTcpConnectFailure(error);
		return -error;
	}
	if (ShouldRetryTcpConnect(*connection) && !SendTcpSyn(*connection)) {
		const int error = connection->connect_error ? connection->connect_error : NetErrHostUnreachable;
		ReleaseTcpConnection(context);
		NoteTcpConnectFailure(error);
		return -error;
	}
	return IsTcpConnectReady(*connection) ? 1 : 0;
}

bool Devsman::CancelTcpConnect(const uni::Network::TCPConnectionContext& context, int error) {
	NetIPv4Guard ipv4_guard;
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	if (!connection || !connection->tcp || IsTcpConnectReady(*connection)) return false;
	if (error) {
		RecordTcpConnectError(context, error);
		if (error == NetErrTimedOut) net_stats.tcp_connect_timeout++;
		NoteTcpConnectFailure(error);
	}
	const bool released = ReleaseTcpConnection(context);
	if (released) RequestNetTimerRefresh();
	return released;
}

stdsint Devsman::ConnectTcp(const uni::Network::IPv4Address& target_ip,
	uint16 destination_port, uint16& source_port, uni::Network::TCPConnectionContext& context) {
	return ConnectTcp(net_config.ipv4_address, target_ip, destination_port, source_port, context);
}

stdsint Devsman::ConnectTcp(const uni::Network::IPv4Address& local_ip,
	const uni::Network::IPv4Address& target_ip,
	uint16 destination_port, uint16& source_port, uni::Network::TCPConnectionContext& context) {
	const stdsint started = StartTcpConnect(local_ip, target_ip, destination_port, source_port, context);
	if (started <= 0) return started;
	for (;;) {
		const stdsint status = CheckTcpConnect(context);
		if (status != 0) return status;
		syscall(syscall_t::REST, 1, 10);
	}
}

bool Devsman::ShutdownTcpWrite(const uni::Network::TCPConnectionContext& context) {
	NetIPv4Guard ipv4_guard;
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	if (!connection || !connection->tcp) return false;
	if (connection->tx_shutdown) return true;
	if (connection->reset_received) {
		const bool released = ReleaseTcpConnection(context);
		if (released) RequestNetTimerRefresh();
		return released;
	}
	if (connection->connect_error || connection->keepalive_timeout || IsTcpTxRetryExhausted(*connection)) {
		const bool released = ReleaseTcpConnection(context);
		if (released) RequestNetTimerRefresh();
		return released;
	}
	if (!StartTcpWriteFin(*connection)) return false;
	connection->tx_shutdown = true;
	RequestNetTimerRefresh();
	return true;
}

bool Devsman::CloseTcpConnection(const uni::Network::TCPConnectionContext& context) {
	NetIPv4Guard ipv4_guard;
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	if (!connection || !connection->tcp) return false;
	connection->orphaned = true;
	if (connection->close_phase == NetTcpClosePhase::Closed) {
		const bool released = ReleaseTcpConnection(context);
		if (released) RequestNetTimerRefresh();
		return released;
	}
	if (connection->reset_received || connection->keepalive_timeout || connection->connect_error ||
		IsTcpTxRetryExhausted(*connection)) {
		const bool released = ReleaseTcpConnection(context);
		if (released) RequestNetTimerRefresh();
		return released;
	}
	return ShutdownTcpWrite(context);
}

bool Devsman::WaitTcpReceive(const uni::Network::TCPConnectionContext& context) {
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	if (!connection) return false;
	if (IsTcpReceiveReady(*connection)) return true;
	auto* th = Taskman::CurrentTB();
	if (!th) return false;
	if (!AddTcpRxReader(*connection, th)) return false;
	if (IsTcpReceiveReady(*connection)) {
		Devsman::CancelSocketWait(th);
		return true;
	}
	if (SocketInterrupted(th)) {
		Devsman::CancelSocketWait(th);
		return false;
	}
	th->Block(ThreadBlock::BlockReason::BR_RecvSock);
	if (th->state != ThreadBlock::State::Pended) {
		Devsman::CancelSocketWait(th);
		return true;
	}
	if (SocketInterrupted(th)) {
		Devsman::CancelSocketWait(th);
		th->Unblock(ThreadBlock::BlockReason::BR_RecvSock);
		return false;
	}
	Taskman::Schedule(true);
	connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	return connection && IsTcpReceiveReady(*connection);
}

bool Devsman::HasTcpReceive(const uni::Network::TCPConnectionContext& context) {
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	return connection && IsTcpReceiveReady(*connection);
}

bool Devsman::IsTcpReceiveClosed(const uni::Network::TCPConnectionContext& context) {
		NetIPv4Guard ipv4_guard;
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	if (!connection || !connection->tcp) return true;
	if (connection->reset_received) return false;
	return !(connection->tcp ? connection->tcp->getReceiveSize() : 0) && IsTcpPeerFinClosed(*connection);
}

bool Devsman::HasTcpError(const uni::Network::TCPConnectionContext& context) {
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	return connection && (connection->reset_received || connection->connect_error ||
		connection->keepalive_timeout || IsTcpTxRetryExhausted(*connection));
}

int Devsman::TcpErrorCode(const uni::Network::TCPConnectionContext& context) {
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	if (!connection || !connection->tcp) return NetErrConnectionReset;
	if (connection->reset_received) return NetErrConnectionReset;
	if (connection->keepalive_timeout) return NetErrTimedOut;
	if (IsTcpTxRetryExhausted(*connection)) return NetErrTimedOut;
	if (connection->connect_error) return connection->connect_error;
	if (connection->close_phase == NetTcpClosePhase::Reset) return NetErrConnectionReset;
	return 0;
}

bool Devsman::IsTcpSendClosed(const uni::Network::TCPConnectionContext& context) {
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	if (!connection || !connection->tcp) return true;
	if (connection->reset_received || connection->keepalive_timeout || connection->connect_error) return true;
	if (connection->tx_shutdown) return true;
	if (connection->close_phase != NetTcpClosePhase::None) return true;
	if (connection->tcp->getControl().state == uni::Network::TCPConnectionState::LastAck) return true;
	return false;
}

bool Devsman::HasTcpSendSpace(const uni::Network::TCPConnectionContext& context) {
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	if (!connection || !connection->tcp) return false;
	if (connection->reset_received) return false;
	if (connection->keepalive_timeout || connection->connect_error) return false;
	if (connection->tx_shutdown) return false;
	if (connection->close_phase != NetTcpClosePhase::None) return false;
	if (connection->tcp->getControl().state == uni::Network::TCPConnectionState::LastAck) return false;
	return connection->tcp->getTransmitCount() < NetTcpTxPendingCapacity && !IsTcpTxRetryExhausted(*connection);
}

bool Devsman::ConfigureTcpKeepAlive(const uni::Network::TCPConnectionContext& context,
	bool enabled, stduint idle_ticks, stduint interval_ticks, stduint probe_limit) {
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	if (!connection || !connection->tcp || !idle_ticks || !interval_ticks || !probe_limit) return false;
	connection->keepalive_enabled = enabled;
	connection->keepalive_idle_ticks = idle_ticks;
	connection->keepalive_interval_ticks = interval_ticks;
	connection->keepalive_probe_limit = probe_limit;
	connection->last_keepalive_tick = 0;
	connection->keepalive_probe_count = 0;
	RequestNetTimerRefresh();
	return true;
}

bool Devsman::ShutdownTcpReceive(const uni::Network::TCPConnectionContext& context) {
		NetIPv4Guard ipv4_guard;
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	if (!connection || !connection->tcp) return false;
	connection->rx_shutdown = true;
	ClearTcpReceiveBuffers(*connection);
	WakeTcpRxReaders(*connection);
	return true;
}

stdsint Devsman::ReceiveTcp(const uni::Network::TCPConnectionContext& context, void* payload, stduint capacity) {
		NetIPv4Guard ipv4_guard;
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	if (!connection) return -1;
	if ((connection->tcp ? connection->tcp->getReceiveSize() : 0)) return DequeueTcpRx(*connection, payload, capacity);
	if (connection->rx_shutdown) return 0;
	if (connection->reset_received) return -1;
	if (connection->keepalive_timeout) return -1;
	if (connection->connect_error) return -1;
	return DequeueTcpRx(*connection, payload, capacity);
}

stdsint Devsman::SendTcp(const uni::Network::TCPConnectionContext& context, const void* payload, stduint length) {
		NetIPv4Guard ipv4_guard;
	auto* connection = FindTcpConnection(context.local.address, context.local.port,
		context.remote.address, context.remote.port);
	if (!connection || !connection->tcp) return -1;
	if (connection->reset_received) return -1;
	if (connection->keepalive_timeout) return -1;
	if (connection->connect_error) return -1;
	if (connection->tx_shutdown) return -1;
	if (connection->close_phase != NetTcpClosePhase::None) return -1;
	if (connection->tcp->getControl().state == uni::Network::TCPConnectionState::LastAck) return -1;
	if (!length) return 0;
	if (!payload) return -1;
	if (!PrepareTcpTransmit(*connection)) {
		plogwarn("[Net] send tcp tx buffer unavailable");
		return -1;
	}
	stduint chunk_capacity = NetTcpSendMss(*connection);
	if (!chunk_capacity) return -1;
	const stduint buffer_capacity = NetFrameBufferSize - uni::Network::TCPMinHeaderLength;
	if (chunk_capacity > buffer_capacity) chunk_capacity = buffer_capacity;
	const auto* bytes = reinterpret_cast<const uint8*>(payload);
	stduint total = 0;
	bool timer_refresh_sent = false;
	while (total < length) {
		while (connection->tcp->getTransmitCount() >= NetTcpTxPendingCapacity) {
			if (IsTcpTxRetryExhausted(*connection)) return total ? stdsint(total) : -1;
			PollPublicIPv4();
			ProcessTcpControlTimers();
			connection = FindTcpConnection(context.local.address, context.local.port,
				context.remote.address, context.remote.port);
			if (!connection || !connection->tcp) return total ? stdsint(total) : -1;
			if (connection->reset_received) return total ? stdsint(total) : -1;
			if (connection->keepalive_timeout || connection->connect_error ||
				connection->tx_shutdown) return total ? stdsint(total) : -1;
			if (connection->close_phase != NetTcpClosePhase::None) return total ? stdsint(total) : -1;
			if (connection->tcp->getControl().state == uni::Network::TCPConnectionState::LastAck) {
				return total ? stdsint(total) : -1;
			}
			if (connection->tcp->getTransmitCount() < NetTcpTxPendingCapacity) break;
			return stdsint(total);
		}
		if (!EnsureTcpTxStorage(*connection)) return total ? stdsint(total) : -1;
		const stduint remaining = length - total;
		const stduint send_window = TcpPeerSendWindow(*connection);
		stduint chunk = remaining < chunk_capacity ? remaining : chunk_capacity;
		const uint32 sequence = connection->tcp->getControl().local_next_sequence;
		if (!EnqueueTcpTxPending(*connection, sequence, bytes + total, chunk)) {
			return total ? stdsint(total) : -1;
		}
		if (!timer_refresh_sent) {
			RequestNetTimerRefresh();
			timer_refresh_sent = true;
		}
		stduint send_length = chunk;
		if (send_length > send_window) send_length = send_window;
		if (!send_length) {
			connection->tcp->getControl().local_next_sequence += uint32(chunk);
			total += chunk;
			continue;
		}
		uni::Network::TransportPayloadContext packet{
			{
				{ uni::Network::NetworkAddressIPv4(context.local.address), context.local.port },
				{ uni::Network::NetworkAddressIPv4(context.remote.address), context.remote.port },
			},
			bytes + total,
			send_length,
		};
		const stdsint sent = connection->tcp->Send(packet);
		if (sent < 0) {
			CancelTcpNewestTxPending(*connection);
			return total ? stdsint(total) : sent;
		}
		const stduint sent_length = sent > 0 ? stduint(sent) : 0;
		if (sent_length < chunk) {
			connection->tcp->getControl().local_next_sequence += uint32(chunk - sent_length);
		}
		total += chunk;
	}
	return stdsint(total);
}

stdsint Devsman::ReceiveUdp(uint16 port, uni::Network::UDPDatagramContext& context, void* payload, stduint capacity) {
	bool old_if = net_socket_wait_lock.Acquire();
	auto* inbox = FindUdpInbox(port);
	const stdsint result = inbox ? inbox->queue.Dequeue(context, payload, capacity) :
		stdsint(uni::Network::TransportError::NotReady);
	net_socket_wait_lock.Release(old_if);
	return result;
}

stdsint Devsman::ReceiveUdp(uint16 port, stduint inbox_id,
	uni::Network::UDPDatagramContext& context, void* payload, stduint capacity) {
	bool old_if = net_socket_wait_lock.Acquire();
	auto* inbox = FindUdpInbox(port, inbox_id);
	const stdsint result = inbox ? inbox->queue.Dequeue(context, payload, capacity) :
		stdsint(uni::Network::TransportError::NotReady);
	net_socket_wait_lock.Release(old_if);
	return result;
}

bool Devsman::WaitUdp(uint16 port) {
	bool old_if = net_socket_wait_lock.Acquire();
	auto* inbox = FindUdpInbox(port);
	const stduint id = inbox ? inbox->id : 0;
	net_socket_wait_lock.Release(old_if);
	return id && WaitUdp(port, id);
}

bool Devsman::WaitUdp(uint16 port, stduint inbox_id) {
	if (HasUdp(port, inbox_id)) return true;
	auto* th = Taskman::CurrentTB();
	if (!th || !AddUdpInboxReader(port, inbox_id, th)) return false;
	if (HasUdp(port, inbox_id)) {
		Devsman::CancelSocketWait(th);
		return true;
	}
	if (SocketInterrupted(th)) {
		Devsman::CancelSocketWait(th);
		return false;
	}
	th->Block(ThreadBlock::BlockReason::BR_RecvSock);
	if (th->state != ThreadBlock::State::Pended) {
		Devsman::CancelSocketWait(th);
		return true;
	}
	bool old_if = net_socket_wait_lock.Acquire();
	auto* inbox = FindUdpInbox(port, inbox_id);
	const bool exists = inbox != nullptr;
	const bool ready = inbox && inbox->queue.getCount() != 0;
	net_socket_wait_lock.Release(old_if);
	if (ready || !exists || SocketInterrupted(th)) {
		Devsman::CancelSocketWait(th);
		th->Unblock(ThreadBlock::BlockReason::BR_RecvSock);
		return ready;
	}
	Taskman::Schedule(true);
	return HasUdp(port, inbox_id);
}

bool Devsman::HasUdp(uint16 port, stduint inbox_id) {
	bool old_if = net_socket_wait_lock.Acquire();
	auto* inbox = FindUdpInbox(port, inbox_id);
	const bool ready = inbox && inbox->queue.getCount() != 0;
	net_socket_wait_lock.Release(old_if);
	return ready;
}

bool Devsman::HasUdpFrom(uint16 port, stduint inbox_id,
	const uni::Network::IPv4Address& remote_ip, uint16 remote_port) {
	bool ready = false;
	bool old_if = net_socket_wait_lock.Acquire();
	auto* inbox = FindUdpInbox(port, inbox_id);
	if (inbox) for0(i, inbox->queue.getCount()) {
		const auto* datagram = inbox->queue.getDatagram(i);
		if (datagram->source.address == remote_ip && datagram->source.port == remote_port) {
			ready = true;
			break;
		}
	}
	net_socket_wait_lock.Release(old_if);
	return ready;
}

int Devsman::ConsumeUdpError(uint16 local_port,
	const uni::Network::IPv4Address& remote_ip, uint16 remote_port) {
	bool old_if = net_socket_wait_lock.Acquire();
	for0(i, NetUdpErrorCapacity) {
		auto& entry = net_udp_errors[i];
		if (!entry.valid) continue;
		if (entry.local_port != local_port || entry.remote_port != remote_port ||
			!(entry.remote_ip == remote_ip)) continue;
		const int error = entry.error;
		entry = {};
		net_socket_wait_lock.Release(old_if);
		return error;
	}
	net_socket_wait_lock.Release(old_if);
	return 0;
}

stdsint Devsman::SendUdp(const uni::Network::MacAddress& target_mac, const uni::Network::IPv4Address& target_ip,
	uint16 source_port, uint16 destination_port, const void* payload, stduint length) {
	NetIPv4Guard ipv4_guard;
	if (!source_port || !destination_port) {
		plogwarn("[Net] send udp invalid ports src=%u dst=%u",
			(unsigned)source_port, (unsigned)destination_port);
		return -1;
	}
	if (target_mac.isZero() || target_ip.isZero()) {
		plogwarn("[Net] send udp invalid target mac/ip");
		return -1;
	}
	if (!EnsureUdpTxBuffer()) {
		plogwarn("[Net] send udp tx buffer unavailable");
		return -1;
	}
	auto* dev = FindDefaultLinkDevice();
	if (!dev) {
		plogwarn("[Net] send udp no default link device");
		return -1;
	}
	uni::Network::UDPObject udp(&net_ipv4_interface, net_buffers.udp_tx, NetFrameBufferSize);
	udp.setIdentification(net_ipv4_identification++);
	udp.Bind({ uni::Network::NetworkAddressIPv4(net_config.ipv4_address), source_port });
	udp.Connect({ uni::Network::NetworkAddressIPv4(target_ip), destination_port });
	uni::Network::TransportPayloadContext context{
		{
			{ uni::Network::NetworkAddressIPv4(net_config.ipv4_address), source_port },
			{ uni::Network::NetworkAddressIPv4(target_ip), destination_port },
		},
		payload,
		length,
	};
	uni::Network::NetworkPacketContext packet{};
	if (udp.BuildPacket(packet, context) < 0) {
		return -1;
	}
	NetIPv4Route route{};
	if (!ResolveIPv4Route(target_ip, route)) return -1;
	if (!route.local && !route.broadcast)
		net_ipv4.getNeighborCache().Learn(route.next_hop, target_mac, NetMilliseconds());
	const stdsint sent = net_ipv4_interface.SendPacket(packet);
	return sent > 0 ? stdsint(length) : sent;
}

stdsint Devsman::SendUdp(const uni::Network::IPv4Address& target_ip,
	uint16 source_port, uint16 destination_port, const void* payload, stduint length) {
	NetIPv4Guard ipv4_guard;
	return SendUdp(uni::Network::IPv4Address{}, target_ip,
		source_port, destination_port, payload, length);
}

stdsint Devsman::SendUdp(const uni::Network::IPv4Address& source_ip,
	const uni::Network::IPv4Address& target_ip,
	uint16 source_port, uint16 destination_port, const void* payload, stduint length) {
	NetIPv4Guard ipv4_guard;
	if (!source_port || !destination_port || target_ip.isZero()) {
		plogwarn("[Net] send udp invalid args src=%u dst=%u ip=%u.%u.%u.%u",
			(unsigned)source_port, (unsigned)destination_port,
			(unsigned)target_ip.octet[0], (unsigned)target_ip.octet[1],
			(unsigned)target_ip.octet[2], (unsigned)target_ip.octet[3]);
		return -1;
	}
	if (!EnsureUdpTxBuffer()) {
		plogwarn("[Net] send udp tx buffer unavailable");
		return -1;
	}
	NetIPv4Route route{};
	if (!ResolveIPv4Route(target_ip, route)) {
		plogwarn("[Net] send udp no route target=%u.%u.%u.%u",
			(unsigned)target_ip.octet[0], (unsigned)target_ip.octet[1],
			(unsigned)target_ip.octet[2], (unsigned)target_ip.octet[3]);
		return -1;
	}
	const auto effective_source = source_ip.isZero() ? route.source : source_ip;
	return SendUdpDatagram(net_ipv4_interface, net_buffers.udp_tx,
		effective_source, target_ip, source_port, destination_port,
		payload, length, net_ipv4_identification++);
}

bool Devsman::GetDefaultIPv4Route(void* route, stduint length) {
	if (!route || length < sizeof(syscall_net_route_ipv4_t)) return false;
	auto* output = reinterpret_cast<syscall_net_route_ipv4_t*>(route);
	auto* dev = FindDefaultLinkDevice();
	if (!dev) return false;
	const stduint index = FindLinkDeviceIndex(dev);
	if (index == stduint(-1)) return false;
	*output = {};
	for0(i, uni::Network::IPv4AddressLength) {
		output->destination[i] = 0;
		output->netmask[i] = 0;
		output->gateway[i] = net_config.ipv4_gateway.octet[i];
	}
	output->flags = syscall_net_route_flag_gateway;
	if (net_config.default_route_up && dev->getLinkState() == uni::Network::LinkState::Up) {
		output->flags |= syscall_net_route_flag_up;
	}
	output->link_index = uint16(index);
	return true;
}

bool Devsman::GetIPv4Interface(stduint index, void* iface, stduint length) {
	NetIPv4Guard ipv4_guard;
	if (!iface || length < sizeof(syscall_net_interface_ipv4_t)) return false;
	auto* output = reinterpret_cast<syscall_net_interface_ipv4_t*>(iface);
	return FillIPv4Interface(index, *output);
}

bool Devsman::ApplyIPv4Config(const void* config, stduint length) {
		NetIPv4Guard ipv4_guard;
	if (!config || length < sizeof(syscall_net_config_ipv4_t)) return false;
	const auto& input = *reinterpret_cast<const syscall_net_config_ipv4_t*>(config);
	if (!GetLinkDevice(input.interface_index)) return false;

	uni::Network::IPv4Address address{};
	uni::Network::IPv4Address netmask{};
	uni::Network::IPv4Address gateway{};
	uni::Network::IPv4Address dns{};
	uni::Network::IPv4Address dns_servers[NetDnsServerCapacity]{};
	for0(i, uni::Network::IPv4AddressLength) {
		address.octet[i] = input.address[i];
		netmask.octet[i] = input.netmask[i];
		gateway.octet[i] = input.gateway[i];
		dns.octet[i] = input.dns[i];
	}
	if (address.isZero() != netmask.isZero()) return false;
	if (!IsIPv4NetmaskValid(netmask)) return false;
	if (!gateway.isZero() && (address.isZero() || !IsSameIPv4Subnet(address, gateway, netmask))) return false;
	if ((input.flags & syscall_net_config_flag_route_up) && gateway.isZero()) return false;
	if (input.dns_count > NetDnsServerCapacity) return false;
	stduint dns_count = 0;
	for0(a, input.dns_count) {
		uni::Network::IPv4Address candidate{};
		for0(i, uni::Network::IPv4AddressLength) candidate.octet[i] = input.dns_servers[a][i];
		if (candidate.isZero()) continue;
		bool duplicate = false;
		for0(i, dns_count) if (dns_servers[i] == candidate) duplicate = true;
		if (!duplicate) dns_servers[dns_count++] = candidate;
	}
	if (!dns_count && !dns.isZero()) dns_servers[dns_count++] = dns;
	if (dns_count) dns = dns_servers[0];
	NetIPv4ConfigSource source{};
	NetIPv4ConfigSource dns_source{};
	NetIPv4ConfigSource route_source{};
	if (!ConfigSourceFromCode(input.source, source) ||
		!ConfigSourceFromCode(input.dns_source, dns_source) ||
		!ConfigSourceFromCode(input.route_source, route_source)) return false;
	if (!IsApplicableConfigSource(source) || !IsApplicableConfigSource(dns_source) ||
		!IsApplicableConfigSource(route_source)) return false;
	const bool preserve_dhcp = IsDhcpConfigSource(source);
	if (preserve_dhcp) {
		if (!net_dhcp.client || !net_dhcp.client->isBound() ||
			!(address == net_config.ipv4_address) || !(netmask == net_config.ipv4_netmask) ||
			(input.lease_seconds && input.lease_seconds != net_config.dhcp_lease_time)) return false;
	}
	else if (IsDhcpConfigSource(dns_source) || IsDhcpConfigSource(route_source)) return false;
	if (IsDhcpConfigSource(route_source) &&
		(!(gateway == net_config.ipv4_gateway) ||
			((input.flags & syscall_net_config_flag_route_up) != 0) != net_config.default_route_up)) return false;
	if (IsDhcpConfigSource(dns_source)) {
		if (dns_count != net_config.dns_server_count) return false;
		for0(i, dns_count) if (!(dns_servers[i] == net_config.dns_servers[i])) return false;
	}

	const auto old_address = net_config.ipv4_address;
	const auto old_netmask = net_config.ipv4_netmask;
	const auto old_gateway = net_config.ipv4_gateway;
	const bool old_route_up = net_config.default_route_up;
	if (!preserve_dhcp) ResetDhcpClient();
	net_config.ipv4_address = address;
	net_config.ipv4_netmask = netmask;
	net_config.ipv4_gateway = gateway;
	if (!preserve_dhcp) net_config.dhcp_server = {};
	net_config.dhcp_lease_time = preserve_dhcp ? net_config.dhcp_lease_time : 0;
	net_config.source = source;
	net_config.route_source = route_source;
	net_config.default_route_up = (input.flags & syscall_net_config_flag_route_up) != 0;
	net_config.dns_server = dns;
	net_config.dns_server_count = dns_count;
	for0(i, NetDnsServerCapacity) net_config.dns_servers[i] = {};
	for0(i, dns_count) net_config.dns_servers[i] = dns_servers[i];
	net_config.dns_source = dns_source;

	if (!(old_address == address) || !(old_netmask == netmask) || !(old_gateway == gateway) ||
		old_route_up != net_config.default_route_up) {
		if (EnsurePublicIPv4()) net_ipv4.ApplyConfig(net_ipv4_snapshot);
		RequestNetTimerRefresh();
		for0(i, NetTcpConnectionCapacity) {
			auto& connection = net_tcp_connections[i];
			if (!connection.valid || !connection.tcp) continue;
			MarkTcpRemoteError(connection, NetErrNetworkUnreachable);
		}
	}
	ClearDnsCache();
	return true;
}

stduint Devsman::IPv4ArpCacheCount() {
		NetIPv4Guard ipv4_guard;
	ExpireArpCache();
	stduint count = 0;
	for0(i, net_ipv4.getNeighborCache().getCapacity()) if (IsArpNeighborUsable(*net_ipv4.getNeighborCache().getEntry(i))) count++;
	return count;
}

bool Devsman::GetIPv4ArpCacheEntry(stduint index, void* entry, stduint length) {
		NetIPv4Guard ipv4_guard;
	if (!entry || length < sizeof(syscall_net_arp_ipv4_t)) return false;
	ExpireArpCache();
	auto* output = reinterpret_cast<syscall_net_arp_ipv4_t*>(entry);
	stduint ordinal = 0;
	for0(i, net_ipv4.getNeighborCache().getCapacity()) {
		const auto& cached = *net_ipv4.getNeighborCache().getEntry(i);
		if (!IsArpNeighborUsable(cached)) continue;
		if (ordinal++ != index) continue;
		*output = {};
		for0(j, uni::Network::IPv4AddressLength) output->address[j] = cached.protocol.octet[j];
		for0(j, numsof(output->hardware)) output->hardware[j] = cached.hardware.octet[j];
		output->flags = syscall_net_route_flag_up;
		output->entry_index = uint16(index);
		return true;
	}
	return false;
}

stduint Devsman::UdpInboxCount() {
	bool old_if = net_socket_wait_lock.Acquire();
	const stduint count = net_udp_inbox_count;
	net_socket_wait_lock.Release(old_if);
	return count;
}

bool Devsman::GetUdpInboxEntry(stduint index, void* entry, stduint length) {
	if (!entry || length < sizeof(syscall_net_udp_inbox_t)) return false;
	bool old_if = net_socket_wait_lock.Acquire();
	if (index >= net_udp_inbox_count) { net_socket_wait_lock.Release(old_if); return false; }
	const auto& inbox = net_udp_inboxes[index];
	auto* output = reinterpret_cast<syscall_net_udp_inbox_t*>(entry);
	*output = {};
	for0(i, uni::Network::IPv4AddressLength) output->local_address[i] = inbox.local_address.octet[i];
	output->port = inbox.port;
	output->flags = syscall_net_route_flag_up;
	if (inbox.reuse_address) output->flags |= 0x0100u;
	output->entry_index = uint16(index);
	output->queued = uint16(inbox.queue.getCount());
	output->drops = uint16(inbox.queue.getDropCount());
	output->waiters = uint16(inbox.read_waiter_count);
	output->queue_capacity = uint16(inbox.queue.getCapacity());
	output->waiter_capacity = uint16(NetUdpInboxWaiterCapacity);
	output->payload_capacity = uint16(inbox.queue.getPayloadCapacity());
	output->inbox_id = inbox.id;
	net_socket_wait_lock.Release(old_if);
	return true;
}

stduint Devsman::PendingUdpCount() {
	NetIPv4Guard ipv4_guard;
	stduint count = 0;
	for0(i, net_ipv4.getPendingCount()) {
		const auto* packet = net_ipv4.getPendingPacket(i);
		if (packet && packet->protocol == uint8(uni::Network::IPv4Protocol::UDP)) ++count;
	}
	return count;
}

bool Devsman::GetPendingUdpEntry(stduint index, void* entry, stduint length) {
	NetIPv4Guard ipv4_guard;
	if (!entry || length < sizeof(syscall_net_pending_udp_t)) return false;
	auto* output = (syscall_net_pending_udp_t*)entry;
	stduint ordinal = 0;
	for0(i, net_ipv4.getPendingCount()) {
		uint64 queued_ms = 0;
		const auto* packet = net_ipv4.getPendingPacket(i, &queued_ms);
		if (!packet || packet->protocol != uint8(uni::Network::IPv4Protocol::UDP) ||
			packet->payload_length < uni::Network::UDPHeaderLength || ordinal++ != index) continue;
		uni::Network::IPv4Address source{}, target{};
		uni::Network::NetworkReadIPv4Address(packet->source, source);
		uni::Network::NetworkReadIPv4Address(packet->destination, target);
		uni::Network::IPv4Route route{};
		if (!net_ipv4.ResolveRoute(target, route)) return false;
		*output = {};
		for0(j, uni::Network::IPv4AddressLength) {
			output->source_address[j] = source.octet[j];
			output->target_address[j] = target.octet[j];
			output->next_hop[j] = route.next_hop.octet[j];
		}
		const auto* udp = (const uni::Network::UDPHeader*)packet->payload;
		output->source_port = uni::Network::EthernetRead16(udp->source_port);
		output->destination_port = uni::Network::EthernetRead16(udp->destination_port);
		output->entry_index = uint16(index);
		output->payload_length = uint16(packet->payload_length - uni::Network::UDPHeaderLength);
		for0(j, net_ipv4.getNeighborCache().getCapacity()) {
			const auto* neighbor = net_ipv4.getNeighborCache().getEntry(j);
			if (neighbor->valid && neighbor->protocol == route.next_hop)
				output->arp_requests = uint16(neighbor->request_count);
		}
		const uint64 age_ticks = (NetMilliseconds() - queued_ms) * Systime::GetTickFrequency() /
			NET_MILLISECONDS_PER_SECOND;
		output->age_ticks = uint16(age_ticks > 0xFFFFU ? 0xFFFFU : age_ticks);
		return true;
	}
	return false;
}

stduint Devsman::DnsCacheCount() {
	ExpireDnsCache();
	stduint count = 0;
	for0(i, NetDnsCacheCapacity) if (net_dns_cache[i].valid) count++;
	return count;
}

bool Devsman::GetDnsCacheEntry(stduint index, void* entry, stduint length) {
	if (!entry || length < sizeof(syscall_net_dns_cache_t)) return false;
	ExpireDnsCache();
	auto* output = reinterpret_cast<syscall_net_dns_cache_t*>(entry);
	stduint ordinal = 0;
	for0(i, NetDnsCacheCapacity) {
		const auto& cached = net_dns_cache[i];
		if (!cached.valid) continue;
		if (ordinal++ != index) continue;
		*output = {};
		for0(j, uni::Network::IPv4AddressLength) output->address[j] = cached.address.octet[j];
		stduint address_count = cached.address_count;
		if (!address_count && !cached.address.isZero()) address_count = 1;
		if (address_count > syscall_net_dns_cache_address_capacity) {
			address_count = syscall_net_dns_cache_address_capacity;
		}
		output->address_count = uint16(address_count);
		for0(a, address_count) {
			for0(j, uni::Network::IPv4AddressLength) {
				output->addresses[a][j] = cached.addresses[a].octet[j];
			}
		}
		output->flags = cached.negative ? syscall_net_dns_cache_flag_negative : 0;
		output->entry_index = uint16(index);
		const stduint remaining_ticks = cached.expire_tick - tick;
		output->ttl = uint32((remaining_ticks + CONFIG_SysTickFreq - 1) / CONFIG_SysTickFreq);
		output->age = cached.created_tick && tick >= cached.created_tick ?
			uint32((tick - cached.created_tick) / CONFIG_SysTickFreq) : 0;
		output->answer_count = uint32(cached.answer_count);
		NetStringCopy(output->host, numsof(output->host), cached.host);
		NetStringCopy(output->status, numsof(output->status), cached.status);
		NetStringCopy(output->cname_target, numsof(output->cname_target), cached.cname_target);
		return true;
	}
	return false;
}

bool Devsman::StoreDnsCacheEntry(const void* entry, stduint length) {
	if (!entry || length < sizeof(syscall_net_dns_cache_t)) return false;
	const auto* input = reinterpret_cast<const syscall_net_dns_cache_t*>(entry);
	if (!input->host[0]) return false;
	if (NetStringLength(input->host, numsof(input->host)) >= numsof(input->host)) return false;
	const bool negative = (input->flags & syscall_net_dns_cache_flag_negative) != 0;
	stduint ttl = input->ttl;
	if (!ttl && negative) ttl = NetDnsCacheFailureTtlSeconds;
	if (!ttl) return false;
	if (ttl > 86400u) ttl = 86400u;
	auto* target = FindDnsCacheEntry(input->host);
	if (!target) {
		target = &net_dns_cache[net_dns_cache_next];
		net_dns_cache_next = (net_dns_cache_next + 1) % NetDnsCacheCapacity;
	}
	*target = {};
	for0(i, uni::Network::IPv4AddressLength) target->address.octet[i] = input->address[i];
	stduint address_count = input->address_count;
	if (address_count > syscall_net_dns_cache_address_capacity) {
		address_count = syscall_net_dns_cache_address_capacity;
	}
	for0(a, address_count) {
		for0(i, uni::Network::IPv4AddressLength) {
			target->addresses[a].octet[i] = input->addresses[a][i];
		}
	}
	if (!address_count && !target->address.isZero()) {
		target->addresses[0] = target->address;
		address_count = 1;
	}
	if (address_count && target->address.isZero()) target->address = target->addresses[0];
	target->address_count = address_count;
	NetStringCopy(target->host, numsof(target->host), input->host);
	if (input->status[0]) NetStringCopy(target->status, numsof(target->status), input->status);
	else NetStringCopy(target->status, numsof(target->status), negative ? "cached-fail" : "ok");
	NetStringCopy(target->cname_target, numsof(target->cname_target), input->cname_target);
	target->expire_tick = tick + ttl * CONFIG_SysTickFreq;
	target->created_tick = tick;
	target->ttl_seconds = ttl;
	target->answer_count = input->answer_count;
	target->negative = negative;
	target->valid = true;
	return true;
}

bool Devsman::ClearDnsCache() {
	for0(i, NetDnsCacheCapacity) net_dns_cache[i] = {};
	net_dns_cache_next = 0;
	return true;
}

bool Devsman::ClearDnsCache(const char* host) {
	if (!host || !host[0]) return ClearDnsCache();
	for0(i, NetDnsCacheCapacity) {
		auto& entry = net_dns_cache[i];
		if (!entry.valid || !NetStringEqual(entry.host, host)) continue;
		entry = {};
	}
	return true;
}

bool Devsman::SetDnsServer(const uni::Network::IPv4Address& address) {
	return SetDnsServers(address.isZero() ? nullptr : &address, address.isZero() ? 0 : 1);
}

bool Devsman::SetDnsServers(const uni::Network::IPv4Address* addresses, stduint count) {
	if (!addresses) count = 0;
	if (count > NetDnsServerCapacity) count = NetDnsServerCapacity;
	net_config.dns_server_count = 0;
	for0(i, NetDnsServerCapacity) net_config.dns_servers[i] = {};
	for0(i, count) {
		if (addresses[i].isZero()) continue;
		bool duplicate = false;
		for0(j, net_config.dns_server_count) {
			if (net_config.dns_servers[j] == addresses[i]) {
				duplicate = true;
				break;
			}
		}
		if (duplicate) continue;
		net_config.dns_servers[net_config.dns_server_count++] = addresses[i];
	}
	net_config.dns_server = net_config.dns_server_count ?
		net_config.dns_servers[0] : uni::Network::IPv4Address{};
	net_config.dns_source = net_config.dns_server_count ?
		NetIPv4ConfigSource::Temporary : net_config.source;
	ClearDnsCache();
	return true;
}

stduint Devsman::GetDnsServers(uni::Network::IPv4Address* addresses, stduint capacity) {
	if (!addresses) return net_config.dns_server_count;
	stduint count = net_config.dns_server_count;
	if (count > capacity) count = capacity;
	for0(i, count) addresses[i] = net_config.dns_servers[i];
	return count;
}

stduint Devsman::TcpListenerCount() {
	stduint count = 0;
	for0(i, NetTcpListenCapacity) {
		if (net_tcp_listeners[i].port && net_tcp_listeners[i].tcp) count++;
	}
	return count;
}

bool Devsman::GetTcpListenerEntry(stduint index, void* entry, stduint length) {
	if (!entry || length < sizeof(syscall_net_tcp_listener_t)) return false;
	auto* output = reinterpret_cast<syscall_net_tcp_listener_t*>(entry);
	stduint ordinal = 0;
	for0(i, NetTcpListenCapacity) {
		auto& listener = net_tcp_listeners[i];
		if (!listener.port || !listener.tcp) continue;
		if (ordinal++ != index) continue;
		*output = {};
		for0(i, uni::Network::IPv4AddressLength) output->local_address[i] = listener.local_address.octet[i];
		output->port = listener.port;
		output->flags = syscall_net_route_flag_up;
		output->backlog = uint16(TcpListenerBacklogLimit(listener));
		output->pending = uint16(listener.tcp->getPendingAcceptCount());
		output->entry_index = uint16(index);
		return true;
	}
	return false;
}

stduint Devsman::TcpConnectionCount() {
	stduint count = 0;
	for0(i, NetTcpConnectionCapacity) {
		if (net_tcp_connections[i].valid && net_tcp_connections[i].tcp) count++;
	}
	return count;
}

bool Devsman::GetTcpConnectionEntry(stduint index, void* entry, stduint length) {
		NetIPv4Guard ipv4_guard;
	if (!entry || length < sizeof(syscall_net_tcp_connection_t)) return false;
	auto* output = reinterpret_cast<syscall_net_tcp_connection_t*>(entry);
	stduint ordinal = 0;
	for0(i, NetTcpConnectionCapacity) {
		auto& connection = net_tcp_connections[i];
		if (!connection.valid || !connection.tcp) continue;
		if (ordinal++ != index) continue;
		const auto& control = connection.tcp->getControl();
		*output = {};
		for0(j, uni::Network::IPv4AddressLength) {
			output->local_address[j] = control.context.local.address.octet[j];
			output->remote_address[j] = control.context.remote.address.octet[j];
		}
		output->local_port = control.context.local.port;
		output->remote_port = control.context.remote.port;
		switch (connection.close_phase) {
		case NetTcpClosePhase::FinWait1:
			output->state = 4;
			break;
		case NetTcpClosePhase::FinWait2:
			output->state = 5;
			break;
		case NetTcpClosePhase::Closing:
			output->state = 6;
			break;
		case NetTcpClosePhase::TimeWait:
			output->state = 7;
			break;
		case NetTcpClosePhase::Reset:
			output->state = 8;
			break;
		case NetTcpClosePhase::Closed:
			output->state = 9;
			break;
		default:
			output->state = uint16(control.state);
			break;
		}
		output->close_phase = uint16(connection.close_phase);
		output->close_reason = TcpCloseReasonCode(connection);
		if (connection.reset_received) output->error = uint16(NetErrConnectionReset);
		else if (IsTcpTxRetryExhausted(connection)) output->error = uint16(NetErrTimedOut);
		else if (connection.connect_error > 0) output->error = uint16(connection.connect_error);
		output->flags = syscall_net_route_flag_up;
		if (connection.active_open) output->flags |= 0x0100u;
		if (connection.local_fin_acknowledged) output->flags |= 0x0200u;
		if (IsTcpTxRetryExhausted(connection)) output->flags |= 0x0400u;
		if (connection.reset_received) output->flags |= 0x0800u;
		if (connection.rx_shutdown) output->flags |= 0x1000u;
		if (connection.peer_fin_received) output->flags |= 0x2000u;
		if (connection.keepalive_timeout) output->flags |= 0x4000u;
		if (connection.tx_shutdown) output->flags |= 0x8000u;
		output->entry_index = uint16(index);
		output->rx_bytes = uint16((connection.tcp ? connection.tcp->getReceiveSize() : 0));
		output->tx_pending = uint16(connection.tcp->getTransmitCount());
		output->tx_retry_count = connection.tcp->getTransmitCount() ?
			uint16((*connection.tcp->getTransmitRecord(connection.tcp->getTransmitHead())).retry_count) : 0;
		output->local_mss = connection.local_mss;
		output->peer_mss = connection.peer_mss;
		output->send_mss = uint16(NetTcpSendMss(connection));
		output->rx_window = TcpReceiveWindow(connection);
		output->peer_window = connection.peer_window;
		uni::Network::TCPReceiveStatistics receive_statistics{};
		connection.tcp->getReceiveStatistics(receive_statistics);
		output->rx_duplicate = uint16(receive_statistics.duplicate_segments);
		output->rx_out_of_order = uint16(receive_statistics.out_of_order_segments);
		output->rx_window_full = uint16(receive_statistics.window_full);
		output->tx_retransmit = connection.tx_retransmit;
		if (connection.close_phase == NetTcpClosePhase::TimeWait) {
			const stduint age = tick - connection.time_wait_tick;
			const stduint remaining = age >= NetTcpTimeWaitTicks ? 0 : NetTcpTimeWaitTicks - age;
			output->time_wait_age = uint16(age);
			output->time_wait_remaining = uint16(remaining);
		}
		output->rx_idle_ticks = connection.last_rx_tick ? uint16(tick - connection.last_rx_tick) : 0;
		output->tx_idle_ticks = connection.last_tx_tick ? uint16(tick - connection.last_tx_tick) : 0;
		output->fin_age_ticks = connection.last_fin_tick && tick >= connection.last_fin_tick ?
			uint16(tick - connection.last_fin_tick) : 0;
		output->fin_retry_count = uint16(connection.fin_retry_count);
		output->keepalive_probe_count = uint16(connection.keepalive_probe_count);
		output->keepalive_idle_ticks = connection.keepalive_enabled ?
			uint32(connection.keepalive_idle_ticks) : 0;
		output->keepalive_interval_ticks = connection.keepalive_enabled ?
			uint32(connection.keepalive_interval_ticks) : 0;
		output->keepalive_probe_limit = connection.keepalive_enabled ?
			uint32(connection.keepalive_probe_limit) : 0;
		output->close_age_ticks = connection.close_phase_tick && tick >= connection.close_phase_tick ?
			uint16(tick - connection.close_phase_tick) : 0;
		output->close_remaining_ticks = uint16(TcpCloseRemainingTicks(connection));
		return true;
	}
	return false;
}

bool Devsman::GetNetStats(void* stats, stduint length) {
	if (!stats || length < sizeof(syscall_net_stats_t)) return false;
	auto* output = reinterpret_cast<syscall_net_stats_t*>(stats);
	*output = net_stats;
	output->tcp_connect_last_age = net_tcp_connect_last_tick && tick >= net_tcp_connect_last_tick ?
		uint16(tick - net_tcp_connect_last_tick) : 0;
	return true;
}

bool Devsman::GetNetFault(void* state, stduint length) {
	if (!state || length < sizeof(syscall_net_fault_t)) return false;
	auto* output = reinterpret_cast<syscall_net_fault_t*>(state);
	*output = net_fault.state;
	output->rx_held = net_fault.rx_held.valid ? 1 : 0;
	output->tx_held = net_fault.tx_held.valid ? 1 : 0;
	return true;
}

bool Devsman::SetNetFault(const void* config, stduint length) {
	if (!config || length < sizeof(syscall_net_fault_t)) return false;
	const auto& input = *reinterpret_cast<const syscall_net_fault_t*>(config);
	if (input.flags & ~(syscall_net_fault_rx | syscall_net_fault_tx)) return false;
	if (input.ether_type > 0xFFFFu || input.ipv4_protocol > 0xFFu ||
		input.source_port > 0xFFFFu || input.destination_port > 0xFFFFu) return false;
	if (input.truncate_length > NetworkDriverFrameCapacity) return false;

	net_fault.rx_held.dev = nullptr;
	net_fault.rx_held.length = 0;
	net_fault.rx_held.release_tick = 0;
	net_fault.rx_held.valid = false;
	net_fault.tx_held.dev = nullptr;
	net_fault.tx_held.length = 0;
	net_fault.tx_held.release_tick = 0;
	net_fault.tx_held.valid = false;
	net_fault.state = {};
	net_fault.state.flags = input.flags;
	net_fault.state.ether_type = input.ether_type;
	net_fault.state.ipv4_protocol = input.ipv4_protocol;
	net_fault.state.source_port = input.source_port;
	net_fault.state.destination_port = input.destination_port;
	net_fault.state.start_after = input.start_after;
	net_fault.state.drop_every = input.drop_every;
	net_fault.state.duplicate_every = input.duplicate_every;
	net_fault.state.reorder_every = input.reorder_every;
	net_fault.state.corrupt_every = input.corrupt_every;
	net_fault.state.truncate_every = input.truncate_every;
	net_fault.state.truncate_length = input.truncate_length;
	net_fault.state.reorder_delay_ticks = input.reorder_delay_ticks;
	RequestNetTimerRefresh();
	return true;
}

bool Devsman::ResetNetFault() {
	net_fault.state.rx_seen = 0;
	net_fault.state.tx_seen = 0;
	net_fault.state.rx_dropped = 0;
	net_fault.state.tx_dropped = 0;
	net_fault.state.rx_duplicated = 0;
	net_fault.state.tx_duplicated = 0;
	net_fault.state.rx_reordered = 0;
	net_fault.state.tx_reordered = 0;
	net_fault.state.rx_corrupted = 0;
	net_fault.state.tx_corrupted = 0;
	net_fault.state.rx_truncated = 0;
	net_fault.state.tx_truncated = 0;
	net_fault.state.rx_held = 0;
	net_fault.state.tx_held = 0;
	return true;
}

void Devsman::RecordSocketError(NetSocketErrorSource source) {
	switch (source) {
	case NetSocketErrorSource::Icmp:
		net_stats.socket_error_icmp++;
		return;
	case NetSocketErrorSource::Reset:
		net_stats.socket_error_rst++;
		return;
	case NetSocketErrorSource::Timeout:
		net_stats.socket_error_timeout++;
		return;
	case NetSocketErrorSource::Shutdown:
		net_stats.socket_error_shutdown++;
		return;
	}
}

bool Devsman::RenewDhcp() {
	NetIPv4Guard ipv4_guard;
	return StartDhcpDiscovery();
}

bool Devsman::ReleaseDhcp() {
	NetIPv4Guard ipv4_guard;
	net_dhcp.enabled = false;
	const bool releasing = net_dhcp.client && net_dhcp.client->Release(NetMilliseconds());
	if (!releasing) {
		ApplyStaticIPv4Config();
		if (EnsurePublicIPv4()) net_ipv4.ApplyConfig(net_ipv4_snapshot);
	}
	RequestNetTimerRefresh();
	return true;
}

void serv_netw_loop() {
	RegisterBuiltinUdpPorts();
	ploginfo("[Net] Service thread start pid=%u", Taskman::CurrentPID());
	if (!EnsureNetServiceBuffers()) plogwarn("[Net] frame buffer allocation failed");
	RegisterConfiguredEthernet();
	ProcessNetTimers();
	PollLinkDevices();
	if (net_link_device_count) net_link_poll_deadline = tick.load() + maxof(stduint(1), Systime::GetTickFrequency() / 1000);
	ArmNetServiceTimer();
	while (true) {
		NetServiceHandleMessage();
	}
}

#endif
