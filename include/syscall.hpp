#ifndef SYSCALL_HPP_
#define SYSCALL_HPP_

#include <c/datime.h>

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

struct file_readlink_request_t {
	char* buffer;
	stduint capacity;
};

// Single-unit TIME reads; UTC seconds are truncated to the native signed width.
enum
	#ifdef _INC_CPP
	class
	#endif
	syscall_time_operation_t
	#ifdef _INC_CPP
	: stduint
	#endif
{
	GetSystemTime = 0x20, IsValid, GetUtcOffset
};

// DELF operation zero preserves the legacy bool ABI; status operations return zero or negative errno.
enum
	#ifdef _INC_CPP
	class
	#endif
	file_remove_operation_t
	#ifdef _INC_CPP
	: stduint
	#endif
{
	Unlink,
	RemoveDirectory,
	UnlinkStatus,
};

enum
	#ifdef _INC_CPP
	class
	#endif
	syscall_t
	#ifdef _INC_CPP
	: stduint
	#endif
{
	OUTC, // outstr (chr/str, len)->0  |.x86 x64 rv
	INNC, // innstr (blk,&kc,&prop)->ch| x86 x64 rv
	EXIT, // exit   (code)             | x86 x64 rv
	TIME, // uptime (0/1), local BCD (0x10/0x11), system clock (0x20..0x22)
	REST, // halt   (unit, time)       | x86 x64
	COMM, // syncom (mod, obj, &msg)   | x86 x64 rv
	// [Fileops]
	OPEN, // open   (path,flags,mode)>=0 | x86 x64 rv ARM
	CLOS, // close  (fd)->0            | x86 x64
	READ, // read   (fd, adr, len)->len| x86 x64
	WRIT, // write  (fd, adr, len)->len| x86 x64
	DELF, // remove (pathname,operation)->result | x86 x64
	MOVE, // rename/symlink (source,destination,operation)->status
	PROP, // properties (fd/path, &result, query)->status
	ENUM, // enumer (fd,&kde,cnt)->cnt | x86
	// [Process]
	WAIT, // wait   (pid, &status)->pid| x86 x64    | pid 0 for any
	FORK, // fork   ()->pid            | x86 x64
	TMSG, // trymsg ()->(msg_unsovled) | x86 x64 rv
	EXEC, // spawn  (path,argv,envp)->0| x86 x64
	EXET, // exec   (path,argv,envp)->0| x86 x64
	PFUN, // procfn () |(TODO) | priority ...
	// [Signals]
	SIGA, // sigaction (sig,&new,&old) | x86
	KILL, // kill      (pid, sig, tid) | x86
	SIGR, // sigreturn ()              | -
	// [Fileops Extend]
	SETD, // chdir  (path)->status     | x86
	GETD, // getcwd (buf, size)->len   | x86
	MMAP, // mmap   (size,fl,fd)->addr | x86
	UMAP, // munmap (addr,size) ->0    | x86
	SMAP, // setmap (addr,size,prot)->0| x86 x64 rv
	DUP2, // dup2   (oldfd, newfd)->newfd | x86
	PIPE, // pipe   (pipefd)->0           | x86
	SEEK, // lseek  (fd, offset, whence)->pos | x86

	// [Management]
	GETI, // get id (type) -> id
	SETI, // set id (type, id) -> status
	MANA, // manage (func, op1, op2)->?|(TODO)      | shutdown reboot...

	// [Threads]
	TNEW, // thread_create (entry, arg, stack_top)->tid  | x86 x64
	TEXI, // thread_exit   (exit_code)                   | x86 x64
	TJOI, // thread_join   (tid, &exit_code)->status     | x86 x64
	TGET, // thread_self   ()->tid                       | x86 x64
	TDET, // thread_detach (tid)->status                 | x86 x64
	TYLD, // thread_yield  ()->0                         | x86 x64
	FUTX, // futex         (addr, op, val)->status       | x86 x64

	// [Network]
	SOCK, // socket (domain, type, protocol)->fd        | x86 x64
	BIND, // bind   (fd, addr, len)->status             | x86 x64
	CONN, // conn   (fd, addr, len)->status             | x86 x64
	SEND, // send   (fd, payload, len)->len             | x86 x64
	RECV, // recv   (fd, payload, len)->len             | x86 x64
	ROUT, // route  (func, p1, p2)->status              | x86 x64
	FCTL, // fcntl  (fd, cmd, arg)->status             | x86 x64 rv
	SADR, // socket address (fd, query, func)->status   | x86 x64
	SOPT, // socket option (fd, query, func)->status    | x86 x64
	POLL, // poll   (fds, nfds, timeout)->ready count  | x86 x64
	LIST, // listen (fd, backlog)->status              | x86 x64
	ACPT, // accept (fd, address, address_length)->fd   | x86 x64
	SCLS, // socket close direction (fd, how)->status   | x86 x64
	IOCT, // ioctl  (fd, request, argument)->status     | x86 x64 rv

	// [Management Extend]
	USER, // account lookup or authenticated identity switch
	UMSK, // replace process creation mask and return its previous value
	STAT, // get current environment status

	FILE = 0xF0, // fextend(op,arg0,&arg)->status [Fileops Extend 2]

	DBUG = 0xFE, // sysinfo_classic to stdout(func)
	TEST = 0xFF, // getpid (T,E,S)->0 | x86

	// [Powercall] by Ring1
	POWERCALL_HELLO = 0x10000,// () -> 0
	POWERCALL_DEV_OPEN,// (node_id, class, flags) -> dev_handle
	POWERCALL_DEV_CLOSE,// (dev_handle, 0, 0) -> 0
	POWERCALL_DEV_PROPER,// (dev_handle, proper, args) -> status
	POWERCALL_DEV_READ,// (dev_handle, adr, len) -> len
	POWERCALL_DEV_WRITE,// (dev_handle, adr, len) -> len
	POWERCALL_DEV_CTRL,// (dev_handle, cmd, args) -> status
	POWERCALL_DEV_MMAP,// (dev_handle, args, 0) -> addr
	POWERCALL_DEV_UMAP,// (addr, size, flags) -> 0
	POWERCALL_DEV_IO_READ,// (dev_handle, args, 0) -> status
	POWERCALL_DEV_IO_WRITE,// (dev_handle, args, 0) -> 0
	POWERCALL_DEV_WAIT,// (dev_handle, timeout, flags) -> event
	POWERCALL_DEV_ACK,// (dev_handle, event, generation) -> 0
	POWERCALL_DEV_DMA_ALLOC,// (dev_handle, size, flags) -> dma_handle
	POWERCALL_DEV_DMA_FREE,// (dma_handle, 0, 0) -> 0
	POWERCALL_DEV_DMA_MAP,// (dma_handle, info, flags) -> 0
	POWERCALL_DEV_PUBLISH,// (dev_handle, cmd, args) -> status
	POWERCALL_DEV_TIMER,// (dev_handle, ticks, token) -> status
	POWERCALL_DEV_IO_READ_STREAM,// (dev_handle, args, 0) -> status
	POWERCALL_DEV_IO_WRITE_STREAM,// (dev_handle, args, 0) -> status
	POWERCALL__END__
};// . stand for well for multi-thread
// Locks usually end with `_lock;`

