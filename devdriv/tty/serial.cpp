// UTF-8 g++ TAB4 LF 
// AllAuthor: @ArinaMgk
// ModuTitle: Serial / UART
// Copyright: Dosconio Mecocoa, BSD 3-Clause License

/*
* Intel 8250
* NS16450, NS16550(A)

Send 0x3FA (FCR) 0xC7（Enable and Clear FIFO）,  Read 0x3FA MS2B (IIR)。
- 00  8250
- 10  16550
- 11  16550A

*/

#define _MCU_XART_TEMP
#include "../../include/mecocoa.hpp"
#include "c/driver/UART.h"
#if defined(_MPU_STM32MP13)
#include <c/driver/interrupt/GIC.h>
#endif
#if defined(_MCU_STM32H7x) || defined(_MPU_STM32MP13)
#if __has_include("unicfg.hpp")
#include "unicfg.hpp"
#else
#error "BoardConfig is not defined"
#endif
#endif

#if CONFIG_ENABLE_DISTRIBUTED && (_MCCA & 0xFF00) != 0x8600
SerialObject* SerialObject::FromOutput(OstreamTrait* target) {
	#if defined(_MCU_STM32H7x)
	auto& port = SerialMainUART();
	#elif (_MCCA & 0xFF00) == 0x1000
	auto& port = SerialRiscvUART0();
	#endif
	#if defined(_MCU_STM32H7x) || (_MCCA & 0xFF00) == 0x1000
	if (target && (target == &port || target == port.GetConsole())) return &port;
	#endif
	return nullptr;
}

stdsint SerialObject::WriteDistributed(const byte* data, stduint length) {
	if (Taskman::CurrentTID() != Task_Distrib) return -EPERM;
	if (GetType() != SerialType::Distributed) return -ENODEV;
	if (!data && length) return -EINVAL;
	return console->out(reinterpret_cast<const char*>(data), length);
}
#endif

// Any Serial may be chosen to output system log.

void sysinfo_classic(OstreamTrait& com1, byte func);

#if CONFIG_ENABLE_DISTRIBUTED
extern Mutex default_vtty_mutex;
static Mutex serial_control_mutex;

SerialObject::IORoute SerialObject::BeginIO() {
	auto state = io_state.load();
	while (!(state & ClosingBit)) {
		if (io_state.compare_exchange(state, state + 1))
			return (state & DistributedBit) ? IORoute::Distributed : IORoute::Ordinary;
	}
	return IORoute::Closing;
}

void SerialObject::WriteLog(const char* data, stduint length) {
	// The logger can run in an IRQ or while the scheduler lock is held.
	const auto route = BeginIO();
	if (route == IORoute::Closing) return;
	if (route == IORoute::Ordinary) console->out(data, length);
	EndIO();
}

#endif

int SerialObject::out(const char* data, stduint length) {
#if CONFIG_ENABLE_DISTRIBUTED
	const auto route = BeginIO();
	if (route == IORoute::Closing) return 0;
	const int written = route == IORoute::Ordinary ? console->out(data, length) :
		Distributed::BufferTerminalOutput(*channel, VTTY_OUTQ(vtty), data, length);
	EndIO();
	return written;
#else
	return console->out(data, length);
#endif
}

int SerialObject::inn() {
#if CONFIG_ENABLE_DISTRIBUTED
	const auto route = BeginIO();
	if (route == IORoute::Closing) return -1;
	const int value = route == IORoute::Ordinary ? console->inn() : -1;
	EndIO();
	return value;
#else
	return console->inn();
#endif
}

#if CONFIG_ENABLE_DISTRIBUTED
stdsint SerialObject::CheckDistributed() const {
	if (!available || !console) return -ENODEV;
	if (GetType() == SerialType::Distributed) return -EBUSY;
	if (type != SerialType::Debug && type != SerialType::Terminal) return -ENOTSUP;
	if (vtty) {
		auto* output = VTTY_OUTQ(vtty);
		if (!output || !output->slice.address || !output->slice.length) return -ENOMEM;
	}
	return 0;
}

