// ASCII g++ TAB4 LF
// AllAuthor: @ArinaMgk
// ModuTitle: [Service] File Manage - ELF32-C++ x86 Bare-Metal
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"
#include <c/format/filesys/FAT.h>
#include <c/msgface.h>
#if (_MCCA & 0xFF00) == 0x8600
#include "../include/devsman-storage.hpp"
#endif

// Failed image construction and normal process destruction must release CWD storage under VFS.
ProcFiles::~ProcFiles() {
	Filesys::ReleaseInode(cwd_inode);
}

extern void Consman_InitializeFreeType();

#if !CONFIG_ENABLE_MMU
static inline stduint _fileman_strcopy(char* dest, const char* sors, stduint length) {
	if (!length) return 0;
	StrCopyN(dest, sors, length - 1);
	dest[length - 1] = 0;
	return StrLength(dest);
}
#define StrCopyP(a,b,c,d,e) _fileman_strcopy(a,c,e)
#define MemCopyP(a,b,c,d,e) (MemCopyN(a,c,e), _IMM(e))
#endif

#define FSBUF_SIZE 0x4000
// Preserve the original table capacity when shared ownership increases each slot's size.
static constexpr stduint GlobalFileDescriptorCount = 0x1000 / (2 * sizeof(int) + sizeof(vfs_file*));
struct FDescData {
	FileDescriptor* table = nullptr;
	stduint count = 0;
};
SpinlockBlock<FDescData> f_desc_info;

static int AllocateProcessFdSlot(ProcFiles& files) {
	for (stduint i = 0; i < files.pfiles.Count(); i++) {
		if (!files.pfiles[i]) return (int)i;
	}
	if (files.pfiles.Count() >= DEFAULT_FILES_LIMIT) return -1;
	const int fd = (int)files.pfiles.Count();
	files.pfiles.Append(nullptr);
	return fd;
}

static FileDescriptor* AllocateGlobalFileDescriptor() {
	auto f_desc = f_desc_info.Lock();
	for (stduint i = 0; i < GlobalFileDescriptorCount; i++) {
		if (!f_desc->table[i].reserved) {
			if (i >= f_desc->count) f_desc->count = i + 1;
			f_desc->table[i].reserved = true;
			return &f_desc->table[i];
		}
	}
	return nullptr;
}

static void ReleaseGlobalFileDescriptor(FileDescriptor* pfd) {
	if (!pfd) return;
	auto f_desc = f_desc_info.Lock();
	pfd->vfile = nullptr;
	pfd->reserved = false;
}

static bool AttachProcessFileDescriptor(ProcFiles& files, int fd, FileDescriptor* pfd, vfs_file* file, int mode) {
	if (fd < 0 || !pfd || !file) return false;
	files.pfiles[fd] = pfd;
	file->f_mode = mode;
	pfd->owner = SharedPtr<vfs_file>(file, [](vfs_file* opened) { Filesys::Close(opened); });
	pfd->vfile = pfd->owner.get();
	if (!pfd->owner) { files.pfiles[fd] = nullptr; return false; }
	return true;
}

static bool CloseFileSlotUnlocked(ProcFiles& files, int fd) {
	if (fd < 0 || fd >= (stdsint)files.pfiles.Count() || !files.pfiles[fd]) {
		return false;
	}
	FileDescriptor* pfd = files.pfiles[fd];
	auto owner = static_cast<SharedPtr<vfs_file>&&>(pfd->owner);
	ReleaseGlobalFileDescriptor(pfd);
	files.pfiles[fd] = nullptr;
	return true;
}

//// ---- ---- SYSCALL ---- ---- ////

//{TODO} relative path
stdsint ProcessBlock::Open(rostr pathname, int flags, stduint mode, int directory_fd) {
	const auto context = Userman::GetCreationContext(*this);
	const auto& credentials = context.credentials;
	FilesysCreateAttributes creation;
	creation.uid = credentials.efct.uid;
	creation.gid = credentials.efct.gid;
	creation.mode = (mode & 0777) & ~context.mask;
	auto files = this->fileman.Lock();
	uni::SharedPtr<uni::vfs_file> directory;
	if (pathname && *pathname != '/' && directory_fd != AT_FDCWD) {
		if (directory_fd < 0 || stduint(directory_fd) >= files->pfiles.Count() ||
			!files->pfiles[directory_fd] || !files->pfiles[directory_fd]->owner) return -EBADF;
		directory = files->pfiles[directory_fd]->owner;
	}
	int fd = AllocateProcessFdSlot(*files);
	if (fd == -1) {
		plogwarn("no file slot available");
		return -EMFILE;
	}
	FileDescriptor* pfd = AllocateGlobalFileDescriptor();
	if (!pfd) {
		plogwarn("no file desc slot available");
		return -ENFILE;
	}
	
	vfs_file* file = nullptr;
	// Use the requesting process's credentials and CWD even when Fileman runs the lookup.
	int ret = Filesys::Open(pathname, flags, &file, files->cwd, &credentials, files->cwd_identity, &creation, directory);
	
	if (ret < 0 || !file) {
		ReleaseGlobalFileDescriptor(pfd);
		// plogwarn("pathname %s failed to %s", pathname, (flags & O_RDWR) ? "open" : "create");
		return ret < 0 ? ret : -1;
	}
	
	if (!AttachProcessFileDescriptor(*files, fd, pfd, file, flags)) {
		ReleaseGlobalFileDescriptor(pfd);
		return -ENOMEM;
	}
	return fd;
}
stdsint ProcessBlock::CreateDirectoryAt(int directory_fd, const char* path, stduint mode) {
	const auto context = Userman::GetCreationContext(*this);
	FilesysCreateAttributes creation;
	creation.uid = context.credentials.efct.uid;
	creation.gid = context.credentials.efct.gid;
	creation.mode = (mode & 0777) & ~context.mask;
	uni::vfs_file* opened = nullptr;
	int status;
	{
		auto files = fileman.Lock();
		uni::SharedPtr<uni::vfs_file> directory;
		if (path && *path != '/' && directory_fd != AT_FDCWD) {
			if (directory_fd < 0 || stduint(directory_fd) >= files->pfiles.Count() ||
				!files->pfiles[directory_fd] || !files->pfiles[directory_fd]->owner) return -EBADF;
			directory = files->pfiles[directory_fd]->owner;
		}
		status = Filesys::Open(path, O_CREAT | O_EXCL | O_DIRECTORY | O_RDONLY, &opened,
			files->cwd, &context.credentials, files->cwd_identity, &creation, directory);
	}
	if (opened) Filesys::Close(opened);
	return status;
}

auto ProcessBlock::OpenStandards(uni::Dnode* vtty) -> bool {
	auto focus_tty = self.focus_tty.Lock();
	if (!vtty) {
		*focus_tty = nullptr;
		return false;
	}
	*focus_tty = vtty;
	const stdsint stdin_fd = self.Open("/dev/tty", O_RDONLY); // stdin
	const stdsint stdout_fd = self.Open("/dev/tty", O_WRONLY); // stdout
	const stdsint stderr_fd = self.Open("/dev/tty", O_WRONLY); // stderr
	if (stdin_fd == 0 && stdout_fd == 1 && stderr_fd == 2) return true;
	plogwarn("ProcessBlock::OpenStandards");
	if (stderr_fd >= 0) self.Close(stderr_fd);
	if (stdout_fd >= 0) self.Close(stdout_fd);
	if (stdin_fd >= 0) self.Close(stdin_fd);
	*focus_tty = nullptr;
	return false;
}

stdsint ProcessBlock::Socket(stduint domain, stduint type, stduint protocol) {
	auto files = this->fileman.Lock();
	int fd = AllocateProcessFdSlot(*files);
	if (fd == -1) return -1;
	FileDescriptor* pfd = AllocateGlobalFileDescriptor();
	if (!pfd) return -1;

	vfs_file* file = nullptr;
	if (Filesys::CreateSocket(&file, uni::Network::SocketDomain(domain),
		uni::Network::SocketType(type), uni::Network::SocketProtocol(protocol)) < 0 || !file) {
		ReleaseGlobalFileDescriptor(pfd);
		return -1;
	}

	if (!AttachProcessFileDescriptor(*files, fd, pfd, file, O_RDWR)) {
		ReleaseGlobalFileDescriptor(pfd);
		return -1;
	}
	return fd;
}

