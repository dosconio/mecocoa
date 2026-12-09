// ASCII CPP-ISO11 TAB4 LF
// ModuTitle: W5500 MACRAW link device
// Copyright: Dosconio Mecocoa, BSD 3-Clause License

#include "../../include/mecocoa.hpp"

#if defined(_MCU_STM32H7x)
#include <c/driver/SPI.h>
#include <cpp/Device/RCC/RCC>
#include <cpp/Device/SysTick>
#include <cpp/System/Network/Layer/Link.hpp>
#include "unicfg.hpp"

namespace {
	using namespace uni;
	using namespace uni::Network;

	constexpr uint8 W5500CommonBlock = 0x00;
	constexpr uint8 W5500SocketRegisterBlock = 0x01;
	constexpr uint8 W5500SocketTxBlock = 0x02;
	constexpr uint8 W5500SocketRxBlock = 0x03;
	constexpr uint8 W5500Socket0RegisterBlock = W5500SocketRegisterBlock;
	constexpr uint8 W5500Socket0TxBlock = W5500SocketTxBlock;
	constexpr uint8 W5500Socket0RxBlock = W5500SocketRxBlock;
	constexpr uint16 W5500SourceMacRegister = 0x0009;
	constexpr uint16 W5500SocketRxMemorySizeRegister = 0x001E;
	constexpr uint16 W5500SocketTxMemorySizeRegister = 0x001F;
	constexpr uint16 W5500PhyConfigurationRegister = 0x002E;
	constexpr uint16 W5500VersionRegister = 0x0039;
	constexpr uint16 W5500SocketModeRegister = 0x0000;
	constexpr uint16 W5500SocketCommandRegister = 0x0001;
	constexpr uint16 W5500SocketInterruptRegister = 0x0002;
	constexpr uint16 W5500SocketStatusRegister = 0x0003;
	constexpr uint16 W5500SocketTxFreeSizeRegister = 0x0020;
	constexpr uint16 W5500SocketTxWritePointerRegister = 0x0024;
	constexpr uint16 W5500SocketRxReceivedSizeRegister = 0x0026;
	constexpr uint16 W5500SocketRxReadPointerRegister = 0x0028;
	constexpr uint8 W5500SocketModeMacRaw = 0x04;
	constexpr uint8 W5500SocketCommandOpen = 0x01;
	constexpr uint8 W5500SocketCommandSend = 0x20;
	constexpr uint8 W5500SocketCommandReceive = 0x40;
	constexpr uint8 W5500SocketInterruptSendOkTimeout = 0x18;
	constexpr uint8 W5500SocketStatusMacRaw = 0x42;
	constexpr uint8 W5500SocketBufferSize16K = 16;
	constexpr uint8 W5500PhyLinkMask = 0x01;
	constexpr stduint W5500SocketBufferBytes = 16u * 1024u;
	constexpr stduint W5500SocketBufferMask = W5500SocketBufferBytes - 1;
	constexpr stduint W5500MacRawHeaderSize = 2;
	constexpr stduint W5500MaximumFrameSize = 1514;
	constexpr stduint W5500SpiHeaderSize = 3;
	constexpr stduint W5500SpiBufferSize = W5500SpiHeaderSize + W5500MaximumFrameSize;
	constexpr stdsint W5500ErrorAgain = -11;
	constexpr stdsint W5500ErrorInvalid = -22;
	constexpr stdsint W5500ErrorIo = -5;
	constexpr stdsint W5500ErrorMessageSize = -90;
	constexpr uint32 W5500LinkPollMilliseconds = 250;
	constexpr uint32 W5500ResetDelayMilliseconds = 1;
	constexpr uint32 W5500InitRetryMilliseconds = 1000;
	enum class W5500InitPhase : byte { NotStarted, ResetAsserted, ResetReleased };

