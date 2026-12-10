// included only by syscall.hpp

struct file_proper_t {
	uint64 size = 0;					// File size in bytes
	stduint mode = 0;					// File mode (type and permissions)
	datime_t modified = {};			// Full calendar year in modified.year
	byte modified_valid = 0;
};

enum class file_property_query_t : stduint {
	ReadDescriptorLegacy, // Read file_proper_t from a descriptor.
	ReadDescriptor, // Read file_status_t from a descriptor.
	ReadDescriptorLinks, // Read file_status_links_t from a descriptor.
	ReadDescriptorFull, // Read file_status_full_t from a descriptor.

	ReadPath, // Read file_status_t through the final symbolic link.
	ReadPathNoFollow, // Read file_status_t without following the final symbolic link.
	ReadPathLinks, // Read file_status_links_t through the final symbolic link.
	ReadPathNoFollowLinks, // Read file_status_links_t without following the final symbolic link.
	ReadPathFull, // Read file_status_full_t through the final symbolic link.
	ReadPathNoFollowFull, // Read file_status_full_t without following the final symbolic link.
	ReadPathAt, // Read file_status_full_t relative to a directory descriptor.

	ReadLink, // Read the stored symbolic-link target.
	ReadDirectoryEntries, // Read directory_entry_full_t records.
	ControlDirectoryPosition, // Query or set the directory-stream position.

	SetModeDescriptor, // Set mode through a descriptor.
	SetModePath, // Set mode through a path.
	SetOwnerDescriptor, // Set ownership through a descriptor.
	SetOwnerPath, // Set ownership through a path.
};

struct file_status_at_request_t {
	int directory_fd;
	const char* path;
	int flags;
};

struct file_permission_request_t {
	stduint mode = 0;
	stdsint uid = -1;
	stdsint gid = -1;
};

// Extended PROP queries use this layout; legacy descriptor queries retain file_proper_t.
struct file_status_t {
	file_proper_t basic;
	uint32 uid = 0;
	uint32 gid = 0;
};

struct file_status_links_t {
	file_status_t status;
	uint32 nlink = 0;
	byte nlink_valid = 0;
};

enum class file_status_field_t : uint64 {
	Basic = 1, Identity = 2, LinkCount = 4, Device = 8,
	AccessTime = 16, ModifyTime = 32, ChangeTime = 64,
	BlockSize = 128, Blocks = 256,
};

struct file_timestamp_t {
	sint64 seconds = 0;
	uint32 nanoseconds = 0;
};

struct file_status_full_t {
	uint64 valid = 0;
	uint64 dev = 0;
	uint64 ino = 0;
	uint64 rdev = 0;
	uint64 size = 0;
	uint64 nlink = 0;
	uint64 blksize = 0;
	uint64 blocks = 0;
	uint32 mode = 0;
	uint32 uid = 0;
	uint32 gid = 0;
	file_timestamp_t atime;
	file_timestamp_t mtime;
	file_timestamp_t ctime;
	datime_t legacy_modified = {}; // Compatibility source until native UTC timestamps are supplied.
	byte legacy_modified_valid = 0;
};

enum
	#ifdef _INC_CPP
	class
	#endif
	file_move_operation_t
	#ifdef _INC_CPP
	: stduint
	#endif
{
	Rename = 0,
	CreateSymlink,
	CreateHardlink,
};

enum class SyscallExtendFile : stduint {
	OpenAt, // Open a path relative to a directory descriptor.
	CreateDirectoryAt, // Create a directory without allocating a descriptor.
	TruncatePath, // Resize a file selected by path.
	TruncateDescriptor, // Resize a file selected by a writable descriptor.
	CheckAccessAt, // Check access relative to a directory descriptor.
	RemoveAt, // Remove a file or an empty directory relative to a descriptor.
	RenameAt, // Rename between two directory descriptors.
};

struct file_open_at_request_t {
	const char* path;
	int flags;
	uint32 mode;
};

struct file_directory_at_request_t {
	const char* path;
	uint32 mode;
};

struct file_seek_request_t {
	sint64 offset;
	sint64 result;
};

struct file_truncate_request_t {
	const char* path;
	sint64 length;
};

struct file_access_at_request_t {
	const char* path;
	int mode;
	int flags;
};

struct file_remove_at_request_t {
	const char* path;
	int flags;
};

struct file_rename_at_request_t {
	const char* source;
	int destination_directory_fd;
	const char* destination;
};

struct file_readlink_request_t {
	char* buffer;
	stduint capacity;
};

struct directory_entry_full_t {
	uint64 ino = 0;
	uint64 next_cookie = 0; // Opaque position in this directory stream.
	byte type = 0; // DT_* values shared with dirent.h.
	char name[64] = {};
};

struct directory_read_request_t {
	directory_entry_full_t* entries;
	stduint capacity;
};

enum class directory_position_operation_t : stduint { Get, Set };

struct directory_position_request_t {
	directory_position_operation_t operation;
	uint64 cookie;
};