stdsint ProcessBlock::BindSocket(int fd, const uni::Network::SocketAddress* address, stduint length) {
	if (!address || length < sizeof(uni::Network::SocketAddress)) return -1;
	auto files = this->fileman.Lock();
	if (fd < 0 || fd >= (stdsint)files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) return -1;
	auto* file = files->pfiles[fd]->vfile;
	if (!file->f_inode || (file->f_inode->i_mode & I_TYPE_MASK) != I_SOCK) return -1;
	if (length < address->length || address->length < sizeof(uni::Network::SocketAddress)) return -1;
	return Filesys::BindSocket(file, *address);
}

stdsint ProcessBlock::ConnectSocket(int fd, const uni::Network::SocketAddress* address, stduint length) {
	if (!address || length < sizeof(uni::Network::SocketAddress)) return -1;
	auto files = this->fileman.Lock();
	if (fd < 0 || fd >= (stdsint)files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) return -1;
	auto* file = files->pfiles[fd]->vfile;
	if (!file->f_inode || (file->f_inode->i_mode & I_TYPE_MASK) != I_SOCK) return -1;
	if (length < address->length || address->length < sizeof(uni::Network::SocketAddress)) return -1;
	return Filesys::ConnectSocket(file, *address);
}

stdsint ProcessBlock::ListenSocket(int fd, stduint backlog) {
	auto files = this->fileman.Lock();
	if (fd < 0 || fd >= (stdsint)files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) return -1;
	auto* file = files->pfiles[fd]->vfile;
	if (!file->f_inode || (file->f_inode->i_mode & I_TYPE_MASK) != I_SOCK) return -1;
	return Filesys::ListenSocket(file, backlog);
}

stdsint ProcessBlock::AcceptSocket(int fd, uni::Network::SocketAddress* address, stduint* address_length) {
	SharedPtr<vfs_file> retained_file;
	{
		auto files = this->fileman.Lock();
		if (fd < 0 || fd >= (stdsint)files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) return -1;
		auto* source = files->pfiles[fd]->vfile;
		if (!source->f_inode || (source->f_inode->i_mode & I_TYPE_MASK) != I_SOCK) return -1;
		retained_file = files->pfiles[fd]->owner;
	}
	if (!retained_file) return -1;

	vfs_file* accepted_file = nullptr;
	const stdsint accepted = Filesys::AcceptSocket(retained_file.get(), &accepted_file, address, address_length);
	if (accepted <= 0) return accepted;

	auto files = this->fileman.Lock();
	const int new_fd = AllocateProcessFdSlot(*files);
	if (new_fd == -1) {
		Filesys::Close(accepted_file);
		return -1;
	}
	FileDescriptor* pfd = AllocateGlobalFileDescriptor();
	if (!pfd) {
		files->pfiles[new_fd] = nullptr;
		Filesys::Close(accepted_file);
		return -1;
	}
	if (!AttachProcessFileDescriptor(*files, new_fd, pfd, accepted_file, O_RDWR)) {
		ReleaseGlobalFileDescriptor(pfd);
		return -1;
	}
	return new_fd;
}

stdsint ProcessBlock::SendSocket(int fd, const void* payload, stduint length, const uni::Network::SocketAddress* address) {
	if (length > 0x7FFFFFFFu) return -1;
	auto files = this->fileman.Lock();
	if (fd < 0 || fd >= (stdsint)files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) return -1;
	auto* file = files->pfiles[fd]->vfile;
	if (!file->f_inode || (file->f_inode->i_mode & I_TYPE_MASK) != I_SOCK) return -1;
	if (address && address->length < sizeof(uni::Network::SocketAddress)) return -1;
	return Filesys::SendSocket(file, payload, length, address);
}

stdsint ProcessBlock::RecvSocket(int fd, void* payload, stduint capacity,
	uni::Network::SocketAddress* address, stduint* address_length, stduint flags) {
	auto files = this->fileman.Lock();
	if (fd < 0 || fd >= (stdsint)files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) return -1;
	auto* file = files->pfiles[fd]->vfile;
	if (!file->f_inode || (file->f_inode->i_mode & I_TYPE_MASK) != I_SOCK) return -1;
	return Filesys::RecvSocket(file, payload, capacity, address, address_length, flags);
}

stdsint ProcessBlock::Poll(syscall_pollfd_t* fds, stduint nfds, stdsint timeout) {
	if (!nfds) {
		if (timeout > 0) syscall(syscall_t::REST, 1, (stduint)timeout);
		return 0;
	}
	if (!fds) return -1;
	const stduint start_tick = tick;
	const stduint timeout_ticks = timeout > 0 ?
		((stduint)timeout * CONFIG_SysTickFreq + 999) / 1000 : 0;

	for (;;) {
		stdsint ready = 0;
		{
			auto files = this->fileman.Lock();
			for0(i, nfds) {
				fds[i].revents = 0;
				const int fd = fds[i].fd;
				if (fd < 0 || fd >= (stdsint)files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) {
					fds[i].revents = syscall_poll_invalid;
					ready++;
					continue;
				}
				auto* file = files->pfiles[fd]->vfile;
				stduint revents = 0;
				if (Filesys::Poll(file, (stduint)fds[i].events, &revents) < 0) {
					fds[i].revents = syscall_poll_error;
					ready++;
					continue;
				}
				fds[i].revents = (sint16)revents;
				if (fds[i].revents) ready++;
			}
		}
		if (ready || timeout == 0) return ready;
		if (timeout > 0 && tick - start_tick >= timeout_ticks) return 0;
		stduint sleep_ms = 10;
		if (timeout > 0) {
			const stduint elapsed_ticks = tick - start_tick;
			const stduint remaining_ticks = elapsed_ticks < timeout_ticks ? timeout_ticks - elapsed_ticks : 0;
			if (!remaining_ticks) return 0;
			const stduint remaining_ms = (remaining_ticks * 1000 + CONFIG_SysTickFreq - 1) / CONFIG_SysTickFreq;
			if (remaining_ms < sleep_ms) sleep_ms = remaining_ms ? remaining_ms : 1;
		}
		syscall(syscall_t::REST, 1, sleep_ms);
	}
}

stdsint ProcessBlock::Fcntl(int fd, int cmd, stduint arg) {
	auto files = this->fileman.Lock();
	if (fd < 0 || fd >= (stdsint)files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) return -1;
	auto* entry = files->pfiles[fd];
	auto* file = entry->vfile;
	MutexLocal position_guard(&file->position_lock);
	switch (cmd) {
	case F_GETFL:
		return file->f_mode;
	case F_SETFL: {
		const int status_mask = O_APPEND | O_NONBLOCK;
		const int next_mode = (file->f_mode & ~status_mask) | ((int)arg & status_mask);
		file->f_mode = next_mode;
		return 0;
	}
	default:
		return -1;
	}
}

stdsint ProcessBlock::GetSocketAddress(int fd, bool peer,
	uni::Network::SocketAddress* address, stduint* address_length) {
	auto files = this->fileman.Lock();
	if (fd < 0 || fd >= (stdsint)files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) return -1;
	auto* file = files->pfiles[fd]->vfile;
	if (!file->f_inode || (file->f_inode->i_mode & I_TYPE_MASK) != I_SOCK) return -1;
	return Filesys::GetSocketAddress(file, peer, address, address_length);
}

stdsint ProcessBlock::SetSocketOption(int fd, stduint level, stduint option_name, int value) {
	auto files = this->fileman.Lock();
	if (fd < 0 || fd >= (stdsint)files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) return -1;
	auto* file = files->pfiles[fd]->vfile;
	if (!file->f_inode || (file->f_inode->i_mode & I_TYPE_MASK) != I_SOCK) return -1;
	return Filesys::SetSocketOption(file, level, option_name, value);
}

