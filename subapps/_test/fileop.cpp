//#include <c/stdinc.h>
#include "aaaaa.h"
#include "c/consio.h"
#include "unistd.h"
#include <c/ISO_IEC_STD/signal.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "../../include/syscall.hpp"
#include <sys/mman.h>
#include <sys/wait.h>
#include <dirent.h>
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <c/ISO_IEC_STD/errno.h>
#include <c/ustring.h>

using namespace uni;

// Read through a fresh open to distinguish namespace replacement from the retained old descriptor.
static bool RenameContents(const char* path, const char* expected) {
	const int fd = open(path, O_RDONLY);
	if (fd < 0) return false;
	char buffer[16] = {};
	const int length = int(StrLength(expected));
	const int got = int(read(fd, buffer, sizeof(buffer)));
	close(fd);
	return got == length && !StrCompare(buffer, expected);
}

// Enumerate the backend directory so a cached pathname cannot hide an early end marker.
static bool DirectoryContains(const char* path, const char* name) {
	DIR* directory = opendir(path);
	if (!directory) return false;
	bool found = false;
	while (auto* entry = readdir(directory)) {
		if (!StrCompare(entry->d_name, name)) { found = true; break; }
	}
	closedir(directory);
	return found;
}

// Use an exclusively created directory and never reuse or truncate pre-existing test data.
static int TestRename(const char* base) {
	if (!base || StrLength(base) > 400) return 1;
	auto* paths = static_cast<char*>(malloc(8 * 512));
	if (!paths) return 1;
	char* root = paths;
	snprintf(root, 512, "%s/rename-%u", base, unsigned(getpid()));
	if (mkdir(root, 0700)) { free(paths); return 1; }
	static const char* const names[] = { "source-long-name.txt", "target-long-name.txt", "TARGET-LONG-NAME.TXT", "left", "right", "right/child", "right/moved.txt" };
	for (unsigned i = 0; i < 7; ++i) snprintf(paths + (i + 1) * 512, 512, "%s/%s", root, names[i]);
	char* source = paths + 512;
	char* target = paths + 1024;
	char* alias = paths + 1536;
	char* left = paths + 2048;
	char* right = paths + 2560;
	char* child = paths + 3072;
	char* moved = paths + 3584;
	int source_fd = -1, target_fd = -1, alias_fd = -1, child_fd = -1;
	const char* step = "create files";
	bool passed = false;
	do {
		source_fd = open(source, O_CREAT | O_EXCL | O_RDWR, 0600);
		target_fd = open(target, O_CREAT | O_EXCL | O_RDWR, 0600);
		if (source_fd < 0 || target_fd < 0 || write(source_fd, "NEW", 3) != 3) break;
		// FAT accepts this alternate spelling; case-sensitive RootFs must report an absent alias.
		alias_fd = open(alias, O_RDWR);
		if (alias_fd < 0 && errno != ENOENT) break;
		step = "retain an empty target after replacement";
		if (rename(source, target) || !RenameContents(target, "NEW")) break;
		if (write(target_fd, "OLD", 3) != 3 || !RenameContents(target, "NEW")) break;
		if (alias_fd >= 0 && (lseek(alias_fd, 0, SEEK_SET) != 0 || write(alias_fd, "old", 3) != 3 || !RenameContents(target, "NEW"))) break;
		const int absent = open(source, O_RDONLY);
		if (absent >= 0) { close(absent); break; }
		if (errno != ENOENT) break;
		step = "mkdir left";
		if (mkdir(left, 0700)) break;
		step = "preserve later entries when reusing deleted directory slots";
		if (!DirectoryContains(root, names[1])) break;
		step = "mkdir right";
		if (mkdir(right, 0700)) break;
		step = "file over directory (expected EISDIR)";
		errno = 0;
		if (rename(target, left) != -1 || errno != EISDIR) break;
		step = "directory over file (expected ENOTDIR)";
		errno = 0;
		if (rename(left, target) != -1 || errno != ENOTDIR) break;
		step = "create right/child";
		child_fd = open(child, O_CREAT | O_EXCL | O_RDWR, 0600);
		if (child_fd < 0) break;
		step = "directory over nonempty directory (expected ENOTEMPTY)";
		errno = 0;
		if (rename(left, right) != -1 || errno != ENOTEMPTY) break;
		close(child_fd); child_fd = -1;
		step = "unlink right/child";
		if (unlink(child)) break;
		step = "replace an empty directory and move across parents";
		if (rename(left, right) || rename(target, moved) || !RenameContents(moved, "NEW")) break;
		step = "retain an overwritten nonempty file";
		close(source_fd); source_fd = -1;
		source_fd = open(source, O_CREAT | O_EXCL | O_RDWR, 0600);
		if (source_fd < 0 || write(source_fd, "END", 3) != 3) break;
		const int retained = open(moved, O_RDWR);
		if (retained < 0) break;
		const bool replaced = !rename(source, moved) && lseek(retained, 0, SEEK_SET) == 0 && write(retained, "OLD", 3) == 3 && RenameContents(moved, "END");
		close(retained);
		if (!replaced) break;
		passed = true;
	} while (false);
	if (!passed) outsfmt("rename test failed: %s (errno=%d)\n\r", step, errno);
	if (child_fd >= 0) close(child_fd);
	if (alias_fd >= 0) close(alias_fd);
	if (target_fd >= 0) close(target_fd);
	if (source_fd >= 0) close(source_fd);
	unlink(child); unlink(moved); unlink(source); unlink(target);
	rmdir(left); rmdir(right); rmdir(root);
	free(paths);
	if (passed) outsfmt("rename test passed\n\r");
	return passed ? 0 : 1;
}

static bool QueryFullStatus(stduint object, file_property_query_t query, file_status_full_t& result) {
	const auto status = stdsint(syscall(syscall_t::PROP, object, _IMM(&result), _IMM(query)));
	if (status < 0) { errno = int(-status); return false; }
	return true;
}

static int TestDirectory(const char* base) {
	DIR* stream = opendir(base);
	if (!stream) { outsfmt("directory test failed: open %s (errno=%d)\n\r", base, errno); return 1; }
	auto* names = static_cast<char*>(malloc(1536));
	if (!names) { closedir(stream); return 1; }
	char* first = names;
	char* second = names + 512;
	char* path = names + 1024;
	bool passed = false;
	const char* step = "initial position";
	do {
		if (telldir(stream) != 0) break;
		errno = 0;
		auto* entry = readdir(stream);
		if (!entry) {
			if (errno) break;
			rewinddir(stream);
			passed = telldir(stream) == 0;
			outsfmt("directory position replay skipped: empty directory.\n\r");
			break;
		}
		snprintf(first, 512, "%s", entry->d_name);
		const ino_t first_inode = entry->d_ino;
		if (!first_inode) break;
		const long cookie = telldir(stream);
		if (cookie < 0) break;
		step = "entry identity";
		if (StrCompare(first, ".") && StrCompare(first, "..")) {
			struct stat parent{}, child{};
			snprintf(path, 512, "%s/%s", base, first);
			if (stat(base, &parent)) break;
			if (!lstat(path, &child)) {
				if (parent.st_dev == child.st_dev && first_inode != child.st_ino) break;
			}
			else if (errno != EACCES) break;
		}
		step = "restore native cursor";
		errno = 0;
		entry = readdir(stream);
		const bool has_second = entry != nullptr;
		if (!has_second && errno) break;
		ino_t second_inode = 0;
		if (has_second) { snprintf(second, 512, "%s", entry->d_name); second_inode = entry->d_ino; }
		while (entry) { errno = 0; entry = readdir(stream); }
		if (errno) break;
		errno = 0;
		seekdir(stream, cookie);
		if (errno) break;
		entry = readdir(stream);
		if (has_second) {
			if (!entry || StrCompare(entry->d_name, second) || entry->d_ino != second_inode) break;
		}
		else if (entry || errno) break;
		step = "rewind native cursor";
		rewinddir(stream);
		if (telldir(stream) != 0 || !(entry = readdir(stream)) ||
			StrCompare(entry->d_name, first) || entry->d_ino != first_inode) break;
		passed = true;
	} while (false);
	const int error = errno;
	closedir(stream);
	free(names);
	if (passed) outsfmt("directory test passed\n\r");
	else outsfmt("directory test failed: %s (errno=%d)\n\r", step, error);
	return passed ? 0 : 1;
}

static bool ValidStatTimes(const struct stat& value) {
	return value.st_atim.tv_nsec >= 0 && value.st_atim.tv_nsec < 1000000000 &&
		value.st_mtim.tv_nsec >= 0 && value.st_mtim.tv_nsec < 1000000000 &&
		value.st_ctim.tv_nsec >= 0 && value.st_ctim.tv_nsec < 1000000000;
}