stdsint SerialObject::ClaimDistributed(SerialChannel& prepared, bool& cleared_default) {
	MutexLocal control(&serial_control_mutex);
	if (const auto error = CheckDistributed()) return error;
	// Only the successful CAS publishes this pointer to I/O callers.
	channel = &prepared;
	const auto started = Systime::GetTick();
	do {
		if (!io_state.load()) {
			MutexLocal defaults(&default_vtty_mutex);
			stduint idle = 0;
			if (io_state.compare_exchange(idle, DistributedBit)) {
				cleared_default = vtty && default_vtty == vtty;
				if (cleared_default) default_vtty = nullptr;
				return 0;
			}
		}
		Taskman::Schedule(true);
	} while (Systime::GetTick() - started < Systime::GetTickFrequency());
	channel = nullptr;
	return -ETIMEDOUT;
}

stdsint SerialObject::ReleaseDistributed(SerialChannel& expected, bool cleared_default, const uni::Atomic<stduint>& buffered_output) {
	MutexLocal control(&serial_control_mutex);
	if (GetChannel() != &expected) return -ENOTCONN;
	// Only the control thread sets ClosingBit; all existing borrowers still owe EndIO().
	io_state.fetch_add(ClosingBit);
	while (io_state.load(uni::MemoryOrder_Acquire) & IOCountMask) Taskman::Schedule(true);

	const stduint length = buffered_output.load();
	stduint unsent = length;
	if (length) {
		auto* output = VTTY_OUTQ(vtty);
		const auto written = WriteDistributed(reinterpret_cast<const byte*>(output->slice.address), length);
		if (written > 0) unsent -= static_cast<stduint>(written);
	}
	MutexLocal defaults(&default_vtty_mutex);
	if (cleared_default && !default_vtty) default_vtty = vtty;
	channel = nullptr;
	io_state.store(0, uni::MemoryOrder_Release);
	return static_cast<stdsint>(unsent);
}

#endif

bool SerialObject::BindVTTY(Dnode* node) {
	if (!available || GetType() == SerialType::Distributed || !node) return false;
	vtty = node;
	return true;
}

bool SerialObject::AttachVTTY() {
	if (!available || GetType() == SerialType::Distributed || !console) return false;
	if (vtty) return true;
	#if CONFIG_ENABLE_DISTRIBUTED
	vtty = VTTY_Append(this);
	#else
	vtty = VTTY_Append(console);
	#endif
	return vtty != nullptr;
}

bool SerialObject::MakeDefaultVTTY() {
	#if CONFIG_ENABLE_DISTRIBUTED
	MutexLocal defaults(&default_vtty_mutex);
	#endif
	if (!available || GetType() == SerialType::Distributed || !vtty) return false;
	default_vtty = vtty;
	return true;
}

bool SerialObject::AttachTerminal() {
	if (GetType() != SerialType::Terminal) return false;
	return AttachVTTY();
}

void SerialObject::EnsureCot() {
#if CONFIG_ENABLE_DISTRIBUTED
	MutexLocal control(&serial_control_mutex);
#endif
	if (GetType() != SerialType::Terminal || !vtty) return;
	// The helper publishes the cache; assigning its return could restore an exited process.
	VTTY_EnsureTerminalShell(vtty, &cot);
}

void SerialObject::Receive(byte data) { Receive(&data, 1); }

void SerialObject::Receive(const byte* data, stduint length) {
	if (!data || !length) return;
	#if CONFIG_ENABLE_DISTRIBUTED
	const auto route = BeginIO();
	if (route == IORoute::Closing) return;
	if (route == IORoute::Distributed) Distributed::Receive(*channel, data, length);
	else ReceiveOrdinary(data, length);
	EndIO();
	#else
	ReceiveOrdinary(data, length);
	#endif
}

void SerialObject::ReportReceiveLoss() {
	#if CONFIG_ENABLE_DISTRIBUTED
	const auto route = BeginIO();
	if (route == IORoute::Closing) return;
	if (route == IORoute::Distributed) Distributed::ReportReceiveLoss(*channel);
	EndIO();
	#endif
}