	Mutex w5500_spi_mutex;
	Mutex w5500_operation_mutex;
	alignas(4) uint8 w5500_spi_tx[W5500SpiBufferSize]{};
	alignas(4) uint8 w5500_spi_rx[W5500SpiBufferSize]{};
	bool w5500_initialized = false;
	bool w5500_spi_ready = false;
	uint64 w5500_last_link_poll = 0;
	uint64 w5500_init_phase_tick = 0;
	uint64 w5500_last_init_attempt = 0;
	LinkState w5500_link_state = LinkState::Unknown;
	bool w5500_link_sampled = false;
	bool w5500_init_attempted = false;
	W5500InitPhase w5500_init_phase = W5500InitPhase::NotStarted;
	LinkStatistics w5500_statistics{};
	DeviceNode* w5500_device_node = nullptr;
	const char* w5500_init_stage = "idle";
	uint8 w5500_probe_version = 0;
	void PollChipLink();
	bool RegisterDeviceTree();

	class W5500OperationGuard {
		Mutex& mutex_;
	public:
		explicit W5500OperationGuard(Mutex& mutex) : mutex_(mutex) { mutex_.Acquire(); }
		~W5500OperationGuard() { mutex_.Release(); }
	};

	uint8 SocketRegisterBlock(uint8 socket) {
		return uint8(W5500SocketRegisterBlock + (socket << 2));
	}

	bool SpiTransfer(uint16 address, uint8 block, bool write, const uint8* tx_data,
		uint8* rx_data, stduint size) {
		if (size > W5500MaximumFrameSize || (write && size && !tx_data)) return false;
		w5500_spi_mutex.Acquire();
		const stduint transfer_size = W5500SpiHeaderSize + size;
		w5500_spi_tx[0] = uint8(address >> 8);
		w5500_spi_tx[1] = uint8(address);
		w5500_spi_tx[2] = uint8((block << 3) | (write ? 0x04 : 0x00));
		for (stduint i = 0; i < size; ++i)
			w5500_spi_tx[W5500SpiHeaderSize + i] = write ? tx_data[i] : 0;

		auto& chip_select = GPIO[BoardConfig::W5500::CsPort][BoardConfig::W5500::CsPin];
		chip_select = false;
		const stduint transferred = SPI2.Transceive(w5500_spi_tx, w5500_spi_rx, transfer_size);
		chip_select = true;
		const bool success = transferred == transfer_size;
		if (success && !write && rx_data)
			for (stduint i = 0; i < size; ++i)
				rx_data[i] = w5500_spi_rx[W5500SpiHeaderSize + i];
		w5500_spi_mutex.Release();
		return success;
	}

	bool ReadRegister(uint16 address, uint8 block, uint8& value) {
		return SpiTransfer(address, block, false, nullptr, &value, 1);
	}

	bool WriteRegister(uint16 address, uint8 block, uint8 value) {
		return SpiTransfer(address, block, true, &value, nullptr, 1);
	}

	bool ReadWord(uint16 address, uint8 block, uint16& value) {
		uint8 bytes[2]{};
		if (!SpiTransfer(address, block, false, nullptr, bytes, sizeof(bytes))) return false;
		value = uint16((uint16(bytes[0]) << 8) | bytes[1]);
		return true;
	}

	bool ReadStableWord(uint16 address, uint8 block, uint16& value) {
		uint16 previous = 0;
		if (!ReadWord(address, block, previous)) return false;
		for (unsigned attempt = 0; attempt < 4; ++attempt) {
			uint16 current = 0;
			if (!ReadWord(address, block, current)) return false;
			if (current == previous) {
				value = current;
				return true;
			}
			previous = current;
		}
		return false;
	}

	bool WriteWord(uint16 address, uint8 block, uint16 value) {
		const uint8 bytes[2] = { uint8(value >> 8), uint8(value) };
		return SpiTransfer(address, block, true, bytes, nullptr, sizeof(bytes));
	}

