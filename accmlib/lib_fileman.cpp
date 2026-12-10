#include "aaaaa.h"
#include <unistd.h>
#include <stdio.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/ioctl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <c/ISO_IEC_STD/errno.h>

static stdsint PosixIoResult(stdsint result) {
	if (result < -1) {
		errno = int(-result);
		return -1;
	}
	return result;
}


int open(const char* path, int oflag, ...) {
	mode_t mode = 0;
	if (oflag & O_CREAT) {
		va_list arguments;
		va_start(arguments, oflag);
		mode = va_arg(arguments, mode_t);
		va_end(arguments);
	}
	return int(PosixIoResult(stdsint(syscall(syscall_t::OPEN, _IMM(path), oflag, mode))));
}

// POSIX openat: https://pubs.opengroup.org/onlinepubs/9799919799/functions/open.html.
int openat(int directory_fd, const char* path, int flags, ...) {
	mode_t mode = 0;
	if (flags & O_CREAT) {
		va_list arguments;
		va_start(arguments, flags);
		mode = va_arg(arguments, mode_t);
		va_end(arguments);
	}
	file_open_at_request_t request{path, flags, mode};
	const auto status = stdsint(syscall(syscall_t::FILE, _IMM(SyscallExtendFile::OpenAt), stduint(directory_fd), _IMM(&request)));
	if (status < 0) { errno = int(-status); return -1; }
	return int(status);
}

// POSIX mkdirat: https://pubs.opengroup.org/onlinepubs/9799919799/functions/mkdir.html.
int mkdirat(int directory_fd, const char* path, mode_t mode) {
	file_directory_at_request_t request{path, mode};
	const auto status = stdsint(syscall(syscall_t::FILE, _IMM(SyscallExtendFile::CreateDirectoryAt), stduint(directory_fd), _IMM(&request)));
	if (status < 0) { errno = int(-status); return -1; }
	return int(status);
}

// POSIX.1 file operations use FILE and translate negative errno uniformly.
static int ExtendFile(SyscallExtendFile operation, stdsint argument, const void* request) {
	const auto status = stdsint(syscall(syscall_t::FILE, _IMM(operation), stduint(argument), _IMM(request)));
	if (status < 0) { errno = int(-status); return -1; }
	return int(status);
}

int truncate(const char* path, off_t length) {
	file_truncate_request_t request{path, sint64(length)};
	return ExtendFile(SyscallExtendFile::TruncatePath, 0, &request);
}

int ftruncate(int fd, off_t length) {
	file_truncate_request_t request{nullptr, sint64(length)};
	return ExtendFile(SyscallExtendFile::TruncateDescriptor, fd, &request);
}

int faccessat(int directory_fd, const char* path, int mode, int flags) {
	file_access_at_request_t request{path, mode, flags};
	return ExtendFile(SyscallExtendFile::CheckAccessAt, directory_fd, &request);
}

int access(const char* path, int mode) {
	return faccessat(AT_FDCWD, path, mode, 0);
}

int unlinkat(int directory_fd, const char* path, int flags) {
	file_remove_at_request_t request{path, flags};
	return ExtendFile(SyscallExtendFile::RemoveAt, directory_fd, &request);
}

int renameat(int source_fd, const char* source, int destination_fd, const char* destination) {
	file_rename_at_request_t request{source, destination_fd, destination};
	return ExtendFile(SyscallExtendFile::RenameAt, source_fd, &request);
}

int fcntl(int fd, int cmd, ...) {
	stduint arg = 0;
	va_list ap;
	va_start(ap, cmd);
	if (cmd == F_SETFL) arg = (stduint)va_arg(ap, int);
	va_end(ap);
	return syscall(syscall_t::FCTL, fd, cmd, arg);
}

int ioctl(int fd, unsigned long request, ...) {
	if (request != MCCA_DEVCTL_GET_BLOCK_SIZE &&
		request != MCCA_DEVCTL_GET_UNIT_COUNT &&
		request != MCCA_DEVCTL_GET_BYTE_SIZE) return -1;

	va_list ap;
	va_start(ap, request);
	void* argument = va_arg(ap, void*);
	va_end(ap);
	if (!argument) return -1;
	return syscall(syscall_t::IOCT, fd, (stduint)request, _IMM(argument));
}

int poll(struct pollfd* fds, nfds_t nfds, int timeout) {
	return (int)syscall(syscall_t::POLL, _IMM(fds), (stduint)nfds, (stduint)timeout);
}