void SerialObject::ReceiveOrdinary(const byte* data, stduint length) {
	switch (type) {
	case SerialType::Debug:
		if (!console) return;
		for (stduint index = 0; index < length; ++index) {
			const byte ch = data[index];
			if (ch == '\r') console->OutFormat("\n");
			console->OutFormat("%c", ch);
			sysinfo_classic(*console, ch);
		}
		break;
	case SerialType::Terminal:
	{
		if (!vtty) return;
		auto* q = VTTY_INNQ(vtty);
		bool has_input = false;
		bool interrupt_foreground = false;
		for (stduint index = 0; index < length; ++index) {
			byte ch = data[index];
			if (ch == 0x03) {
				interrupt_foreground = true;
				continue;
			}
			if (ch == '\r') ch = '\n';
			else if (ch == 127) ch = '\b';
			if (q) q->Enqueue({ch, 0});
			has_input = true;
		}
		// Handle terminal actions once after the input batch has been queued.
		if (interrupt_foreground) Consman::InterruptForeground(vtty, true);
		if (!has_input) break;
		Consman::WakeBlockedWaitersDeferred();
		if (!GetCot()) {
			// One-shot delivery runs from Devsman and loads the shell in Fileman.
			if (!Systime::AppendDriverMessage(1, Task_FileSys, _IMM(FilemanMsg::START_SERIAL_COT), reinterpret_cast<stduint>(this))) {
				// Input remains queued; a later character or boot compensation can retry.
				return;
			}
		}
		break;
	}
	case SerialType::Distributed:
	case SerialType::Echo:
	case SerialType::Device:
		break;
	}
}

_ESYM_C void R_COM1_INIT();
bool SerialCom1Available();

#if (_MCCA & 0xFF00) == 0x8600
#if 1
__attribute__((section(".init.rmod")))
RMOD_LIST RMOD_LIST_COM1{
	.init = R_COM1_INIT,
	.name = "COM1",
};
#endif

UART_t com1(PORT_COM1_DATA);
UART_t com2(0x02F8);
UART_t com3(0x03E8);
UART_t com4(0x02E8);

namespace {
	bool g_com1_available = false;

	struct LegacyComPort {
		const char* name;
		stduint base;
		stduint irq;
		SerialObject* object;
	};

	SerialObject serial_com1(&com1, SerialType::Debug);
	SerialObject serial_com2(&com2, SerialType::Terminal);
	SerialObject serial_com3(&com3, SerialType::Terminal);
	SerialObject serial_com4(&com4, SerialType::Terminal);

	LegacyComPort legacy_com_ports[] = {
		{"uart@com1", 0x03F8, IRQ_COM13_RS232_P1, &serial_com1},
		{"uart@com2", 0x02F8, IRQ_COM24_Serial, &serial_com2},
		{"uart@com3", 0x03E8, IRQ_COM13_RS232_P1, &serial_com3},
		{"uart@com4", 0x02E8, IRQ_COM24_Serial, &serial_com4},
	};

	bool probe_legacy_uart_scratch(stduint base) {
		// Legacy UART SCR is a software scratch register, so a read/write
		// round trip here checks whether the port range is decoded before
		// touching baud, FIFO, modem, or interrupt-control registers.
		const auto scratch = base + 7;
		const uint8 saved = innpb(scratch);
		outpb(scratch, 0x5A);
		const uint8 first = innpb(scratch);
		outpb(scratch, 0xA5);
		const uint8 second = innpb(scratch);
		outpb(scratch, saved);
		return first == 0x5A && second == 0xA5;
	}

	void register_available_legacy_com_ports() {
		if (!Devsman::Root()) return;
		for0a(i, legacy_com_ports) {
			auto& port = legacy_com_ports[i];
			if (!port.object->IsAvailable()) continue;
			ploginfo("[UART] %s detected at %[16H]", port.name, port.base);
			auto* controller = Devsman::RegisterPlatformDevice(port.name, "uart-8250", port.object);
			if (!controller) {
				plogwarn("[UART] Cannot register controller %s", port.name);
				continue;
			}
			if (!Devsman::AddIoPortResource(controller, 0, port.base, 8) ||
				!Devsman::AddIrqResource(controller, port.irq)) {
				plogwarn("[UART] Cannot register resources for %s", port.name);
				continue;
			}
			auto* node = Devsman::RegisterSerialPort(controller, port.name, port.object);
			if (!node) {
				plogwarn("[UART] Cannot register serial port %s", port.name);
				continue;
			}
			// Built-in UART nodes outlive their VTTY; publish the reverse link before services start.
			if (auto* tty = port.object->GetVTTY(); tty && tty->type)
				reinterpret_cast<vtty_type_t*>(tty->type)->device_node = node;
		}
	}