	bool TransferSocketBuffer(uint16 address, uint8 block, const uint8* tx_data,
		uint8* rx_data, stduint size, bool write) {
		const stduint offset = address & W5500SocketBufferMask;
		const stduint first_size = minof(size, W5500SocketBufferBytes - offset);
		if (!SpiTransfer(uint16(address), block, write,
			write ? tx_data : nullptr, write ? nullptr : rx_data, first_size)) return false;
		if (first_size == size) return true;
		return SpiTransfer(0, block, write,
			write ? tx_data + first_size : nullptr, write ? nullptr : rx_data + first_size,
			size - first_size);
	}

	bool ConfigurePinsAndSpi() {
		if (!RCC.setPeriphClock(PeriphClock::SPI123, BoardConfig::W5500::SpiClockSource)) return false;
		GPIO[BoardConfig::W5500::SpiPort].enClock(true);
		GPIO[BoardConfig::W5500::CsPort].enClock(true);
		auto& cs = GPIO[BoardConfig::W5500::CsPort][BoardConfig::W5500::CsPin];
		auto& reset = GPIO[BoardConfig::W5500::ResetPort][BoardConfig::W5500::ResetPin];
		cs.setMode(GPIOMode::OUT_PushPull, GPIOSpeed::High);
		reset.setMode(GPIOMode::OUT_PushPull, GPIOSpeed::High);
		cs = true;
		reset = true;
		const unsigned pins[] = {
			BoardConfig::W5500::SckPin,
			BoardConfig::W5500::MisoPin,
			BoardConfig::W5500::MosiPin,
		};
		for (const auto pin : pins) {
			auto& gpio = GPIO[BoardConfig::W5500::SpiPort][pin];
			gpio.setMode(GPIOMode::OUT_AF_PushPull, GPIOSpeed::High);
			if (!gpio._set_alternate(byte(BoardConfig::W5500::SpiAlternateFunction))) return false;
		}
		if (!SPI2.enClock(true)) return false;
		SPI2.setMode(SPIMode_E::Master)
			.setDirection(SPIDirection_E::TwoLine)
			.setDataSize(SPIDataSize_E::Bits8)
			.setClockPolarity(SPIClockPolarity_E::Low)
			.setClockPhase(SPIClockPhase_E::Edge1)
			.setNss(SPINss_E::Soft)
			.setFirstBit(SPIFirstBit_E::MSB)
			.setMasterKeepIO(SPIMasterKeepIO_E::Enable)
			.setBaudRate(BoardConfig::W5500::SpiBaudRate);
		if (!SPI2.setMode()) return false;
		// ES0392 section 2.22.5: keep CRCSIZE at 7 with CRC disabled and nonzero TSIZE.
		auto cfg1 = SPI2[SPIReg::CFG1];
		cfg1 = (stduint(cfg1) & ~SPI_CFG1_CRCSIZE_Msk) |
			(stduint(SPIDataSize_E::Bits8) << SPI_CFG1_CRCSIZE_Pos);
		return true;
	}

	bool ConfigureSocketMemory() {
		for (uint8 socket = 0; socket < 8; ++socket) {
			const uint8 size = socket == 0 ? W5500SocketBufferSize16K : 0;
			const uint8 block = SocketRegisterBlock(socket);
			w5500_init_stage = "socket-tx-memory";
			if (!WriteRegister(W5500SocketTxMemorySizeRegister, block, size)) return false;
			w5500_init_stage = "socket-rx-memory";
			if (!WriteRegister(W5500SocketRxMemorySizeRegister, block, size)) return false;
		}
		return true;
	}