stdsint ProcessBlock::GetSocketOption(int fd, stduint level, stduint option_name, int* value) {
	auto files = this->fileman.Lock();
	if (fd < 0 || fd >= (stdsint)files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) return -1;
	auto* file = files->pfiles[fd]->vfile;
	if (!file->f_inode || (file->f_inode->i_mode & I_TYPE_MASK) != I_SOCK) return -1;
	return Filesys::GetSocketOption(file, level, option_name, value);
}

stdsint ProcessBlock::ShutdownSocket(int fd, stduint how) {
	auto files = this->fileman.Lock();
	if (fd < 0 || fd >= (stdsint)files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) return -1;
	auto* file = files->pfiles[fd]->vfile;
	if (!file->f_inode || (file->f_inode->i_mode & I_TYPE_MASK) != I_SOCK) return -1;
	return Filesys::ShutdownSocket(file, how);
}

stduint ProcessBlock::Rdwt(bool wr_type, stduint fid, Slice slice)
{
	_Comment(const) ProcessBlock* pb = this;
	if (!pb || this->state == ProcessBlock::State::Expiring || this->state == ProcessBlock::State::Invalid) {
		return 0;
	}
	const auto io_credentials = Userman::GetCredentials(*this);
	if (!PrepareUserBuffer(this, slice.address, slice.length, !wr_type)) return stduint(-EFAULT);
	auto files = this->fileman.Lock();
	if (fid >= files->pfiles.Count()) {
		return stduint(-EBADF);
	}
	if (!pb || fid >= files->pfiles.Count() || !files->pfiles[fid] || !files->pfiles[fid]->vfile)
		return stduint(-EBADF);
	// I/O uses the access granted at open time, including for inherited descriptors.
	const int mode = files->pfiles[fid]->vfile->f_mode & O_ACCMODE;
	if (wr_type ? (mode != O_WRONLY && mode != O_RDWR) : mode == O_WRONLY)
		return stduint(-EBADF);
	
	auto retained_file = files->pfiles[fid]->owner;
	vfs_file* file = retained_file.get();
	const bool is_magic_tty = file->f_inode &&
		(stduint)file->f_inode->internal_handler == (stduint)~0;

	// Check if this is a pipe that may block during I/O.
	// Pipe I/O must NOT hold fileman lock, because ReadPipe/WritePipe can
	// block the current thread, and other threads (or process cleanup) need
	// to acquire fileman lock to proceed.
	const bool is_pipe = file->f_inode &&
		(file->f_inode->i_mode & I_TYPE_MASK) == I_NAMED_PIPE;
	PipeChannel* pipe_chan = nullptr;

	if (is_magic_tty) {
		// Task_Console owns the focus_tty path; terminal I/O has no seek offset.
		stduint total_bytes = 0;
		stduint bytes_left = slice.length;
		stduint curr_addr = slice.address;

		files.Unlock();
		while (bytes_left > 0) {
			stduint chunk = minof(bytes_left, (stduint)FSBUF_SIZE);
			FMT_ConsoleMsg_RDWR req = { curr_addr, chunk, pb->getID() };
			stduint ret = 0;
			syssend(Task_Console, &req, sizeof(req), _IMM(wr_type ? ConsoleMsg::WRIT : ConsoleMsg::READ));
			sysrecv(Task_Console, &ret, sizeof(ret));
			if ((stdsint)ret <= 0) {
				break;
			}

			total_bytes += ret;
			curr_addr += ret;
			bytes_left -= ret;
			if (ret < chunk) {
				break;
			}
		}

		return total_bytes;
	}

	const bool regular = file->f_inode && (file->f_inode->i_mode & I_TYPE_MASK) == I_REGULAR;
	// A request owns its open-file offset and all append chunks until completion.
	Mutex_T<ThreadBlock>* position_lock = regular ? &file->position_lock : nullptr;
	struct IoGuard {
		Mutex_T<ThreadBlock>* position;
		bool write;
		IoGuard(Mutex_T<ThreadBlock>* p, bool w) : position(p), write(w) {
			if (position) position->Acquire();
			if (write) file_write_request_lock.Acquire();
		}
		~IoGuard() {
			if (write) file_write_request_lock.Release();
			if (position) position->Release();
		}
	} io_guard(position_lock, regular && wr_type);

	// For pipes, release fileman lock before doing I/O that may block.
	// ReadPipe/WritePipe can block the thread, and holding fileman lock
	// during that time prevents other threads from accessing file descriptors
	// (e.g., process exit cleanup, dup2, etc.), causing deadlocks.
	if (is_pipe) {
		pipe_chan = Filesys::AcquirePipeChannel(file);
		if (!pipe_chan) return 0;
		files.Unlock();
	}

	int total_bytes = 0;
	int bytes_left = slice.length;
	int io_error = 0;
	stduint curr_addr = slice.address;
	byte* buffer = new byte[FSBUF_SIZE];
	if (!buffer) {
		if (pipe_chan) Filesys::ReleasePipeChannel(pipe_chan);
		return stduint(-ENOMEM);
	}

	// Loop to process data in chunks due to kernel buffer size limits
	// and to safely transfer data across different address spaces.
	while (bytes_left > 0) {
		// Calculate the chunk size for this iteration
		int chunk = minof(bytes_left, FSBUF_SIZE);
		int bytes_processed = 0;

		if (wr_type) {
			if (MccaMemCopyP(
				buffer, nullptr, true,
				(void*)curr_addr, pb, false,
				chunk) != stduint(chunk)) {
				io_error = -EFAULT;
				break;
			}
			if (is_pipe) {
				bytes_processed = Filesys::WritePipe(pipe_chan, buffer, chunk);
			}
			else if (file->f_inode && (file->f_inode->i_mode & I_TYPE_MASK) == I_CHAR_SPECIAL) {
				// Bypass global vfs_lock spinlock for character special devices to avoid deadlocks.
				bytes_processed = file->f_inode->i_sb->fs->writfl(file->f_inode->internal_handler, Slice64{ file->f_pos, (stduint)chunk }, (const byte*)buffer);
			}
			else {
				bytes_processed = Filesys::Write(file, buffer, chunk, regular, &io_credentials);
			}
		}
		else {
			if (is_pipe) {
				bytes_processed = Filesys::ReadPipe(pipe_chan, buffer, chunk);
			}
			else if (file->f_inode && (file->f_inode->i_mode & I_TYPE_MASK) == I_CHAR_SPECIAL) {
				// Bypass global vfs_lock spinlock for character special devices to avoid deadlocks.
				bytes_processed = file->f_inode->i_sb->fs->readfl(file->f_inode->internal_handler, Slice64{ file->f_pos, (stduint)chunk }, (byte*)buffer);
			}
			else {
				bytes_processed = Filesys::Read(file, buffer, chunk);
			}
			if (bytes_processed > 0) {
				if (MccaMemCopyP(
					(void*)curr_addr, pb, false,
					buffer, nullptr, true,
					bytes_processed) != stduint(bytes_processed)) {
					io_error = -EFAULT;
					break;
				}
			}
		}

		// Break if error occurred or EOF reached
		if (bytes_processed <= 0) {
			if (bytes_processed < 0) io_error = bytes_processed;
			break;
		}

		// Update tracking variables
		total_bytes += bytes_processed;
		curr_addr += bytes_processed;
		bytes_left -= bytes_processed;

		// Backend VFS I/O advances regular offsets; raw character drivers do not.
		if (!is_pipe && file->f_inode && (file->f_inode->i_mode & I_TYPE_MASK) == I_CHAR_SPECIAL)
			file->f_pos += bytes_processed;

		// If the processed bytes are less than the chunk requested, we likely hit the end of the file.
		if (bytes_processed < chunk) {
			break;
		}
	}


	delete[] buffer;
	if (pipe_chan) Filesys::ReleasePipeChannel(pipe_chan);
	return total_bytes > 0 ? total_bytes : io_error;
}