	void initialize_legacy_uart_port(const LegacyComPort& port) {
		outpb(port.base + 1, 0x00);	// Disable all interrupts
		outpb(port.base + 3, 0x80);	// Enable DLAB (set baud rate divisor)
		outpb(port.base + 0, 0x03);	// Set divisor to 3 (lo byte) 38400 baud
		outpb(port.base + 1, 0x00);	// Set divisor to 3 (hi byte)
		outpb(port.base + 3, 0x03);	// 8 bits, no parity, one stop bit (DLAB = 0)
		outpb(port.base + 2, 0xC7);	// Enable FIFO, clear them, with 14-byte threshold
		outpb(port.base + 4, 0x0B);	// IRQs enabled, RTS/DSR set (OUT2 bit must be 1)
		// Enable "Received Data Available" interrupt explicitly after DLAB is cleared.
		outpb(port.base + 1, 0x01);
	}

	bool serial_irq_has_available_port(stduint irq) {
		for0a(i, legacy_com_ports) {
			const auto& port = legacy_com_ports[i];
			if (port.object->IsAvailable() && port.irq == irq) return true;
		}
		return false;
	}

	bool serial_tx_ready(const LegacyComPort& port) {
		return innpb(port.base + 5) & 0x20;
	}

	void serial_out_byte(const LegacyComPort& port, uint8 data) {
		while (!serial_tx_ready(port));
		outpb(port.base, data);
	}

	uint8 serial_in_byte(const LegacyComPort& port) {
		return innpb(port.base);
	}

	void handle_serial_input(LegacyComPort& port) {
		const uint8 data = serial_in_byte(port);
		port.object->Receive(data);
	}

	void drain_serial_interrupts(stduint irq) {
		for0a(i, legacy_com_ports) {
			auto& port = legacy_com_ports[i];
			if (!port.object->IsAvailable() || port.irq != irq) continue;
			uint8 iir = innpb(port.base + 2);
			while ((iir & 0x01) == 0) {// Pending
				const uint8 int_id = (iir >> 1) & 0x07;// reason
				switch (int_id) {
				case 0x02: // Received Data Available
				case 0x06: // Character Timeout Indication (16550+ FIFO timeout)
					handle_serial_input(port);
					break;
				case 0x01: // Transmitter Holding Register Empty
					break;
				case 0x03: // Receiver Line Status
					innpb(port.base + 5); // Clear Pending
					break;
				case 0x00: // Modem Status
					innpb(port.base + 6); // Clear Pending
					break;
				}
				iir = innpb(port.base + 2);
			}
		}
	}
}

#if CONFIG_ENABLE_DISTRIBUTED
SerialObject* SerialObject::FromOutput(OstreamTrait* target) {
	if (!target) return nullptr;
	for (const auto& port : legacy_com_ports) {
		if (target == port.object->GetConsole() || target == port.object) return port.object;
	}
	return nullptr;
}

stdsint SerialObject::WriteDistributed(const byte* data, stduint length) {
	if (Taskman::CurrentTID() != Task_Distrib) return -EPERM;
	if (GetType() != SerialType::Distributed) return -ENODEV;
	if (!data && length) return -EINVAL;
	for (const auto& port : legacy_com_ports) {
		if (port.object != this) continue;
		const bool replay = io_state.load() & ClosingBit;
		const auto timeout = Systime::GetTickFrequency();
		auto started = Systime::GetTick();
		for (stduint i = 0; i < length; ++i) {
			// Replay shares one deadline so a slow UART cannot hold the terminal indefinitely.
			if (!replay) started = Systime::GetTick();
			for (;;) {
				if (Systime::GetTick() - started >= timeout) return i ? static_cast<stdsint>(i) : -ETIMEDOUT;
				if (serial_tx_ready(port)) break;
				Taskman::Schedule(true);
			}
			outpb(port.base, data[i]);
		}
		return length;
	}
	return -ENODEV;
}
#endif

void SerialInitializeTerminals() {
	if (Consman::ento_gui && serial_com1.IsAvailable()) {
		serial_com1.AttachVTTY();
		serial_com1.MakeDefaultVTTY();
	}
	for0a(i, legacy_com_ports) {
		auto* object = legacy_com_ports[i].object;
		if (object->IsAvailable()) object->AttachTerminal();
	}
}

auto ProbeLegacyUart(stduint base) -> bool { return probe_legacy_uart_scratch(base); }
bool SerialCom1Available() {
	return g_com1_available;
}

//

_ESYM_C void ScreenLogAttach();

//

bool R_COM1_ENTO() {
	for0a(i, legacy_com_ports) {
		auto& port = legacy_com_ports[i];
		const bool available = probe_legacy_uart_scratch(port.base);
		port.object->SetAvailable(available);
		if (available) {
			initialize_legacy_uart_port(port);
		}
	}
	g_com1_available = legacy_com_ports[0].object->IsAvailable();
	if (g_com1_available) {
		con0_out = &com1;
	}
	return true;
}