	bool InitializeChip() {
		if (!BoardConfig::W5500::Enabled || !w5500_spi_ready) return false;
		w5500_probe_version = 0;
		w5500_init_stage = "version-read";
		if (!ReadRegister(W5500VersionRegister, W5500CommonBlock, w5500_probe_version)) return false;
		w5500_init_stage = "version-check";
		if (w5500_probe_version != 0x04) return false;
		w5500_init_stage = "mac-write";
		if (!SpiTransfer(W5500SourceMacRegister, W5500CommonBlock, true,
			BoardConfig::W5500::MacAddress, nullptr, sizeof(BoardConfig::W5500::MacAddress))) return false;
		if (!ConfigureSocketMemory()) return false;
		w5500_init_stage = "macraw-mode";
		if (!WriteRegister(W5500SocketModeRegister, W5500Socket0RegisterBlock,
			W5500SocketModeMacRaw)) return false;
		w5500_init_stage = "socket-open";
		if (!WriteRegister(W5500SocketCommandRegister, W5500Socket0RegisterBlock,
			W5500SocketCommandOpen)) return false;
		w5500_initialized = true;
		w5500_link_state = LinkState::Unknown;
		return true;
	}

	bool RegisterDeviceTree() {
		if (!w5500_device_node) {
			const auto bus_name = String::newFormat("spi-hard@%u", BoardConfig::W5500::SpiInstance);
			auto* bus = Devsman::FindNamedNode(DeviceNodeType::SpiBus, bus_name.reference());
			if (!bus) return false;
			w5500_device_node = Devsman::RegisterDevice(bus, DeviceNodeType::SpiDevice,
				DeviceBusType::SPI, "w5500@0", "w5500-macraw");
			if (!w5500_device_node) return false;
		}
		const bool ready = Devsman::AddConfigurationResource(w5500_device_node, 0, "spi-frequency-hz",
				RCC.getPeriphClockFreq(PeriphClock::SPI123) / BoardConfig::W5500::SpiClockDivider);
		if (!ready) {
			plogwarn("[W5500] device-tree resources incomplete");
			return false;
		}
		return true;
	}

	class W5500LinkDevice final : public LinkDevice {
	public:
		const char* getName() const override { return "w5500"; }
		LinkMedium getMedium() const override { return LinkMedium::Ethernet; }
		LinkState getLinkState() const override {
			W5500OperationGuard guard(w5500_operation_mutex);
			PollChipLink();
			return w5500_link_state;
		}
		MacAddress getAddress() const override {
			MacAddress address{};
			for (stduint i = 0; i < numsof(address.octet); ++i)
				address.octet[i] = BoardConfig::W5500::MacAddress[i];
			return address;
		}
		stduint getMtu() const override { return 1500; }

		stdsint Send(const LinkFrameView& frame) override {
			W5500OperationGuard guard(w5500_operation_mutex);
			PollChipLink();
			if (!w5500_initialized || w5500_link_state != LinkState::Up) return W5500ErrorIo;
			if (!frame.data || frame.length < 14) return W5500ErrorInvalid;
			if (frame.length > W5500MaximumFrameSize) {
				++w5500_statistics.tx_drops;
				return W5500ErrorMessageSize;
			}
			uint8 command = 0;
			uint8 status = 0;
			uint16 free_size = 0;
			if (!ReadRegister(W5500SocketCommandRegister, W5500Socket0RegisterBlock, command) || command ||
				!ReadRegister(W5500SocketStatusRegister, W5500Socket0RegisterBlock, status) ||
				status != W5500SocketStatusMacRaw ||
				!ReadStableWord(W5500SocketTxFreeSizeRegister, W5500Socket0RegisterBlock, free_size))
				return W5500ErrorAgain;
			if (free_size < frame.length) return W5500ErrorAgain;
			uint16 write_pointer = 0;
			if (!ReadWord(W5500SocketTxWritePointerRegister, W5500Socket0RegisterBlock, write_pointer) ||
				!TransferSocketBuffer(write_pointer, W5500Socket0TxBlock,
					static_cast<const uint8*>(frame.data), nullptr, frame.length, true) ||
				!WriteWord(W5500SocketTxWritePointerRegister, W5500Socket0RegisterBlock,
					uint16(write_pointer + frame.length)) ||
				!WriteRegister(W5500SocketInterruptRegister, W5500Socket0RegisterBlock,
					W5500SocketInterruptSendOkTimeout) ||
				!WriteRegister(W5500SocketCommandRegister, W5500Socket0RegisterBlock,
					W5500SocketCommandSend)) {
				++w5500_statistics.tx_errors;
				return W5500ErrorIo;
			}
			++w5500_statistics.tx_packets;
			w5500_statistics.tx_bytes += frame.length;
			return stdsint(frame.length);
		}