enum TestFeature {
	TestFeature_Audio,
	TestFeature_Network,
};// syscall('T', 'F', TestFeature) -> 1 for available

enum
	#ifdef _INC_CPP
	class
	#endif
	syscall_id_type_t
	#ifdef _INC_CPP
	: stduint
	#endif
{
	Core,
	Process,
	Thread,
	User,
	UserGroup,
	EffectiveUser,
	EffectiveUserGroup,
};

enum
	#ifdef _INC_CPP
	class
	#endif
	syscall_user_query_t
	#ifdef _INC_CPP
	: stduint
	#endif
{
	UserByName,
	UserByID,
	GroupByName,
	GroupByID,
	Login,
	GetGroups,
	SetGroups,
	AccountGroups,
	GroupByNameMembers,
	GroupByIDMembers,
};

// STAT
#ifdef _INC_CPP // only c++
enum class syscall_stat_query_t : stduint {
	Memory,
	Temperature,
};
struct syscall_stat_memory_t {
	stduint total;
	stduint used;
	stduint free;
};
struct syscall_stat_temperature_t {
	stdsint milli_celsius;
};
#endif

// AccountGroups counts native signed-word GIDs; size is capacity and count reports the required entries.
typedef struct syscall_group_list_t {
	stdsint* data;
	stduint size;
	uint32 base;
	stduint count;
} syscall_group_list_t;

