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
#if defined(_MCU_STM32H7x)
#if __has_include("unicfg.hpp")
#include "unicfg.hpp"
#else
#error "BoardConfig is not defined"
#endif
#endif

// Any Serial may be chosen to output system log.

void sysinfo_classic(OstreamTrait& com1, byte func);

bool SerialObject::BindVTTY(Dnode* node) {
	if (!available || type == SerialType::Distributed || !node) return false;
	vtty = node;
	return true;
}

bool SerialObject::AttachVTTY() {
	if (!available || type == SerialType::Distributed || !console) return false;
	if (vtty) return true;
	vtty = VTTY_Append(console);
	return vtty != nullptr;
}

bool SerialObject::MakeDefaultVTTY() {
	if (!available || type == SerialType::Distributed || !vtty) return false;
	default_vtty = vtty;
	return true;
}

bool SerialObject::AttachTerminal() {
	if (type != SerialType::Terminal) return false;
	return AttachVTTY();
}

void SerialObject::EnsureCot() {
	if (type != SerialType::Terminal || !vtty) return;
	// The helper publishes the cache; assigning its return could restore an exited process.
	VTTY_EnsureTerminalShell(vtty, &cot);
}

void SerialObject::Receive(byte data) { Receive(&data, 1); }

void SerialObject::Receive(const byte* data, stduint length) {
	if (!data || !length) return;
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
			if (auto* node = Devsman::RegisterPlatformDevice(port.name, "uart-8250", port.object)) {
				Devsman::AddIoPortResource(node, 0, port.base, 8);
				Devsman::AddIrqResource(node, port.irq);
				// Built-in UART nodes outlive their VTTY; publish the reverse link before services start.
				if (auto* tty = port.object->GetVTTY(); tty && tty->type)
					reinterpret_cast<vtty_type_t*>(tty->type)->device_node = node;
			}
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

// ARM M-profile console UART: its receive interrupt feeds the virtual TTY that /dev/tty reads from.

_ESYM_C void R_XART1_INIT();

__attribute__((section(".init.rmod")))
extern const RMOD_LIST RMOD_LIST_XART1{
	R_XART1_INIT,
	"XART1",
	{}
};

namespace {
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
		if (!created) return true;
		bool ready = Devsman::AddMemoryResource(node, 0, xart.getAddress(),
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

	SerialObject serial_xart1(&XART1, SerialType::Terminal);
}

SerialObject& SerialSTM32H7UART1() {
	return serial_xart1;
}

// Runs from the USART1 vector, which calls the handler installed by XART1.setInterrupt.
void Handint_XART1() {
	byte buffer[32];
	// USART_ISR_RXNE; reading RDR is what clears it, so drain until it is empty
	while (XART1[XARTReg::ISR] & USART_ISR_RXNE) {
		stduint count = 0;
		while (count < sizeof(buffer) && (XART1[XARTReg::ISR] & USART_ISR_RXNE))
			buffer[count++] = (byte)((uint16)XART1[XARTReg::RDR] & 0xFF);
		if (!serial_xart1.GetVTTY()) continue;// no TTY yet: drop it, but keep RXNE cleared
		serial_xart1.Receive(buffer, count);
	}
}

void R_XART1_INIT() {
	// Registered here, not lazily: a process takes its console from vttys when loaded.
	serial_xart1.SetAvailable(true);
	serial_xart1.AttachTerminal();
	serial_xart1.MakeDefaultVTTY();
	XART1.setInterrupt(Handint_XART1);
	USART_CR1_RXNEIE(XART1) = 1;
	XART1.enInterrupt(true);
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