void R_COM1_INIT() {
	// R_COM1_ENTO();
	if (g_com1_available); else {
		// Do not register or enable IRQ for a COM port that did not answer the
		// SCR probe; later console code also checks SerialCom1Available().
		if (Devsman::Root()) plogwarn("[UART] COM1 probe failed at %[16H], skip init", PORT_COM1_DATA);
		#if _UEFI_AUFDBG
		ScreenLogAttach();
		#endif
	}
	// Ensure IRQ_COM13_RS232_P1 maps to IRQ 4 (IDT index 0x24 if base is 0x20) [cite: 282]
	if (serial_irq_has_available_port(IRQ_COM13_RS232_P1)) {
		(void)Devsman::EnableInterrupt(InterruptSource::Fixed(IRQ_COM13_RS232_P1), Handint_COM1);
	}
	if (serial_irq_has_available_port(IRQ_COM24_Serial)) {
		(void)Devsman::EnableInterrupt(InterruptSource::Fixed(IRQ_COM24_Serial), Handint_COM2);
	}
	// flap32 prehost calls R_COM1_INIT() before Memory::initialize().
	// Register into device tree only after Devsman has created the tree.
	register_available_legacy_com_ports();
}

void Handint_COM1()
{
	IC.SendEOI(IRQ_COM13_RS232_P1); // Acknowledge interrupt
	drain_serial_interrupts(IRQ_COM13_RS232_P1);
}

void Handint_COM2()
{
	IC.SendEOI(IRQ_COM24_Serial); // Acknowledge interrupt
	drain_serial_interrupts(IRQ_COM24_Serial);
}

#elif (_MCCA & 0xFFFF) == 0x2032

// ARM console UART: its receive interrupt feeds the virtual TTY that /dev/tty reads from.

_ESYM_C void R_XART_INIT();

__attribute__((section(".init.rmod")))
extern const RMOD_LIST RMOD_LIST_XART {
	R_XART_INIT,
	"XART",
	{}
};

namespace {
	auto& xart_main = BoardConfig::Xart::Main;
	SerialObject serial_xart(&xart_main, SerialType::Terminal);

	#if defined(_MCU_STM32H7x)
	bool RegisterXart(UART_t& xart) {
		const auto id = xart.getID();
		const bool synchronous = XART.isSync(id);
		const auto name = String::newFormat(synchronous ? "usart%u" : "uart%u", (unsigned)id);
		bool created = false;
		auto* node = Devsman::RegisterBus(DeviceBusType::UART, DeviceNodeType::UartBus,
			name.reference(), nullptr, synchronous ? "stm32-usart" : "stm32-uart", &xart, &created);
		if (!node) return false;
		node->fields.rcc_state = xart.isAble() ? DeviceRccState::Enabled : DeviceRccState::Disabled;
		bool ready = true;
		if (created) {
			ready = Devsman::AddMemoryResource(node, 0, xart.getAddress(),
				uint64(_IMM(XARTReg::PRESC)) + sizeof(uint32)) &&
				Devsman::AddResource(node, DeviceResource{uint16(DeviceResourceType::IrqLine),
					DeviceResourceFlag_None, 0, uint64(_IMM(xart.getRequest())), 1, 0});
			BoardConfig::Xart::Pins pins{};
			if (ready && BoardConfig::Xart::GetPins(id, pins)) {
				const auto& tx_port = GPIO[pins.TxPort];
				const auto& rx_port = GPIO[pins.RxPort];
				const bool enabled = xart.isAble();
				const auto tx_af = enabled && tx_port.isAble()
					? tx_port[pins.TxPin].getAlternate() : DevicePinNoAlternateFunction;
				const auto rx_af = enabled && rx_port.isAble()
					? rx_port[pins.RxPin].getAlternate() : DevicePinNoAlternateFunction;
				ready = Devsman::AddPinResource(node, 0, "TX", pins.TxPort, pins.TxPin, tx_af) &&
					Devsman::AddPinResource(node, 1, "RX", pins.RxPort, pins.RxPin, rx_af);
			}
			if (ready) {
				uint32 data_bits = xart.getWordLengthBits();
				const auto parity = xart.getCheck();
				if (data_bits && parity != UARTCheck::None) --data_bits;
				ready = Devsman::AddConfigurationResource(node, 0, "baud-rate", xart.getBaudRate()) &&
					Devsman::AddConfigurationResource(node, 1, "data-bits", data_bits) &&
					Devsman::AddConfigurationResource(node, 2, "parity", uint64(parity)) &&
					Devsman::AddConfigurationResource(node, 3, "stop-half-bits", xart.getStopHalfBits());
			}
		}
		if (ready && &xart == &xart_main) {
			auto& serial = SerialMainUART();
			auto* tty = serial.GetVTTY();
			auto* terminal = tty && tty->type ? reinterpret_cast<vtty_type_t*>(tty->type) : nullptr;
			const auto kind = node->fields.runtime_kind;
			if (!terminal || (terminal->device_node && terminal->device_node != node) ||
				(kind != DeviceRuntimeKind::None &&
					(kind != DeviceRuntimeKind::Serial || node->fields.runtime.serial_port != &serial))) {
				plogwarn("[UART] XART%u serial association unavailable or conflicting", (unsigned)id);
				ready = false;
			}
			else {
				// The main UART node and VTTY share one borrowed serial runtime.
				node->fields.runtime.serial_port = &serial;
				node->fields.runtime_kind = DeviceRuntimeKind::Serial;
				terminal->device_node = node;
			}
		}
		if (!ready && created) Devsman::UnregisterBus(node);
		return ready;
	}