		stdsint Receive(LinkMutableFrameView& frame) override {
			W5500OperationGuard guard(w5500_operation_mutex);
			PollChipLink();
			if (!w5500_initialized || w5500_link_state != LinkState::Up) return W5500ErrorIo;
			if (!frame.data || !frame.capacity) return W5500ErrorInvalid;
			uint16 received_size = 0;
			if (!ReadStableWord(W5500SocketRxReceivedSizeRegister,
				W5500Socket0RegisterBlock, received_size)) {
				++w5500_statistics.rx_errors;
				return W5500ErrorIo;
			}
			if (received_size < W5500MacRawHeaderSize) return 0;
			uint16 read_pointer = 0;
			uint8 packet_length_bytes[2]{};
			if (!ReadWord(W5500SocketRxReadPointerRegister,
				W5500Socket0RegisterBlock, read_pointer) ||
				!TransferSocketBuffer(read_pointer, W5500Socket0RxBlock,
				nullptr, packet_length_bytes, sizeof(packet_length_bytes), false)) {
				++w5500_statistics.rx_errors;
				return W5500ErrorIo;
			}
			// WIZnet ioLibrary recvfrom(): MACRAW packet info includes its two-byte header.
			const uint16 record_size = uint16((uint16(packet_length_bytes[0]) << 8) |
				packet_length_bytes[1]);
			if (record_size <= W5500MacRawHeaderSize || record_size > W5500SocketBufferBytes) {
				++w5500_statistics.rx_errors;
				w5500_initialized = false;
				w5500_init_phase = W5500InitPhase::NotStarted;
				w5500_link_state = LinkState::Unknown;
				return W5500ErrorIo;
			}
			if (record_size > received_size) return 0;
			const stduint packet_length = record_size - W5500MacRawHeaderSize;
			const uint16 next_pointer = uint16(read_pointer + record_size);
			if (packet_length > W5500MaximumFrameSize || packet_length > frame.capacity) {
				if (!ConsumePacket(next_pointer)) return W5500ErrorIo;
				++w5500_statistics.rx_drops;
				return W5500ErrorMessageSize;
			}
			if (!TransferSocketBuffer(uint16(read_pointer + W5500MacRawHeaderSize),
				W5500Socket0RxBlock, nullptr, static_cast<uint8*>(frame.data), packet_length, false) ||
				!ConsumePacket(next_pointer)) {
				++w5500_statistics.rx_errors;
				return W5500ErrorIo;
			}
			frame.length = packet_length;
			++w5500_statistics.rx_packets;
			w5500_statistics.rx_bytes += packet_length;
			return stdsint(packet_length);
		}

		stdsint Control(stduint, void*) override { return W5500ErrorInvalid; }
		void getStatistics(LinkStatistics& statistics) const override {
			W5500OperationGuard guard(w5500_operation_mutex);
			statistics = w5500_statistics;
		}

	private:
		bool ConsumePacket(uint16 next_pointer) {
			return WriteWord(W5500SocketRxReadPointerRegister,
				W5500Socket0RegisterBlock, next_pointer) &&
				WriteRegister(W5500SocketCommandRegister,
					W5500Socket0RegisterBlock, W5500SocketCommandReceive);
		}
	};

	W5500LinkDevice w5500_link_device;