bool ProcessBlock::Close(int fid)
{
	SharedPtr<vfs_file> owner;
	{
		auto files = this->fileman.Lock();
		if (fid < 0 || fid >= (stdsint)files->pfiles.Count() || !files->pfiles[fid]) return false;
		auto* pfd = files->pfiles[fid];
		owner = static_cast<SharedPtr<vfs_file>&&>(pfd->owner);
		files->pfiles[fid] = nullptr;
		ReleaseGlobalFileDescriptor(pfd);
	}
	return true;
}

//{} unchk unused
sint64 ProcessBlock::Seek(int fd, sint64 off, int whence) {
	auto files = this->fileman.Lock();
	// Validate ProcessBlock and File Descriptor
	if (fd < 0 || stduint(fd) >= files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->vfile) return -EBADF;
	vfs_file* file = files->pfiles[fd]->vfile;
	if (!file->f_inode) return -EBADF;
	const stduint type = file->f_inode->i_mode & I_TYPE_MASK;
	if (type == I_NAMED_PIPE || type == I_SOCK) return -ESPIPE;
	MutexLocal position_guard(&file->position_lock);
	const uint64 size = file->f_inode->i_size;
	uint64 base;
	// SEEK_SET: 0, SEEK_CUR: 1, SEEK_END: 2
	switch (whence) {
	case 0: base = 0; break;
	case 1: base = file->f_pos; break;
	case 2: base = size; break;
	default: return -EINVAL; // Invalid whence
	}
	// POSIX allows seeking past the end of a file (creates a hole on next write),
	// but seeking before the beginning of the file is strictly an error.
	uint64 position;
	if (off < 0) {
		const uint64 distance = uint64(-(off + 1)) + 1;
		if (distance > base) return -EINVAL;
		position = base - distance;
	}
	else {
		if (base > uint64(INT64_MAX) || uint64(off) > uint64(INT64_MAX) - base) return -EOVERFLOW;
		position = base + uint64(off);
	}
	if (position > uint64(INT64_MAX)) return -EOVERFLOW;
	// Regular files may seek past EOF; the write path zero-fills the gap.
	if (type != I_REGULAR) position = minof(position, size);
	// All descriptor aliases observe this one open-file offset.
	file->f_pos = position;
	return sint64(position);
}

stdsint ProcessBlock::Dup2(int oldfd, int newfd) {
	auto files = this->fileman.Lock();

	// Validate original file descriptor
	if (oldfd < 0 || oldfd >= (stdsint)files->pfiles.Count() || !files->pfiles[oldfd]) {
		return -1;
	}

	if (newfd < 0) {
		// Find a minimum available file slot (dup semantics)
		for (stduint i = 0; i < files->pfiles.Count(); i++) {
			if (!files->pfiles[i]) {
				newfd = i;
				break;
			}
		}
		if (newfd == -1 && files->pfiles.Count() < DEFAULT_FILES_LIMIT) {
			newfd = files->pfiles.Count();
			files->pfiles.Append(nullptr);
		}
		if (newfd == -1) {
			plogwarn("no file slot available");
			return -1;
		}
	}
	else {
		if (newfd >= (stdsint)DEFAULT_FILES_LIMIT) return -1;
		// POSIX standard: doing nothing if oldfd equals newfd
		if (oldfd == newfd) {
			return newfd;
		}

		// Expand the process file descriptors vector size if needed
		while (files->pfiles.Count() <= (stduint)newfd) {
			files->pfiles.Append(nullptr);
		}
	}

	// Duplicate descriptor to the target slot
	auto* clone = FileDescriptor_Clone(files->pfiles[oldfd]);
	if (!clone) return -1;
	if (files->pfiles[newfd]) CloseFileSlotUnlocked(*files, newfd);
	files->pfiles[newfd] = clone;

	return newfd;
}

stdsint ProcessBlock::Pipe(int pipefd[2]) {
	auto files = this->fileman.Lock();
	vfs_file* reader = nullptr;
	vfs_file* writer = nullptr;

	if (Filesys::CreatePipe(&reader, &writer) < 0) {
		return -1;
	}

	// Helper logic to allocate fd and bind FileDescriptor in fileman
	auto alloc_fd = [&files](vfs_file* file, int mode) -> int {
		int fd = AllocateProcessFdSlot(*files);
		if (fd == -1) { Filesys::Close(file); return -1; }

		FileDescriptor* pfd = AllocateGlobalFileDescriptor();
		if (!pfd) { Filesys::Close(file); return -1; }

		if (!AttachProcessFileDescriptor(*files, fd, pfd, file, mode)) {
			ReleaseGlobalFileDescriptor(pfd);
			return -1;
		}
		return fd;
	};

	int fd_r = alloc_fd(reader, O_RDONLY);
	int fd_w = alloc_fd(writer, O_WRONLY);

	if (fd_r < 0 || fd_w < 0) {
		if (fd_r >= 0) CloseFileSlotUnlocked(*files, fd_r);
		if (fd_w >= 0) CloseFileSlotUnlocked(*files, fd_w);
		return -1;
	}

	// Safely copy fd values to user space array
	MccaMemCopyP(
		pipefd, this, false,
		&fd_r, nullptr, true,
		sizeof(int));
	MccaMemCopyP(
		pipefd + 1, this, false,
		&fd_w, nullptr, true,
		sizeof(int));

	return 0;
}

FileDescriptor* FileDescriptor_Clone(FileDescriptor* src) {
	if (!src || !src->owner) return nullptr;
	auto* pfd = AllocateGlobalFileDescriptor();
	if (!pfd) return nullptr;
	pfd->owner = src->owner;
	pfd->vfile = pfd->owner.get();
	return pfd;
}

#if defined(_MCU_STM32H7x)
// Fileman bootstraps before the SD mount publishes the virtual root, so the user app start is retried
static constexpr stduint _usr_app_retry_delay = CONFIG_SysTickFreq / 5;
static constexpr stduint _usr_app_retry_limit = 25;
static stduint _usr_app_retry_count = 0;

static bool _StartUserApp(const String& runtime_root, const char* name, bool tty_master) {
	String path = String::newFormat("%s/apps/%s", runtime_root.reference(), name);
	ProcessBlock* pb = Taskman::CreateFile(path.reference(), RING_U, Task_Init, nullptr, false);
	if (!pb) {
		plogwarn("[Fileman] Failed to start %s.", name);
		return false;
	}
	pb->main_thread->name.reset(StrHeap(name));
	auto* terminal = DefaultVTTY();
	pb->OpenStandards(terminal);
	Taskman::Append(pb);
	Taskman::AppendThread(pb->main_thread);
	if (tty_master && terminal && terminal->type) {
		auto tty = (vtty_type_t*)terminal->type;
		tty->master_pid = pb->pid;
		tty->proc_group.Append(pb->pid);
	}
	return true;
}

static void _TryStartUserApp() {
	const auto& runtime_root = Filesys::GetSystemRuntimeRootPath();
	if (!runtime_root.getByteCount()) {
		if (++_usr_app_retry_count <= _usr_app_retry_limit) {
			(void)Systime::AppendDriverMessage(_usr_app_retry_delay, Task_FileSys, _IMM(FilemanMsg::TEST));
		}
		else plogerro("[Fileman] no runtime root, the user app is not started");
		return;
	}
	auto& serial = SerialSTM32H7UART1();
	if (auto* input = VTTY_INNQ(serial.GetVTTY()); input && !input->isEmpty()) serial.EnsureCot();
	Consman_InitializeFreeType();
	_StartUserApp(runtime_root, "ribbon", false);
}
#endif

//// ---- ---- SERVICE ---- ---- ////

#if ((_MCCA & 0xFF00) == 0x8600 || defined(_MCU_STM32H7x)) && CONFIG_ENABLE_USB
static bool IsUSBStorageSource(stduint tid) {
	if (tid == Task_Devsman) return true;
	if (tid == Task_Usb_Serv) return true;
	return false;
}
#endif