// USER returns NUL-separated strings in caller storage; size becomes the required byte count.
typedef struct syscall_account_buffer_t {
	char* data;
	stduint size;
	uint32 uid;
	uint32 gid;
} syscall_account_buffer_t;

enum
	#ifdef _INC_CPP
	class
	#endif
	syscall_linux_t
	#ifdef _INC_CPP
	: stduint
	#endif
{
	_
};

#define IRQ_SYSCALL 0x81// leave 0x80 for unix-like syscall

#ifndef _ACCM
#if (_MCCA & 0xFF00) == 0x8600

_ESYM_C void Handint_SYSCALL_Entry();
_ESYM_C void Handint_INTCALL_Entry();
_ESYM_C stduint Handint_SYSCALL(CallgateFrame* frame);

#elif (_MCCA & 0xFF00) == 0x1000

struct NormalTaskContext;
void syscall(NormalTaskContext* cxt);


#endif
#else
#endif
struct file_proper_t {
	stduint size = 0;					// File size in bytes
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

struct syscall_mmap_request_t {
	stduint address = 0;
	stduint prot = 0;
	stduint flags = 0;
	stdsint fd = -1;
	stdsint offset = 0;
};

struct dirent_t {
	stduint is_dir = 0;					// Directory flag (0: file, 1: directory)
	char name[64] = {};					// File name
};

struct syscall_net_send_t {
	const void* payload = nullptr;
	stduint length = 0;
	const void* address = nullptr;
	stduint address_length = 0;
};

struct syscall_net_recv_t {
	void* payload = nullptr;
	stduint capacity = 0;
	void* address = nullptr;
	stduint* address_length = nullptr;
};

struct syscall_net_socket_address_t {
	void* address = nullptr;
	stduint* address_length = nullptr;
};

struct syscall_net_socket_option_t {
	stduint level = 0;
	stduint option_name = 0;
	void* option_value = nullptr;
	stduint option_length = 0;
	stduint* result_length = nullptr;
};

struct syscall_timeval_t {
	stduint tv_sec = 0;
	stduint tv_usec = 0;
};

struct syscall_pollfd_t {
	int fd = 0;
	sint16 events = 0;
	sint16 revents = 0;
};

enum class syscall_net_socket_address_func_t : stduint {
	Local = 0,
	Peer,
};

enum class syscall_net_socket_option_func_t : stduint {
	Set = 0,
	Get,
};

constexpr stduint syscall_net_io_flag_wait = 0x0001u;
constexpr stduint syscall_net_msg_flag_dontwait = 0x0040u;
constexpr stduint syscall_net_socket_level_socket = 1u;
constexpr stduint syscall_net_socket_level_tcp = 6u;
constexpr stduint syscall_net_socket_option_reuse_address = 2u;
constexpr stduint syscall_net_socket_option_type = 3u;
constexpr stduint syscall_net_socket_option_error = 4u;
constexpr stduint syscall_net_socket_option_receive_timeout = 5u;
constexpr stduint syscall_net_socket_option_send_timeout = 6u;
constexpr stduint syscall_net_socket_option_keepalive = 9u;
constexpr stduint syscall_net_tcp_option_keep_idle = 4u;
constexpr stduint syscall_net_tcp_option_keep_interval = 5u;
constexpr stduint syscall_net_tcp_option_keep_count = 6u;
constexpr stduint syscall_net_shutdown_read = 0u;
constexpr stduint syscall_net_shutdown_write = 1u;
constexpr stduint syscall_net_shutdown_both = 2u;
constexpr sint16 syscall_poll_in = 0x0001;
constexpr sint16 syscall_poll_out = 0x0004;
constexpr sint16 syscall_poll_error = 0x0008;
constexpr sint16 syscall_poll_hangup = 0x0010;
constexpr sint16 syscall_poll_invalid = 0x0020;

enum class syscall_net_route_func_t : stduint {
	IPv4Default = 0,
	IPv4InterfaceCount,
	IPv4Interface,
	IPv4ArpCacheCount,
	IPv4ArpCacheEntry,
	TCPListenerCount,
	TCPListenerEntry,
	TCPConnectionCount,
	TCPConnectionEntry,
	NetStats,
	DHCPRenew,
	DHCPRelease,
	UDPInboxCount,
	UDPInboxEntry,
	UDPPendingCount,
	UDPPendingEntry,
	DNSCacheCount,
	DNSCacheEntry,
	DNSCacheStore,
	DNSCacheClear,
	DNSSetServer,
	DNSGetServers,
	IPv4ApplyConfig,
	FaultGet,
	FaultSet,
	FaultReset,
};

constexpr uint16 syscall_net_route_flag_up = 0x0001u;
constexpr uint16 syscall_net_route_flag_gateway = 0x0002u;
constexpr uint16 syscall_net_config_flag_route_up = 0x0001u;
constexpr uint16 syscall_net_dns_cache_flag_negative = 0x0001u;
constexpr stduint syscall_net_dns_cache_address_capacity = 4u;
constexpr stduint syscall_net_dns_server_capacity = 4u;
constexpr uint16 syscall_net_config_source_static = 0u;
constexpr uint16 syscall_net_config_source_dhcp_offered = 1u;
constexpr uint16 syscall_net_config_source_dhcp_bound = 2u;
constexpr uint16 syscall_net_config_source_dhcp_nak = 3u;
constexpr uint16 syscall_net_config_source_dhcp_failed = 4u;
constexpr uint16 syscall_net_config_source_temporary = 5u;

constexpr uint16 syscall_net_dhcp_state_none = 0u;
constexpr uint16 syscall_net_dhcp_state_init = 1u;
constexpr uint16 syscall_net_dhcp_state_discovering = 2u;
constexpr uint16 syscall_net_dhcp_state_offered = 3u;
constexpr uint16 syscall_net_dhcp_state_requesting = 4u;
constexpr uint16 syscall_net_dhcp_state_bound = 5u;
constexpr uint16 syscall_net_dhcp_state_nak = 6u;

constexpr uint32 syscall_net_fault_rx = 0x0001u;
constexpr uint32 syscall_net_fault_tx = 0x0002u;

struct syscall_net_fault_t {
	uint32 flags = 0;
	uint32 ether_type = 0;
	uint32 ipv4_protocol = 0;
	uint32 source_port = 0;
	uint32 destination_port = 0;
	uint32 start_after = 0;
	uint32 drop_every = 0;
	uint32 duplicate_every = 0;
	uint32 reorder_every = 0;
	uint32 corrupt_every = 0;
	uint32 truncate_every = 0;
	uint32 truncate_length = 0;
	uint32 reorder_delay_ticks = 0;
	uint32 rx_seen = 0;
	uint32 tx_seen = 0;
	uint32 rx_dropped = 0;
	uint32 tx_dropped = 0;
	uint32 rx_duplicated = 0;
	uint32 tx_duplicated = 0;
	uint32 rx_reordered = 0;
	uint32 tx_reordered = 0;
	uint32 rx_corrupted = 0;
	uint32 tx_corrupted = 0;
	uint32 rx_truncated = 0;
	uint32 tx_truncated = 0;
	uint32 rx_held = 0;
	uint32 tx_held = 0;
};

struct syscall_net_route_ipv4_t {
	uint8 destination[4] = {};
	uint8 netmask[4] = {};
	uint8 gateway[4] = {};
	uint16 flags = 0;
	uint16 link_index = 0;
};

struct syscall_net_interface_ipv4_t {
	uint8 address[4] = {};
	uint8 netmask[4] = {};
	uint8 hardware[6] = {};
	uint16 flags = 0;
	uint16 mtu = 0;
	uint16 link_index = 0;
	uint16 link_state = 0;
	uint16 config_source = 0;
	char name[32] = {};
	uint8 gateway[4] = {};
	uint8 dhcp_server[4] = {};
	uint8 dns[4] = {};
	uint32 dhcp_lease_time = 0;
	uint32 dhcp_bound_age = 0;
	uint32 dhcp_t1_time = 0;
	uint32 dhcp_t2_time = 0;
	uint32 dhcp_renew_in = 0;
	uint32 dhcp_xid = 0;
	uint16 dhcp_state = 0;
	uint16 dhcp_retry_count = 0;
	uint16 dns_source = 0;
	uint16 route_source = 0;
};

struct syscall_net_config_ipv4_t {
	uint8 address[4] = {};
	uint8 netmask[4] = {};
	uint8 gateway[4] = {};
	uint8 dns[4] = {};
	uint8 dns_servers[syscall_net_dns_server_capacity][4] = {};
	uint16 interface_index = 0;
	uint16 flags = 0;
	uint16 source = syscall_net_config_source_temporary;
	uint16 dns_source = syscall_net_config_source_temporary;
	uint16 route_source = syscall_net_config_source_temporary;
	uint16 dns_count = 0;
	uint32 lease_seconds = 0;
};

struct syscall_net_arp_ipv4_t {
	uint8 address[4] = {};
	uint8 hardware[6] = {};
	uint16 flags = 0;
	uint16 entry_index = 0;
};

struct syscall_net_tcp_listener_t {
	uint8 local_address[4] = {};
	uint16 port = 0;
	uint16 flags = 0;
	uint16 backlog = 0;
	uint16 pending = 0;
	uint16 entry_index = 0;
};

struct syscall_net_tcp_connection_t {
	uint8 local_address[4] = {};
	uint8 remote_address[4] = {};
	uint16 local_port = 0;
	uint16 remote_port = 0;
	uint16 state = 0;
	uint16 flags = 0;
	uint16 error = 0;
	uint16 close_phase = 0;
	uint16 close_reason = 0;
	uint16 entry_index = 0;
	uint16 rx_bytes = 0;
	uint16 tx_pending = 0;
	uint16 tx_retry_count = 0;
	uint16 local_mss = 0;
	uint16 peer_mss = 0;
	uint16 send_mss = 0;
	uint16 rx_window = 0;
	uint16 peer_window = 0;
	uint16 rx_duplicate = 0;
	uint16 rx_out_of_order = 0;
	uint16 rx_window_full = 0;
	uint16 tx_retransmit = 0;
	uint16 time_wait_age = 0;
	uint16 time_wait_remaining = 0;
	uint16 rx_idle_ticks = 0;
	uint16 tx_idle_ticks = 0;
	uint16 fin_age_ticks = 0;
	uint16 fin_retry_count = 0;
	uint16 keepalive_probe_count = 0;
	uint32 keepalive_idle_ticks = 0;
	uint32 keepalive_interval_ticks = 0;
	uint32 keepalive_probe_limit = 0;
	uint16 close_age_ticks = 0;
	uint16 close_remaining_ticks = 0;
};

struct syscall_net_udp_inbox_t {
	uint8 local_address[4] = {};
	uint16 port = 0;
	uint16 flags = 0;
	uint16 entry_index = 0;
	uint16 queued = 0;
	uint16 drops = 0;
	uint16 waiters = 0;
	uint16 queue_capacity = 0;
	uint16 waiter_capacity = 0;
	uint16 payload_capacity = 0;
	stduint inbox_id = 0;
};

struct syscall_net_pending_udp_t {
	uint8 source_address[4] = {};
	uint8 target_address[4] = {};
	uint8 next_hop[4] = {};
	uint16 source_port = 0;
	uint16 destination_port = 0;
	uint16 entry_index = 0;
	uint16 payload_length = 0;
	uint16 arp_requests = 0;
	uint16 age_ticks = 0;
};

struct syscall_net_dns_cache_t {
	uint8 address[4] = {};
	uint16 flags = 0;
	uint16 entry_index = 0;
	uint32 ttl = 0;
	uint32 age = 0;
	uint32 answer_count = 0;
	char host[64] = {};
	char status[24] = {};
	char cname_target[64] = {};
	uint16 address_count = 0;
	uint16 reserved = 0;
	uint8 addresses[syscall_net_dns_cache_address_capacity][4] = {};
};

struct syscall_net_dns_server_t {
	uint8 address[4] = {};
	uint16 count = 0;
	uint16 reserved = 0;
	uint8 addresses[syscall_net_dns_server_capacity][4] = {};
};

struct syscall_net_stats_t {
	uint32 rx_frames = 0;
	uint32 tx_frames = 0;
	uint32 rx_arp = 0;
	uint32 tx_arp = 0;
	uint32 rx_ipv4 = 0;
	uint32 rx_icmp = 0;
	uint32 tx_icmp = 0;
	uint32 rx_udp = 0;
	uint32 tx_udp = 0;
	uint32 rx_tcp = 0;
	uint32 tx_tcp = 0;
	uint32 rx_malformed = 0;
	uint32 rx_checksum_error = 0;
	uint32 udp_no_port = 0;
	uint32 udp_drop = 0;
	uint32 icmp_unreachable_tx = 0;
	uint32 icmp_unreachable_rx = 0;
	uint32 tcp_rst_tx = 0;
	uint32 tcp_rst_rx = 0;
	uint32 tcp_retransmit = 0;
	uint32 tcp_connect_timeout = 0;
	uint32 tcp_timewait_expire = 0;
	uint32 dhcp_discover_tx = 0;
	uint32 dhcp_request_tx = 0;
	uint32 dhcp_offer_rx = 0;
	uint32 dhcp_ack_rx = 0;
	uint32 dhcp_nak_rx = 0;
	uint32 tcp_accept = 0;
	uint32 tcp_connect_failed = 0;
	uint32 tcp_connect_refused = 0;
	uint32 tcp_connect_host_unreach = 0;
	uint32 tcp_connect_net_unreach = 0;
	uint32 tcp_connect_no_buffer = 0;
	uint32 tcp_connect_addr_in_use = 0;
	uint32 tcp_listener_close = 0;
	uint32 socket_error_icmp = 0;
	uint32 socket_error_rst = 0;
	uint32 socket_error_timeout = 0;
	uint32 socket_error_shutdown = 0;
	uint8 tcp_connect_last_local_address[4] = {};
	uint8 tcp_connect_last_remote_address[4] = {};
	uint16 tcp_connect_last_local_port = 0;
	uint16 tcp_connect_last_remote_port = 0;
	uint16 tcp_connect_last_error = 0;
	uint16 tcp_connect_last_age = 0;
};

_ESYM_C stduint syscall(syscall_t callid, stduint p1 = 0, stduint p2 = 0, stduint p3 = 0);// MCCA 4 PARA SYSC

struct Syscall {
	static void Initialize();
};

constexpr stduint syscall_exec_spawn_request_tag = 1;

#endif
