#include "aaaaa.h"
#include <unistd.h>
#include <stdio.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/ioctl.h>
#include <stdarg.h>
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
	return (off_t)syscall(syscall_t::SEEK, fd, (stduint)offset, (stduint)whence);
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
	file_status_links_t snapshot{};
	auto& result = snapshot.status;
	const auto status = stdsint(syscall(syscall_t::PROP, object, _IMM(&snapshot), _IMM(query)));
	if (status < 0) {
		errno = int(-status);
		return -1;
	}
	const uid_t owner = uid_t(result.uid);
	const gid_t group = gid_t(result.gid);
	if (owner < 0 || group < 0 || uint64(owner) != uint64(result.uid) ||
		uint64(group) != uint64(result.gid)) {
		errno = EOVERFLOW;
		return -1;
	}
	struct stat converted = {};
	converted.st_size = result.basic.size;
	converted.st_mode = result.basic.mode;
	converted.st_uid = owner;
	converted.st_gid = group;
	converted.st_nlink_valid = snapshot.nlink_valid;
	converted.st_nlink = snapshot.nlink_valid ? snapshot.nlink : 0;
	if (result.basic.modified_valid) {
		struct tm date = {};
		date.tm_year = result.basic.modified.year - 1900;
		date.tm_mon = result.basic.modified.month;
		date.tm_mday = result.basic.modified.mday;
		date.tm_hour = result.basic.modified.hour;
		date.tm_min = result.basic.modified.minute;
		date.tm_sec = result.basic.modified.second;
		date.tm_isdst = 0;
		converted.st_mtime = mktime(&date);
	}
	*buf = converted;
	return 0;
}

int fstat(int fd, struct stat* buf) {
	return QueryFileStatus(stduint(fd), file_property_query_t::DescriptorLinks, buf);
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
	return QueryFileStatus(_IMM(path), file_property_query_t::PathNoFollowLinks, buf);
}

int stat(const char* path, struct stat* buf) {
	return QueryFileStatus(_IMM(path), file_property_query_t::PathLinks, buf);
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
	return SetFilePermissions(_IMM(path), file_property_query_t::ChangeModePath, request);
}

int fchmod(int fd, mode_t mode) {
	file_permission_request_t request;
	request.mode = mode;
	return SetFilePermissions(stduint(fd), file_property_query_t::ChangeModeDescriptor, request);
}

int chown(const char* path, uid_t owner, gid_t group) {
	file_permission_request_t request;
	request.uid = owner;
	request.gid = group;
	return SetFilePermissions(_IMM(path), file_property_query_t::ChangeOwnerPath, request);
}

int fchown(int fd, uid_t owner, gid_t group) {
	file_permission_request_t request;
	request.uid = owner;
	request.gid = group;
	return SetFilePermissions(stduint(fd), file_property_query_t::ChangeOwnerDescriptor, request);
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
	if (!dirp || dirp->fd < 0) return nullptr;

	dirent_t kde;
	int ret = syscall(syscall_t::ENUM, dirp->fd, _IMM(&kde), 1);
	if (ret <= 0) {
		return nullptr;
	}

	dirp->current_entry.d_ino = 1;
	dirp->current_entry.d_off = 0;
	dirp->current_entry.d_reclen = sizeof(struct dirent);
	dirp->current_entry.d_type = kde.is_dir ? DT_DIR : DT_UNKNOWN;

	stduint name_len = 0;
	while (name_len < 255 && kde.name[name_len]) {
		dirp->current_entry.d_name[name_len] = kde.name[name_len];
		name_len++;
	}
	dirp->current_entry.d_name[name_len] = '\0';

	return &dirp->current_entry;
}

int closedir(DIR *dirp) {
	if (!dirp) return -1;
	for (int i = 0; i < MAX_DIR_STREAMS; i++) {
		if (&g_dir_pool[i] == dirp) {
			if (g_dir_used[i]) {
				close(dirp->fd);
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