#if 1
// Copy all user input before acquiring descriptor or VFS locks.
static stdsint HandleFileOperation(ProcessBlock& caller, SyscallExtendFile operation,
	stdsint argument, stduint address, stduint capacity) {
	union {
		file_truncate_request_t resize;
		file_access_at_request_t access;
		file_remove_at_request_t remove;
		file_rename_at_request_t rename;
	} request{};
	stduint length;
	switch (operation) {
	case SyscallExtendFile::TruncatePath:
	case SyscallExtendFile::TruncateDescriptor: length = sizeof(request.resize); break;
	case SyscallExtendFile::CheckAccessAt: length = sizeof(request.access); break;
	case SyscallExtendFile::RemoveAt: length = sizeof(request.remove); break;
	case SyscallExtendFile::RenameAt: length = sizeof(request.rename); break;
	default: return -ENOSYS;
	}
	if (!address || MccaMemCopyP(&request, nullptr, true, (void*)address, &caller,
		caller.ring == RING_M, length) != length) return -EFAULT;
	const bool resizing = operation == SyscallExtendFile::TruncatePath || operation == SyscallExtendFile::TruncateDescriptor;
	if (resizing && request.resize.length < 0) return -EINVAL;
	if (operation == SyscallExtendFile::RemoveAt && (request.remove.flags & ~AT_REMOVEDIR)) return -EINVAL;
	auto path = uni::make_unique<char[]>(capacity);
	if (!path) return -ENOMEM;
	stdsint status = -EFAULT;
	if (operation != SyscallExtendFile::TruncateDescriptor &&
		!MccaStrCopyP(path.get(), capacity, resizing ? request.resize.path :
			operation == SyscallExtendFile::CheckAccessAt ? request.access.path :
			operation == SyscallExtendFile::RemoveAt ? request.remove.path : request.rename.source,
			&caller, nullptr, &status)) return status;
	uni::UniquePtr<char[]> destination;
	if (operation == SyscallExtendFile::RenameAt) {
		destination = uni::make_unique<char[]>(capacity);
		if (!destination) return -ENOMEM;
		if (!MccaStrCopyP(destination.get(), capacity, request.rename.destination, &caller, nullptr, &status)) return status;
	}
	const auto credentials = Userman::GetCredentials(caller);
	auto files = caller.fileman.Lock();
	auto retain = [&](stdsint fd, uni::SharedPtr<uni::vfs_file>& result) -> int {
		if (fd < 0 || stduint(fd) >= files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->owner) return -EBADF;
		result = files->pfiles[fd]->owner;
		return 0;
	};
	uni::SharedPtr<uni::vfs_file> directory;
	if (operation == SyscallExtendFile::TruncateDescriptor) {
		const int retained = retain(argument, directory);
		return retained < 0 ? retained : Filesys::Truncate(directory.get(), uint64(request.resize.length), &credentials);
	}
	if (operation == SyscallExtendFile::TruncatePath)
		return Filesys::TruncatePath(path.get(), uint64(request.resize.length), credentials, files->cwd, files->cwd_identity);
	if (path[0] != '/' && argument != AT_FDCWD) {
		const int retained = retain(argument, directory);
		if (retained < 0) return retained;
	}
	if (operation == SyscallExtendFile::CheckAccessAt)
		return Filesys::AccessAt(path.get(), request.access.mode, request.access.flags, directory, credentials, files->cwd, files->cwd_identity);
	if (operation == SyscallExtendFile::RemoveAt)
		return request.remove.flags & AT_REMOVEDIR ?
			Filesys::RemoveDirectory(path.get(), files->cwd, &credentials, files->cwd_identity, directory) :
			Filesys::Unlink(path.get(), files->cwd, &credentials, files->cwd_identity, directory);
	uni::SharedPtr<uni::vfs_file> target_directory;
	if (destination[0] != '/' && request.rename.destination_directory_fd != AT_FDCWD) {
		const int retained = retain(request.rename.destination_directory_fd, target_directory);
		if (retained < 0) return retained;
	}
	return Filesys::Rename(path.get(), destination.get(), files->cwd, &credentials, files->cwd_identity, directory, target_directory);
}