static int TestMetadata(const char* base) {
	if (!base || !*base || StrLength(base) > 380) return 1;
	auto* path = static_cast<char*>(malloc(512));
	if (!path) return 1;
	snprintf(path, 512, "%s/metadata-%u", base, unsigned(getpid()));
	int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
	if (fd < 0) { outsfmt("metadata test failed: open (errno=%d)\n\r", errno); free(path); return 1; }
	bool passed = false;
	const char* step = "allocation and timestamp representation";
	do {
		struct stat before{}, after{}, unchanged{};
		if (fstat(fd, &before) || !ValidStatTimes(before) || before.st_blksize <= 0 || before.st_blocks < 0) break;
		if (write(fd, "METADATA", 8) != 8 || fstat(fd, &after) || !ValidStatTimes(after) || after.st_size != 8 || after.st_blocks <= 0) break;
		step = "stat does not change timestamps";
		if (fstat(fd, &unchanged) || after.st_atim.tv_sec != unchanged.st_atim.tv_sec || after.st_atim.tv_nsec != unchanged.st_atim.tv_nsec ||
			after.st_mtim.tv_sec != unchanged.st_mtim.tv_sec || after.st_mtim.tv_nsec != unchanged.st_mtim.tv_nsec ||
			after.st_ctim.tv_sec != unchanged.st_ctim.tv_sec || after.st_ctim.tv_nsec != unchanged.st_ctim.tv_nsec) break;
		step = "cached reads preserve modification time";
		char buffer[8];
		for (unsigned i = 0; i < 2; ++i) {
			if (lseek(fd, 0, SEEK_SET) || read(fd, buffer, sizeof(buffer)) != sizeof(buffer)) break;
			if (i == 1) passed = true;
		}
		if (!passed || fstat(fd, &unchanged) || !ValidStatTimes(unchanged) || after.st_mtim.tv_sec != unchanged.st_mtim.tv_sec || after.st_mtim.tv_nsec != unchanged.st_mtim.tv_nsec) { passed = false; break; }
		passed = false;
		step = "truncate updates actual allocation";
		const int truncated = open(path, O_WRONLY | O_TRUNC);
		if (truncated < 0) break;
		close(truncated);
		if (fstat(fd, &unchanged) || unchanged.st_size || unchanged.st_blocks < 0 || !ValidStatTimes(unchanged) ||
			lseek(fd, 0, SEEK_SET) || write(fd, "METADATA", 8) != 8 || fstat(fd, &after)) break;
		step = "unlink retains timestamps and allocation";
		if (unlink(path) || fstat(fd, &unchanged) || unchanged.st_ino != after.st_ino || unchanged.st_blocks != after.st_blocks ||
			unchanged.st_mtim.tv_sec != after.st_mtim.tv_sec || unchanged.st_mtim.tv_nsec != after.st_mtim.tv_nsec) break;
		step = "unlinked descriptor writes";
		if (write(fd, "!", 1) != 1 || fstat(fd, &unchanged) || unchanged.st_size != 9 || !ValidStatTimes(unchanged)) break;
		if (!after.st_mtim.tv_sec) outsfmt("metadata clock checks skipped: no valid modification time.\n\r");
		passed = true;
	} while (false);
	const int error = errno;
	close(fd);
	unlink(path);
	free(path);
	if (passed) outsfmt("metadata test passed\n\r");
	else outsfmt("metadata test failed: %s (errno=%d)\n\r", step, error);
	return passed ? 0 : 1;
}

static int TestStatus(const char* base) {
	if (!base || !*base || StrLength(base) > 380) return 1;
	auto* paths = static_cast<char*>(malloc(8 * 512));
	if (!paths) return 1;
	char* root = paths;
	char* a = paths + 512;
	char* b = paths + 1024;
	char* symbolic = paths + 1536;
	char* sub = paths + 2048;
	char* scratch = paths + 2560;
	char* first_name = paths + 3072;
	char* second_name = paths + 3584;
	snprintf(root, 512, "%s/status-%u", base, unsigned(getpid()));
	snprintf(a, 512, "%s/a", root);
	snprintf(b, 512, "%s/b", root);
	snprintf(symbolic, 512, "%s/symbolic", root);
	snprintf(sub, 512, "%s/sub", root);
	if (mkdir(root, 0700)) { outsfmt("stat test failed: mkdir %s (errno=%d)\n\r", root, errno); free(paths); return 1; }
	int fd = -1;
	DIR* stream = nullptr;
	byte* guard = nullptr;
	bool passed = false;
	const char* step = "identity and hard links";
	do {
		fd = open(a, O_CREAT | O_EXCL | O_RDWR, mode_t(0600));
		if (fd < 0 || write(fd, "DATA", 4) != 4 || link(a, b) || symlink("a", symbolic) || mkdir(sub, 0700)) break;
		struct stat original{}, alias{};
		if (stat(a, &original) || stat(b, &alias) || !original.st_dev || !original.st_ino ||
			original.st_dev != alias.st_dev || original.st_ino != alias.st_ino || alias.st_nlink != 2 ||
			original.st_atim.tv_sec != alias.st_atim.tv_sec || original.st_atim.tv_nsec != alias.st_atim.tv_nsec ||
			original.st_mtim.tv_sec != alias.st_mtim.tv_sec || original.st_mtim.tv_nsec != alias.st_mtim.tv_nsec ||
			original.st_ctim.tv_sec != alias.st_ctim.tv_sec || original.st_ctim.tv_nsec != alias.st_ctim.tv_nsec ||
			original.st_blocks != alias.st_blocks) break;
		if (lstat(symbolic, &alias) || !S_ISLNK(alias.st_mode) || alias.st_ino == original.st_ino ||
			stat(symbolic, &alias) || alias.st_ino != original.st_ino) break;
		step = "legacy PROP output bounds";
		const stduint bytes = sizeof(file_status_full_t) + 16;
		guard = static_cast<byte*>(malloc(bytes));
		if (!guard) break;
		const file_property_query_t queries[] = {file_property_query_t::ReadDescriptorLegacy,
			file_property_query_t::ReadDescriptor, file_property_query_t::ReadDescriptorLinks};
		const stduint lengths[] = {sizeof(file_proper_t), sizeof(file_status_t), sizeof(file_status_links_t)};
		bool bounded = true;
		for (unsigned i = 0; i < 3 && bounded; ++i) {
			for (stduint j = 0; j < bytes; ++j) guard[j] = 0xA5;
			const auto status = stdsint(syscall(syscall_t::PROP, stduint(fd), _IMM(guard), _IMM(queries[i])));
			if (status) { bounded = false; break; }
			for (stduint j = lengths[i]; j < bytes; ++j) if (guard[j] != 0xA5) bounded = false;
		}
		free(guard); guard = nullptr;
		if (!bounded) break;
		step = "directory stream position";
		stream = opendir(root);
		if (!stream || dirfd(stream) < 0 || telldir(stream) != 0) break;
		step = "fstatat directory anchor and symbolic links";
		const int directory_fd = dirfd(stream);
		if (fstatat(directory_fd, "a", &alias, 0) || alias.st_ino != original.st_ino || alias.st_dev != original.st_dev ||
			fstatat(directory_fd, "symbolic", &alias, AT_SYMLINK_NOFOLLOW) || !S_ISLNK(alias.st_mode) ||
			fstatat(directory_fd, "symbolic", &alias, 0) || alias.st_ino != original.st_ino) break;
		if (a[0] == '/' && (fstatat(-1, a, &alias, 0) || alias.st_ino != original.st_ino ||
			fstatat(AT_FDCWD, a, &alias, 0) || alias.st_ino != original.st_ino)) break;
		step = "fstatat invalid descriptor, flags and empty path";
		errno = 0;
		if (fstatat(-1, "a", &alias, 0) != -1 || errno != EBADF) break;
		errno = 0;
		if (fstatat(fd, "a", &alias, 0) != -1 || errno != ENOTDIR) break;
		errno = 0;
		if (fstatat(directory_fd, "a", &alias, -1) != -1 || errno != EINVAL) break;
		errno = 0;
		if (fstatat(directory_fd, "", &alias, 0) != -1 || errno != ENOENT) break;
		step = "directory stream position";
		auto* entry = readdir(stream);
		if (!entry) break;
		snprintf(first_name, 512, "%s", entry->d_name);
		const long position = telldir(stream);
		if (position < 0) break;
		entry = readdir(stream);
		if (!entry) break;
		snprintf(second_name, 512, "%s", entry->d_name);
		const ino_t second_inode = entry->d_ino;
		errno = 0;
		seekdir(stream, position);
		if (errno || !(entry = readdir(stream)) || StrCompare(entry->d_name, second_name) || entry->d_ino != second_inode) break;
		rewinddir(stream);
		if (telldir(stream) != 0 || !(entry = readdir(stream)) || StrCompare(entry->d_name, first_name)) break;
		rewinddir(stream);
		unsigned count = 0;
		bool coherent = true;
		while (true) {
			errno = 0;
			entry = readdir(stream);
			if (!entry) { if (errno) coherent = false; break; }
			if (!StrCompare(entry->d_name, ".") || !StrCompare(entry->d_name, "..")) continue;
			snprintf(scratch, 512, "%s/%s", root, entry->d_name);
			if (lstat(scratch, &alias) || !entry->d_ino || entry->d_ino != alias.st_ino ||
				entry->d_type != ((alias.st_mode & S_IFMT) >> 12)) { coherent = false; break; }
			++count;
		}
		closedir(stream); stream = nullptr;
		if (!coherent || count != 4) break;
		step = "identity after unlink and replacement";
		if (unlink(a) || fstat(fd, &alias) || alias.st_ino != original.st_ino || alias.st_nlink != 1 ||
			unlink(b) || fstat(fd, &alias) || alias.st_ino != original.st_ino || alias.st_dev != original.st_dev || alias.st_nlink) break;
		const int replacement = open(a, O_CREAT | O_EXCL | O_RDWR, mode_t(0600));
		if (replacement < 0) break;
		close(replacement);
		if (stat(a, &alias) || alias.st_ino == original.st_ino) break;
		step = "device identity";
		if (stat("/dev/tty", &alias) == 0) {
			if (!S_ISCHR(alias.st_mode) || !alias.st_rdev) break;
		}
		else if (errno == ENOENT || errno == EACCES) outsfmt("device identity check skipped: /dev/tty unavailable.\n\r");
		else break;
		passed = true;
	} while (false);
	const int failure_errno = errno;
	if (guard) free(guard);
	if (stream) closedir(stream);
	if (fd >= 0) close(fd);
	unlink(symbolic); unlink(a); unlink(b); rmdir(sub);
	if (rmdir(root) && passed) { passed = false; step = "cleanup"; }
	if (passed) outsfmt("stat test passed\n\r");
	else outsfmt("stat test failed: %s (errno=%d)\n\r", step, failure_errno);
	free(paths);
	return passed ? 0 : 1;
}