int select(int nfds, fd_set* readfds, fd_set* writefds, fd_set* exceptfds, struct timeval* timeout) {
	if (nfds < 0 || nfds > FD_SETSIZE) return -1;
	const int timeout_ms = timeout ?
		(int)(timeout->tv_sec * 1000 + (timeout->tv_usec + 999) / 1000) : -1;
	if (nfds == 0) return poll(nullptr, 0, timeout_ms);

	struct pollfd pollfds[FD_SETSIZE] = {};
	nfds_t poll_count = 0;
	for (int fd = 0; fd < nfds; fd++) {
		short events = 0;
		if (readfds && FD_ISSET(fd, readfds)) events |= POLLIN;
		if (writefds && FD_ISSET(fd, writefds)) events |= POLLOUT;
		const bool watch_except = exceptfds && FD_ISSET(fd, exceptfds);
		if (!events && !watch_except) continue;
		pollfds[poll_count].fd = fd;
		pollfds[poll_count].events = events;
		poll_count++;
	}
	const int ready = poll(pollfds, poll_count, timeout_ms);
	if (ready < 0) return ready;

	if (readfds) FD_ZERO(readfds);
	if (writefds) FD_ZERO(writefds);
	if (exceptfds) FD_ZERO(exceptfds);
	int selected = 0;
	for (nfds_t i = 0; i < poll_count; i++) {
		const int fd = pollfds[i].fd;
		bool selected_fd = false;
		if (readfds && (pollfds[i].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
			FD_SET(fd, readfds);
			selected_fd = true;
		}
		if (writefds && (pollfds[i].revents & (POLLOUT | POLLHUP | POLLERR | POLLNVAL))) {
			FD_SET(fd, writefds);
			selected_fd = true;
		}
		if (exceptfds && (pollfds[i].revents & (POLLHUP | POLLERR | POLLNVAL))) {
			FD_SET(fd, exceptfds);
			selected_fd = true;
		}
		if (selected_fd) selected++;
	}
	return selected;
}

int close(int fd) {
	return syscall(syscall_t::CLOS, fd, nil, nil);
}

stdsint read(int fd, void* buf, stduint nbyte) {
	return PosixIoResult((stdsint)syscall(syscall_t::READ, fd, _IMM(buf), nbyte));
}

stdsint write(int fd, const void* buf, size_t nbyte) {
	return PosixIoResult((stdsint)syscall(syscall_t::WRIT, fd, _IMM(buf), nbyte));
}

off_t lseek(int fd, off_t offset, int whence) {
	file_seek_request_t request{offset, 0};
	const stdsint status = stdsint(syscall(syscall_t::SEEK, fd, _IMM(&request), (stduint)whence));
	if (status < 0) { errno = int(-status); return -1; }
	return request.result;
}


int chdir(const char* path) {
	// Invoke the SETD system call
	return int(PosixIoResult(stdsint(syscall(syscall_t::SETD, _IMM(path), nil, nil))));
}

char* getcwd(char* buf, size_t size) {
	// Invoke the GETD system call
	const auto ret = PosixIoResult(stdsint(syscall(syscall_t::GETD, _IMM(buf), size, nil)));
	if (ret < 0) {
		return nullptr;
	}
	return buf;
}

#include <dirent.h>

// All stat entry points translate the same PROP snapshot and leave the caller's output untouched on failure.
static int QueryFileStatus(stduint object, file_property_query_t query, struct stat* buf) {
	if (!buf) {
		errno = EFAULT;
		return -1;
	}
	auto* snapshot = static_cast<file_status_full_t*>(malloc(sizeof(file_status_full_t)));
	if (!snapshot) { errno = ENOMEM; return -1; }
	const auto status = stdsint(syscall(syscall_t::PROP, object, _IMM(snapshot), _IMM(query)));
	if (status < 0) {
		free(snapshot);
		errno = int(-status);
		return -1;
	}
	const auto& result = *snapshot;
	const uid_t owner = uid_t(result.uid);
	const gid_t group = gid_t(result.gid);
	if (owner < 0 || group < 0 || uint64(owner) != uint64(result.uid) ||
		uint64(group) != uint64(result.gid)) {
		free(snapshot);
		errno = EOVERFLOW;
		return -1;
	}
	struct stat converted = {};
	converted.st_size = off_t(result.size);
	if (converted.st_size < 0 || uint64(converted.st_size) != result.size ||
		snapshot->blksize > uint64(~stduint(0) >> 1) || snapshot->blocks > (uint64(~uint64(0)) >> 1)) {
		free(snapshot);
		errno = EOVERFLOW;
		return -1;
	}
	converted.st_dev = snapshot->dev;
	converted.st_ino = snapshot->ino;
	converted.st_rdev = snapshot->rdev;
	converted.st_blksize = blksize_t(snapshot->blksize);
	converted.st_blocks = blkcnt_t(snapshot->blocks);
	converted.st_mode = result.mode;
	converted.st_uid = owner;
	converted.st_gid = group;
	converted.st_nlink = snapshot->nlink;
	const file_timestamp_t* times[] = {&snapshot->atime, &snapshot->mtime, &snapshot->ctime};
	struct timespec* output[] = {&converted.st_atim, &converted.st_mtim, &converted.st_ctim};
	const uint64 bits[] = {uint64(file_status_field_t::AccessTime), uint64(file_status_field_t::ModifyTime), uint64(file_status_field_t::ChangeTime)};
	for (unsigned i = 0; i < 3; ++i) {
		if (!(snapshot->valid & bits[i])) continue;
		if (times[i]->nanoseconds >= 1000000000) { free(snapshot); errno = EIO; return -1; }
		output[i]->tv_sec = times[i]->seconds;
		output[i]->tv_nsec = long(times[i]->nanoseconds);
	}
	free(snapshot);
	*buf = converted;
	return 0;
}

int fstatat(int dirfd, const char* path, struct stat* buf, int flags) {
	file_status_at_request_t request{dirfd, path, flags};
	return QueryFileStatus(_IMM(&request), file_property_query_t::ReadPathAt, buf);
}

int fstat(int fd, struct stat* buf) {
	return QueryFileStatus(stduint(fd), file_property_query_t::ReadDescriptorFull, buf);
}

int link(const char* oldpath, const char* newpath) {
	const auto status = stdsint(syscall(syscall_t::MOVE, _IMM(oldpath), _IMM(newpath), _IMM(file_move_operation_t::CreateHardlink)));
	if (status >= 0) return int(status);
	errno = int(-status);
	return -1;
}

int symlink(const char* target, const char* path) {
	return int(PosixIoResult(stdsint(syscall(syscall_t::MOVE, _IMM(target), _IMM(path), _IMM(file_move_operation_t::CreateSymlink)))));
}

stdsint readlink(const char* path, char* buffer, stduint capacity) {
	file_readlink_request_t request{buffer, capacity};
	return PosixIoResult(stdsint(syscall(syscall_t::PROP, _IMM(path), _IMM(&request), _IMM(file_property_query_t::ReadLink))));
}

int lstat(const char* path, struct stat* buf) {
	return QueryFileStatus(_IMM(path), file_property_query_t::ReadPathNoFollowFull, buf);
}

int stat(const char* path, struct stat* buf) {
	return QueryFileStatus(_IMM(path), file_property_query_t::ReadPathFull, buf);
}

// PROP returns negative errno values for every permission update failure.
static int SetFilePermissions(stduint object, file_property_query_t query, const file_permission_request_t& request) {
	const auto status = stdsint(syscall(syscall_t::PROP, object, _IMM(&request), _IMM(query)));
	if (status < 0) {
		errno = int(-status);
		return -1;
	}
	return 0;
}

int chmod(const char* path, mode_t mode) {
	file_permission_request_t request;
	request.mode = mode;
	return SetFilePermissions(_IMM(path), file_property_query_t::SetModePath, request);
}

int fchmod(int fd, mode_t mode) {
	file_permission_request_t request;
	request.mode = mode;
	return SetFilePermissions(stduint(fd), file_property_query_t::SetModeDescriptor, request);
}

int chown(const char* path, uid_t owner, gid_t group) {
	file_permission_request_t request;
	request.uid = owner;
	request.gid = group;
	return SetFilePermissions(_IMM(path), file_property_query_t::SetOwnerPath, request);
}

int fchown(int fd, uid_t owner, gid_t group) {
	file_permission_request_t request;
	request.uid = owner;
	request.gid = group;
	return SetFilePermissions(stduint(fd), file_property_query_t::SetOwnerDescriptor, request);
}

#define MAX_DIR_STREAMS 8
static DIR g_dir_pool[MAX_DIR_STREAMS];
static bool g_dir_used[MAX_DIR_STREAMS];

DIR *opendir(const char *name) {
	int fd = open(name, O_RDONLY);
	if (fd < 0) return nullptr;

	struct stat st;
	if (fstat(fd, &st) < 0 || !S_ISDIR(st.st_mode)) {
		close(fd);
		return nullptr;
	}

	for (int i = 0; i < MAX_DIR_STREAMS; i++) {
		if (!g_dir_used[i]) {
			g_dir_used[i] = true;
			g_dir_pool[i].fd = fd;
			g_dir_pool[i].current_entry.d_ino = 0;
			g_dir_pool[i].current_entry.d_off = 0;
			g_dir_pool[i].current_entry.d_reclen = sizeof(struct dirent);
			return &g_dir_pool[i];
		}
	}
	close(fd);
	return nullptr;
}

DIR *fdopendir(int fd) {
	struct stat st;
	if (fstat(fd, &st) < 0 || !S_ISDIR(st.st_mode)) {
		return nullptr;
	}

	for (int i = 0; i < MAX_DIR_STREAMS; i++) {
		if (!g_dir_used[i]) {
			g_dir_used[i] = true;
			g_dir_pool[i].fd = fd;
			g_dir_pool[i].current_entry.d_ino = 0;
			g_dir_pool[i].current_entry.d_off = 0;
			g_dir_pool[i].current_entry.d_reclen = sizeof(struct dirent);
			return &g_dir_pool[i];
		}
	}
	return nullptr;
}

struct dirent *readdir(DIR *dirp) {
	if (!dirp || dirp->fd < 0) { errno = EBADF; return nullptr; }

	directory_entry_full_t kde{};
	directory_read_request_t request{&kde, 1};
	const auto ret = stdsint(syscall(syscall_t::PROP, stduint(dirp->fd), _IMM(&request), _IMM(file_property_query_t::ReadDirectoryEntries)));
	if (ret <= 0) {
		if (ret < 0) errno = int(-ret);
		return nullptr;
	}

	dirp->current_entry.d_ino = kde.ino;
	dirp->current_entry.d_off = stduint(kde.next_cookie);
	dirp->current_entry.d_reclen = sizeof(struct dirent);
	dirp->current_entry.d_type = kde.type;

	stduint name_len = 0;
	while (name_len < 255 && kde.name[name_len]) {
		dirp->current_entry.d_name[name_len] = kde.name[name_len];
		name_len++;
	}
	dirp->current_entry.d_name[name_len] = '\0';

	return &dirp->current_entry;
}

int dirfd(DIR* dirp) {
	if (!dirp || dirp->fd < 0) { errno = EBADF; return -1; }
	return dirp->fd;
}

static bool SetDirectoryPosition(DIR* dirp, uint64 cookie) {
	if (dirfd(dirp) < 0) return false;
	directory_position_request_t request{directory_position_operation_t::Set, cookie};
	const auto status = stdsint(syscall(syscall_t::PROP, stduint(dirp->fd), _IMM(&request), _IMM(file_property_query_t::ControlDirectoryPosition)));
	if (status < 0) { errno = int(-status); return false; }
	return true;
}

void rewinddir(DIR* dirp) {
	SetDirectoryPosition(dirp, 0);
}

void seekdir(DIR* dirp, long location) {
	if (location < 0) { errno = EINVAL; return; }
	SetDirectoryPosition(dirp, uint64(location));
}

long telldir(DIR* dirp) {
	if (dirfd(dirp) < 0) return -1;
	directory_position_request_t request{directory_position_operation_t::Get, 0};
	const auto status = stdsint(syscall(syscall_t::PROP, stduint(dirp->fd), _IMM(&request), _IMM(file_property_query_t::ControlDirectoryPosition)));
	if (status < 0) { errno = int(-status); return -1; }
	if (request.cookie > uint64(~0UL >> 1)) { errno = EOVERFLOW; return -1; }
	return long(request.cookie);
}

int closedir(DIR *dirp) {
	if (!dirp) return -1;
	for (int i = 0; i < MAX_DIR_STREAMS; i++) {
		if (&g_dir_pool[i] == dirp) {
			if (g_dir_used[i]) {
				close(dirp->fd);
				dirp->fd = -1;
				g_dir_used[i] = false;
				return 0;
			}
		}
	}
	return -1;
}

// POSIX.1-2024 umask exchanges the creation mask: https://pubs.opengroup.org/onlinepubs/9799919799/functions/umask.html.
mode_t umask(mode_t mask) {
	return mode_t(syscall(syscall_t::UMSK, mask, 0, 0));
}

int mkdir(const char *path, mode_t mode) {
	// Create directory using open with O_CREAT and O_DIRECTORY flags
	int fd = open(path, O_CREAT | O_EXCL | O_DIRECTORY | O_RDONLY, mode);
	if (fd < 0) return -1;
	close(fd);
	return 0;
}

// Remove an empty directory and expose the kernel's specific failure through errno.
int rmdir(const char* pathname) {
	const auto status = stdsint(syscall(syscall_t::DELF, _IMM(pathname), _IMM(file_remove_operation_t::RemoveDirectory), nil));
	if (status < 0) {
		errno = int(-status);
		return -1;
	}
	return 0;
}

int unlink(const char* pathname) {
	return int(PosixIoResult(stdsint(syscall(syscall_t::DELF, _IMM(pathname),
		_IMM(file_remove_operation_t::UnlinkStatus), nil))));
}

// Convert the kernel's negative errno result to the public rename convention.
int rename(const char* oldpath, const char* newpath) {
	const auto status = stdsint(syscall(syscall_t::MOVE, _IMM(oldpath), _IMM(newpath), 0));
	if (status >= 0) return int(status);
	errno = int(-status);
	return -1;
}