	void PollChipLink() {
		const uint64 now = SysTick::getTick();
		if (!w5500_initialized) {
			if (!w5500_spi_ready) {
				w5500_spi_ready = ConfigurePinsAndSpi();
				if (!w5500_spi_ready) return;
			}
			if (!RegisterDeviceTree()) return;
			const uint32 tick_frequency = maxof(uint32(1), uint32(SysTick::getFreq()));
			// getTick() reports milliseconds; add one tick period for timestamp quantization.
			const uint32 reset_wait_ms = W5500ResetDelayMilliseconds +
				(1000u + tick_frequency - 1) / tick_frequency;
			auto& reset = GPIO[BoardConfig::W5500::ResetPort][BoardConfig::W5500::ResetPin];
			if (w5500_init_phase == W5500InitPhase::NotStarted) {
				if (w5500_init_attempted && now - w5500_last_init_attempt < W5500InitRetryMilliseconds) return;
				w5500_init_attempted = true;
				w5500_last_init_attempt = now;
				reset = false;
				w5500_init_phase = W5500InitPhase::ResetAsserted;
				w5500_init_phase_tick = SysTick::getTick();
				return;
			}
			if (w5500_init_phase == W5500InitPhase::ResetAsserted) {
				if (now - w5500_init_phase_tick < reset_wait_ms) return;
				reset = true;
				w5500_init_phase = W5500InitPhase::ResetReleased;
				w5500_init_phase_tick = SysTick::getTick();
				return;
			}
			if (now - w5500_init_phase_tick < reset_wait_ms) return;
			if (InitializeChip()) return;
			w5500_init_phase = W5500InitPhase::NotStarted;
			static bool reported = false;
			if (!reported) {
				plogwarn("[W5500] init failed stage=%s version=%02X expected=04",
					w5500_init_stage, unsigned(w5500_probe_version));
				reported = true;
			}
			return;
		}
		if (w5500_link_sampled && now - w5500_last_link_poll < W5500LinkPollMilliseconds) return;
		w5500_link_sampled = true;
		w5500_last_link_poll = now;
		uint8 phy = 0;
		uint8 socket_status = 0;
		uint8 command = 0;
		if (!ReadRegister(W5500PhyConfigurationRegister, W5500CommonBlock, phy) ||
			!ReadRegister(W5500SocketStatusRegister, W5500Socket0RegisterBlock, socket_status) ||
			!ReadRegister(W5500SocketCommandRegister, W5500Socket0RegisterBlock, command)) {
			w5500_link_state = LinkState::Unknown;
			++w5500_statistics.rx_errors;
			return;
		}
		if (socket_status != W5500SocketStatusMacRaw && command == 0) {
			if (!WriteRegister(W5500SocketModeRegister, W5500Socket0RegisterBlock,
				W5500SocketModeMacRaw) ||
				!WriteRegister(W5500SocketCommandRegister, W5500Socket0RegisterBlock,
					W5500SocketCommandOpen)) {
				w5500_link_state = LinkState::Unknown;
				return;
			}
		}
		const LinkState next_state = ((phy & W5500PhyLinkMask) && socket_status == W5500SocketStatusMacRaw)
			? LinkState::Up : LinkState::Down;
		if (next_state != w5500_link_state) {
			++w5500_statistics.link_changes;
			w5500_link_state = next_state;
		}
	}
}

#if CONFIG_ENABLE_NETWORK
_ESYM_C void R_W5500_INIT();

__attribute__((section(".init.rmod")))
extern const RMOD_LIST RMOD_LIST_W5500{
	R_W5500_INIT,
	"W5500",
	{}
};

void R_W5500_INIT() {
	if (!BoardConfig::W5500::Enabled) return;
	if (!Devsman::RegisterLinkDevice(&w5500_link_device))
		plogwarn("[W5500] link-device registration failed");
}
#endif

#endif