static bool HardlinkCount(const char* path, uint32 count, stduint type) {
	struct stat info{};
	file_status_full_t raw{};
	return lstat(path, &info) == 0 && QueryFullStatus(_IMM(path), file_property_query_t::ReadPathNoFollowFull, raw) &&
		(raw.valid & uint64(file_status_field_t::LinkCount)) && info.st_nlink == count && (info.st_mode & S_IFMT) == type;
}

static int TestHardlink(const char* base) {
	if (!base || !*base || StrLength(base) > 380) {
		outsfmt("hardlink test failed: invalid base directory\n\r");
		return 1;
	}
	auto* paths = static_cast<char*>(malloc(18 * 512));
	if (!paths) {
		outsfmt("hardlink test failed: allocate paths (errno=%d)\n\r", ENOMEM);
		return 1;
	}
	char* root = paths;
	snprintf(root, 512, "%s/hardlink-%u", base, unsigned(getpid()));
	if (mkdir(root, 0700)) {
		const int error = errno;
		outsfmt("hardlink test failed: mkdir %s (errno=%d)\n\r", root, error);
		free(paths);
		return 1;
	}
	static const char* names[] = {"original.txt", "alias.txt", "sub", "sub/alias.txt",
		"replacement.txt", "moving.txt", "replacement-alias.txt", "symbolic",
		"symbolic-alias", "other", "other/child", "sub/child", "targetdir",
		"blocked", "blocked/hidden", "blocked/new", "cross"};
	for (unsigned i = 0; i < 17; ++i) snprintf(paths + (i + 1) * 512, 512, "%s/%s", root, names[i]);
	char* original = paths + 512;
	char* alias = paths + 1024;
	char* sub = paths + 1536;
	char* nested = paths + 2048;
	char* replacement = paths + 2560;
	char* moving = paths + 3072;
	char* backup = paths + 3584;
	char* symbolic = paths + 4096;
	char* symalias = paths + 4608;
	char* other = paths + 5120;
	char* child = paths + 5632;
	char* moved_dir = paths + 6144;
	char* target_dir = paths + 6656;
	char* blocked = paths + 7168;
	char* hidden = paths + 7680;
	char* denied_name = paths + 8192;
	char* cross = paths + 8704;
	int fd = -1, independent = -1, duplicate = -1, temporary = -1;
	char* mapping = static_cast<char*>(MAP_FAILED);
	bool passed = false;
	const char* step = "create original file and directory";
	do {
		if (!HardlinkCount(root, 2, S_IFDIR) || mkdir(sub, 0700) || !HardlinkCount(root, 3, S_IFDIR)) break;
		fd = open(original, O_CREAT | O_EXCL | O_RDWR, mode_t(0600));
		if (fd < 0 || write(fd, "HARD", 4) != 4 || !HardlinkCount(original, 1, S_IFREG)) break;
		step = "three names share content and link count";
		if (link(original, alias) || !HardlinkCount(original, 2, S_IFREG) || link(original, nested)) break;
		if (!HardlinkCount(original, 3, S_IFREG) || !HardlinkCount(alias, 3, S_IFREG) ||
			!HardlinkCount(nested, 3, S_IFREG) || !HardlinkCount(sub, 2, S_IFDIR)) break;
		if (!RenameContents(alias, "HARD") || !RenameContents(nested, "HARD")) break;
		step = "independent opens and shared dup offsets";
		independent = open(alias, O_RDWR);
		duplicate = dup(fd);
		char ch = 0;
		if (independent < 0 || duplicate < 0 || lseek(fd, 0, SEEK_SET) != 0 ||
			read(duplicate, &ch, 1) != 1 || ch != 'H' || lseek(fd, 0, SEEK_CUR) != 1 ||
			lseek(independent, 0, SEEK_CUR) != 0) break;
		if (write(independent, "LINK", 4) != 4 || !RenameContents(nested, "LINK")) break;
		close(duplicate); duplicate = -1;
		close(independent); independent = -1;
		step = "truncate and permissions through another name";
		temporary = open(alias, O_WRONLY | O_TRUNC);
		if (temporary < 0 || write(temporary, "ONE", 3) != 3) break;
		close(temporary); temporary = -1;
		struct stat info{};
		if (!RenameContents(original, "ONE") || stat(nested, &info) || info.st_size != 3 ||
			chmod(alias, 0640) || stat(original, &info) || (info.st_mode & 0777) != 0640 ||
			chmod(nested, 0600)) break;
		if (lseek(fd, 0, SEEK_SET) != 0 || write(fd, "HARD", 4) != 4) break;
		step = "rename identical inodes and replace one of several target names";
		if (rename(alias, nested) || !HardlinkCount(alias, 3, S_IFREG) || !HardlinkCount(nested, 3, S_IFREG)) break;
		temporary = open(replacement, O_CREAT | O_EXCL | O_RDWR, mode_t(0600));
		if (temporary < 0 || write(temporary, "OLD", 3) != 3 || link(replacement, backup)) break;
		close(temporary); temporary = -1;
		if (link(original, moving) || rename(moving, replacement) || !HardlinkCount(original, 4, S_IFREG) ||
			!HardlinkCount(backup, 1, S_IFREG) || !RenameContents(backup, "OLD") ||
			!RenameContents(replacement, "HARD") || unlink(replacement) || unlink(backup)) break;
		step = "link the symbolic link itself";
		if (symlink("original.txt", symbolic) || link(symbolic, symalias) ||
			!HardlinkCount(symbolic, 2, S_IFLNK) || !HardlinkCount(symalias, 2, S_IFLNK)) break;
		char text[16] = {};
		if (readlink(symalias, text, sizeof(text)) != 12 || !RenameContents(symalias, "HARD") ||
			unlink(symbolic) || !HardlinkCount(symalias, 1, S_IFLNK) || unlink(symalias)) break;
		step = "directory counts across moves and replacement";
		if (mkdir(other, 0700) || mkdir(child, 0700) || !HardlinkCount(other, 3, S_IFDIR) ||
			rename(child, moved_dir) || !HardlinkCount(other, 2, S_IFDIR) || !HardlinkCount(sub, 3, S_IFDIR) ||
			mkdir(target_dir, 0700) || !HardlinkCount(root, 5, S_IFDIR) || rename(moved_dir, target_dir) ||
			!HardlinkCount(root, 5, S_IFDIR) || !HardlinkCount(sub, 2, S_IFDIR) ||
			rmdir(target_dir) || rmdir(other) || !HardlinkCount(root, 3, S_IFDIR)) break;
		step = "reject an existing name";
		errno = 0;
		if (link(original, alias) != -1 || errno != EEXIST || !HardlinkCount(original, 3, S_IFREG)) break;
		step = "reject a directory hard link";
		errno = 0;
		if (link(sub, moving) != -1 || errno != EPERM) break;
		step = "reject a missing source";
		errno = 0;
		if (link(moving, backup) != -1 || errno != ENOENT) break;
		if (getuid() != 0) {
			step = "ordinary-user permission denials";
			if (chmod(original, 0000)) break;
			errno = 0;
			temporary = open(alias, O_RDONLY);
			const bool denied = temporary < 0 && errno == EACCES;
			const bool linked = link(original, moving) == 0;
			const bool restored = chmod(original, 0600) == 0;
			if (temporary >= 0) { close(temporary); temporary = -1; }
			if (!denied || !linked || !restored || unlink(moving)) break;
			if (mkdir(blocked, 0700)) break;
			temporary = open(hidden, O_CREAT | O_EXCL | O_RDWR, mode_t(0600));
			if (temporary < 0) break;
			close(temporary); temporary = -1;
			if (chmod(blocked, 0500)) break;
			errno = 0;
			const bool unwritable = link(original, denied_name) == -1 && errno == EACCES;
			if (chmod(blocked, 0600)) break;
			errno = 0;
			const bool unsearchable = link(hidden, moving) == -1 && errno == EACCES;
			errno = 0;
			const bool destination_denied = link(original, denied_name) == -1 && errno == EACCES;
			const bool searchable = chmod(blocked, 0700) == 0;
			if (!unwritable || !unsearchable || !destination_denied || !searchable ||
				unlink(hidden) || rmdir(blocked)) break;
		}
		else outsfmt("hardlink permission-denial checks skipped for UID 0.\n\r");
		step = "cross-mount rejection and unknown link counts";
		if (stat("/md0", &info) == 0 && S_ISDIR(info.st_mode)) {
			file_status_full_t raw{};
			if (!QueryFullStatus(_IMM("/md0"), file_property_query_t::ReadPathFull, raw) ||
				(raw.valid & uint64(file_status_field_t::LinkCount))) break;
			snprintf(cross, 512, "/md0/hardlink-%u", unsigned(getpid()));
			step = "cross-mount destination lookup";
			errno = 0;
			const int lookup = lstat(cross, &info);
			const int lookup_error = errno;
			if (lookup == 0 || (lookup_error != ENOENT && lookup_error != EACCES)) break;
			step = "cross-mount link rejection";
			errno = 0;
			const int result = link(original, cross);
			const int error = errno;
			if (result != -1) {
				if (result == 0 && lookup_error == ENOENT) unlink(cross);
				break;
			}
			if (lookup_error == EACCES) {
				if (error != EACCES || getuid() == 0) break;
			}
			else if (error != EXDEV && (error != EACCES || getuid() == 0)) break;
			if (error == EACCES)
				outsfmt("hardlink EXDEV check skipped: /md0 permission denied; EACCES verified.\n\r");
			if (lookup_error == ENOENT) {
				step = "cross-mount rejection leaves no name";
				errno = 0;
				if (lstat(cross, &info) != -1 || errno != ENOENT) break;
			}
			if (!HardlinkCount(original, 3, S_IFREG)) break;
		}
		else outsfmt("hardlink cross-mount checks skipped: /md0 unavailable.\n\r");
		step = "shared mapping through a different name";
#if (defined(__i386__) || defined(__x86_64__)) && (!defined(CONFIG_ENABLE_MMU) || CONFIG_ENABLE_MMU)
		mapping = static_cast<char*>(mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
		if (mapping == MAP_FAILED || mapping[0] != 'H') break;
		mapping[0] = 'S';
		if (!RenameContents(alias, "SARD")) break;
		temporary = open(nested, O_WRONLY);
		if (temporary < 0 || write(temporary, "HARD", 4) != 4 || mapping[0] != 'H') break;
		close(temporary); temporary = -1;
#else
		outsfmt("hardlink mapping checks skipped on this architecture.\n\r");
#endif
		step = "unlink each name while retaining fd and mapping";
		if (unlink(original) || !HardlinkCount(alias, 2, S_IFREG) || !RenameContents(nested, "HARD") ||
			unlink(alias) || !HardlinkCount(nested, 1, S_IFREG) || unlink(nested) ||
			fstat(fd, &info) || info.st_nlink != 0) break;
		file_status_full_t retained{};
		if (!QueryFullStatus(stduint(fd), file_property_query_t::ReadDescriptorFull, retained) ||
			!(retained.valid & uint64(file_status_field_t::LinkCount)) || retained.nlink) break;
		errno = 0;
		if (stat(original, &info) != -1 || errno != ENOENT) break;
		if (lseek(fd, 0, SEEK_SET) != 0 || write(fd, "LIVE", 4) != 4) break;
		if (mapping != MAP_FAILED && mapping[0] != 'L') break;
		temporary = open(original, O_CREAT | O_EXCL | O_RDWR, mode_t(0600));
		if (temporary < 0 || write(temporary, "NEW", 3) != 3 ||
			!HardlinkCount(original, 1, S_IFREG) || fstat(fd, &info) || info.st_nlink != 0) break;
		close(temporary); temporary = -1;
		close(fd); fd = -1;
		if (mapping != MAP_FAILED) {
			if (mapping[0] != 'L' || munmap(mapping, 4096)) break;
			mapping = static_cast<char*>(MAP_FAILED);
		}
		if (!RenameContents(original, "NEW") || unlink(original) || rmdir(sub) || !HardlinkCount(root, 2, S_IFDIR)) break;
		passed = true;
	} while (false);
	const int failure_errno = errno;
	if (temporary >= 0) close(temporary);
	if (duplicate >= 0) close(duplicate);
	if (independent >= 0) close(independent);
	if (fd >= 0) close(fd);
	if (mapping != MAP_FAILED) munmap(mapping, 4096);
	chmod(blocked, 0700);
	unlink(denied_name); unlink(hidden);
	unlink(symbolic); unlink(symalias); unlink(moving); unlink(replacement); unlink(backup);
	unlink(original); unlink(alias); unlink(nested);
	rmdir(child); rmdir(moved_dir); rmdir(target_dir); rmdir(blocked); rmdir(other); rmdir(sub);
	const int cleanup = rmdir(root);
	if (passed && cleanup) { passed = false; step = "cleanup"; }
	if (passed) outsfmt("hardlink test passed\n\r");
	else outsfmt("hardlink test failed: %s (errno=%d)\n\r", step, cleanup && !failure_errno ? errno : failure_errno);
	free(paths);
	return passed ? 0 : 1;
}

static int TestSymlink(const char* base) {
	if (!base || StrLength(base) > 380) return 1;
	auto* paths = static_cast<char*>(malloc(10 * 512));
	if (!paths) return 1;
	char* root = paths;
	snprintf(root, 512, "%s/symlink-%u", base, unsigned(getpid()));
	if (mkdir(root, 0700)) { free(paths); return 1; }
	static const char* names[] = {"data", "relative", "absolute", "moved", "loop-a", "loop-b", "dir", "directory", "directory/data"};
	for (unsigned i = 0; i < 9; ++i) snprintf(paths + (i + 1) * 512, 512, "%s/%s", root, names[i]);
	char* data = paths + 512;
	char* relative = paths + 1024;
	char* absolute = paths + 1536;
	char* moved = paths + 2048;
	char* loop_a = paths + 2560;
	char* loop_b = paths + 3072;
	char* directory = paths + 3584;
	char* dirlink = paths + 4096;
	char* nested = paths + 4608;
	const char* step = "create relative and absolute links";
	bool passed = false;
	int fd = -1;
	do {
		fd = open(data, O_CREAT | O_EXCL | O_RDWR, mode_t(0600));
		if (fd < 0 || write(fd, "LINK", 4) != 4) break;
		close(fd); fd = -1;
		if (symlink("data", relative) || symlink(data, absolute)) break;
		step = "stat and lstat";
		struct stat status{};
		if (lstat(relative, &status) || !S_ISLNK(status.st_mode) || status.st_size != 4) break;
		if (stat(relative, &status) || !S_ISREG(status.st_mode) || status.st_size != 4) break;
		step = "readlink truncation without NUL";
		char text[8] = {'?', '?', '?', '?', '?', '?', '?', '?'};
		if (readlink(relative, text, 2) != 2 || text[0] != 'd' || text[1] != 'a' || text[2] != '?') break;
		if (readlink(relative, text, sizeof(text)) != 4 || text[4] != '?') break;
		if (!RenameContents(relative, "LINK") || !RenameContents(absolute, "LINK")) break;
		step = "readlink rejects regular files and creation rejects existing links";
		errno = 0;
		if (readlink(data, text, sizeof(text)) != -1 || errno != EINVAL) break;
		errno = 0;
		if (symlink("other", relative) != -1 || errno != EEXIST) break;
		if (getuid() != 0) {
			step = "target permissions";
			if (chmod(data, 0000)) break;
			fd = open(relative, O_RDONLY);
			const bool denied = fd < 0 && errno == EACCES;
			const bool restored = chmod(data, 0600) == 0;
			if (!denied || !restored) break;
			step = "directory search permissions";
			if (chmod(root, 0000)) break;
			const bool blocked = stat(relative, &status) == -1 && errno == EACCES;
			const bool searchable = chmod(root, 0700) == 0;
			if (!blocked || !searchable) break;
		}
		else outsfmt("symlink permission-denial checks skipped for UID 0.\n\r");
		step = "exclusive creation and rename the link itself";
		errno = 0;
		fd = open(relative, O_CREAT | O_EXCL | O_RDWR, mode_t(0600));
		if (fd >= 0 || errno != EEXIST || rename(relative, moved)) break;
		if (lstat(moved, &status) || !S_ISLNK(status.st_mode) || !RenameContents(data, "LINK")) break;
		if (symlink("missing", relative)) break;
		errno = 0;
		if (stat(relative, &status) != -1 || errno != ENOENT || lstat(relative, &status)) break;
		step = "replace a dangling link without following it";
		if (rename(moved, relative) || !RenameContents(relative, "LINK")) break;
		step = "unlink does not remove target";
		if (unlink(relative) || !RenameContents(data, "LINK")) break;
		step = "create through a dangling link";
		if (unlink(data)) break;
		fd = open(absolute, O_CREAT | O_RDWR, mode_t(0600));
		if (fd < 0 || write(fd, "NEW", 3) != 3) break;
		close(fd); fd = -1;
		if (!RenameContents(data, "NEW") || lstat(absolute, &status) || !S_ISLNK(status.st_mode)) break;
		step = "link cycles";
		if (symlink("loop-b", loop_a) || symlink("loop-a", loop_b)) break;
		errno = 0;
		if (stat(loop_a, &status) != -1 || errno != ELOOP) break;
		if (lstat(loop_a, &status) || !S_ISLNK(status.st_mode)) break;
		step = "directory links and trailing slash";
		if (mkdir(directory, 0700) || symlink(".", dirlink)) break;
		if (!RenameContents(nested, "NEW")) break;
		errno = 0;
		if (rmdir(dirlink) != -1 || errno != ENOTDIR) break;
		char* trailing = moved;
		snprintf(trailing, 512, "%s/", dirlink);
		errno = 0;
		if (unlink(trailing) != -1 || errno != ENOTDIR) break;
		step = "cross-mount directory target";
		if (stat("/md0", &status) == 0 && S_ISDIR(status.st_mode)) {
			if (symlink("/md0", relative) || lstat(relative, &status) || !S_ISLNK(status.st_mode)) break;
			if (stat(relative, &status) || !S_ISDIR(status.st_mode) || unlink(relative)) break;
		}
		step = "self link";
		if (unlink(loop_a) || symlink("loop-a", loop_a)) break;
		errno = 0;
		if (stat(loop_a, &status) != -1 || errno != ELOOP) break;
		passed = true;
	} while (false);
	if (fd >= 0) close(fd);
	if (!passed) outsfmt("symlink test failed: %s (errno=%d)\n\r", step, errno);
	unlink(relative); unlink(absolute); unlink(loop_a); unlink(loop_b); unlink(dirlink); unlink(data);
	rmdir(directory); rmdir(root);
	free(paths);
	if (passed) outsfmt("symlink test passed\n\r");
	return passed ? 0 : 1;
}

// mnt33 fat16
// Exercise shared open descriptions and whole-request append beyond Fileman's 16 KiB buffer.
static int TestOpenDescription(const char* base) {
	if (!base || StrLength(base) > 400) return 1;
	auto* paths = static_cast<char*>(malloc(1024));
	if (!paths) return 1;
	snprintf(paths, 512, "%s/ofd-%u", base, unsigned(getpid()));
	if (mkdir(paths, 0700)) { free(paths); return 1; }
	char* path = paths + 512;
	snprintf(path, 512, "%s/data", paths);
	int fd = -1, copy = -1, target = -1;
	bool passed = false;
	const char* step = "create";
	do {
		fd = open(path, O_CREAT | O_EXCL | O_RDWR, mode_t(0600));
		if (fd < 0 || write(fd, "abcdef", 6) != 6 || lseek(fd, 0, SEEK_SET)) break;
		step = "dup offset and flags";
		copy = dup(fd);
		char ch = 0;
		if (copy < 0 || read(copy, &ch, 1) != 1 || ch != 'a' || read(fd, &ch, 1) != 1 || ch != 'b') break;
		if (fcntl(copy, F_SETFL, O_APPEND) || !(fcntl(fd, F_GETFL) & O_APPEND)) break;
		step = "dup2 and close one alias";
		target = open(path, O_RDONLY);
		if (target < 0 || dup2(fd, target) != target) break;
		close(copy); copy = -1;
		if (read(target, &ch, 1) != 1 || ch != 'c') break;
		step = "fork offset and flags";
		const pid_t child = fork();
		if (child < 0) break;
		if (!child) {
			const bool ok = read(target, &ch, 1) == 1 && ch == 'd' && !fcntl(target, F_SETFL, 0);
			close(fd); close(target);
			_exit(ok ? 0 : 1);
		}
		siginfo_t status = {};
		if (waitid(P_PID, child, &status, WEXITED) || status.si_pid != child || status.si_status) break;
		if ((fcntl(fd, F_GETFL) & O_APPEND) || read(fd, &ch, 1) != 1 || ch != 'e') break;
		step = "unlink errno and retained object";
		errno = 0;
		if (unlink(paths) != -1 || errno != EISDIR || unlink(path)) break;
		errno = 0;
		if (unlink(path) != -1 || errno != ENOENT || read(target, &ch, 1) != 1 || ch != 'f') break;
		close(target); target = -1;
		close(fd); fd = -1;
		step = "independent append opens";
		fd = open(path, O_CREAT | O_EXCL | O_WRONLY | O_APPEND, mode_t(0600));
		if (fd < 0) break;
		const unsigned record_size = 32771;
		auto* record = static_cast<char*>(malloc(record_size));
		if (!record) break;
		const pid_t writer = fork();
		if (writer < 0) { free(record); break; }
		if (!writer) {
			close(fd);
			const int output = open(path, O_WRONLY | O_APPEND);
			for (unsigned i = 0; i < record_size; ++i) record[i] = 'B';
			bool ok = output >= 0;
			for (unsigned i = 0; ok && i < 4; ++i) ok = write(output, record, record_size) == record_size;
			if (output >= 0) close(output);
			free(record);
			_exit(ok ? 0 : 1);
		}
		for (unsigned i = 0; i < record_size; ++i) record[i] = 'A';
		bool ok = true;
		for (unsigned i = 0; i < 4; ++i) if (write(fd, record, record_size) != record_size) ok = false;
		status = {};
		if (waitid(P_PID, writer, &status, WEXITED) || status.si_pid != writer || status.si_status) ok = false;
		close(fd); fd = open(path, O_RDONLY);
		unsigned counts[2] = {};
		for (unsigned i = 0; ok && i < 8; ++i) {
			if (read(fd, record, record_size) != record_size || (record[0] != 'A' && record[0] != 'B')) { ok = false; break; }
			++counts[record[0] == 'B'];
			for (unsigned j = 1; j < record_size; ++j) if (record[j] != record[0]) { ok = false; break; }
		}
		if (ok && (counts[0] != 4 || counts[1] != 4 || read(fd, &ch, 1) != 0)) ok = false;
		free(record);
		if (!ok) break;
		step = "pipe duplicate lifetime";
		int ends[2];
		if (pipe(ends)) break;
		const int writer_copy = dup(ends[1]);
		close(ends[1]);
		if (writer_copy < 0) { close(ends[0]); break; }
		ok = write(writer_copy, "P", 1) == 1;
		close(writer_copy);
		ok = ok && read(ends[0], &ch, 1) == 1 && ch == 'P' && read(ends[0], &ch, 1) == 0;
		close(ends[0]);
		if (!ok) break;
		passed = true;
	} while (false);
	if (target >= 0) close(target);
	if (copy >= 0) close(copy);
	if (fd >= 0) close(fd);
	unlink(path);
	rmdir(paths);
	free(paths);
	if (passed) outsfmt("open description test passed\n\r");
	else outsfmt("open description test failed: %s (errno=%d)\n\r", step, errno);
	return passed ? 0 : 1;
}

// POSIX directory-relative operations retain the opened directory across rename.
static int TestOpenAt(const char* base) {
	if (!base || StrLength(base) > 360) return 1;
	auto* paths = static_cast<char*>(malloc(5 * 512));
	auto* info = static_cast<struct stat*>(malloc(sizeof(struct stat)));
	if (!paths || !info) { free(paths); free(info); return 1; }
	snprintf(paths, 512, "%s/at-%u", base, unsigned(getpid()));
	snprintf(paths + 512, 512, "%s/before", paths);
	snprintf(paths + 1024, 512, "%s/after", paths);
	snprintf(paths + 1536, 512, "%s/after/item", paths);
	snprintf(paths + 2048, 512, "%s/after/subdir", paths);
	const mode_t previous_mask = umask(0022);
	int directory = -1, file = -1, reopened = -1;
	bool passed = false, created = false, renamed = false;
	const char* step = "create fixture";
	do {
		if (mkdir(paths, 0700)) break;
		created = true;
		if (mkdir(paths + 512, 0755)) break;
		directory = open(paths + 512, O_RDONLY | O_DIRECTORY);
		if (directory < 0) break;
		step = "create file and directory through dirfd";
		if (mkdirat(directory, "subdir", 0777)) break;
		file = openat(directory, "item", O_CREAT | O_EXCL | O_RDWR, mode_t(0666));
		if (file < 0 || write(file, "A", 1) != 1) break;
		if (fstat(file, info) || (info->st_mode & 0777) != 0644 ||
			fstatat(directory, "subdir", info, 0) || !S_ISDIR(info->st_mode) || (info->st_mode & 0777) != 0755) break;
		step = "retain directory identity across rename";
		if (rename(paths + 512, paths + 1024)) break;
		renamed = true;
		reopened = openat(directory, "item", O_RDONLY);
		char content = 0;
		if (reopened < 0 || read(reopened, &content, 1) != 1 || content != 'A') break;
		close(reopened); reopened = -1;
		step = "reject invalid and non-directory descriptors";
		errno = 0;
		reopened = openat(-1, "item", O_RDONLY);
		if (reopened != -1 || errno != EBADF) break;
		errno = 0;
		reopened = openat(file, "item", O_RDONLY);
		if (reopened != -1 || errno != ENOTDIR) break;
		errno = 0;
		if (mkdirat(-1, "subdir", 0755) != -1 || errno != EBADF) break;
		errno = 0;
		if (mkdirat(file, "subdir", 0755) != -1 || errno != ENOTDIR) break;
		step = "absolute paths ignore dirfd";
		reopened = openat(-1, paths + 1536, O_RDONLY);
		if (reopened < 0) break;
		close(reopened); reopened = -1;
		errno = 0;
		if (mkdirat(-1, paths + 2048, 0755) != -1 || errno != EEXIST) break;
		step = "reject empty paths and invalid request pointers";
		errno = 0;
		reopened = openat(directory, "", O_RDONLY);
		if (reopened != -1 || errno != ENOENT) break;
		if (stdsint(syscall(syscall_t::FILE, _IMM(SyscallExtendFile::OpenAt), stduint(directory), 1)) != -EFAULT) break;
		passed = true;
	} while (false);
	const int error = errno;
	if (reopened >= 0) close(reopened);
	if (file >= 0) close(file);
	if (directory >= 0) close(directory);
	if (created) {
		if (!renamed) {
			snprintf(paths + 1536, 512, "%s/before/item", paths);
			snprintf(paths + 2048, 512, "%s/before/subdir", paths);
		}
		unlink(paths + 1536); rmdir(paths + 2048);
		rmdir(paths + (renamed ? 1024 : 512)); rmdir(paths);
	}
	umask(previous_mask);
	if (passed) outsfmt("openat/mkdirat test passed\n\r");
	else outsfmt("openat/mkdirat test failed: %s (errno=%d)\n\r", step, error);
	free(info); free(paths);
	return passed ? 0 : 1;
}

static volatile sig_atomic_t truncate_ready_descriptor = -1;

static void FailTruncateChild(int status) {
	if (truncate_ready_descriptor >= 0) {
		const char failed = 'E';
		write(truncate_ready_descriptor, &failed, 1);
	}
	_exit(status);
}

static void TruncateBusSignal(int) {
	FailTruncateChild(80);
}

static void TruncateSegvSignal(int) {
	FailTruncateChild(84);
}

static bool WaitTruncateChild(pid_t child, int expected) {
	siginfo_t status{};
	if (child <= 0 || waitid(P_PID, child, &status, WEXITED) || status.si_pid != child) return false;
	if (status.si_status != expected)
		outsfmt("truncate child exited with status %d (expected %d)\n\r", status.si_status, expected);
	return status.si_status == expected;
}

// POSIX.1 ftruncate: discarded complete pages fault with SIGBUS, including private COW pages.
static bool TestTruncateMappings(int directory_fd) {
	#if _ACCM == 0x8632 || _ACCM == 0x8664
	const stduint page_size = 4096;
	const int fd = openat(directory_fd, "mapped", O_CREAT | O_EXCL | O_RDWR, mode_t(0600));
	if (fd < 0) return false;
	bool passed = true;
	const char* step = "map file";
	for (unsigned mode = 0; mode < 4 && passed; ++mode) {
		step = "prepare three-page file";
		if (ftruncate(fd, 3 * page_size)) { passed = false; break; }
		char* mapping = (char*)mmap(nullptr, 3 * page_size,
			mode == 2 ? PROT_READ | PROT_WRITE : PROT_READ,
			mode == 1 || mode == 2 ? MAP_PRIVATE : MAP_SHARED, fd, 0);
		if (mapping == MAP_FAILED) { passed = false; break; }
		if (mode != 3) {
			volatile char value = mapping[2 * page_size];
			(void)value;
		}
		if (mode == 2) mapping[2 * page_size] = 'P';
		int ready[2] = { -1, -1 }, release[2] = { -1, -1 };
		pid_t child = -1;
		if (pipe(ready) || pipe(release)) passed = false;
		else child = fork();
		if (!child) {
			close(ready[0]); close(release[1]);
			truncate_ready_descriptor = ready[1];
			if (signal(SIGBUS, TruncateBusSignal) == SIG_ERR ||
				signal(SIGSEGV, TruncateSegvSignal) == SIG_ERR) FailTruncateChild(82);
			if (mode == 2) mapping[2 * page_size] = 'C';
			char token = 'R';
			if (write(ready[1], &token, 1) != 1) _exit(83);
			truncate_ready_descriptor = -1;
			close(ready[1]);
			if (read(release[0], &token, 1) != 1) _exit(83);
			volatile char value = mapping[2 * page_size];
			(void)value;
			_exit(81);
		}
		step = mode == 0 ? "resident shared page" : mode == 1 ? "resident private page" :
			mode == 2 ? "forked private COW page" : "cold file page";
		if (child > 0) {
			close(ready[1]); ready[1] = -1;
			close(release[0]); release[0] = -1;
			char token = 0;
			passed = read(ready[0], &token, 1) == 1 && token == 'R' && !ftruncate(fd, page_size) &&
				write(release[1], &token, 1) == 1;
			close(release[1]); release[1] = -1;
			const bool signalled = WaitTruncateChild(child, 80);
			passed = passed && signalled;
		}
		else passed = false;
		for (unsigned i = 0; i < 2; ++i) {
			if (ready[i] >= 0) close(ready[i]);
			if (release[i] >= 0) close(release[i]);
		}
		if (passed) {
			step = "regrow discarded pages";
			passed = !ftruncate(fd, 3 * page_size);
			if (passed && ((volatile char*)mapping)[2 * page_size]) passed = false;
		}
		if (munmap(mapping, 3 * page_size)) passed = false;
	}
	if (passed) {
		step = "partial unmap and partial EOF";
		char* shared = (char*)mmap(nullptr, 3 * page_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		char* private_map = (char*)mmap(nullptr, page_size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
		if (shared == MAP_FAILED || private_map == MAP_FAILED) passed = false;
		else {
			shared[64] = 'S';
			private_map[64] = 'P';
			volatile char value = shared[2 * page_size];
			(void)value;
			const bool split = !munmap(shared + page_size, page_size);
			passed = split;
			if (passed) {
				passed = !ftruncate(fd, 65) && shared[64] == 'S' && private_map[64] == 'P' &&
					!shared[65] && !shared[page_size - 1];
				const pid_t child = passed ? fork() : -1;
				if (!child) {
					if (signal(SIGBUS, TruncateBusSignal) == SIG_ERR) _exit(82);
					volatile char byte = shared[2 * page_size];
					(void)byte;
					_exit(81);
				}
				passed = passed && WaitTruncateChild(child, 80);
				char byte = 1;
				if (passed) passed = !ftruncate(fd, page_size) &&
					lseek(fd, 123, SEEK_SET) == 123 && read(fd, &byte, 1) == 1 && !byte &&
					private_map[64] == 'P';
			}
			if (split) {
				if (munmap(shared, page_size) || munmap(shared + 2 * page_size, page_size)) passed = false;
			}
			else munmap(shared, 3 * page_size);
		}
		if (shared != MAP_FAILED && private_map == MAP_FAILED) munmap(shared, 3 * page_size);
		if (private_map != MAP_FAILED && munmap(private_map, page_size)) passed = false;
	}
	if (passed) {
		step = "kernel copies through a live private mapping";
		char* mapping = (char*)mmap(nullptr, page_size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
		int channel[2] = { -1, -1 };
		if (mapping == MAP_FAILED || pipe(channel)) passed = false;
		else {
			mapping[0] = 'K';
			char byte = 0;
			passed = write(channel[1], mapping, 1) == 1 && read(channel[0], &byte, 1) == 1 && byte == 'K' &&
				write(channel[1], "C", 1) == 1 && read(channel[0], mapping, 1) == 1 && mapping[0] == 'C' &&
				!ftruncate(fd, 0);
			if (passed) {
				step = "write from a discarded mapping returns EFAULT";
				errno = 0;
				const auto sent = write(channel[1], mapping, 1);
				passed = sent == -1 && errno == EFAULT;
				if (!passed) outsfmt("discarded source: write=%d errno=%d\n\r", int(sent), errno);
				if (passed) {
					step = "read into a discarded mapping returns EFAULT";
					passed = write(channel[1], "N", 1) == 1;
					if (passed) {
						errno = 0;
						const auto received = read(channel[0], mapping, 1);
						passed = received == -1 && errno == EFAULT;
						if (!passed) outsfmt("discarded destination: read=%d errno=%d\n\r", int(received), errno);
					}
				}
			}
		}
		if (channel[0] >= 0) close(channel[0]);
		if (channel[1] >= 0) close(channel[1]);
		if (mapping != MAP_FAILED && munmap(mapping, page_size)) passed = false;
	}
	const int error = errno;
	if (!passed) outsfmt("truncate mapping test failed: %s (errno=%d)\n\r", step, error);
	close(fd);
	unlinkat(directory_fd, "mapped", 0);
	errno = error;
	return passed;
	#else
	(void)directory_fd;
	outsfmt("truncate mapping checks skipped on this architecture.\n\r");
	return true;
	#endif
}

// POSIX truncate, access and directory-relative checks use an isolated namespace and retain open descriptors.
static int TestFileApi(const char* base) {
	if (!base || StrLength(base) > 340) return 1;
	auto* paths = static_cast<char*>(malloc(7 * 512));
	auto* info = static_cast<struct stat*>(malloc(sizeof(struct stat)));
	if (!paths || !info) { free(paths); free(info); return 1; }
	snprintf(paths, 512, "%s/api-%u", base, unsigned(getpid()));
	const char* names[] = {"a", "b", "a/data", "a/alias", "a/sym", "b/moved"};
	for (unsigned i = 0; i < 6; ++i) snprintf(paths + (i + 1) * 512, 512, "%s/%s", paths, names[i]);
	int left = -1, right = -1, fd = -1, read_only = -1;
	bool created = false, passed = false, symlinked = false;
	const char* step = "create fixture";
	do {
		if (mkdir(paths, 0755)) break;
		created = true;
		step = "set fixture directory mode";
		if (chmod(paths, 0755) && errno != ENOTSUP && errno != EOPNOTSUPP) break;
		step = "create fixture subdirectories";
		if (mkdir(paths + 512, 0755) || mkdir(paths + 1024, 0755)) break;
		step = "open source directory descriptor";
		left = open(paths + 512, O_RDONLY | O_DIRECTORY);
		if (left < 0) break;
		step = "open destination directory descriptor";
		right = open(paths + 1024, O_RDONLY | O_DIRECTORY);
		if (right < 0) break;
		step = "create data file through directory descriptor";
		fd = openat(left, "data", O_CREAT | O_EXCL | O_RDWR, mode_t(0600));
		if (fd < 0 || write(fd, "abcdef", 6) != 6) break;
		step = "seek before resize";
		errno = 0;
		if (lseek(fd, 5, SEEK_SET) != 5) break;
		step = "shrink and preserve offset";
		if (ftruncate(fd, 3) || lseek(fd, 0, SEEK_CUR) != 5) break;
		step = "grow and query size";
		if (ftruncate(fd, 16) || fstat(fd, info) || info->st_size != 16) break;
		step = "read retained prefix after resize";
		char data[16];
		if (lseek(fd, 0, SEEK_SET) || read(fd, data, sizeof(data)) != sizeof(data) || MemCompare(data, "abc", 3)) break;
		step = "zero-fill after shrink and regrowth";
		bool zero = true;
		for (unsigned i = 3; i < sizeof(data); ++i) if (data[i]) {
			outsfmt("regrowth exposed byte %u: 0x%02x\n\r", i, unsigned((byte)data[i]));
			zero = false;
			break;
		}
		if (!zero) break;
		errno = 0;
		if (ftruncate(fd, off_t(-1)) != -1 || errno != EINVAL) break;
		read_only = openat(left, "data", O_RDONLY);
		errno = 0;
		if (read_only < 0 || ftruncate(read_only, 1) != -1 || errno != EINVAL) break;
		step = "create symlink";
		if (!symlink("data", paths + 2560)) symlinked = true;
		else if (errno != ENOTSUP && errno != EOPNOTSUPP) break;
		else outsfmt("file API symlink target check skipped: backend does not support symlinks.\n\r");
		step = symlinked ? "truncate symlink target" : "truncate ordinary path";
		if (truncate(paths + (symlinked ? 2560 : 1536), 8)) break;
		step = "query size after path truncation";
		if (fstat(fd, info) || info->st_size != 8) break;
		step = "check access with real credentials";
		if (access(paths + 1536, F_OK | R_OK)) break;
		step = "check access with effective credentials";
		if (faccessat(left, "data", W_OK, AT_EACCESS)) break;
		errno = 0;
		if (faccessat(left, "data", 8, 0) != -1 || errno != EINVAL) break;
		step = "real and effective access credentials";
		if (!geteuid() && (info->st_mode & 0777) == 0600) {
			const pid_t child = fork();
			if (!child) {
				if (seteuid(1000)) _exit(10);
				const bool real = access(paths + 1536, R_OK) == 0;
				errno = 0;
				const bool effective = faccessat(left, "data", R_OK, AT_EACCESS) == -1 && errno == EACCES;
				_exit(real && effective ? 0 : 11);
			}
			siginfo_t result{};
			if (child < 0 || waitid(P_PID, child, &result, WEXITED) || result.si_pid != child || result.si_status) break;
		}
		else if (!geteuid())
			outsfmt("file API identity check skipped: backend does not preserve private file modes.\n\r");
		step = "rename across directory descriptors";
		if (renameat(left, "data", right, "moved") || fstatat(right, "moved", info, 0) || info->st_size != 8) break;
		step = "unlink a dangling symlink and retain an unnamed open file";
		if ((symlinked && unlinkat(left, "sym", 0)) || unlinkat(right, "moved", 0) ||
			ftruncate(fd, 4) || fstat(fd, info) || info->st_size != 4) break;
		step = "remove an empty directory";
		if (mkdirat(right, "empty", 0700) || unlinkat(right, "empty", AT_REMOVEDIR)) break;
		errno = 0;
		if (unlinkat(-1, "missing", 0) != -1 || errno != EBADF) break;
		errno = 0;
		if (unlinkat(right, "missing", 1) != -1 || errno != EINVAL) break;
		step = "truncate mapped pages and kernel user buffers";
		if (!TestTruncateMappings(left)) break;
		passed = true;
	} while (false);
	const int error = errno;
	if (read_only >= 0) close(read_only);
	if (fd >= 0) close(fd);
	if (left >= 0) close(left);
	if (right >= 0) close(right);
	if (created) {
		for (unsigned i = 3; i < 7; ++i) unlink(paths + i * 512);
		rmdir(paths + 512); rmdir(paths + 1024); rmdir(paths);
	}
	if (passed) outsfmt("file API test passed\n\r");
	else outsfmt("file API test failed: %s (errno=%d)\n\r", step, error);
	free(info); free(paths);
	return passed ? 0 : 1;
}

static bool WaitSetIdChild(pid_t child, int expected_status = 0) {
	siginfo_t status{};
	if (child <= 0 || waitid(P_PID, child, &status, WEXITED) || status.si_pid != child) return false;
	if (status.si_status != expected_status) outsfmt("set-ID child exited with status %d (expected %d)\n\r", status.si_status, expected_status);
	return status.si_status == expected_status;
}

static bool DropSetIdTestUser() {
	return !setgroups(0, nullptr) && !setgid(1000) && !setuid(1000);
}

static int TestSetIdProbe() {
	if (getuid() != 1000 || geteuid() != 0 || getgid() != 1000 || getegid() != 1001 || getgroups(0, nullptr) != 0) return 1;
	if (seteuid(1000) || setegid(1000) || setegid(1001)) return 2;
	errno = 0;
	if (setuid(1234) != -1 || errno != EPERM) return 3;
	if (seteuid(0) || geteuid() != 0 || getuid() != 1000) return 4;
	if (setgid(1000) || setuid(1000)) return 5;
	errno = 0;
	if (seteuid(0) != -1 || errno != EPERM) return 6;
	errno = 0;
	if (setegid(1001) != -1 || errno != EPERM) return 7;
	return getuid() == 1000 && geteuid() == 1000 && getgid() == 1000 && getegid() == 1000 ? 0 : 8;
}

static bool RunSetIdWrite(const char* path, int operation) {
	const pid_t child = fork();
	if (!child) {
		if (operation != 3 && !DropSetIdTestUser()) _exit(10);
		const int fd = open(path, operation == 1 ? O_WRONLY | O_TRUNC : O_RDWR);
		if (fd < 0) _exit(11);
		if (operation < 2) {
			const bool ok = operation == 1 || write(fd, "X", 1) == 1;
			close(fd);
			_exit(ok ? 0 : 12);
		}
		void* mapped = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (mapped == MAP_FAILED) _exit(13);
		if (operation == 3) {
			static_cast<volatile char*>(mapped)[0] = 'R';
			if (!DropSetIdTestUser()) _exit(14);
		}
		static_cast<volatile char*>(mapped)[1] = 'U';
		const bool ok = !munmap(mapped, 4096);
		close(fd);
		_exit(ok ? 0 : 15);
	}
	return WaitSetIdChild(child);
}

static int TestSetId(const char* base, const char* source, bool dynamic = false) {
	#if _ACCM != 0x8632
	if (dynamic) { outsfmt("dynamic set-ID test currently requires x86.\n\r"); return 1; }
	#endif
	if (geteuid() != 0) { outsfmt("set-ID test requires root for fixture creation.\n\r"); return 1; }
	if (!base || StrLength(base) > 360) { outsfmt("set-ID test failed: invalid base directory path\n\r"); return 1; }
	char program[512];
	if (!source) {
		const char* vroot = getenv("VRPATH");
		const int length = vroot && *vroot ? snprintf(program, sizeof(program), "%s/apps/%s", vroot, dynamic ? "testso" : "test_fileop") : -1;
		if (length < 0 || stduint(length) >= sizeof(program)) {
			outsfmt("set-ID test cannot resolve %s through VRPATH; supply its full path.\n\r", dynamic ? "testso" : "test_fileop");
			return 1;
		}
		source = program;
	}
	auto* paths = static_cast<char*>(malloc(3 * 512));
	auto* buffer = static_cast<char*>(malloc(4096));
	if (!paths || !buffer) { outsfmt("set-ID test failed: allocation\n\r"); free(paths); free(buffer); return 1; }
	char* root = paths;
	char* image = paths + 512;
	char* data = paths + 1024;
	snprintf(root, 512, "%s/%s-%u", base, dynamic ? "setid-dynamic" : "setid", unsigned(getpid()));
	snprintf(image, 512, "%s/image", root);
	snprintf(data, 512, "%s/data", root);
	if (mkdir(root, 0755)) {
		outsfmt("set-ID test failed: mkdir %s (errno=%d)\n\r", root, errno);
		free(paths); free(buffer); return 1;
	}
	int input = -1, output = -1;
	bool passed = false;
	const char* step = "prepare test directory";
	do {
		if (chmod(root, 0755)) break;
		step = "open source executable";
		input = open(source, O_RDONLY);
		if (input < 0) { outsfmt("set-ID source: %s\n\r", source); break; }
		step = "create executable copy";
		output = open(image, O_CREAT | O_EXCL | O_WRONLY, 0700);
		if (output < 0) break;
		bool copied = true;
		for (;;) {
			const auto bytes = read(input, buffer, 4096);
			if (bytes < 0) { step = "read source executable"; copied = false; break; }
			if (!bytes) break;
			if (write(output, buffer, bytes) != bytes) { step = "write executable copy"; copied = false; break; }
		}
		close(input); input = -1;
		close(output); output = -1;
		if (!copied) break;
		step = "set executable owner and mode";
		if (chown(image, 0, 1001) || chmod(image, 06755)) break;
		step = dynamic ? "dynamic plain/setuid/setgid exec and saved IDs" : "static setuid/setgid exec, temporary and permanent drops";
		const mode_t modes[] = {0755, 04755, 02755, 06755};
		bool executed = true;
		for (unsigned int index = dynamic ? 0 : 3; index < 4; index++) {
			if (chmod(image, modes[index])) { executed = false; break; }
			int result_pipe[2] = {-1, -1};
			if (dynamic && pipe(result_pipe)) { executed = false; break; }
			const pid_t child = fork();
			if (child < 0) {
				if (dynamic) { close(result_pipe[0]); close(result_pipe[1]); }
				executed = false; break;
			}
			if (!child) {
				if (dynamic) close(result_pipe[0]);
				char result_argument[16];
				snprintf(result_argument, sizeof(result_argument), "%d", result_pipe[1]);
				if (!DropSetIdTestUser()) _exit(20);
				char* arguments[] = {image, const_cast<char*>("--setid-probe"),
					dynamic ? const_cast<char*>(modes[index] & 04000 ? "0" : "1000") : nullptr,
					dynamic ? const_cast<char*>(modes[index] & 02000 ? "1001" : "1000") : nullptr,
					dynamic ? result_argument : nullptr, nullptr};
				execv(image, arguments);
				_exit(21);
			}
			bool confirmed = true;
			if (dynamic) {
				close(result_pipe[1]);
				char result = 0;
				confirmed = read(result_pipe[0], &result, 1) == 1 && result == 'S';
				close(result_pipe[0]);
			}
			if (!WaitSetIdChild(child) || !confirmed) {
				if (dynamic) outsfmt("dynamic set-ID case failed: mode=%o, probe_confirmed=%d\n\r", unsigned(modes[index]), int(confirmed));
				executed = false; break;
			}
		}
		if (!executed) break;
		if (dynamic) {
			step = "dynamic loader failure terminates the committed image";
			const pid_t child = fork();
			if (!child) {
				if (!DropSetIdTestUser()) _exit(24);
				char long_path[300];
				MemSet(long_path, 'x', sizeof(long_path) - 1);
				long_path[sizeof(long_path) - 1] = 0;
				MemCopyN(long_path, "VRPATH=", 7);
				char* environment[] = {long_path, nullptr};
				char* arguments[] = {image, const_cast<char*>("--setid-probe"),
					const_cast<char*>("0"), const_cast<char*>("1001"), nullptr};
				execve(image, arguments, environment);
				_exit(26);
			}
			if (!WaitSetIdChild(child, ENAMETOOLONG)) break;
		}
		step = "failed set-ID exec preserves the caller identity";
		output = open(data, O_CREAT | O_EXCL | O_WRONLY, 0700);
		if (output < 0 || write(output, "invalid ELF", 11) != 11) break;
		close(output); output = -1;
		if (chown(data, 0, 1001) || chmod(data, 06755)) break;
		const pid_t failed_exec = fork();
		if (!failed_exec) {
			if (!DropSetIdTestUser()) _exit(22);
			char* arguments[] = {data, nullptr};
			const int result = execv(data, arguments);
			_exit(result == -1 && getuid() == 1000 && geteuid() == 1000 && getgid() == 1000 && getegid() == 1000 ? 0 : 23);
		}
		if (!WaitSetIdChild(failed_exec)) break;
		step = "write, truncate, shared mapping and write after dropping root clear set-ID";
		bool cleared = true;
		for (int operation = 0; operation < 4; ++operation) {
			output = open(data, O_WRONLY | O_TRUNC);
			if (output < 0) { cleared = false; break; }
			MemSet(buffer, 0, 4096);
			const bool filled = write(output, buffer, 4096) == 4096;
			close(output); output = -1;
			struct stat info{};
			if (!filled || chmod(data, 06777) || !RunSetIdWrite(data, operation) || stat(data, &info) || (info.st_mode & 06000)) { cleared = false; break; }
		}
		if (!cleared) break;
		passed = true;
	} while (false);
	const int error = errno;
	if (input >= 0) close(input);
	if (output >= 0) close(output);
	unlink(image); unlink(data); rmdir(root);
	if (passed) outsfmt("%sset-ID test passed\n\r", dynamic ? "dynamic " : "");
	else outsfmt("%sset-ID test failed: %s (errno=%d)\n\r", dynamic ? "dynamic " : "", step, error);
	free(buffer); free(paths);
	return passed ? 0 : 1;
}

// mnt34 fat32

int main(int argc, char** argv)
{
	if (argc == 3 && !StrCompare(argv[1], "--fileapi")) return TestFileApi(argv[2]);
	if (argc == 3 && !StrCompare(argv[1], "--openat")) return TestOpenAt(argv[2]);
	if (argc == 2 && !StrCompare(argv[1], "--setid-probe")) return TestSetIdProbe();
	if ((argc == 3 || argc == 4) && !StrCompare(argv[1], "--setid")) return TestSetId(argv[2], argc == 4 ? argv[3] : nullptr);
	if ((argc == 3 || argc == 4) && !StrCompare(argv[1], "--setid-dynamic")) return TestSetId(argv[2], argc == 4 ? argv[3] : nullptr, true);
	if (argc == 3 && !StrCompare(argv[1], "--dir")) return TestDirectory(argv[2]);
	if (argc == 3 && !StrCompare(argv[1], "--metadata")) return TestMetadata(argv[2]);
	if (argc == 3 && !StrCompare(argv[1], "--stat")) return TestStatus(argv[2]);
	if (argc == 3 && !StrCompare(argv[1], "--hardlink")) return TestHardlink(argv[2]);
	if (argc == 3 && !StrCompare(argv[1], "--symlink")) return TestSymlink(argv[2]);
	if (argc == 3 && !StrCompare(argv[1], "--rename")) return TestRename(argv[2]);
	if (argc == 3 && !StrCompare(argv[1], "--ofd")) return TestOpenDescription(argv[2]);

	rostr filename = "/md0/owo.txt";

	int fd = sysopen(filename);
	if (fd < 0) {
		fd = sys_createfil(filename);
	}

	if (fd >= 0) {
		outsfmt("Open success! FD=%d\n\r", fd);
		const char* msg = "Hello from Mecocoa VFS!\n";
		write(fd, (void*)msg, 24);
		close(fd);

		fd = sysopen(filename);
		if (fd >= 0) {
			char buf[32] = {0};
			read(fd, buf, 24);
			outsfmt("Read result: %s\n\r", buf);
			close(fd);
		}
	} else {
		outsfmt("Open failed with code %d\n\r", fd);
	}

	sys_removefil(filename);


}