	void RegisterXarts() {
		for (stduint id = 1; id <= XART.Count(); ++id) {
			// Convert USART objects through their actual type before using the UART base.
			auto* xart = XART.isSync(id)
				? static_cast<UART_t*>(static_cast<USART_t*>(XART[id]))
				: static_cast<UART_t*>(XART[id]);
			const bool restore_interrupts = IC.TryMaskInterrupt();
			const bool ready = xart && RegisterXart(*xart);
			if (restore_interrupts) IC.enInterrupt(true);
			if (!ready) plogwarn("[UART] XART%u resource registration failed", (unsigned)id);
		}
	}
	#endif
}

SerialObject& SerialMainUART() {
	return serial_xart;
}

// Runs from the UART vector, which calls the handler installed by xart_main.setInterrupt.
void Handint_XART() {
	// UniSYM calls this handler after abortReceive() disables RXNEIE on overrun.
	if (!_IMM(USART_CR1_RXNEIE(xart_main)) && xart_main.error && !StrCompare(xart_main.error, "ORE")) {
		serial_xart.ReportReceiveLoss();
		// RM0433 USART_RQR/USART_ICR: discard pending data before rearming continuous RX.
		xart_main[XARTReg::RQR] = USART_RQR_RXFRQ;
		xart_main[XARTReg::ICR] = USART_ICR_ORECF;
		xart_main.error = nullptr;
		USART_CR1_RXNEIE(xart_main) = 1;
	}
	byte buffer[32];
	// USART_ISR_RXNE; reading RDR is what clears it, so drain until it is empty
	while (xart_main[XARTReg::ISR] & USART_ISR_RXNE) {
		stduint count = 0;
		while (count < sizeof(buffer) && (xart_main[XARTReg::ISR] & USART_ISR_RXNE))
			buffer[count++] = (byte)((uint16)xart_main[XARTReg::RDR] & 0xFF);
		if (!serial_xart.GetVTTY()) continue;// no TTY yet: drop it, but keep RXNE cleared
		serial_xart.Receive(buffer, count);
	}
}

void R_XART_INIT() {
	// Registered here, not lazily: a process takes its console from vttys when loaded.
	serial_xart.SetAvailable(true);
	serial_xart.AttachTerminal();
	serial_xart.MakeDefaultVTTY();
	xart_main.setInterrupt(Handint_XART);
	#if defined(_MPU_STM32MP13)
	// Bridge the library UART entry into the kernel dispatcher before enabling RX IRQs.
	const auto irq = xart_main.getRequest();
	const auto handler = IRQ_GetHandler(irq);
	if (!handler) erro();
	register_interrupt_handler(irq, handler);
	#endif
	USART_CR1_RXNEIE(xart_main) = 1;
	xart_main.enInterrupt(true);
	#if defined(_MCU_STM32H7x)
	RegisterXarts();
	#endif
}

#elif (_MCCA & 0xFF00) == 0x1000

namespace {
	SerialObject serial_uart0(&UART0, SerialType::Terminal);
}

SerialObject& SerialRiscvUART0() {
	return serial_uart0;
}

#endif