void serv_file_loop()// for IDE 0:0, 0:1
{
	{
		auto f_desc = f_desc_info.Lock();
		f_desc->table = new FileDescriptor[GlobalFileDescriptorCount]();
		f_desc->count = 0;
	}
	constexpr stduint pathbuf_size = 512;
	byte* const pathbuf = new byte[pathbuf_size];
	//
	stduint to_args[8] = {};// 8*4=32 bytes
	stduint sig_type = 0, sig_src = 0;
	stduint retval[1];
	bool bootstrapped = false;
	::ThreadBlock* tb;

	while (true) {
		Filesys::RetryReclaims();
		switch ((FilemanMsg)sig_type)
		{
		case FilemanMsg::TEST:// (no-feedback)
		{
			#if defined(_MCU_STM32H7x)
			// The bootstrap below runs before the SD mount, so a repeated TEST retries the user app start
			if (bootstrapped) {
				_TryStartUserApp();
				break;
			}
			#endif
			if (bootstrapped) {
				plogerro("Fileman TEST after bootstrapped: recv_ret=%d src=%u type=%u args=%[x] %[x] %[x] %[x]",
					retval[0],
					sig_src,
					sig_type,
					to_args[0],
					to_args[1],
					to_args[2],
					to_args[3]);
				#if CONFIG_ENABLE_MMU
				plogerro(">>> %x", Taskman::LocateThread(sig_src)->parent_process->paging.root_level_page);
				#endif
				plogerro("Fileman: TEST message received after bootstrapped");
				break;
			}
			bootstrapped = true;
			// Init
			#if (_MCCA & 0xFF00) == 0x8600
			// Filesys::Tree(Console, true);
			Consman_InitializeFreeType();
			ProcessBlock* init_p = Taskman::CreateFile(("/md0/init"), RING_U, Task_Kernel, nullptr, false);
			if (init_p) {
				init_p->main_thread->name.reset(StrHeap("init"));
				{
					auto* terminal = DefaultVTTY();
					auto focus_tty = init_p->focus_tty.Lock();
					*focus_tty = terminal;
					if (*focus_tty) {
						init_p->Open("/dev/tty", O_RDWR); // stdin
						init_p->Open("/dev/tty", O_RDWR); // stdout
						init_p->Open("/dev/tty", O_RDWR); // stderr
					}
				}
				Taskman::Append(init_p);
				Taskman::AppendThread(init_p->main_thread);
			}
			else {
				plogerro("Failed to load /md0/init");
			}
			#endif

			// Shell
			#if (_MCCA & 0xFF00) == 0x8600
			#if _GUI_ENABLE
			ProcessBlock* ribbon = Taskman::CreateFile(("/md0/ribbon"), RING_U, Task_Init, nullptr, false);
			if (!ribbon) {
				plogwarn("[Fileman] Failed to start ribbon.");
			}
			else {
				ribbon->main_thread->name.reset(StrHeap("ribbon"));
				ribbon->OpenStandards(DefaultVTTY());
			}
			Taskman::Append(ribbon);
			Taskman::AppendThread(ribbon->main_thread);

			//{TORM}
			ploginfo("Loading first Shell...");
			ProcessBlock* shell_p = Taskman::Create((void*)&serv_shell_process, RING_M);
			if (shell_p) shell_p->main_thread->name.reset(StrHeap("shell"));
			ploginfo("Create new shell-form: pid%u", shell_p ? shell_p->pid : 0);
			#else
			Bcons_EnsureCot(0);
			#endif

			#elif (_MCCA & 0xFF00) == 0x1000
			// The terminal application is started by the first UART0 input.

			#elif defined(_MCU_STM32H7x)
			// The virtual root is absent on this first bootstrap, the helper re-arms TEST in that case
			_TryStartUserApp();
			#endif
			if (Taskman::Locate(Task_Init)) {
				(void)syssend_async(Task_Devsman, nullptr, 0,
					_IMM(DevsmanMsg::LOAD_DRIVER_DIRECTORY));
			}
			break;
		}
		case FilemanMsg::RUPT:// (usercall-forbidden&meaningless)
			break;
		case FilemanMsg::OPEN://(flags, thid, usr_filename, mode) | open a file and return the file descriptor
		{
			stduint retval = ~_IMM0;
			ProcessBlock* safe_pb = ProcessBlock::AcquireActive(to_args[1]);
			if (safe_pb) {
				const bool valid_path = MccaStrCopyP((char*)pathbuf, pathbuf_size,
					(rostr)to_args[2], safe_pb) && pathbuf[0];
				// ploginfo("[fileman] TID %u open %s with %[32H]", to_args[1], pathbuf, to_args[0]);
				if (valid_path)
					retval = static_cast<stduint>(safe_pb->Open((rostr)pathbuf, to_args[0], to_args[3]));
				ProcessBlock::Release(safe_pb);
			}
			syssend(sig_src, &retval, sizeof(retval), 0);
			break;
		}
		case FilemanMsg::CLOSE:// -> 0 for success
		{
			stdsint ret = -1;
			ProcessBlock* safe_pb = ProcessBlock::AcquireActiveByPID(to_args[1]);
			if (safe_pb) {
				ret = safe_pb->Close(to_args[0]) ? 0 : -1;// POSIX Close
				ProcessBlock::Release(safe_pb);
			}
			syssend(sig_src, &ret, sizeof(ret), 0);
			break;
		}
		case FilemanMsg::READ://
		case FilemanMsg::WRITE://
		{

			ProcessBlock* safe_pb = ProcessBlock::AcquireActive(to_args[3]);
			if (safe_pb) {
				stduint ret = safe_pb->Rdwt(
					(FilemanMsg)sig_type == FilemanMsg::WRITE,
					to_args[0], Slice{ to_args[1], to_args[2] }
				);
				syssend(sig_src, &ret, sizeof(ret));
				ProcessBlock::Release(safe_pb);
			}
			else {
				stduint err_ret = 0;
				if (to_args[3] != sig_src) syssend(sig_src, &err_ret, sizeof(err_ret));
			}
			// ploginfo("[fileman] rdwt %d %d %d", to_args[0], to_args[1], to_args[2]);
			break;
		}
		case FilemanMsg::REMOVE: // (pathname, operation), identity comes from the sending thread
		{
			const auto operation = file_remove_operation_t(to_args[1]);
			const bool legacy = operation == file_remove_operation_t::Unlink;
			stdsint status = -ESRCH;
			auto* caller = ProcessBlock::AcquireActive(sig_src);
			if (caller) {
				if (!legacy && operation != file_remove_operation_t::RemoveDirectory && operation != file_remove_operation_t::UnlinkStatus) status = -EINVAL;
				else if (MccaStrCopyP((char*)pathbuf, pathbuf_size, (rostr)to_args[0], caller, nullptr, &status)) {
					const auto credentials = Userman::GetCredentials(*caller);
					auto files = caller->fileman.Lock();
					if (legacy) status = Filesys::Remove((rostr)pathbuf, files->cwd, &credentials, files->cwd_identity) ? 1 : 0;
					else if (operation == file_remove_operation_t::UnlinkStatus) status = Filesys::Unlink((rostr)pathbuf, files->cwd, &credentials, files->cwd_identity);
					else status = Filesys::RemoveDirectory((rostr)pathbuf, files->cwd, &credentials, files->cwd_identity);
				}
			}
			if (legacy && status < 0) status = 0;
			syssend(sig_src, &status, sizeof(status));
			if (caller) ProcessBlock::Release(caller);
			break;
		}
		case FilemanMsg::ENUMER:
		{
			if (to_args[4] == _IMM(file_property_query_t::ReadDirectoryEntries)) {
				stdsint status = -ESRCH;
				auto* caller = to_args[3] == sig_src ? ProcessBlock::AcquireActive(sig_src) : nullptr;
				if (caller) {
					uni::SharedPtr<uni::vfs_file> file;
					{
						auto files = caller->fileman.Lock();
						const stduint fd = to_args[0];
						if (fd < files->pfiles.Count() && files->pfiles[fd]) file = files->pfiles[fd]->owner;
					}
					status = -EBADF;
					if (file) {
						const stduint capacity = to_args[2];
						if (capacity > (~stduint(0) >> 1) || capacity > ~_IMM0 / sizeof(directory_entry_full_t)) status = -EINVAL;
						else if (!capacity) status = 0;
						else if (!to_args[1] || to_args[1] > ~_IMM0 - capacity * sizeof(directory_entry_full_t)) status = -EFAULT;
						else {
							auto entries = uni::make_unique<directory_entry_full_t[]>(capacity);
							status = -ENOMEM;
							if (entries) {
								status = 0;
								{
									MutexLocal position_guard(&file->position_lock);
									for (stduint i = 0; i < capacity; ++i) {
										const int next = Filesys::EnumerFull(file.get(), entries[i]);
										if (next <= 0) { if (!status) status = next; break; }
										++status;
									}
								}
								if (status > 0) {
									const stduint bytes = stduint(status) * sizeof(directory_entry_full_t);
									const bool kernel_output = caller->ring == RING_M;
									if (MccaMemCopyP((void*)to_args[1], kernel_output ? nullptr : caller, kernel_output,
										entries.get(), nullptr, true, bytes) != bytes) status = -EFAULT;
								}
							}
						}
					}
					file.reset();
					syssend(sig_src, &status, sizeof(status));
					ProcessBlock::Release(caller);
				}
				else syssend(sig_src, &status, sizeof(status));
				break;
			}
			ProcessBlock* safe_pb = ProcessBlock::AcquireActive(to_args[3]);

			stduint ret = 0;
			if (safe_pb) {
				{
					auto files = safe_pb->fileman.Lock();
					int fd = to_args[0];
					if (fd >= 0 && fd < (stdsint)files->pfiles.Count() && files->pfiles[fd] && files->pfiles[fd]->vfile) {
						MutexLocal position_guard(&files->pfiles[fd]->vfile->position_lock);
						ret = Filesys::Enumer(files->pfiles[fd]->vfile, (void*)to_args[1], to_args[2], safe_pb);
					}
				}
				syssend(sig_src, &ret, sizeof(ret));
				ProcessBlock::Release(safe_pb);
			}
			else {
				if (to_args[3] != sig_src) syssend(sig_src, &ret, sizeof(ret));
			}
			break;
		}


		case FilemanMsg::SETD:
		{
			stdsint err_ret = -1;
			stdsint reply = 0;
			ProcessBlock* safe_pb = ProcessBlock::AcquireActive(to_args[1]);
			if (!safe_pb) {
				syssend(sig_src, &err_ret, sizeof(err_ret));
				break;
			}
			const bool valid_path = MccaStrCopyP((char*)pathbuf, pathbuf_size,
				(rostr)to_args[0], safe_pb) && pathbuf[0];
			if (valid_path) {
				const auto credentials = Userman::GetCredentials(*safe_pb);
				auto files = safe_pb->fileman.Lock();
				reply = Filesys::ChangeDirectory((const char*)pathbuf, files->cwd,
					files->cwd_identity, files->cwd_inode, credentials);
			}
			else reply = err_ret;
			syssend(sig_src, &reply, sizeof(reply));
			ProcessBlock::Release(safe_pb);
			break;
		}

		case FilemanMsg::GETD:
		{
			ProcessBlock* safe_pb = ProcessBlock::AcquireActive(to_args[2]);
			if (!safe_pb) {
				stdsint err_ret = -ESRCH;
				syssend(sig_src, &err_ret, sizeof(err_ret));
				break;
			}
			stduint usr_buf = to_args[0];
			stduint size = to_args[1];
			if (!usr_buf || size == 0) {
				stdsint err_ret = -EINVAL;
				syssend(sig_src, &err_ret, sizeof(err_ret));
				ProcessBlock::Release(safe_pb);
				break;
			}
			String abs_path;
			stdsint status;
			{
				auto files = safe_pb->fileman.Lock();
				status = Filesys::GetWorkingDirectory(files->cwd, files->cwd_identity, abs_path);
			}
			if (status < 0) {
				syssend(sig_src, &status, sizeof(status));
				ProcessBlock::Release(safe_pb);
				break;
			}
			stduint path_len = StrLength(abs_path.reference());
			if (size < path_len + 1) {
				stdsint size_err = -ERANGE;
				syssend(sig_src, &size_err, sizeof(size_err));
				ProcessBlock::Release(safe_pb);
				break;
			}
			stduint copied = MccaMemCopyP((void*)usr_buf, safe_pb, false,
				abs_path.reference(), nullptr, true, path_len + 1);
			stdsint get_ret = (copied < path_len + 1) ? -EFAULT : (stdsint)path_len;
			syssend(sig_src, &get_ret, sizeof(get_ret));
			ProcessBlock::Release(safe_pb);
			break;
		}

		// ... ...

		case FilemanMsg::STAT:
		{
			const auto query = file_property_query_t(to_args[3]);
			const bool at = query == file_property_query_t::ReadPathAt;
			const bool full = at || query == file_property_query_t::ReadPathFull || query == file_property_query_t::ReadPathNoFollowFull;
			const bool links = query == file_property_query_t::ReadPathLinks ||
				query == file_property_query_t::ReadPathNoFollowLinks;
			const bool nofollow = query == file_property_query_t::ReadPathNoFollow ||
				query == file_property_query_t::ReadPathNoFollowLinks || query == file_property_query_t::ReadPathNoFollowFull;
			const bool supported = links || full || query == file_property_query_t::ReadPath ||
				query == file_property_query_t::ReadPathNoFollow;
			stdsint status = supported ? -ESRCH : -EINVAL;
			auto* caller = supported && to_args[0] == sig_src ? ProcessBlock::AcquireActive(sig_src) : nullptr;
			if (caller) {
				// Copy user paths before entering VFS; user memory preparation can fault.
				file_status_at_request_t request{};
				bool copied = true;
				if (at && (!to_args[1] || MccaMemCopyP(&request, nullptr, true, (void*)to_args[1],
					caller, caller->ring == RING_M, sizeof(request)) != sizeof(request))) { status = -EFAULT; copied = false; }
				if (copied && at && (request.flags & ~AT_SYMLINK_NOFOLLOW)) { status = -EINVAL; copied = false; }
				if (copied) copied = MccaStrCopyP((char*)pathbuf, pathbuf_size,
					at ? request.path : (rostr)to_args[1], caller, nullptr, &status);
				uni::UniquePtr<file_status_full_t> result;
				if (full) result = uni::make_unique<file_status_full_t>();
				file_status_links_t legacy{};
				if (full && !result) {
					status = -ENOMEM;
					syssend(sig_src, &status, sizeof(status));
					ProcessBlock::Release(caller);
					break;
				}
				const auto credentials = Userman::GetCredentials(*caller);
				if (copied) {
					{
						auto files = caller->fileman.Lock();
						uni::SharedPtr<uni::vfs_file> directory;
						if (at && pathbuf[0] != '/' && request.directory_fd != AT_FDCWD) {
							const int fd = request.directory_fd;
							if (fd < 0 || stduint(fd) >= files->pfiles.Count() || !files->pfiles[fd] || !files->pfiles[fd]->owner) status = -EBADF;
							else directory = files->pfiles[fd]->owner;
						}
						if (at) {
							if (pathbuf[0] == '/' || request.directory_fd == AT_FDCWD || directory)
								status = Filesys::StatAt((const char*)pathbuf, request.flags, directory,
									credentials, files->cwd, files->cwd_identity, *result);
						}
						else if (full) status = nofollow ?
							Filesys::LstatPath((const char*)pathbuf, credentials, files->cwd, files->cwd_identity, *result) :
							Filesys::StatPath((const char*)pathbuf, credentials, files->cwd, files->cwd_identity, *result);
						else status = nofollow ?
							Filesys::LstatPath((const char*)pathbuf, credentials, files->cwd, files->cwd_identity, legacy) :
							Filesys::StatPath((const char*)pathbuf, credentials, files->cwd, files->cwd_identity, legacy);
					}
					if (!status) {
						const bool kernel_output = caller->ring == RING_M;
						const stduint size = full ? sizeof(file_status_full_t) : links ? sizeof(file_status_links_t) : sizeof(file_status_t);
						if (!to_args[2] || to_args[2] > ~_IMM0 - size ||
							MccaMemCopyP((void*)to_args[2],
							kernel_output ? nullptr : caller, kernel_output,
							full ? static_cast<void*>(result.get()) : static_cast<void*>(&legacy), nullptr, true, size) != size) status = -EFAULT;
					}
				}
			}
			syssend(sig_src, &status, sizeof(status));
			if (caller) ProcessBlock::Release(caller);
			break;
		}
		case FilemanMsg::PERMIT:
		{
			stdsint status = -ESRCH;
			auto* caller = ProcessBlock::AcquireActive(to_args[0]);
			if (caller) {
				const bool copied = MccaStrCopyP((char*)pathbuf, pathbuf_size, (rostr)to_args[1], caller, nullptr, &status);
				if (copied) {
					file_permission_request_t change;
					change.mode = to_args[3];
					change.uid = stdsint(to_args[4]);
					change.gid = stdsint(to_args[5]);
					const auto credentials = Userman::GetCredentials(*caller);
					auto files = caller->fileman.Lock();
					status = Filesys::SetPermissionsPath((const char*)pathbuf, credentials, files->cwd, files->cwd_identity, change, to_args[2] != 0);
				}
			}
			syssend(sig_src, &status, sizeof(status));
			if (caller) ProcessBlock::Release(caller);
			break;
		}
		case FilemanMsg::RENAME:
		case FilemanMsg::SYMLINK:
		case FilemanMsg::LINK:
		{
			stdsint status = -ESRCH;
			// Resolve identity from the actual sending thread, never from a PID supplied in the request.
			auto* caller = ProcessBlock::AcquireActive(sig_src);
			if (caller) {
				auto destination = uni::make_unique<char[]>(pathbuf_size);
				if (!destination) status = -ENOMEM;
				else if (MccaStrCopyP((char*)pathbuf, pathbuf_size, (rostr)to_args[0], caller, nullptr, &status) &&
					MccaStrCopyP(destination.get(), pathbuf_size, (rostr)to_args[1], caller, nullptr, &status)) {
					const auto credentials = Userman::GetCredentials(*caller);
					auto files = caller->fileman.Lock();
					status = sig_type == _IMM(FilemanMsg::LINK) ?
						Filesys::Link((const char*)pathbuf, destination.get(), files->cwd, &credentials, files->cwd_identity) :
						sig_type == _IMM(FilemanMsg::SYMLINK) ?
						Filesys::Symlink((const char*)pathbuf, destination.get(), files->cwd, &credentials, files->cwd_identity) :
						Filesys::Rename((const char*)pathbuf, destination.get(), files->cwd, &credentials, files->cwd_identity);
				}
			}
			syssend(sig_src, &status, sizeof(status));
			if (caller) ProcessBlock::Release(caller);
			break;
		}
		case FilemanMsg::READLINK:
		{
			stdsint status = -ESRCH;
			auto* caller = ProcessBlock::AcquireActive(sig_src);
			if (caller) {
				auto buffer = uni::make_unique<byte[]>(pathbuf_size);
				if (!buffer) status = -ENOMEM;
				else if (!to_args[2] || to_args[2] > (~stduint(0) >> 1)) status = -EINVAL;
				else if (MccaStrCopyP((char*)pathbuf, pathbuf_size, (rostr)to_args[0], caller, nullptr, &status)) {
					const auto credentials = Userman::GetCredentials(*caller);
					{
						auto files = caller->fileman.Lock();
						status = Filesys::Readlink((const char*)pathbuf, buffer.get(), minof(to_args[2], pathbuf_size),
							files->cwd, &credentials, files->cwd_identity);
					}
					if (status >= 0) {
						const bool kernel_output = caller->ring == RING_M;
						if (!to_args[1] || to_args[1] > ~_IMM0 - stduint(status) ||
							MccaMemCopyP((void*)to_args[1], kernel_output ? nullptr : caller, kernel_output,
								buffer.get(), nullptr, true, stduint(status)) != stduint(status)) status = -EFAULT;
					}
				}
			}
			syssend(sig_src, &status, sizeof(status));
			if (caller) ProcessBlock::Release(caller);
			break;
		}
		case FilemanMsg::DIRECTORY_POSITION:
		{
			stdsint status = -ESRCH;
			auto* caller = to_args[0] == sig_src ? ProcessBlock::AcquireActive(sig_src) : nullptr;
			if (caller) {
				uni::SharedPtr<uni::vfs_file> file;
				{
					auto files = caller->fileman.Lock();
					const stduint fd = to_args[1];
					if (fd < files->pfiles.Count() && files->pfiles[fd]) file = files->pfiles[fd]->owner;
				}
				status = -EBADF;
				if (file) {
					directory_position_request_t result{};
					result.operation = directory_position_operation_t(to_args[2]);
					result.cookie = uint64(uint32(to_args[3])) | (uint64(uint32(to_args[4])) << 32);
					if (result.operation != directory_position_operation_t::Get && result.operation != directory_position_operation_t::Set) status = -EINVAL;
					else {
						{
							MutexLocal position_guard(&file->position_lock);
							status = Filesys::DirectoryPosition(file.get(), result.operation == directory_position_operation_t::Set, result.cookie);
						}
						const bool kernel_output = caller->ring == RING_M;
						if (!status && (!to_args[5] || to_args[5] > ~_IMM0 - sizeof(result) ||
							MccaMemCopyP((void*)to_args[5], kernel_output ? nullptr : caller, kernel_output,
								&result, nullptr, true, sizeof(result)) != sizeof(result))) status = -EFAULT;
					}
				}
				file.reset();
				syssend(sig_src, &status, sizeof(status));
				ProcessBlock::Release(caller);
			}
			else syssend(sig_src, &status, sizeof(status));
			break;
		}
		#if (_MCCA & 0xFF00) == 0x8600
		case FilemanMsg::STORAGE_READY:
		{
			if (sig_src != Task_Devsman) break;
			DeviceNode* node = reinterpret_cast<DeviceNode*>(to_args[0]);
			if (!node || DeviceNodeType(node->fields.node_type) != DeviceNodeType::StorageDevice ||
				!node->link.addr) break;
			auto* controller = node->link.getParent();
			if (!controller || !controller->addr ||
				StrCompare(controller->addr, "floppy@flc0") != 0) break;
			auto* adapter = static_cast<Powercall::StorageAdapter*>(node->fields.binding.driver_data);
			if (!adapter || adapter->GetNode() != node || !adapter->HasMedia()) break;
			const char* path = nullptr;
			if (StrCompare(node->link.addr, "floppy@0") == 0) path = "/mnt/fl0";
			else if (StrCompare(node->link.addr, "floppy@1") == 0) path = "/mnt/fl1";
			if (!path) {
				plogwarn("[Fileman] storage mount path missing node=%s", node->link.addr);
				break;
			}
			if (Filesys::Mount(*adapter, 0, path, node))
				ploginfo("[Floppy] Mounted on %s successfully", path);
			else
				plogwarn("[Fileman] storage mount failed node=%s path=%s", node->link.addr, path);
			break;
		}
		#endif
		#if ((_MCCA & 0xFF00) == 0x8600 || defined(_MCU_STM32H7x)) && CONFIG_ENABLE_USB
		case FilemanMsg::USB_MSC_PROBE:
			if (IsUSBStorageSource(sig_src)) {
				Devsman::ProcessUSBMSCProbe(reinterpret_cast<void*>(to_args[0]));
			}
			else plogwarn("[Fileman] USB_MSC_PROBE rejected source=%u", sig_src);
			break;
		case FilemanMsg::USB_MSC_MOUNT:
			if (IsUSBStorageSource(sig_src)) {
				Devsman::MountUSBMSCStorage(reinterpret_cast<void*>(to_args[0]));
			}
			else plogwarn("[Fileman] USB_MSC_MOUNT rejected source=%u", sig_src);
			break;
		case FilemanMsg::USB_MSC_UNMOUNT:
			if (IsUSBStorageSource(sig_src)) {
				Devsman::UnmountUSBMSCStorage(reinterpret_cast<void*>(to_args[0]));
			}
			else plogwarn("[Fileman] USB_MSC_UNMOUNT rejected source=%u", sig_src);
			break;
		#endif
		#if _MCCA == 0x8664
		case FilemanMsg::LOAD_DRIVER_FILE:
			if (sig_src == Task_Devsman) {
				ProcessBlock* driver = Taskman::CreateFile(
					reinterpret_cast<const char*>(to_args[0]), RING_S,
					Task_Devsman, nullptr, false);
				syssend(sig_src, &driver, sizeof(driver));
			}
			break;
		#endif
		#if (_MCCA & 0xFF00) == 0x8600
		case FilemanMsg::INITIALIZE_FREETYPE:
			Consman_InitializeFreeType();
			break;
		#endif
		case FilemanMsg::START_SERIAL_COT:
		{
			// DriverMessage timers are dispatched by the Devsman service.
			if (sig_src != Task_Devsman) break;
			auto* serial = reinterpret_cast<SerialObject*>(to_args[0]);
			if (!serial || !serial->IsAvailable() || serial->GetType() != SerialType::Terminal || !serial->GetVTTY()) break;
			serial->EnsureCot();
			break;
		}
		case FilemanMsg::EXTEND:
		{
			stdsint status = -ESRCH;
			auto* caller = ProcessBlock::AcquireActive(sig_src);
			if (caller) {
				const auto operation = SyscallExtendFile(to_args[0]);
				const int directory_fd = int(stdsint(to_args[1]));
				status = -ENOSYS;
				if (operation == SyscallExtendFile::OpenAt || operation == SyscallExtendFile::CreateDirectoryAt) {
					status = -EINVAL;
					if (stdsint(directory_fd) == stdsint(to_args[1])) {
						file_open_at_request_t opened{};
						file_directory_at_request_t created{};
						const bool opening = operation == SyscallExtendFile::OpenAt;
						const stduint length = opening ? sizeof(opened) : sizeof(created);
						void* destination = opening ? static_cast<void*>(&opened) : static_cast<void*>(&created);
						status = -EFAULT;
						if (to_args[2] && MccaMemCopyP(destination, nullptr, true, (void*)to_args[2],
							caller, caller->ring == RING_M, length) == length &&
							MccaStrCopyP((char*)pathbuf, pathbuf_size, opening ? opened.path : created.path,
								caller, nullptr, &status)) {
							status = opening ? caller->Open((rostr)pathbuf, opened.flags, opened.mode, directory_fd) :
								caller->CreateDirectoryAt(directory_fd, (rostr)pathbuf, created.mode);
						}
					}
				}
				else status = HandleFileOperation(*caller, operation, stdsint(to_args[1]), to_args[2], pathbuf_size);
				ProcessBlock::Release(caller);
			}
			syssend(sig_src, &status, sizeof(status));
			break;
		}
		case FilemanMsg::TEMP:
		{
			ploginfo("- %s", to_args[0]);
			syssend(sig_src, &retval, sizeof(retval[0]));
			break;
		}

		// ... ...
		default:
			plogerro("Bad TYPE in %s %s", __FILE__, __FUNCIDEN__);
			break;
		}
		// Missing trailing request words retain the legacy defaults.
		MemSet(to_args, 0, sizeof(to_args));
		if (sysrecv(ANYPROC, to_args, byteof(to_args), &sig_type, &sig_src) != 0) {
			continue;
		}
		// plogwarn("Fileman: get from %d", sig_src);
	}
}

#endif
