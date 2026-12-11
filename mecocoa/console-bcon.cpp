// ASCII g++ TAB4 LF
// AllAuthor: @dosconio, @ArinaMgk
// ModuTitle: [Service] Console - BareConsole
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"

//// ---- ---- Bcon Impl ---- ---- ////
#if (_MCCA & 0xFF00) == 0x8600 // x86/x64:

extern BareConsole Bcons[TTY_NUMBER];
ProcessBlock* Bcons_EnsureCot(unsigned tty_no) {
	if (Consman::ento_gui) return nullptr;
	if (tty_no >= TTY_NUMBER) return nullptr;
	return VTTY_EnsureTerminalShell(vttys[tty_no], &Bcons_pcot[tty_no]);
}

void uni::BareConsole::doshow(void* _) {
	unsigned id = _IMM(_);
	if (id == Consman::current_screen_TTY) return;
	if (id >= TTY_NUMBER) {
		plogerro("TTY Id %u", id);
		return;
	}
	Bcons[Consman::current_screen_TTY].last_curposi = curget();
	Bcons[id].setStartLine(topline + crtline);
	Consman::current_screen_TTY = id;
	curset(Bcons[id].last_curposi);
	//
	for0(i, 4) Bcons[i].auto_incbegaddr = false;
	Bcons[id].auto_incbegaddr = true;
}

#endif
