// ASCII g++ TAB4 LF
// AllAuthor: @ArinaMgk
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"

#include <cpp/string>
#include <cpp/System/Filesys.hpp>
#include <cpp/System/Network/Layer/Transport.hpp>
#include <c/bitmap.h>
#include <c/msgface.h>
using namespace uni;
#include "../include/filesys.hpp"
#include "../include/fileman.hpp" // for DEV_TTY etc
#include "../include/console.hpp" // for VTTY_OUTQ, SysMessage, vtty_type_t

// VFS and DevFs Implementation

#if !CONFIG_ENABLE_MMU
#define MemCopyP(a,b,c,d,e) MemCopyN(a,c,e)
#endif

static int ResolvePath(const char* pathname, uni::vfs_dentry* base, const ProcessCredentials* credentials,
	uni::vfs_dentry*& result, bool follow_final = true, uni::vfs_dentry** missing_parent = nullptr, char* missing_name = nullptr);

static uni::vfs_dentry* _Index_unlocked(const char* pathname, uni::vfs_dentry* base);

file_system_type* registered_filesystems = nullptr;


namespace uni {
	Mutex file_write_request_lock;
	struct OptionalWriteRequestLock {
		bool locked;
		explicit OptionalWriteRequestLock(bool needed) : locked(needed) { if (locked) file_write_request_lock.Acquire(); }
		~OptionalWriteRequestLock() { if (locked) file_write_request_lock.Release(); }
	};
	String Filesys::system_virtual_root_path = (const char *)NULL;
	String Filesys::system_runtime_root_path = (const char *)NULL;
	#if CONFIG_ENABLE_MMU
	bool ExecutableFilePinned(vfs_inode* inode); // Caller holds vfs_lock.
	int ReadCachedRegularFile(vfs_file* file, void* buffer, stduint count);
	void InvalidateFileCacheVersions(uint64 identity, uint64 current_version);
	void ForgetFileCacheInode(uint64 identity);
	extern Mutex shared_file_copy_lock;
	bool PrepareSharedFileWrite(vfs_inode* inode, uint64 position, stduint length);
	void UpdateSharedFilePages(vfs_inode* inode, uint64 position,
		const byte* data, stduint length);
	bool PrepareSharedFileTruncate(vfs_inode* inode);
	void CompleteSharedFileTruncate(vfs_inode* inode, uint64 old_size,
		uint64 new_size);
	#endif

	// Take the shared-page copy lock before vfs_lock only when the operation
	// can change a regular file. The two locks have a fixed acquisition order.
	struct OptionalSharedFileCopyLock {
		#if CONFIG_ENABLE_MMU
		bool locked;
		explicit OptionalSharedFileCopyLock(bool needed) : locked(needed) {
			if (locked) shared_file_copy_lock.Acquire();
		}
		~OptionalSharedFileCopyLock() {
			if (locked) shared_file_copy_lock.Release();
		}
		#else
		explicit OptionalSharedFileCopyLock(bool) {}
		#endif
	};

	static void ReleaseMountResources(FilesysTrait* filesystem,
		VFSMountOwnership ownership) {
		if (ownership == VFSMountOwnership::Borrowed) return;
		StorageTrait* storage = filesystem ? filesystem->storage : nullptr;
		if (ownership == VFSMountOwnership::Filesystem ||
			ownership == VFSMountOwnership::FilesystemAndStorage) delete filesystem;
		if (ownership == VFSMountOwnership::FilesystemAndStorage) delete storage;
	}

	VFSMountState::VFSMountState(FilesysTrait* filesystem,
		VFSMountOwnership ownership)
		: filesystem(filesystem), storage(ownership != VFSMountOwnership::Borrowed &&
			filesystem ? filesystem->storage : nullptr),
		ownership(ownership) {}

	VFSMountState::~VFSMountState() {
		ReleaseMountResources(filesystem, ownership);
		filesystem = nullptr;
		storage = nullptr;
	}

	struct VFSReclaimRecord {
		SharedPtr<VFSMountState> mount;
		SharedPtr<byte> owner;
		void* handler = nullptr;
		VFSReclaimRecord* next = nullptr;
	};
	static VFSReclaimRecord* pending_reclaims = nullptr;

	vfs_inode::~vfs_inode() {
		#if CONFIG_ENABLE_MMU
		KASSERT(!file_mappings || !file_mappings->Count());
		if (identity && (i_mode & I_TYPE_MASK) == I_REGULAR) ForgetFileCacheInode(identity);
		#endif
		if (is_unlinked && reclaim_record && mount_state && mount_state->filesystem) {
			auto* fs = mount_state->filesystem;
			if (fs->getFaultState() != FilesysFaultState::Healthy || !fs->reclaim(internal_handler)) {
				reclaim_record->mount = mount_state;
				reclaim_record->owner = handle_owner;
				reclaim_record->handler = internal_handler;
				reclaim_record->next = pending_reclaims;
				pending_reclaims = reclaim_record;
				reclaim_record = nullptr;
			}
		}
		delete reclaim_record;
	}


	static SharedPtr<VFSMountState> MakeMountState(FilesysTrait* filesystem,
		VFSMountOwnership ownership) {
		auto* state = new VFSMountState(filesystem, ownership);
		if (!state) {
			ReleaseMountResources(filesystem, ownership);
			return {};
		}
		SystemTimeInfo info{};
		Systime::GetSystemTimeInfo(info);
		state->utc_offset_minutes = info.config.utc_offset_minutes;
		return SharedPtr<VFSMountState>(state);
	}

	static vfs_super_block* super_blocks = nullptr;
	static vfs_dentry* vfs_root = nullptr; // Global root directory
	Mutex vfs_lock;

	void Filesys::RetryReclaims() {
		MutexLocal guard(&vfs_lock);
		auto** link = &pending_reclaims;
		while (*link) {
			auto* record = *link;
			auto* fs = record->mount->filesystem;
			if (fs && fs->getFaultState() == FilesysFaultState::Healthy && fs->reclaim(record->handler)) {
				*link = record->next;
				delete record;
				return;
			}
			link = &record->next;
		}
	}

	// The 256 weak-registry buckets use linked collision chains and do not limit the number of live namespace-backed inodes.
	struct VFSInodeIdentityEntry {
		uint64 identity = 0;
		WeakPtr<vfs_inode> inode;
		VFSInodeIdentityEntry* next = nullptr;
	};
	static constexpr stduint VFSInodeIdentityBucketCount = 256;
	static uint64 next_inode_identity = 1;
	static uint64 next_filesystem_identity = 1;
	static uint64 next_device_identity = 1;
	static VFSInodeIdentityEntry* inode_identities[VFSInodeIdentityBucketCount] = {};
	static constexpr uint16 SocketHandleFlagLocalAddressAuto = 0x0001u;
	static constexpr uint16 SocketHandleFlagReuseAddress = 0x0002u;
	static constexpr uint16 SocketHandleFlagReadShutdown = 0x0004u;
	static constexpr uint16 SocketHandleFlagWriteShutdown = 0x0008u;
	static constexpr uint16 SocketHandleFlagTcpErrorConsumed = 0x0010u;
	static constexpr uint16 SocketHandleFlagKeepAlive = 0x0020u;
	static constexpr uint16 SocketHandleFlagPeerEof = 0x0040u;

	static int UDPTransportError(stdsint result) {
		switch (Network::TransportError(result)) {
		case Network::TransportError::WouldBlock: return EAGAIN;
		case Network::TransportError::BufferTooSmall: return EMSGSIZE;
		case Network::TransportError::QueueFull: return ENOBUFS;
		case Network::TransportError::InvalidArgument: return EINVAL;
		case Network::TransportError::NotReady: return ENOTCONN;
		default: return EIO;
		}
	}

	static void SetSocketError(SocketHandle* socket, int error) {
		if (!socket) return;
		socket->last_error = error;
		if (error) socket->flags &= ~SocketHandleFlagTcpErrorConsumed;
	}

	static void ResetSocketError(SocketHandle* socket) {
		if (!socket) return;
		socket->last_error = 0;
		socket->flags &= ~SocketHandleFlagTcpErrorConsumed;
	}

	static void RecordSocketTimeoutError() {
		#if (_MCCA & 0xFF00) == 0x8600
		Devsman::RecordSocketError(Devsman::NetSocketErrorSource::Timeout);
		#endif
	}

	static void RecordSocketShutdownError() {
		#if (_MCCA & 0xFF00) == 0x8600
		Devsman::RecordSocketError(Devsman::NetSocketErrorSource::Shutdown);
		#endif
	}

	static bool ApplyTcpKeepAlive(SocketHandle* socket) {
		if (!socket) return false;
		if (!socket->is_bound || (!socket->is_connected && !socket->is_connecting)) return true;
		if (socket->type != Network::SocketType::Stream ||
			socket->protocol != Network::SocketProtocol::TCP) return false;
		#if (_MCCA & 0xFF00) != 0x8600
		return false;
		#else
		Network::TCPConnectionContext context{
			{ socket->local_ipv4.address, socket->local_ipv4.port },
			{ socket->remote_ipv4.address, socket->remote_ipv4.port },
		};
		return Devsman::ConfigureTcpKeepAlive(context,
			(socket->flags & SocketHandleFlagKeepAlive) != 0,
			socket->keepalive_idle_seconds * CONFIG_SysTickFreq,
			socket->keepalive_interval_seconds * CONFIG_SysTickFreq,
			socket->keepalive_probe_limit);
		#endif
	}

	static bool IsLocalBindIPv4AddressAllowed(const Network::IPv4Address& address) {
		if (address.isZero()) return true;
		#if (_MCCA & 0xFF00) != 0x8600
		return false;
		#else
		syscall_net_route_ipv4_t route{};
		syscall_net_interface_ipv4_t iface{};
		if (!Devsman::GetDefaultIPv4Route(&route, sizeof(route))) return false;
		if (!Devsman::GetIPv4Interface(route.link_index, &iface, sizeof(iface))) return false;
		for0(i, Network::IPv4AddressLength) {
			if (address.octet[i] != iface.address[i]) return false;
		}
		return true;
		#endif
	}

	static stduint count_mounts_for_source_node_unlocked(DeviceNode* source_device_node) {
		if (!source_device_node) return 0;
		stduint count = 0;
		for (auto* sb = super_blocks; sb; sb = sb->next) {
			if (sb->source_device_node == source_device_node) {
				++count;
			}
		}
		return count;
	}

	static String get_first_mount_path_for_source_node_unlocked(DeviceNode* source_device_node) {
		String res;
		if (!source_device_node) return res;
		for (auto* sb = super_blocks; sb; sb = sb->next) {
			if (sb->source_device_node != source_device_node) continue;
			if (!sb->s_root || !sb->s_root->d_mounted_on) continue;
			return Filesys::getAbsolutePath(sb->s_root->d_mounted_on);
		}
		return res;
	}

	vfs_dentry* Filesys::getRoot() { return vfs_root; }

	DeviceNode* Filesys::GetMountSourceNode(vfs_dentry* dentry) {
		MutexLocal guard(&vfs_lock);
		if (!dentry) return nullptr;
		if (dentry->d_mounts && dentry->d_mounts->d_inode && dentry->d_mounts->d_inode->i_sb) {
			return dentry->d_mounts->d_inode->i_sb->source_device_node;
		}
		if (dentry->d_inode && dentry->d_inode->i_sb) {
			return dentry->d_inode->i_sb->source_device_node;
		}
		return nullptr;
	}

	DeviceNode* Filesys::GetMountSourceNode(const char* pathname, vfs_dentry* base) {
		MutexLocal guard(&vfs_lock);
		vfs_dentry* dentry = _Index_unlocked(pathname, base);
		if (!dentry) return nullptr;
		if (dentry->d_mounts && dentry->d_mounts->d_inode && dentry->d_mounts->d_inode->i_sb) {
			return dentry->d_mounts->d_inode->i_sb->source_device_node;
		}
		if (dentry->d_inode && dentry->d_inode->i_sb) {
			return dentry->d_inode->i_sb->source_device_node;
		}
		return nullptr;
	}

	stduint Filesys::CountMountsForSourceNode(DeviceNode* source_device_node) {
		MutexLocal guard(&vfs_lock);
		return count_mounts_for_source_node_unlocked(source_device_node);
	}

	String Filesys::GetFirstMountPathForSourceNode(DeviceNode* source_device_node) {
		MutexLocal guard(&vfs_lock);
		return get_first_mount_path_for_source_node_unlocked(source_device_node);
	}

	// Allocators
	static vfs_dentry* alloc_dentry(vfs_dentry* parent, const char* name) {
		vfs_dentry* dentry = new vfs_dentry();
		if (!dentry) return nullptr;
		if (name) {
			StrCopy(dentry->d_name, name);
		}
		dentry->d_parent = parent;

		// add to parent's child list
		if (parent) {
			if (!parent->d_first_child) {
				parent->d_first_child = dentry;
			}
			else {
				vfs_dentry* p = parent->d_first_child;
				KASSERT(p != nullptr);
				while (p->d_next_sibling) p = p->d_next_sibling;
				p->d_next_sibling = dentry;
			}
		}
		return dentry;
	}

	// Initialization is single-threaded; later callers hold vfs_lock.
	static SharedPtr<vfs_inode> alloc_inode(vfs_super_block* sb) {
		auto inode = make_shared<vfs_inode>();
		KASSERT(inode);
		KASSERT(next_inode_identity != 0);
		inode->identity = next_inode_identity++;
		inode->i_no = inode->identity;
		inode->content_version = 1;
		inode->i_sb = sb;
		if (sb) {
			if (sb->mount_state && !sb->mount_state->filesystem_id) {
				KASSERT(next_filesystem_identity != 0);
				sb->mount_state->filesystem_id = next_filesystem_identity++;
			}
			inode->mount_state = sb->mount_state;
			inode->i_uid = sb->permissions.uid;
			inode->i_gid = sb->permissions.gid;
		}

		// Namespace-backed inodes use WeakPtr lookup without extending their lifetime; pipes and sockets are not registered.
		if (sb) {
			const stduint bucket = stduint((inode->identity ^
				(inode->identity >> 32)) & (VFSInodeIdentityBucketCount - 1));
			VFSInodeIdentityEntry** link = &inode_identities[bucket];
			while (*link) {
				if (!(*link)->inode.expired()) {
					link = &(*link)->next;
					continue;
				}
				auto* stale = *link;
				*link = stale->next;
				delete stale;
			}
			auto* identity_entry = new VFSInodeIdentityEntry();
			KASSERT(identity_entry);
			identity_entry->identity = inode->identity;
			identity_entry->inode = WeakPtr<vfs_inode>(inode);
			identity_entry->next = inode_identities[bucket];
			inode_identities[bucket] = identity_entry;
		}
		return inode;
	}

	// Apply mount defaults to files and directories. Device nodes have their own policy.
	static stduint InodeMode(const vfs_super_block& sb, stduint type, void* handle = nullptr) {
		if (type == I_DIRECTORY) return type | (sb.permissions.directory_mode & 0777);
		if (type == I_BLOCK_SPECIAL || type == I_CHAR_SPECIAL)
			return type | (sb.fs == &global_devfs && handle == (void*)~_IMM0 ? 0666 : 0600);
		return type | (sb.permissions.file_mode & 0777);
	}

	static constexpr stduint AccessSearch = 1;
	static constexpr stduint AccessExecute = 1;
	static constexpr stduint AccessWrite = 2;
	static constexpr stduint AccessRead = 4;

	// Require every requested bit from the first matching class (owner, group, or other).
	static bool MayAccess(const vfs_inode& inode, const ProcessCredentials* credentials,
		stduint access) {
		// UID 0 and trusted kernel callers bypass mode bits. Callers enforce read-only mounts separately.
		if (!credentials || credentials->efct.uid == 0) return true;
		const unsigned shift = credentials->efct.uid == inode.i_uid ? 6 :
			Userman::HasGroup(*credentials, inode.i_gid) ? 3 : 0;
		return ((inode.i_mode >> shift) & access) == access;
	}

	// POSIX unlink/rename: with vfs_lock held, sticky removal requires root or ownership of the directory or entry.
	static bool MayRemoveStickyEntry(const vfs_inode& parent, const vfs_inode& entry, const ProcessCredentials* credentials) {
		if (!credentials || credentials->efct.uid == 0 || !(parent.i_mode & 01000)) return true;
		return credentials->efct.uid == parent.i_uid || credentials->efct.uid == entry.i_uid;
	}

	// Caller holds vfs_lock.
	static void AdvanceContentVersion(vfs_inode* inode) {
		KASSERT(inode);
		// Never wrap because future page-cache keys contain both identity and content_version.
		KASSERT(inode->content_version != ~(uint64)0);
		inode->content_version++;
		#if CONFIG_ENABLE_MMU
		InvalidateFileCacheVersions(inode->identity, inode->content_version);
		#endif
	}

	static FilesysTrait* GetInodeFilesystem(vfs_inode* inode) {
		if (!inode) return nullptr;
		if (inode->mount_state) return inode->mount_state->filesystem;
		return inode->i_sb ? inode->i_sb->fs : nullptr;
	}

	// Metadata overlays survive unlink and never invalidate cached file contents.
	static int RefreshInodeMetadataUnlocked(vfs_inode* inode, uint32 selected = ~uint32(0)) {
		auto* fs = GetInodeFilesystem(inode);
		if (!fs || !inode->internal_handler) return 0;
		if (!inode->metadata_offset_valid) {
			SystemTimeInfo info{};
			Systime::GetSystemTimeInfo(info);
			inode->metadata_utc_offset = inode->mount_state ? inode->mount_state->utc_offset_minutes : info.config.utc_offset_minutes;
			inode->metadata_offset_valid = true;
		}
		FilesysMetadataRequest request;
		request.utc_offset_minutes = inode->metadata_utc_offset;
		request.fields = selected;
		if (!fs->proper(inode->internal_handler, stduint(FilesysCmd::FS_CMD_GET_METADATA), &request)) return 0;
		if (request.status == FilesysMetadataStatus::Unsupported) return 0;
		if (request.status != FilesysMetadataStatus::Success) return request.status == FilesysMetadataStatus::Overflow ? -EOVERFLOW : -EIO;
		auto& cached = inode->metadata;
		const auto& native = request.metadata;
		const uint32 fields = native.valid & selected & ~inode->metadata_overlay;
		if (fields & FILESYS_METADATA_ACCESSED) cached.accessed = native.accessed;
		if (fields & FILESYS_METADATA_MODIFIED) cached.modified = native.modified;
		if (fields & FILESYS_METADATA_CHANGED) cached.changed = native.changed;
		if (fields & FILESYS_METADATA_BLOCK_SIZE) cached.io_block_size = native.io_block_size;
		if (fields & FILESYS_METADATA_ALLOCATION) cached.allocated_bytes = native.allocated_bytes;
		cached.valid |= fields;
		return 0;
	}

	void CommitInodeTimesUnlocked(vfs_inode* inode) {
		if (!inode || !inode->metadata_overlay || (inode->mount_state && inode->mount_state->read_only)) return;
		auto* fs = GetInodeFilesystem(inode);
		if (!fs || !inode->internal_handler) return;
		FilesysMetadataRequest request;
		request.utc_offset_minutes = inode->metadata_utc_offset;
		request.fields = inode->metadata_overlay;
		request.metadata = inode->metadata;
		if (fs->proper(inode->internal_handler, stduint(FilesysCmd::FS_CMD_SET_TIMES), &request) &&
			request.status == FilesysMetadataStatus::Success) {
			inode->metadata_overlay &= ~request.applied;
			RefreshInodeMetadataUnlocked(inode, request.applied);
		}
	}

	void UpdateInodeTimesUnlocked(vfs_inode* inode, uint32 fields, bool persist) {
		if (!inode || (inode->mount_state && inode->mount_state->read_only)) return;
		const stduint type = inode->i_mode & I_TYPE_MASK;
		if (type != I_REGULAR && type != I_DIRECTORY && type != I_LNK) return;
		if (!inode->metadata_offset_valid) RefreshInodeMetadataUnlocked(inode);
		timeval_t now{};
		if (!Systime::GetSystemTime(now)) return;
		FilesysTimestamp stamp;
		stamp.seconds = now.sec;
		stamp.nanoseconds = uint32(now.mic) * 1000;
		if (fields & FILESYS_METADATA_MODIFIED) inode->metadata.valid &= ~FILESYS_METADATA_ALLOCATION;
		if (fields & FILESYS_METADATA_ACCESSED) inode->metadata.accessed = stamp;
		if (fields & FILESYS_METADATA_MODIFIED) inode->metadata.modified = stamp;
		if (fields & FILESYS_METADATA_CHANGED) inode->metadata.changed = stamp;
		inode->metadata.valid |= fields;
		inode->metadata_overlay |= fields;
		if (persist) CommitInodeTimesUnlocked(inode);
	}

	// Caller holds vfs_lock.
	static int TruncateInode(vfs_inode* inode, uint64 size, const ProcessCredentials* credentials = nullptr) {
		if (!inode) return -EBADF;
		if ((inode->i_mode & I_TYPE_MASK) == I_DIRECTORY) return -EISDIR;
		if ((inode->i_mode & I_TYPE_MASK) != I_REGULAR) return -EINVAL;
		if (inode->mount_state && inode->mount_state->read_only) return -EROFS;
		#if CONFIG_ENABLE_MMU
		if (ExecutableFilePinned(inode)) return -ETXTBSY;
		#endif
		auto* fs = GetInodeFilesystem(inode);
		if (!fs || fs->getFaultState() != FilesysFaultState::Healthy) return -EIO;
		FilesysPermissionResult native;
		if (!fs->permit(inode->internal_handler, native)) {
			if (native.status != FilesysPermissionStatus::Unsupported) return -EIO;
		}
		else if (native.fields.mode && native.mode_mask != 07777 &&
			(native.mode_mask & 0222) == 0222 && !(native.mode & 0222)) return -EACCES;
		#if CONFIG_ENABLE_MMU
		VFSFileTruncatePlan truncate_plan;
		const int prepared = PrepareFileTruncate(inode, size, truncate_plan);
		if (prepared < 0) return prepared;
		const uint64 old_size = inode->i_size;
		#endif
		const stduint old_mode = inode->i_mode;
		const bool clear = credentials && credentials->efct.uid && (old_mode & 06000);
		FilesysPermissionResult update;
		if (clear) {
			update.fields.mode = true;
			update.mode_mask = 06000;
			if (!fs->permit(inode->internal_handler, update, true)) return -(fs->error == FilesysError::Success ? EOPNOTSUPP : Filesys::GetErrorNumber(fs->error));
		}
		if (!fs->truncate(inode->internal_handler, size)) {
			const int error = fs->error == FilesysError::Overflow ? EFBIG :
				fs->error == FilesysError::Success ? EIO : Filesys::GetErrorNumber(fs->error);
			if (clear) {
				update = {};
				update.fields.mode = true;
				update.mode_mask = 06000;
				update.mode = old_mode & 06000;
				if (!fs->permit(inode->internal_handler, update, true)) return -EIO;
			}
			return -error;
		}
		if (clear) inode->i_mode &= ~stduint(06000);
		inode->i_size = size;
		UpdateInodeTimesUnlocked(inode, FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED);
		#if CONFIG_ENABLE_MMU
		CompleteSharedFileTruncate(inode, old_size, size);
		CompleteFileTruncate(inode, truncate_plan);
		#endif
		AdvanceContentVersion(inode);
		return 0;
	}


	// RootFs handles own data independently of directory entries, preserving open files across unlink.
	struct RootFsNode {
		uint32 uid = 0;
		uint32 gid = 0;
		stduint mode = 0;
		vfs_dentry* entry = nullptr; // Directories only
		byte* data = nullptr;
		uint64 size = 0;
		stduint capacity = 0;
		FilesysMetadata metadata;
		RootFsNode() {
			timeval_t now{};
			if (Systime::GetSystemTime(now)) {
				metadata.accessed.seconds = now.sec;
				metadata.accessed.nanoseconds = uint32(now.mic) * 1000;
				metadata.modified = metadata.changed = metadata.accessed;
				metadata.valid = FILESYS_METADATA_ACCESSED | FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED;
			}
		}
		~RootFsNode() { delete[] data; }
	};

	// Caller holds vfs_lock; zero new storage so holes and truncate expansion never expose old data.
	static bool ReserveRootFs(RootFsNode& node, uint64 size) {
		if (uint64(stduint(size)) != size) return false;
		if (size <= node.capacity) return true;
		stduint capacity = node.capacity ? node.capacity : 64;
		while (capacity < size) {
			if (capacity > ~stduint(0) / 2) { capacity = size; break; }
			capacity *= 2;
		}
		auto* data = new byte[capacity];
		if (!data) return false;
		MemSet(data, 0, capacity);
		if (node.size) MemCopyN(data, node.data, node.size);
		delete[] node.data;
		node.data = data;
		node.capacity = capacity;
		return true;
	}

	// Bind synthetic directory metadata to an inode-owned handle before publishing the inode.
	static bool InitializeRootFsInode(vfs_inode& inode, vfs_dentry* entry) {
		auto node = make_shared<RootFsNode>();
		if (!node) return false;
		node->uid = inode.i_uid;
		node->gid = inode.i_gid;
		node->mode = inode.i_mode;
		node->entry = entry;
		inode.i_nlink = 2;
		inode.i_nlink_valid = true;
		inode.handle_owner = SharedPtr<byte>(node, reinterpret_cast<byte*>(node.get()));
		inode.internal_handler = node.get();
		return true;
	}

	// A Pseudo Memory Filesystem to serve as Rootfs
	class RootFs : public FilesysTrait {
	public:
		// RootFs owns its in-memory inode metadata; callers hold vfs_lock before reading or updating it.
		virtual bool permit(void* handler, FilesysPermissionResult& result, bool set_or_get = false) override {
			if (!set_or_get) result = {};
			auto* node = static_cast<RootFsNode*>(handler);
			result.status = FilesysPermissionStatus::InvalidArgument;
			if (!node) return false;
			auto& inode = *node;
			if (set_or_get) {
				if ((!result.fields.uid && !result.fields.gid && !result.fields.mode) ||
					(result.fields.mode && ((result.mode | result.mode_mask) & ~stduint(07777)))) return false;
				if (result.fields.uid) inode.uid = result.uid;
				if (result.fields.gid) inode.gid = result.gid;
				if (result.fields.mode) inode.mode = (inode.mode & ~result.mode_mask) | (result.mode & result.mode_mask);
			}
			result.uid = inode.uid;
			result.gid = inode.gid;
			result.mode = inode.mode & 07777;
			result.mode_mask = 07777;
			result.fields.uid = result.fields.gid = result.fields.mode = true;
			result.status = FilesysPermissionStatus::Success;
			return true;
		}
		virtual bool makefs(rostr vol_label, void* moreinfo = 0) override { return true; }
		virtual bool loadfs(void* moreinfo = 0) override { return true; }
		// Commit initial metadata before VFS makes the new name visible.
		virtual bool create(rostr fullpath, stduint flags, FilesysCreateParameter& parameter) override {
			error = FilesysError::Success;
			const auto* attributes = parameter.attributes;
			if (!attributes) { error_number = EINVAL; error = FilesysError::InvalidArgument; return false; }
			auto* parent = reinterpret_cast<RootFsNode*>(parameter.handler.get());
			if (!parent || (parent->mode & I_TYPE_MASK) != I_DIRECTORY) return false;
			auto node = make_shared<RootFsNode>();
			if (!node) { error_number = ENOMEM; error = FilesysError::NoMemory; return false; }
			node->uid = attributes->uid;
			node->gid = attributes->gid;
			node->mode = (parameter.linkdest ? I_LNK : flags & O_DIRECTORY ? I_DIRECTORY : I_REGULAR) | attributes->mode;
			if (parameter.linkdest) {
				const stduint length = StrLength(parameter.linkdest);
				if (!ReserveRootFs(*node, length)) { error_number = ENOMEM; error = FilesysError::NoMemory; return false; }
				MemCopyN(node->data, parameter.linkdest, length);
				node->size = length;
			}
			parameter.handler = SharedPtr<byte>(node, reinterpret_cast<byte*>(node.get()));
			return true;
		}
		virtual bool remove(rostr pathname) override { return false; }
		virtual void* search(rostr fullpath, FilesysSearchArgs* args) override { return nullptr; }
		// Inspection is read-only; callers retain the directory and serialize access through VFS.
		virtual bool proper(void* handler, stduint cmd, const void* moreinfo = 0) override {
			error = FilesysError::Success;
			if (!handler || !moreinfo) return false;
			auto* metadata_node = static_cast<RootFsNode*>(handler);
			if (cmd == stduint(FilesysCmd::FS_CMD_GET_METADATA)) {
				auto& request = *static_cast<FilesysMetadataRequest*>(const_cast<void*>(moreinfo));
				request.metadata = metadata_node->metadata;
				request.metadata.allocated_bytes = metadata_node->capacity;
				request.metadata.io_block_size = 4096;
				request.metadata.valid |= FILESYS_METADATA_ALLOCATION | FILESYS_METADATA_BLOCK_SIZE;
				request.status = FilesysMetadataStatus::Success;
				return true;
			}
			if (cmd == stduint(FilesysCmd::FS_CMD_SET_TIMES)) {
				auto& request = *static_cast<FilesysMetadataRequest*>(const_cast<void*>(moreinfo));
				if (((request.fields & FILESYS_METADATA_ACCESSED) && request.metadata.accessed.nanoseconds >= 1000000000) ||
					((request.fields & FILESYS_METADATA_MODIFIED) && request.metadata.modified.nanoseconds >= 1000000000) ||
					((request.fields & FILESYS_METADATA_CHANGED) && request.metadata.changed.nanoseconds >= 1000000000)) {
					request.applied = 0;
					request.status = FilesysMetadataStatus::InvalidData;
					return true;
				}
				request.applied = request.fields & (FILESYS_METADATA_ACCESSED | FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED);
				if (request.applied & FILESYS_METADATA_ACCESSED) metadata_node->metadata.accessed = request.metadata.accessed;
				if (request.applied & FILESYS_METADATA_MODIFIED) metadata_node->metadata.modified = request.metadata.modified;
				if (request.applied & FILESYS_METADATA_CHANGED) metadata_node->metadata.changed = request.metadata.changed;
				metadata_node->metadata.valid |= request.applied;
				request.status = FilesysMetadataStatus::Success;
				return true;
			}
			if (cmd != stduint(FilesysCmd::FS_CMD_INSPECT_DIRECTORY)) return false;
			auto* node = static_cast<RootFsNode*>(handler);
			auto& result = *static_cast<FilesysDirectoryState*>(const_cast<void*>(moreinfo));
			if (!node || (node->mode & I_TYPE_MASK) != I_DIRECTORY || !node->entry) result = FilesysDirectoryState::Invalid;
			else result = node->entry->d_first_child ? FilesysDirectoryState::NotEmpty : FilesysDirectoryState::Empty;
			return true;
		}
		virtual bool enumer(void* dir_handler, _tocall_ft _fn, FilesysEnumState* state = nullptr) override {
			error = FilesysError::Success;
			// The inode-owned handle links to its directory entry for namespace enumeration.
			auto* node = static_cast<RootFsNode*>(dir_handler);
			vfs_dentry* dir = node ? node->entry : nullptr;
			if (!dir || !_fn) return false;
			if (state && (state->finished || state->full())) return true;
			vfs_dentry* child = dir->d_first_child;
			while (child) {
				bool is_dir = child->d_inode &&
					(child->d_inode->i_mode & I_TYPE_MASK) == I_DIRECTORY;
				if (!uni::EmitDirectoryEntry(state, _fn, is_dir, child->d_name)) break;
				child = child->d_next_sibling;
			}
			if (state && !state->full()) state->mark_finished();
			return true;
		}
		// VFS holds vfs_lock and owns permission, file-size, executable-pin and page-cache checks.
		virtual stduint readfl(void* handler, Slice64 range, byte* dst) override {
			error = FilesysError::Success;
			auto* node = static_cast<RootFsNode*>(handler);
			if (!node || ((node->mode & I_TYPE_MASK) != I_REGULAR && (node->mode & I_TYPE_MASK) != I_LNK) || range.address >= node->size) return 0;
			const stduint count = minof(range.length, node->size - range.address);
			if (count) MemCopyN(dst, node->data + range.address, count);
			return count;
		}
		virtual stduint writfl(void* handler, Slice64 range, const byte* src) override {
			error = FilesysError::Success;
			auto* node = static_cast<RootFsNode*>(handler);
			if (!node || (node->mode & I_TYPE_MASK) != I_REGULAR || !range.length) return 0;
			if (range.address > UINT64_MAX - range.length) { error = FilesysError::Overflow; return 0; }
			const uint64 end = range.address + range.length;
			if (!ReserveRootFs(*node, end)) { error = FilesysError::NoMemory; return 0; }
			MemCopyN(node->data + range.address, src, range.length);
			if (end > node->size) node->size = end;
			return range.length;
		}
		virtual bool truncate(void* handler, uint64 size) override {
			error = FilesysError::Success;
			auto* node = static_cast<RootFsNode*>(handler);
			if (!node || (node->mode & I_TYPE_MASK) != I_REGULAR) { error = FilesysError::InvalidArgument; return false; }
			if (!ReserveRootFs(*node, size)) { error = FilesysError::NoMemory; return false; }
			if (size < node->size) MemSet(node->data + size, 0, node->size - size);
			node->size = size;
			return true;
		}
		// VFS publishes links after validation; the replaced node retains its inode-owned data.
		virtual bool rename(rostr source, rostr destination, FilesysRenameParameter& parameter) override {
			error = FilesysError::Success;
			(void)source;
			(void)destination;
			if (getFaultState() != FilesysFaultState::Healthy) return false;
			auto* node = static_cast<RootFsNode*>(parameter.handler);
			auto* target = static_cast<RootFsNode*>(parameter.replaced_handler);
			if (!node || ((node->mode & I_TYPE_MASK) == I_DIRECTORY && !node->entry)) return false;
			if (node == target) return true;
			if (target) {
				if (((node->mode & I_TYPE_MASK) == I_DIRECTORY) != ((target->mode & I_TYPE_MASK) == I_DIRECTORY)) return false;
				if ((target->mode & I_TYPE_MASK) == I_DIRECTORY && InspectDirectory(target) != FilesysDirectoryState::Empty) return false;
				target->entry = nullptr;
			}
			return true;
		}
		// RootFs child entries are authoritative while the caller holds vfs_lock.
		virtual FilesysDirectoryRemoveResult rmdir(rostr pathname, void* handler) override {
			switch (InspectDirectory(handler)) {
			case FilesysDirectoryState::Empty: break;
			case FilesysDirectoryState::NotEmpty: return FilesysDirectoryRemoveResult::NotEmpty;
			case FilesysDirectoryState::Unsupported: return FilesysDirectoryRemoveResult::Unsupported;
			case FilesysDirectoryState::IoError: return FilesysDirectoryRemoveResult::IoError;
			default: return FilesysDirectoryRemoveResult::Invalid;
			}
			static_cast<RootFsNode*>(handler)->entry = nullptr;
			return FilesysDirectoryRemoveResult::Success;
		}
		// Remove only the namespace association; inode destruction releases the backing bytes.
		virtual bool unlink(rostr pathname, void* handler) override {
			error = FilesysError::Success;
			auto* node = static_cast<RootFsNode*>(handler);
			if (!node || ((node->mode & I_TYPE_MASK) != I_REGULAR && (node->mode & I_TYPE_MASK) != I_LNK)) return false;
			return true;
		}
	};

	static constexpr stduint kDeviceTreeRootMarker = 0x2000u;
	static constexpr stduint kDeviceTreeMountPathMarker = 0x2001u;
	static constexpr stduint kDeviceTreeNodeTypeMarker = 0x2002u;
	static constexpr stduint kDeviceTreeDriverNameMarker = 0x2003u;
	static constexpr stduint kDeviceTreeBlockSizeMarker = 0x2004u;
	static constexpr stduint kDeviceTreeUnitCountMarker = 0x2005u;
	static constexpr stduint kDeviceTreeByteSizeMarker = 0x2006u;
	static constexpr stduint kDeviceTreeBindingStateMarker = 0x2007u;
	static constexpr stduint kDeviceTreeMountCountMarker = 0x2008u;
	static constexpr stduint kDeviceTreeNodeNameMarker = 0x2009u;
	static constexpr rostr kDeviceTreeMountPathName = "mount-path";
	static constexpr rostr kDeviceTreeNodeTypeName = "node-type";
	static constexpr rostr kDeviceTreeDriverNameName = "driver-name";
	static constexpr rostr kDeviceTreeBlockSizeName = "block-size";
	static constexpr rostr kDeviceTreeUnitCountName = "unit-count";
	static constexpr rostr kDeviceTreeByteSizeName = "byte-size";
	static constexpr rostr kDeviceTreeBindingStateName = "binding-state";
	static constexpr rostr kDeviceTreeMountCountName = "mount-count";
	static constexpr rostr kDeviceTreeNodeNameName = "node-name";

	struct DeviceTreeHandle {
		stduint marker = 0;
		DeviceNode* node = nullptr;
	};

	static DeviceNode* device_tree_find_child(DeviceNode* parent, const char* name, stduint len) {
		if (!parent || !name || !len) return nullptr;
		for (auto* child = reinterpret_cast<DeviceNode*>(parent->link.subf);
			child; child = reinterpret_cast<DeviceNode*>(child->link.next)) {
			if (!child->link.addr) continue;
			if (StrCompareN(child->link.addr, name, len) == 0 && child->link.addr[len] == '\0') {
				return child;
			}
		}
		return nullptr;
	}

	static DeviceTreeHandle* device_tree_set_handle(void* handle_buffer, DeviceNode* node, stduint marker) {
		if (!handle_buffer) return nullptr;
		auto* handle = reinterpret_cast<DeviceTreeHandle*>(handle_buffer);
		handle->marker = marker;
		handle->node = node;
		return handle;
	}

	static DeviceNode* device_tree_handle_node(void* handler) {
		if (!handler) return nullptr;
		auto* handle = reinterpret_cast<DeviceTreeHandle*>(handler);
		if (handle->marker != kDeviceTreeRootMarker) return handle->node;
		return handle->node;
	}

	static bool device_tree_handle_is_root(void* handler) {
		if (!handler) return false;
		auto* handle = reinterpret_cast<DeviceTreeHandle*>(handler);
		return handle->marker == kDeviceTreeRootMarker;
	}

	static const char* device_node_type_name(DeviceNodeType type) {
		switch (type) {
		case DeviceNodeType::SystemRoot: return "SystemRoot";
		case DeviceNodeType::BusRoot: return "BusRoot";
		case DeviceNodeType::PCI_Root: return "PCI_Root";
		case DeviceNodeType::PciBus: return "PciBus";
		case DeviceNodeType::PciDevice: return "PciDevice";
		case DeviceNodeType::IsaBus: return "IsaBus";
		case DeviceNodeType::StorageDevice: return "StorageDevice";
		case DeviceNodeType::UsbBus: return "UsbBus";
		case DeviceNodeType::UsbRootHub: return "UsbRootHub";
		case DeviceNodeType::UsbPort: return "UsbPort";
		case DeviceNodeType::UsbDevice: return "UsbDevice";
		case DeviceNodeType::UsbInterface: return "UsbInterface";
		case DeviceNodeType::PlatformDevice: return "PlatformDevice";
		case DeviceNodeType::SerioController: return "SerioController";
		case DeviceNodeType::SerioDevice: return "SerioDevice";
		case DeviceNodeType::I2cBus: return "I2cBus";
		case DeviceNodeType::I2cDevice: return "I2cDevice";
		case DeviceNodeType::SpiBus: return "SpiBus";
		case DeviceNodeType::SpiDevice: return "SpiDevice";
		case DeviceNodeType::UartBus: return "UartBus";
		case DeviceNodeType::UartDevice: return "UartDevice";
		default: return "Unknown";
		}
	}

	static const char* device_binding_state_name(uint32 state) {
		switch (DriverBindingState(state)) {
		case DriverBindingState::None: return "none";
		case DriverBindingState::Matched: return "matched";
		case DriverBindingState::Probed: return "probed";
		case DriverBindingState::Started: return "started";
		case DriverBindingState::Failed: return "failed";
		default: return "unknown";
		}
	}

	static bool device_tree_handle_is_property(void* handler) {
		if (!handler) return false;
		auto* handle = reinterpret_cast<DeviceTreeHandle*>(handler);
		return handle->marker >= kDeviceTreeMountPathMarker && handle->marker <= kDeviceTreeNodeNameMarker;
	}

	static bool device_tree_node_is_storage(DeviceNode* node) {
		return node && DeviceNodeType(node->fields.node_type) == DeviceNodeType::StorageDevice;
	}

	static bool device_tree_try_storage_numbers(DeviceNode* node, stduint* block_size, stduint* unit_count, uint64* byte_size) {
		if (!device_tree_node_is_storage(node)) return false;
		if (block_size && Devsman::Ctrl(node,
			(stduint)DeviceCtrlCommand::GetBlockSize, block_size) != 0) return false;
		if (unit_count && Devsman::Ctrl(node,
			(stduint)DeviceCtrlCommand::GetUnitCount, unit_count) != 0) return false;
		if (byte_size && Devsman::Ctrl(node,
			(stduint)DeviceCtrlCommand::GetByteSize, byte_size) != 0) return false;
		return true;
	}

	static bool device_tree_property_name_to_marker(const char* name, stduint len, stduint& marker_out) {
		struct PropertyNameMap { const char* name; stduint marker; };
		static const PropertyNameMap maps[] = {
			{kDeviceTreeMountPathName, kDeviceTreeMountPathMarker},
			{kDeviceTreeNodeTypeName, kDeviceTreeNodeTypeMarker},
			{kDeviceTreeDriverNameName, kDeviceTreeDriverNameMarker},
			{kDeviceTreeBindingStateName, kDeviceTreeBindingStateMarker},
			{kDeviceTreeMountCountName, kDeviceTreeMountCountMarker},
			{kDeviceTreeNodeNameName, kDeviceTreeNodeNameMarker},
			{kDeviceTreeBlockSizeName, kDeviceTreeBlockSizeMarker},
			{kDeviceTreeUnitCountName, kDeviceTreeUnitCountMarker},
			{kDeviceTreeByteSizeName, kDeviceTreeByteSizeMarker},
		};
		for (const auto& map : maps) {
			if (len == StrLength(map.name) && StrCompareN(name, map.name, len) == 0) {
				marker_out = map.marker;
				return true;
			}
		}
		return false;
	}

	static bool device_tree_property_available(DeviceNode* node, stduint marker) {
		if (!node) return false;
		switch (marker) {
		case kDeviceTreeMountPathMarker:
			return count_mounts_for_source_node_unlocked(node) != 0;
		case kDeviceTreeNodeNameMarker:
		case kDeviceTreeNodeTypeMarker:
			return true;
		case kDeviceTreeDriverNameMarker:
			return node->fields.binding.driver_name != nullptr;
		case kDeviceTreeBindingStateMarker:
			return node->fields.binding.state != static_cast<uint32>(DriverBindingState::None);
		case kDeviceTreeMountCountMarker:
			return count_mounts_for_source_node_unlocked(node) != 0;
		case kDeviceTreeBlockSizeMarker:
		{
			stduint block_size = 0;
			return device_tree_try_storage_numbers(node, &block_size, nullptr, nullptr);
		}
		case kDeviceTreeUnitCountMarker:
		{
			stduint unit_count = 0;
			return device_tree_try_storage_numbers(node, nullptr, &unit_count, nullptr);
		}
		case kDeviceTreeByteSizeMarker:
		{
			uint64 byte_size = 0;
			return device_tree_try_storage_numbers(node, nullptr, nullptr, &byte_size);
		}
		default:
			return false;
		}
	}

	static stduint device_tree_property_text(DeviceNode* node, stduint marker, char* buf, stduint cap) {
		if (!node || !buf || cap == 0) return 0;
		buf[0] = '\0';
		String out(buf, cap);
		int written = 0;
		switch (marker) {
		case kDeviceTreeMountPathMarker: {
			String mount_path = get_first_mount_path_for_source_node_unlocked(node);
			written = out.Format("%s", mount_path.reference());
			break;
		}
		case kDeviceTreeNodeNameMarker:
			written = out.Format("%s", node->link.addr ? node->link.addr : "");
			break;
		case kDeviceTreeNodeTypeMarker:
			written = out.Format("%s", device_node_type_name(DeviceNodeType(node->fields.node_type)));
			break;
		case kDeviceTreeDriverNameMarker:
			written = out.Format("%s", node->fields.binding.driver_name ? node->fields.binding.driver_name : "");
			break;
		case kDeviceTreeBindingStateMarker:
			written = out.Format("%s", device_binding_state_name(node->fields.binding.state));
			break;
		case kDeviceTreeMountCountMarker:
			written = out.Format("%u", count_mounts_for_source_node_unlocked(node));
			break;
		case kDeviceTreeBlockSizeMarker: {
			stduint block_size = 0;
			if (!device_tree_try_storage_numbers(node, &block_size, nullptr, nullptr)) return 0;
			written = out.Format("%u", block_size);
			break;
		}
		case kDeviceTreeUnitCountMarker: {
			stduint unit_count = 0;
			if (!device_tree_try_storage_numbers(node, nullptr, &unit_count, nullptr)) return 0;
			written = out.Format("%u", unit_count);
			break;
		}
		case kDeviceTreeByteSizeMarker: {
			uint64 byte_size = 0;
			if (!device_tree_try_storage_numbers(node, nullptr, nullptr, &byte_size)) return 0;
			written = out.Format("%[64d]", byte_size);
			break;
		}
		default:
			return 0;
		}
		return written > 0 ? stduint(written) : 0;
	}

	class DeviceTreeFs : public FilesysTrait {
	public:
		// Device-tree properties have no native owner/group/mode storage.
		virtual bool permit(void* handler, FilesysPermissionResult& result, bool set_or_get = false) override {
			if (!set_or_get) result = {};
			result.status = set_or_get ? FilesysPermissionStatus::ReadOnly : FilesysPermissionStatus::Unsupported;
			if (!handler) result.status = FilesysPermissionStatus::InvalidArgument;
			return false;
		}
		virtual bool makefs(rostr vol_label, void* moreinfo = 0) override { return true; }
		virtual bool loadfs(void* moreinfo = 0) override { return true; }
		virtual bool create(rostr fullpath, stduint flags, FilesysCreateParameter& parameter) override { return false; }
		virtual bool remove(rostr pathname) override {
			error = FilesysError::Success; return false; }
		virtual void* search(rostr fullpath, FilesysSearchArgs* args) override {
			error = FilesysError::Success;

			error = FilesysError::Success;
			if (!fullpath || !*fullpath) return nullptr;
			if (StrCompare(fullpath, "/") == 0) {
				return device_tree_set_handle(args ? args->handle_buffer : nullptr, Devsman::Root(), kDeviceTreeRootMarker);
			}
			auto* node = Devsman::Root();
			if (!node) return nullptr;
			const char* segment = fullpath[0] == '/' ? fullpath + 1 : fullpath;
			bool first_segment = true;
			while (*segment) {
				const char* slash = segment;
				while (*slash && *slash != '/') slash++;
				stduint seg_len = stduint(slash - segment);
				if (!seg_len) break;
				const bool is_last_segment = (*slash == '\0');
				stduint property_marker = 0;
				if (is_last_segment && device_tree_property_name_to_marker(segment, seg_len, property_marker)) {
					if (!device_tree_property_available(node, property_marker)) return nullptr;
					if (args && args->on_segment) {
						auto* handle = device_tree_set_handle(args->handle_buffer, node, property_marker);
						if (!handle) return nullptr;
						char prop_name[VFS_MAX_FILENAME];
						stduint copy_len = seg_len >= VFS_MAX_FILENAME ? VFS_MAX_FILENAME - 1 : seg_len;
						MemCopyN(prop_name, segment, copy_len);
						prop_name[copy_len] = '\0';
						if (!args->on_segment(handle, prop_name, 0, 0, args->user_data)) return handle;
					}
					return device_tree_set_handle(args ? args->handle_buffer : nullptr, node, property_marker);
				}
				if (first_segment &&
					node->link.addr &&
					StrCompareN(node->link.addr, segment, seg_len) == 0 &&
					node->link.addr[seg_len] == '\0') {
					// "/system-root" addresses the tree root object itself.
				}
				else {
					node = device_tree_find_child(node, segment, seg_len);
					if (!node) return nullptr;
				}
				if (args && args->on_segment) {
					auto* handle = device_tree_set_handle(args->handle_buffer, node, 0);
					if (!handle) return nullptr;
					char seg_name[VFS_MAX_FILENAME];
					stduint copy_len = seg_len >= VFS_MAX_FILENAME ? VFS_MAX_FILENAME - 1 : seg_len;
					MemCopyN(seg_name, segment, copy_len);
					seg_name[copy_len] = '\0';
					if (!args->on_segment(handle, seg_name, 1, 0, args->user_data)) return handle;
				}
				if (*slash == '\0') break;
				segment = slash + 1;
				first_segment = false;
			}
			return device_tree_set_handle(args ? args->handle_buffer : nullptr, node, 0);
		}
		virtual bool proper(void* handler, stduint cmd, const void* moreinfo = 0) override {
			if (cmd == (stduint)FilesysCmd::FS_CMD_GET_ISDIR) {
				if (auto* p_isdir = (bool*)moreinfo) {
					*p_isdir = handler != nullptr && !device_tree_handle_is_property(handler);
				}
				return true;
			}
			if (cmd == (stduint)FilesysCmd::FS_CMD_GET_SIZE) {
				if (auto* p_size = (uint64*)moreinfo) {
					if (device_tree_handle_is_property(handler)) {
						char text[128];
						*p_size = device_tree_property_text(
							device_tree_handle_node(handler),
							reinterpret_cast<DeviceTreeHandle*>(handler)->marker,
							text, sizeof(text));
					}
					else {
						*p_size = 0;
					}
				}
				return true;
			}
			if (cmd == stduint(FilesysCmd::FS_CMD_GET_HANDLE_SIZE)) {
				if (!moreinfo) { error = FilesysError::InvalidArgument; return false; }
				*static_cast<stduint*>(const_cast<void*>(moreinfo)) = sizeof(DeviceTreeHandle);
				return true;
			}
			return false;
		}
		virtual bool enumer(void* dir_handler, _tocall_ft _fn, FilesysEnumState* state = nullptr) override {
			error = FilesysError::Success;
			if (!_fn) return false;
			if (state && (state->finished || state->full())) return true;
			if (device_tree_handle_is_root(dir_handler)) {
				if (auto* root = Devsman::Root()) {
					for (auto* child = reinterpret_cast<DeviceNode*>(root->link.subf);
						child; child = reinterpret_cast<DeviceNode*>(child->link.next)) {
						if (!child->link.addr) continue;
						if (!uni::EmitDirectoryEntry(state, _fn, true, child->link.addr)) break;
					}
				}
				if (state && !state->full()) state->mark_finished();
				return true;
			}
			auto* node = device_tree_handle_node(dir_handler);
			if (!node) return false;
			for (auto* child = reinterpret_cast<DeviceNode*>(node->link.subf);
				child; child = reinterpret_cast<DeviceNode*>(child->link.next)) {
				if (!child->link.addr) continue;
				if (!uni::EmitDirectoryEntry(state, _fn, true, child->link.addr)) return true;
			}
			if (device_tree_property_available(node, kDeviceTreeNodeTypeMarker) &&
				!uni::EmitDirectoryEntry(state, _fn, false, kDeviceTreeNodeTypeName)) return true;
			if (device_tree_property_available(node, kDeviceTreeNodeNameMarker) &&
				!uni::EmitDirectoryEntry(state, _fn, false, kDeviceTreeNodeNameName)) return true;
			if (device_tree_property_available(node, kDeviceTreeDriverNameMarker) &&
				!uni::EmitDirectoryEntry(state, _fn, false, kDeviceTreeDriverNameName)) return true;
			if (device_tree_property_available(node, kDeviceTreeBindingStateMarker) &&
				!uni::EmitDirectoryEntry(state, _fn, false, kDeviceTreeBindingStateName)) return true;
			if (device_tree_property_available(node, kDeviceTreeBlockSizeMarker) &&
				!uni::EmitDirectoryEntry(state, _fn, false, kDeviceTreeBlockSizeName)) return true;
			if (device_tree_property_available(node, kDeviceTreeUnitCountMarker) &&
				!uni::EmitDirectoryEntry(state, _fn, false, kDeviceTreeUnitCountName)) return true;
			if (device_tree_property_available(node, kDeviceTreeByteSizeMarker) &&
				!uni::EmitDirectoryEntry(state, _fn, false, kDeviceTreeByteSizeName)) return true;
			if (device_tree_property_available(node, kDeviceTreeMountCountMarker) &&
				!uni::EmitDirectoryEntry(state, _fn, false, kDeviceTreeMountCountName)) return true;
			if (device_tree_property_available(node, kDeviceTreeMountPathMarker) &&
				!uni::EmitDirectoryEntry(state, _fn, false, kDeviceTreeMountPathName)) return true;
			if (state) state->mark_finished();
			return true;
		}
		virtual stduint readfl(void* fil_handler, Slice64 file_slice, byte* dst) override {
			error = FilesysError::Success;
			if (!device_tree_handle_is_property(fil_handler) || !dst) return 0;
			char text[128];
			stduint full_len = device_tree_property_text(
				device_tree_handle_node(fil_handler),
				reinterpret_cast<DeviceTreeHandle*>(fil_handler)->marker,
				text, sizeof(text));
			if (file_slice.address >= full_len) return 0;
			stduint remain = full_len - file_slice.address;
			stduint copy_len = file_slice.length < remain ? file_slice.length : remain;
			MemCopyN(dst, text + file_slice.address, copy_len);
			return copy_len;
		}
		virtual stduint writfl(void* fil_handler, Slice64 file_slice, const byte* src) override {
			error = FilesysError::Success;
			return 0;
		}
	};

	static RootFs global_rootfs_driver;
	static DeviceTreeFs global_devtreefs_driver;
	alignas(16) byte buf_root_sb[sizeof(vfs_super_block)];
}
extern file_system_type fs_fat;
extern file_system_type fs_iso9660;
extern file_system_type fs_udf;


void Filesys::Initialize() {

	Filesys::Register(&fs_fat);
	#if CONFIG_FILESYS_ISO9660
	Filesys::Register(&fs_iso9660);
	#endif
	#if CONFIG_FILESYS_UDF
	Filesys::Register(&fs_udf);
	#endif

	vfs_root = alloc_dentry(nullptr, "/");
	vfs_super_block* root_sb = new (buf_root_sb) vfs_super_block();
	root_sb->mount_state = MakeMountState(&global_rootfs_driver,
		VFSMountOwnership::Borrowed);
	KASSERT(root_sb->mount_state);
	root_sb->permissions.no_set_id = false;
	root_sb->mount_state->no_set_id = false;
	root_sb->fs = &global_rootfs_driver;
	root_sb->s_root = vfs_root;
	root_sb->type = nullptr;
	root_sb->device_id = 0;
	root_sb->next = nullptr;
	
	super_blocks = root_sb;
	
	auto root_inode = alloc_inode(root_sb);
	root_inode->i_mode = InodeMode(*root_sb, I_DIRECTORY);
	if (!InitializeRootFsInode(*root_inode, vfs_root)) { plogerro("[RootFs] root allocation failed"); return; } // RootFs: retain the directory entry through its handle.
	vfs_root->d_inode = root_inode;
	vfs_root->d_mounted_on = nullptr;
	
	// Pre-allocate FHS standard directories
	const char* standard_dirs[] = {
		"bin", "boot", "dev", "etc", "her", "home", "proc", "run", "sys", "usr", "var"
	};
	
	for (stduint i = 0; i < sizeof(standard_dirs) / sizeof(const char*); i++) {
		vfs_dentry* dir_dentry = alloc_dentry(vfs_root, standard_dirs[i]);
		auto dir_inod = alloc_inode(root_sb);
		dir_inod->i_mode = InodeMode(*root_sb, I_DIRECTORY);
		if (!InitializeRootFsInode(*dir_inod, dir_dentry)) { plogerro("[RootFs] directory allocation failed"); return; } // RootFs: retain the directory entry through its handle.
		dir_dentry->d_inode = dir_inod;
		++root_inode->i_nlink;
	}

	Filesys::MountFilesys(&global_devtreefs_driver, nullptr, "/.dev");
}

void Filesys::Register(file_system_type* fs_type) {
	KASSERT(fs_type != nullptr);
	fs_type->next = registered_filesystems;
	registered_filesystems = fs_type;
}

// Helper: find dentry by name within a directory
static vfs_dentry* lookup_dentry(vfs_dentry* dir, const char* name, int len) {
	if (!dir || len <= 0 || len >= VFS_MAX_FILENAME) return nullptr;
	vfs_dentry* child = dir->d_first_child;
	while(child) {
		if (StrCompareN(child->d_name, name, len) == 0 && child->d_name[len] == '\0') {
			return child;
		}
		child = child->d_next_sibling;
	}
	return nullptr;
}

// Caller holds vfs_lock.
static bool BuildMountRelativePath(vfs_dentry* dentry, char* path, stduint capacity) {
	if (!dentry || !path || capacity < 2) return false;
	vfs_dentry* components[32];
	stduint count = 0;
	while (dentry && dentry->d_parent) {
		if (count == sizeof(components) / sizeof(components[0])) return false;
		components[count++] = dentry;
		dentry = dentry->d_parent;
	}

	stduint used = 0;
	path[used++] = '/';
	for (stduint i = count; i > 0; --i) {
		const char* name = components[i - 1]->d_name;
		const stduint length = StrLength(name);
		if (used + length + (i > 1 ? 1 : 0) >= capacity) return false;
		MemCopyN(path + used, name, length);
		used += length;
		if (i > 1) path[used++] = '/';
	}
	path[used] = '\0';
	return true;
}

// Caller holds vfs_lock.
static bool BuildMountRelativeChildPath(vfs_dentry* parent, const char* name,
	char* path, stduint capacity) {
	if (!name || !BuildMountRelativePath(parent, path, capacity)) return false;
	stduint used = StrLength(path);
	const stduint length = StrLength(name);
	const bool needs_separator = used != 1;
	if (used + (needs_separator ? 1 : 0) + length >= capacity) return false;
	if (needs_separator) path[used++] = '/';
	MemCopyN(path + used, name, length);
	path[used + length] = '\0';
	return true;
}

// Caller holds vfs_lock.
static bool DetachDentry(vfs_dentry* dentry) {
	if (!dentry || !dentry->d_parent) return false;
	vfs_dentry* parent = dentry->d_parent;
	vfs_dentry** link = &parent->d_first_child;
	while (*link && *link != dentry) link = &(*link)->d_next_sibling;
	if (!*link) return false;
	*link = dentry->d_next_sibling;
	dentry->d_parent = nullptr;
	dentry->d_next_sibling = nullptr;
	return true;
}

// Caller holds vfs_lock.
static void AppendDentry(vfs_dentry* parent, vfs_dentry* dentry) {
	KASSERT(parent && dentry && !dentry->d_parent && !dentry->d_next_sibling);
	dentry->d_parent = parent;
	vfs_dentry** link = &parent->d_first_child;
	while (*link) link = &(*link)->d_next_sibling;
	*link = dentry;
}

// Retire one name; open descriptions and mappings retain the inode independently.
static bool PrepareReclaimUnlocked(vfs_inode& inode) {
	if (inode.reclaim_record || !inode.mount_state || inode.mount_state->filesystem == &global_rootfs_driver) return true;
	inode.reclaim_record = new VFSReclaimRecord();
	return inode.reclaim_record != nullptr;
}

static void RetireNameUnlocked(vfs_inode& inode) {
	if (inode.i_nlink_valid) {
		KASSERT(inode.i_nlink != 0);
		if ((inode.i_mode & I_TYPE_MASK) == I_DIRECTORY) inode.i_nlink = 0;
		else if (--inode.i_nlink) return;
	}
	inode.is_unlinked = true;
	inode.i_sb = nullptr;
}

static constexpr stduint FileHandleSizeMax = floorAlign(16, sizeof(stduint) == sizeof(uint32) ? INT32_MAX : INT64_MAX);

static int QueryHandleSize(FilesysTrait* fs, stduint& size) {
	size = 0;
	if (!fs || !fs->proper(nullptr, stduint(FilesysCmd::FS_CMD_GET_HANDLE_SIZE), &size)) return -EOPNOTSUPP;
	if (!size) return -EIO;
	if (size > FileHandleSizeMax) return -EOVERFLOW;
	return 0;
}

static SharedPtr<byte> AllocateHandle(stduint size) {
	if (!size || size > FileHandleSizeMax) return {};
	const stduint capacity = ceilAlign(16, size);
	auto* data = static_cast<byte*>(::operator new[](capacity, std::align_val_t(16)));
	if (!data || data == reinterpret_cast<byte*>(~stduint(0))) return {};
	KASSERT(!(reinterpret_cast<stduint>(data) & 15));
	MemSet(data, 0, capacity);
	return SharedPtr<byte>(data, [](byte* buffer) { ::operator delete[](buffer, std::align_val_t(16)); });
}

struct vfs_lookup_ctx {
	vfs_dentry* current;
	vfs_super_block* sb;
	bool found_mount_point;
	stduint handle_size;
	int status = 0; // A backend can return a handle even when this callback stops on error.
};

// Cache one component reported by the backend while the caller holds vfs_lock.
static stduint vfs_on_search_segment(void* handle, const char* name, stduint is_dir, uint64 size, void* user_data) {
	vfs_lookup_ctx* ctx = (vfs_lookup_ctx*)user_data;
	if (!ctx || !ctx->current || ctx->status) return 0;
	const auto length = name ? StrLength(name) : 0;
	if (!length || (!handle && is_dir != 2) || length >= VFS_MAX_FILENAME) {
		ctx->status = length >= VFS_MAX_FILENAME ? -ENAMETOOLONG : -EIO;
		return 0;
	}

	vfs_dentry* next_d = lookup_dentry(ctx->current, name, int(length));
	// Case-insensitive backends may report an already cached object under another spelling.
	if (!next_d && handle && (is_dir == 0 || is_dir == 1)) {
		for (auto* cached = ctx->current->d_first_child; cached; cached = cached->d_next_sibling) {
			const auto& inode = cached->d_inode;
			if (!inode || inode->is_unlinked || inode->i_sb != ctx->sb || !inode->internal_handler) continue;
			FilesysHandleComparison comparison;
			comparison.other = handle;
			if (ctx->sb->fs->proper(inode->internal_handler, stduint(FilesysCmd::FS_CMD_COMPARE_HANDLE), &comparison) && comparison.same) {
				next_d = cached;
				break;
			}
		}
	}
	if (!next_d) {
		next_d = alloc_dentry(nullptr, name);
		if (!next_d) {
			ctx->status = -ENOMEM;
			return 0;
		}
		auto new_inod = alloc_inode(ctx->sb);

		new_inod->i_size = size;
		const stduint type = is_dir == 1 ? I_DIRECTORY :
			(is_dir == 2 || is_dir == 4) ? I_CHAR_SPECIAL :
			is_dir == 3 ? I_BLOCK_SPECIAL : I_REGULAR;
		new_inod->i_mode = InodeMode(*ctx->sb, type, handle);
		
		// DevFs passes TTY IDs and the pts directory marker as values. Other handles use a scratch buffer.
		if (is_dir == 2 || (ctx->sb->fs == &global_devfs && type == I_DIRECTORY)) {
			new_inod->internal_handler = handle;
		}
		else {
			new_inod->handle_owner = AllocateHandle(ctx->handle_size);
			if (!new_inod->handle_owner) {
				delete next_d;
				ctx->status = -ENOMEM;
				return 0;
			}
			MemCopyN(new_inod->handle_owner.get(), handle, ctx->handle_size);
			new_inod->internal_handler = new_inod->handle_owner.get();
		}
		
		if (ctx->sb->fs == &global_devfs && (type == I_CHAR_SPECIAL || type == I_BLOCK_SPECIAL)) {
			if (is_dir == 2) {
				new_inod->i_rdev = (uint64(1) << 63) | uint64(stduint(handle));
			}
			else if (auto* device = DevFs::GetDeviceNode(new_inod->internal_handler)) {
				if (!device->vfs_device_id) {
					KASSERT(next_device_identity && next_device_identity < (uint64(1) << 63));
					device->vfs_device_id = next_device_identity++;
				}
				new_inod->i_rdev = device->vfs_device_id;
			}
			new_inod->i_rdev_valid = new_inod->i_rdev != 0;
		}
		next_d->d_inode = new_inod;
		AppendDentry(ctx->current, next_d);
	}
	ctx->current = next_d;
	// Handle mount point crossing during delegation
	if (ctx->current->d_mounts) {
		ctx->current = ctx->current->d_mounts;
		ctx->sb = ctx->current->d_inode->i_sb;
		ctx->found_mount_point = true;
		return 0; // Stop delegating to the old FS, we've crossed a mount point boundary
	}
	return 1; // Continue search
}


static vfs_dentry* _Index_unlocked(const char* pathname, vfs_dentry* base) {
	vfs_dentry* result = nullptr;
	return ResolvePath(pathname, base, nullptr, result) == 0 ? result : nullptr;
}

// Translate each call's backend status without relying on shared error_number state.
static int PermissionError(FilesysPermissionStatus status) {
	switch (status) {
	case FilesysPermissionStatus::Unsupported: return -ENOTSUP;
	case FilesysPermissionStatus::ReadOnly: return -EROFS;
	case FilesysPermissionStatus::InvalidArgument: return -EINVAL;
	case FilesysPermissionStatus::NoMemory: return -ENOMEM;
	default: return -EIO;
	}
}

// Caller holds vfs_lock; unsupported native fields keep their mount or device defaults.
static int RefreshPermissionsUnlocked(vfs_inode& inode) {
	if (!inode.i_sb || inode.is_unlinked) return 0;
	auto* fs = GetInodeFilesystem(&inode);
	if (!fs || !inode.internal_handler) return 0;
	FilesysPermissionResult native;
	if (!fs->permit(inode.internal_handler, native))
		return native.status == FilesysPermissionStatus::Unsupported ? 0 : PermissionError(native.status);
	if (native.fields.mode && ((native.mode_mask | native.mode) & ~stduint(07777))) return -EIO;
	const stduint type = inode.i_mode & I_TYPE_MASK;
	const stduint fallback = InodeMode(*inode.i_sb, type, inode.internal_handler);
	if (native.fields.uid) inode.i_uid = native.uid;
	if (native.fields.gid) inode.i_gid = native.gid;
	if (native.fields.mode) {
		// Partial native masks restrict mount defaults; FAT's writable attribute cannot grant extra write bits.
		const stduint value = native.mode_mask == 07777 ? native.mode : native.mode & fallback;
		inode.i_mode = (fallback & ~native.mode_mask) | (value & native.mode_mask);
	}
	return 0;
}

// Look up one child of an already authorized directory. Caller holds vfs_lock.
static int LookupChild(vfs_dentry* parent, const char* name, int length, vfs_dentry*& child) {
	child = lookup_dentry(parent, name, length);
	if (child) return 0;
	auto* sb = parent->d_inode->i_sb;
	if (!sb || !sb->fs || sb->fs == &global_rootfs_driver) return -ENOENT;

	// Pass only one new component to the backend so VFS checks every parent.
	auto path = uni::make_unique<char[]>(256);
	if (!path) return -ENOMEM;
	if (!BuildMountRelativeChildPath(parent, name, path.get(), 256)) return -ENAMETOOLONG;
	stduint handle_size = 0;
	const int size_status = QueryHandleSize(sb->fs, handle_size);
	if (size_status < 0) return size_status;
	auto handle = AllocateHandle(handle_size);
	if (!handle) return -ENOMEM;
	vfs_lookup_ctx ctx = { sb->s_root, sb, false, handle_size };
	FilesysSearchArgs args = { handle.get(), nullptr, vfs_on_search_segment, &ctx };
	// DevFs may report a TTY with ID zero through the callback and return nullptr.
	sb->fs->search(path.get(), &args);
	const auto search_error = sb->fs->error;
	if (ctx.status) return ctx.status;
	if (search_error != FilesysError::Success) return -Filesys::GetErrorNumber(search_error);
	// Translate a mount root back to its anchor before checking that the result is a direct child.
	child = ctx.found_mount_point ? ctx.current->d_mounted_on : ctx.current;
	if (!child || child->d_parent != parent || !child->d_inode) return -ENOENT;
	return 0;
}

// POSIX pathname resolution: https://pubs.opengroup.org/onlinepubs/9799919799/basedefs/V1_chap04.html; caller holds vfs_lock.
static int ResolvePath(const char* pathname, vfs_dentry* base,
	const ProcessCredentials* credentials, vfs_dentry*& result, bool follow_final,
	vfs_dentry** missing_parent, char* missing_name) {
	result = nullptr;
	if (missing_parent) *missing_parent = nullptr;
	if (!pathname || !*pathname) return -ENOENT;
	if (StrLength(pathname) >= 512) return -ENAMETOOLONG;
	auto work = uni::make_unique<char[]>(1024);
	if (!work) return -ENOMEM;
	char* pending = work.get();
	char* expanded = pending + 512;
	StrCopy(pending, pathname);
	auto* current = *pathname == '/' || !base ? vfs_root : base;
	if (current && current->d_mounts) current = current->d_mounts;
	stduint links = 0;
	while (*pending) {
		char* component = pending;
		while (*component == '/') ++component;
		if (!*component) break;
		if (!current || !current->d_inode || (current->d_inode->i_mode & I_TYPE_MASK) != I_DIRECTORY) return -ENOTDIR;
		int status = credentials ? RefreshPermissionsUnlocked(*current->d_inode) : 0;
		if (status < 0) return status;
		if (!MayAccess(*current->d_inode, credentials, AccessSearch)) return -EACCES;
		char* end = component;
		while (*end && *end != '/') ++end;
		const stduint length = end - component;
		if (length >= VFS_MAX_FILENAME) return -ENAMETOOLONG;
		char name[VFS_MAX_FILENAME];
		MemCopyN(name, component, length);
		name[length] = 0;
		if (length == 1 && name[0] == '.') {
			// Keep the current directory.
		}
		else if (length == 2 && name[0] == '.' && name[1] == '.') {
			if (current->d_parent) current = current->d_parent;
			else if (current->d_mounted_on) {
				auto* anchor = current->d_mounted_on;
				current = anchor->d_parent ? anchor->d_parent : anchor;
			}
		}
		else {
			vfs_dentry* child = nullptr;
			status = LookupChild(current, name, int(length), child);
			if (status < 0) {
				if (status == -ENOENT && !*end && missing_parent && missing_name) {
					*missing_parent = current;
					StrCopy(missing_name, name);
				}
				return status;
			}
			child = child->d_mounts ? child->d_mounts : child;
			if (!child->d_inode) return -ENOENT;
			if ((child->d_inode->i_mode & I_TYPE_MASK) == I_LNK && (follow_final || *end)) {
				if (++links > 40) return -ELOOP;
				const uint64 size = child->d_inode->i_size;
				const stduint suffix = StrLength(end);
				if (!size) return -ENOENT;
				if (size >= 512 || suffix >= 512 - size) return -ENAMETOOLONG;
				auto* fs = GetInodeFilesystem(child->d_inode.get());
				if (!fs || fs->readfl(child->d_inode->internal_handler, Slice64 {0, stduint(size)}, reinterpret_cast<byte*>(expanded)) != size) return -EIO;
				for (stduint i = 0; i < size; ++i) if (!expanded[i]) return -EIO;
				StrCopy(expanded + size, end);
				if (*expanded == '/') {
					current = vfs_root;
					if (current && current->d_mounts) current = current->d_mounts;
				}
				StrCopy(pending, expanded);
				continue;
			}
			current = child;
		}
		if (*end && (!current->d_inode || (current->d_inode->i_mode & I_TYPE_MASK) != I_DIRECTORY)) return -ENOTDIR;
		StrCopy(expanded, end);
		StrCopy(pending, expanded);
	}
	if (!current || !current->d_inode) return -ENOENT;
	const int status = credentials ? RefreshPermissionsUnlocked(*current->d_inode) : 0;
	if (status < 0) return status;
	result = current;
	return 0;
}

static int ResolveEntryPath(const char* path, vfs_dentry* base,
	const ProcessCredentials* credentials, vfs_dentry*& result) {
	if (!path || !*path) return -ENOENT;
	const stduint size = StrLength(path);
	auto normalized = uni::make_unique<char[]>(size + 1);
	if (!normalized) return -ENOMEM;
	StrCopy(normalized.get(), path);
	stduint length = size;
	while (length > 1 && normalized[length - 1] == '/') normalized[--length] = 0;
	const int status = ResolvePath(normalized.get(), base, credentials, result, false);
	if (status < 0) return status;
	if (length != size && (result->d_inode->i_mode & I_TYPE_MASK) != I_DIRECTORY) return -ENOTDIR;
	return 0;
}

// Caller holds vfs_lock.
// Resolve the parent before it is modified. The returned name points into pathname and can name an absent entry.
static int ResolveParentAndName(const char* pathname, vfs_dentry* base,
	const ProcessCredentials* credentials, vfs_dentry** parent, const char** name) {
	if (!pathname || !*pathname) return -ENOENT;
	const char* separator = StrIndexCharRight(pathname, '/');
	if (!separator) {
		*parent = base ? base : vfs_root;
		*name = pathname;
	}
	else {
		*name = separator + 1;
		if (!**name) return -EINVAL;
		stduint length = stduint(separator - pathname);
		if (!length) length = 1;
		if (length >= 512) return -ENAMETOOLONG;
		auto parent_path = uni::make_unique<char[]>(length + 1);
		if (!parent_path) return -ENOMEM;
		MemCopyN(parent_path.get(), pathname, length);
		parent_path[length] = '\0';
		const int status = ResolvePath(parent_path.get(), base, credentials, *parent);
		if (status < 0) return status;
	}

	const stduint length = StrLength(*name);
	if (!*parent || !length) return -ENOENT;
	if (length >= VFS_MAX_FILENAME) return -ENAMETOOLONG;
	if ((length == 1 && (*name)[0] == '.') ||
		(length == 2 && (*name)[0] == '.' && (*name)[1] == '.')) return -EINVAL;
	return 0;
}

vfs_dentry* Filesys::Index(const char* pathname, vfs_dentry* base) {
	MutexLocal guard(&vfs_lock);
	return _Index_unlocked(pathname, base);
}

// Caller holds vfs_lock.
static SharedPtr<vfs_inode> FindInodeUnlocked(uint64 identity) {
	if (!identity) return {};
	// Search only the selected bucket; lock() retains a live inode or returns empty after its last strong owner is gone.
	const stduint bucket = stduint((identity ^ (identity >> 32)) &
		(VFSInodeIdentityBucketCount - 1));
	VFSInodeIdentityEntry** link = &inode_identities[bucket];
	while (*link) {
		auto* entry = *link;
		if (entry->identity == identity) {
			auto inode = entry->inode.lock();
			if (inode) return inode;
			*link = entry->next;
			delete entry;
			return {};
		}
		if (entry->inode.expired()) {
			*link = entry->next;
			delete entry;
			continue;
		}
		link = &entry->next;
	}
	return {};
}

SharedPtr<vfs_inode> Filesys::FindInode(uint64 identity) {
	MutexLocal guard(&vfs_lock);
	return FindInodeUnlocked(identity);
}

// Check the inode identity before dereferencing a CWD that may have been unmounted.
static bool IsLinkedWorkingDirectory(vfs_dentry* cwd, uint64 identity) {
	if (!identity) return !cwd || cwd == vfs_root;
	auto inode = FindInodeUnlocked(identity);
	// Open files can retain detached inodes after pruning clears their superblock pointer.
	return inode && inode->i_sb && cwd && cwd->d_inode.get() == inode.get();
}

int Filesys::ChangeDirectory(const char* pathname, vfs_dentry*& cwd, uint64& cwd_identity, SharedPtr<vfs_inode>& cwd_inode, const ProcessCredentials& credentials) {
	MutexLocal guard(&vfs_lock);
	if (pathname && *pathname != '/' && !IsLinkedWorkingDirectory(cwd, cwd_identity))
		return -ESTALE;
	vfs_dentry* next = nullptr;
	const int status = ResolvePath(pathname, cwd, &credentials, next);
	if (status < 0) return status;
	if (!next->d_inode || (next->d_inode->i_mode & I_TYPE_MASK) != I_DIRECTORY)
		return -ENOTDIR;
	if (!MayAccess(*next->d_inode, &credentials, AccessSearch)) return -EACCES;
	cwd_inode = next->d_inode;
	cwd = next;
	cwd_identity = next == vfs_root ? 0 : next->d_inode->identity;
	return 0;
}

int Filesys::GetWorkingDirectory(vfs_dentry* cwd, uint64 cwd_identity, String& path) {
	MutexLocal guard(&vfs_lock);
	if (!IsLinkedWorkingDirectory(cwd, cwd_identity)) return -ESTALE;
	path = getAbsolutePath(cwd ? cwd : vfs_root);
	return 0;
}

// Caller holds vfs_lock; optional backend timestamps never invalidate the basic inode snapshot.
static int FillStatUnlocked(const SharedPtr<vfs_inode>& inode, file_status_t& result,
	uint32* nlink = nullptr, byte* nlink_valid = nullptr) {
	if (!inode) return -EBADF;
	const int permission_status = RefreshPermissionsUnlocked(*inode);
	if (permission_status < 0) return permission_status;
	MemSet(&result, 0, sizeof(result));
	result.basic.size = inode->i_size;
	result.basic.mode = inode->i_mode;
	result.uid = inode->i_uid;
	result.gid = inode->i_gid;
	if (nlink) *nlink = inode->i_nlink_valid ? inode->i_nlink : 0;
	if (nlink_valid) *nlink_valid = inode->i_nlink_valid ? 1 : 0;
	#ifdef _FILESYS_DATETIME
	RefreshInodeMetadataUnlocked(inode.get());
	if ((inode->metadata.valid & FILESYS_METADATA_MODIFIED) &&
		DecodeFilesysTime(inode->metadata.modified, inode->metadata_utc_offset, result.basic.modified)) result.basic.modified_valid = 1;
	#endif
	return 0;
}

// POSIX link(): https://pubs.opengroup.org/onlinepubs/9799919799/functions/link.html; link the final symlink itself.
int Filesys::Link(const char* source, const char* destination, vfs_dentry* cwd,
	const ProcessCredentials* credentials, uint64 cwd_identity) {
	if (!source || !*source || !destination || !*destination) return -ENOENT;
	MutexLocal guard(&vfs_lock);
	if ((*source != '/' || *destination != '/') && !IsLinkedWorkingDirectory(cwd, cwd_identity)) return -ESTALE;
	vfs_dentry* original = nullptr;
	int status = ResolveEntryPath(source, cwd, credentials, original);
	if (status < 0) return status;
	auto inode = original->d_inode;
	if (!inode) return -ENOENT;
	const stduint type = inode->i_mode & I_TYPE_MASK;
	if (type == I_DIRECTORY) return -EPERM;
	if (type != I_REGULAR && type != I_LNK) return -EOPNOTSUPP;
	vfs_dentry* parent = nullptr;
	const char* name = nullptr;
	status = ResolveParentAndName(destination, cwd, credentials, &parent, &name);
	if (status < 0) return status;
	if (!parent->d_inode || (parent->d_inode->i_mode & I_TYPE_MASK) != I_DIRECTORY) return -ENOTDIR;
	status = RefreshPermissionsUnlocked(*parent->d_inode);
	if (status < 0) return status;
	if (!MayAccess(*parent->d_inode, credentials, AccessWrite | AccessSearch)) return -EACCES;
	auto* sb = inode->i_sb;
	if (!sb || !parent->d_inode->i_sb) return -ESTALE;
	if (sb != parent->d_inode->i_sb) return -EXDEV;
	if (sb->permissions.read_only) return -EROFS;
	if (sb->fs != &global_rootfs_driver) return -EOPNOTSUPP;
	if (sb->fs->getFaultState() != FilesysFaultState::Healthy) return -EIO;
	vfs_dentry* existing = nullptr;
	status = LookupChild(parent, name, int(StrLength(name)), existing);
	if (!status) return -EEXIST;
	if (status != -ENOENT) return status;
	if (!inode->i_nlink_valid || !inode->i_nlink || inode->is_unlinked) return -EIO;
	if (inode->i_nlink == ~uint32(0)) return -EMLINK;
	auto entry = uni::UniquePtr<vfs_dentry>(alloc_dentry(nullptr, name));
	if (!entry) return -ENOMEM;
	entry->d_inode = inode;
	AppendDentry(parent, entry.release());
	UpdateInodeTimesUnlocked(parent->d_inode.get(), FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED);
	++inode->i_nlink;
	UpdateInodeTimesUnlocked(inode.get(), FILESYS_METADATA_CHANGED);
	return 0;
}

int Filesys::Symlink(const char* target, const char* path, vfs_dentry* cwd,
	const ProcessCredentials* credentials, uint64 cwd_identity) {
	if (!target || !*target || !path || !*path) return -ENOENT;
	const stduint length = StrLength(target);
	if (length >= 512) return -ENAMETOOLONG;
	MutexLocal guard(&vfs_lock);
	if (*path != '/' && !IsLinkedWorkingDirectory(cwd, cwd_identity)) return -ESTALE;
	vfs_dentry* parent = nullptr;
	const char* name = nullptr;
	int status = ResolveParentAndName(path, cwd, credentials, &parent, &name);
	if (status < 0) return status;
	if (!parent->d_inode || (parent->d_inode->i_mode & I_TYPE_MASK) != I_DIRECTORY) return -ENOTDIR;
	status = RefreshPermissionsUnlocked(*parent->d_inode);
	if (status < 0) return status;
	if (!MayAccess(*parent->d_inode, credentials, AccessWrite | AccessSearch)) return -EACCES;
	auto* sb = parent->d_inode->i_sb;
	if (!sb || !sb->fs) return -ESTALE;
	if (sb->permissions.read_only) return -EROFS;
	if (sb->fs->getFaultState() != FilesysFaultState::Healthy) return -EIO;
	vfs_dentry* existing = nullptr;
	status = LookupChild(parent, name, int(StrLength(name)), existing);
	if (!status) return -EEXIST;
	if (status != -ENOENT) return status;
	auto inode = alloc_inode(sb);
	auto entry = uni::UniquePtr<vfs_dentry>(alloc_dentry(nullptr, name));
	if (!entry) return -ENOMEM;
	FilesysCreateAttributes attributes;
	attributes.uid = credentials ? credentials->efct.uid : sb->permissions.uid;
	attributes.gid = parent->d_inode->i_mode & 02000 ? parent->d_inode->i_gid :
		credentials ? credentials->efct.gid : sb->permissions.gid;
	attributes.mode = 0777;
	FilesysCreateParameter parameter;
	parameter.handler = parent->d_inode->handle_owner;
	parameter.linkdest = target;
	parameter.attributes = &attributes;
	sb->fs->error = FilesysError::Unsupported;
	if (!sb->fs->create(name, 0, parameter))
		return -(sb->fs->error == FilesysError::Success ? EIO : GetErrorNumber(sb->fs->error));
	inode->handle_owner = parameter.handler;
	inode->internal_handler = inode->handle_owner.get();
	inode->i_mode = I_LNK | attributes.mode;
	inode->i_uid = attributes.uid;
	inode->i_gid = attributes.gid;
	inode->i_size = length;
	if (sb->fs == &global_rootfs_driver) {
		inode->i_nlink = 1;
		inode->i_nlink_valid = true;
	}
	entry->d_inode = inode;
	AppendDentry(parent, entry.release());
	UpdateInodeTimesUnlocked(parent->d_inode.get(), FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED);
	return 0;
}

stdsint Filesys::Readlink(const char* path, void* buffer, stduint capacity,
	vfs_dentry* cwd, const ProcessCredentials* credentials, uint64 cwd_identity) {
	if (!buffer || !capacity || capacity > (~stduint(0) >> 1)) return -EINVAL;
	MutexLocal guard(&vfs_lock);
	if (path && *path != '/' && !IsLinkedWorkingDirectory(cwd, cwd_identity)) return -ESTALE;
	vfs_dentry* entry = nullptr;
	const int status = ResolvePath(path, cwd, credentials, entry, false);
	if (status < 0) return status;
	auto inode = entry->d_inode;
	if (!inode || (inode->i_mode & I_TYPE_MASK) != I_LNK) return -EINVAL;
	auto* fs = GetInodeFilesystem(inode.get());
	if (!fs) return -EIO;
	const stduint count = minof(capacity, inode->i_size);
	const auto read = fs->readfl(inode->internal_handler, Slice64 {0, count}, static_cast<byte*>(buffer));
	if (read) UpdateInodeTimesUnlocked(inode.get(), FILESYS_METADATA_ACCESSED);
	return read == count ? stdsint(count) : -EIO;
}

// All fields are captured under vfs_lock; unsupported backend metadata remains explicitly invalid.
static int FillStatFullUnlocked(const SharedPtr<vfs_inode>& inode, file_status_full_t& result) {
	MemSet(&result, 0, sizeof(result));
	if (!inode) return -EBADF;
	const int status = RefreshPermissionsUnlocked(*inode);
	if (status < 0) return status;
	result.size = inode->i_size;
	result.mode = inode->i_mode;
	result.uid = inode->i_uid;
	result.gid = inode->i_gid;
	result.nlink = inode->i_nlink;
	const int metadata_status = RefreshInodeMetadataUnlocked(inode.get());
	if (metadata_status < 0) return metadata_status;
	result.valid = uint64(file_status_field_t::Basic);
	result.ino = inode->i_no;
	if (inode->mount_state) result.dev = inode->mount_state->filesystem_id;
	const auto& metadata = inode->metadata;
	if (metadata.valid & FILESYS_METADATA_ACCESSED) {
		result.atime.seconds = metadata.accessed.seconds; result.atime.nanoseconds = metadata.accessed.nanoseconds;
		result.valid |= uint64(file_status_field_t::AccessTime);
	}
	if (metadata.valid & FILESYS_METADATA_MODIFIED) {
		result.mtime.seconds = metadata.modified.seconds; result.mtime.nanoseconds = metadata.modified.nanoseconds;
		result.valid |= uint64(file_status_field_t::ModifyTime);
	}
	if (metadata.valid & FILESYS_METADATA_CHANGED) {
		result.ctime.seconds = metadata.changed.seconds; result.ctime.nanoseconds = metadata.changed.nanoseconds;
		result.valid |= uint64(file_status_field_t::ChangeTime);
	}
	if (metadata.valid & FILESYS_METADATA_BLOCK_SIZE) {
		result.blksize = metadata.io_block_size; result.valid |= uint64(file_status_field_t::BlockSize);
	}
	if (metadata.valid & FILESYS_METADATA_ALLOCATION) {
		result.blocks = metadata.allocated_bytes / 512 + (metadata.allocated_bytes % 512 != 0);
		result.valid |= uint64(file_status_field_t::Blocks);
	}
	if (result.ino) result.valid |= uint64(file_status_field_t::Identity);
	if (inode->i_nlink_valid) result.valid |= uint64(file_status_field_t::LinkCount);
	if (inode->i_rdev_valid) {
		result.rdev = inode->i_rdev;
		result.valid |= uint64(file_status_field_t::Device);
	}
	return 0;
}

// The caller holds vfs_lock; old and extended queries use the same traversal and metadata snapshot.
static int QueryPathStatusUnlocked(const char* path, const ProcessCredentials& credentials,
	vfs_dentry* cwd, uint64 cwd_identity, bool follow_final, file_status_t* result,
	uint32* nlink = nullptr, byte* nlink_valid = nullptr, file_status_full_t* full = nullptr) {
	if (!path || !*path) return -ENOENT;
	if (*path != '/' && !IsLinkedWorkingDirectory(cwd, cwd_identity)) return -ESTALE;
	vfs_dentry* entry = nullptr;
	const int status = ResolvePath(path, cwd, &credentials, entry, follow_final);
	if (status < 0) return status;
	// POSIX.1 stat() requires directory search access only (https://pubs.opengroup.org/onlinepubs/9799919799/functions/fstatat.html).
	if (full) return FillStatFullUnlocked(entry->d_inode, *full);
	return FillStatUnlocked(entry->d_inode, *result, nlink, nlink_valid);
}

// Caller holds vfs_lock; the retained descriptor keeps directory storage alive.
static int ResolveDirectoryAt(const char* path, const SharedPtr<vfs_file>& directory,
	vfs_dentry*& base, uint64& identity) {
	if (!path || !*path) return -ENOENT;
	if (*path == '/' || !directory) return 0;
	const auto& inode = directory->f_inode;
	if (!inode) return -EBADF;
	if ((inode->i_mode & I_TYPE_MASK) != I_DIRECTORY) return -ENOTDIR;
	if (inode->is_unlinked || !directory->f_directory ||
		!IsLinkedWorkingDirectory(directory->f_directory, inode->identity)) return -ENOENT;
	base = directory->f_directory;
	identity = base == vfs_root ? 0 : inode->identity;
	return 0;
}

int Filesys::StatAt(const char* path, int flags, const SharedPtr<vfs_file>& directory,
	const ProcessCredentials& credentials, vfs_dentry* cwd, uint64 cwd_identity, file_status_full_t& result) {
	MutexLocal guard(&vfs_lock);
	if (flags & ~AT_SYMLINK_NOFOLLOW) return -EINVAL;
	const int base_status = ResolveDirectoryAt(path, directory, cwd, cwd_identity);
	if (base_status < 0) return base_status;
	return QueryPathStatusUnlocked(path, credentials, cwd, cwd_identity, !(flags & AT_SYMLINK_NOFOLLOW),
		nullptr, nullptr, nullptr, &result);
}

int Filesys::LstatPath(const char* path, const ProcessCredentials& credentials,
	vfs_dentry* cwd, uint64 cwd_identity, file_status_t& result) {
	MutexLocal guard(&vfs_lock);
	return QueryPathStatusUnlocked(path, credentials, cwd, cwd_identity, false, &result);
}

int Filesys::StatPath(const char* path, const ProcessCredentials& credentials,
	vfs_dentry* cwd, uint64 cwd_identity, file_status_t& result) {
	MutexLocal guard(&vfs_lock);
	return QueryPathStatusUnlocked(path, credentials, cwd, cwd_identity, true, &result);
}

int Filesys::StatInode(const SharedPtr<vfs_inode>& inode, file_status_t& result) {
	MutexLocal guard(&vfs_lock);
	return FillStatUnlocked(inode, result);
}

int Filesys::LstatPath(const char* path, const ProcessCredentials& credentials,
	vfs_dentry* cwd, uint64 cwd_identity, file_status_links_t& result) {
	MutexLocal guard(&vfs_lock);
	MemSet(&result, 0, sizeof(result));
	return QueryPathStatusUnlocked(path, credentials, cwd, cwd_identity, false,
		&result.status, &result.nlink, &result.nlink_valid);
}

int Filesys::StatPath(const char* path, const ProcessCredentials& credentials,
	vfs_dentry* cwd, uint64 cwd_identity, file_status_links_t& result) {
	MutexLocal guard(&vfs_lock);
	MemSet(&result, 0, sizeof(result));
	return QueryPathStatusUnlocked(path, credentials, cwd, cwd_identity, true,
		&result.status, &result.nlink, &result.nlink_valid);
}

int Filesys::StatInode(const SharedPtr<vfs_inode>& inode, file_status_links_t& result) {
	MutexLocal guard(&vfs_lock);
	MemSet(&result, 0, sizeof(result));
	return FillStatUnlocked(inode, result.status, &result.nlink, &result.nlink_valid);
}

int Filesys::StatPath(const char* path, const ProcessCredentials& credentials,
	vfs_dentry* cwd, uint64 cwd_identity, file_status_full_t& result) {
	MutexLocal guard(&vfs_lock);
	return QueryPathStatusUnlocked(path, credentials, cwd, cwd_identity, true,
		nullptr, nullptr, nullptr, &result);
}

int Filesys::LstatPath(const char* path, const ProcessCredentials& credentials,
	vfs_dentry* cwd, uint64 cwd_identity, file_status_full_t& result) {
	MutexLocal guard(&vfs_lock);
	return QueryPathStatusUnlocked(path, credentials, cwd, cwd_identity, false,
		nullptr, nullptr, nullptr, &result);
}

int Filesys::StatInode(const SharedPtr<vfs_inode>& inode, file_status_full_t& result) {
	MutexLocal guard(&vfs_lock);
	return FillStatFullUnlocked(inode, result);
}

// Authorize first and update cached metadata only after the backend commits all selected fields.
static int SetPermissionsUnlocked(const SharedPtr<vfs_inode>& inode, const ProcessCredentials& credentials, const file_permission_request_t& request, bool mode_change) {
	if (!inode) return -EBADF;
	if (mode_change && (request.mode & ~stduint(07777))) return -EINVAL;
	if (!mode_change && (request.uid < -1 || request.gid < -1 ||
		(request.uid != -1 && uint64(request.uid) > UID_MAX) ||
		(request.gid != -1 && uint64(request.gid) > GID_MAX))) return -EINVAL;
	const int status = RefreshPermissionsUnlocked(*inode);
	if (status < 0) return status;
	if (inode->mount_state && inode->mount_state->read_only) return -EROFS;
	if (credentials.efct.uid != 0 && credentials.efct.uid != inode->i_uid) return -EPERM;
	if (!mode_change && credentials.efct.uid != 0 &&
		((request.uid != -1 && uint32(request.uid) != inode->i_uid) ||
		(request.gid != -1 && uint32(request.gid) != inode->i_gid && !Userman::HasGroup(credentials, uint32(request.gid))))) return -EPERM;
	if (!mode_change && request.uid == -1 && request.gid == -1) return 0;
	auto* fs = GetInodeFilesystem(inode.get());
	if (!fs || !inode->internal_handler) return -ENOTSUP;
	if (fs->getFaultState() != FilesysFaultState::Healthy) return -EIO;
	FilesysPermissionResult update;
	if (mode_change) {
		update.fields.mode = true;
		update.mode = request.mode;
		if (credentials.efct.uid != 0 && !Userman::HasGroup(credentials, inode->i_gid)) update.mode &= ~stduint(02000);
	}
	else {
		update.fields.uid = request.uid != -1;
		update.fields.gid = request.gid != -1;
		update.uid = uint32(request.uid);
		update.gid = uint32(request.gid);
		// Ownership changes remove set-ID bits.
		if (inode->i_mode & 06000) {
			update.fields.mode = true;
			update.mode_mask = 06000;
		}
	}
	#if CONFIG_ENABLE_MMU
	if (update.fields.mode && (update.mode & 06000) && !PrepareSharedFileTruncate(inode.get())) return -EIO;
	#endif
	const auto applied = update;
	if (!fs->permit(inode->internal_handler, update, true)) return PermissionError(update.status);
	if (applied.fields.uid) inode->i_uid = applied.uid;
	if (applied.fields.gid) inode->i_gid = applied.gid;
	if (applied.fields.mode) inode->i_mode = (inode->i_mode & ~applied.mode_mask) | (applied.mode & applied.mode_mask);
	UpdateInodeTimesUnlocked(inode.get(), FILESYS_METADATA_CHANGED);
	return 0;
}

// Caller holds vfs_lock; shared-page callers also hold shared_file_copy_lock.
int Filesys::ClearSetIdForWrite(vfs_inode* inode) {
	if (!inode || (inode->i_mode & I_TYPE_MASK) != I_REGULAR || !(inode->i_mode & 06000)) return 0;
	auto* fs = GetInodeFilesystem(inode);
	if (!fs || !inode->internal_handler) return -EIO;
	FilesysPermissionResult update;
	update.fields.mode = true;
	update.mode_mask = 06000;
	if (!fs->permit(inode->internal_handler, update, true)) return PermissionError(update.status);
	inode->i_mode &= ~stduint(06000);
	UpdateInodeTimesUnlocked(inode, FILESYS_METADATA_CHANGED);
	return 0;
}

int Filesys::SetPermissionsPath(const char* path, const ProcessCredentials& credentials, vfs_dentry* cwd, uint64 cwd_identity, const file_permission_request_t& request, bool mode_change) {
	if (!path || !*path) return -ENOENT;
	OptionalSharedFileCopyLock copy_guard(true);
	MutexLocal guard(&vfs_lock);
	if (*path != '/' && !IsLinkedWorkingDirectory(cwd, cwd_identity)) return -ESTALE;
	vfs_dentry* entry = nullptr;
	const int status = ResolvePath(path, cwd, &credentials, entry);
	return status < 0 ? status : SetPermissionsUnlocked(entry->d_inode, credentials, request, mode_change);
}

int Filesys::SetPermissionsInode(const SharedPtr<vfs_inode>& inode, const ProcessCredentials& credentials, const file_permission_request_t& request, bool mode_change) {
	OptionalSharedFileCopyLock copy_guard(true);
	MutexLocal guard(&vfs_lock);
	return SetPermissionsUnlocked(inode, credentials, request, mode_change);
}

static bool HasChildMount(vfs_dentry* entry) {
	for (auto* child = entry->d_first_child; child; child = child->d_next_sibling)
		if (child->d_mounts || HasChildMount(child)) return true;
	return false;
}

static void _Prune_unlocked(vfs_dentry* dentry) {
	if (!dentry) return;
	vfs_dentry* child = dentry->d_first_child;
	while (child) {
		vfs_dentry* next = child->d_next_sibling;
		_Prune_unlocked(child);
		child = next;
	}
	if (dentry->d_inode) {
		if (dentry->d_inode->i_nlink_valid) {
			if ((dentry->d_inode->i_mode & I_TYPE_MASK) == I_DIRECTORY)
				reinterpret_cast<RootFsNode*>(dentry->d_inode->internal_handler)->entry = nullptr;
			RetireNameUnlocked(*dentry->d_inode);
		}
		dentry->d_inode->i_sb = nullptr;
		dentry->d_inode.reset();
	}
	delete dentry;
}

static vfs_dentry* _Create_unlocked(const char* pathname, stduint mode, vfs_dentry* base) {
	if (!pathname || pathname[0] == '\0') return nullptr;

	vfs_dentry* current = (pathname[0] == '/') ? vfs_root : base;
	if (!current) current = vfs_root;

	if (pathname[0] == '/') pathname++;

	while (*pathname) {
		while (*pathname == '/') pathname++;
		if (*pathname == '\0') break;

		const char* next_slash = pathname;
		while (*next_slash && *next_slash != '/') next_slash++;
		int len = next_slash - pathname;

		char part[VFS_MAX_FILENAME];
		if (len >= VFS_MAX_FILENAME) len = VFS_MAX_FILENAME - 1;
		MemCopyN(part, pathname, len);
		part[len] = '\0';

		vfs_dentry* next_d = lookup_dentry(current, part, len);
		if (!next_d) {
			if (current->d_inode && current->d_inode->i_nlink_valid && current->d_inode->i_nlink == ~uint32(0)) return nullptr;
			// Create the missing directory entry in the current filesystem (usually rootfs)
			if (!current->d_inode || !current->d_inode->i_sb || current->d_inode->i_sb->fs != &global_rootfs_driver) return nullptr;
			next_d = alloc_dentry(current, part);
			if (!next_d) return nullptr;
			auto inod = alloc_inode(current->d_inode->i_sb);
			inod->i_mode = InodeMode(*current->d_inode->i_sb, I_DIRECTORY); // Mount points are always directories
			if (!InitializeRootFsInode(*inod, next_d)) { KASSERT(DetachDentry(next_d)); delete next_d; return nullptr; } // RootFs: retain the directory entry through its handle.
			next_d->d_inode = inod;
			++current->d_inode->i_nlink;
			UpdateInodeTimesUnlocked(current->d_inode.get(), FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED);
		}

		// Crossing mount points if we are traversing
		if (next_d->d_mounts) current = next_d->d_mounts;
		else current = next_d;

		pathname = next_slash;
	}
	return current;
}

vfs_dentry* Filesys::Create(const char* pathname, stduint mode, vfs_dentry* base) {
	MutexLocal guard(&vfs_lock);
	return _Create_unlocked(pathname, mode, base);
}


bool Filesys::MountFilesys(FilesysTrait* fs, file_system_type* type, const char* target_path,
	DeviceNode* source_device_node, stduint device_id, VFSMountOwnership ownership,
	VFSMountPermissions permissions) {
	if (!fs) return false;
#ifdef _FILESYS_DATETIME
	fs->setTimeSource({
		[](datime_t& result, void*) -> bool {
			return Systime::GetDateTime(result);
		},
		nullptr
	});
#endif
	auto mount_state = MakeMountState(fs, ownership);
	if (!mount_state) return false;
	MutexLocal guard(&vfs_lock);
	vfs_dentry* target = _Index_unlocked(target_path, nullptr);
	if (!target) {
		// Auto-create intermediate directories in VFS if they don't exist
		target = _Create_unlocked(target_path, I_DIRECTORY, nullptr);
	}
	if (!target) return false;
	
	if (target->d_mounts) return false; // Already heavily mounted
	
	// Create new Superblock for the mount
	vfs_super_block* sb = new vfs_super_block();
	if (!sb) return false;
	sb->fs = fs;
	sb->mount_state = mount_state;
	sb->type = type;
	sb->device_id = device_id;
	sb->source_device_node = source_device_node;
	#if CONFIG_FILESYS_ISO9660
	if (type == &fs_iso9660) permissions.read_only = true;
	#endif
	#if CONFIG_FILESYS_UDF
	if (type == &fs_udf) permissions.read_only = true;
	#endif
	if (fs == &global_devtreefs_driver) permissions.read_only = true;
	sb->permissions = permissions;
	mount_state->read_only = permissions.read_only;
	mount_state->no_execute = permissions.no_execute;
	mount_state->no_set_id = permissions.no_set_id;
	// Create new root dentry for this mount
	vfs_dentry* s_root = alloc_dentry(nullptr, target->d_name);
	if (!s_root) { delete sb; return false; }
	s_root->d_inode = alloc_inode(sb);
	s_root->d_inode->i_mode = InodeMode(*sb, I_DIRECTORY);

	// Fetch the physical FS root directory handle into aligned storage
	stduint handle_size = 0;
	if (QueryHandleSize(fs, handle_size) < 0) { delete s_root; delete sb; return false; }
	auto root_handle = AllocateHandle(handle_size);
	if (!root_handle) { delete s_root; delete sb; return false; }
	FilesysSearchArgs root_args = { root_handle.get(), nullptr, nullptr, nullptr };
	void* root_handler = fs->search("/", &root_args);
	if (root_handler) {
		s_root->d_inode->handle_owner = root_handle;
		s_root->d_inode->internal_handler = root_handle.get();
	}
	
	sb->s_root = s_root;
	sb->next = super_blocks;
	super_blocks = sb;
	s_root->d_mounted_on = target; // Store reverse link for path reconstruction
	target->d_mounts = s_root;
	
	// Detect system root partition marker
	if (!system_virtual_root_path.getByteCount() && target_path) {
		String check_path = String::newFormat("%s/.mcca.root", target_path);
		if (_Index_unlocked(check_path.reference(), nullptr) != nullptr) {
			// The system program volume needs synthetic execute bits for applications and ELF interpreters; native modes still override them.
			if (sb->permissions.file_mode == 0644) sb->permissions.file_mode = 0755;
			system_virtual_root_path = target_path;
			#ifdef ARCH_NAME
			system_runtime_root_path = String::newFormat("%s/" ARCH_NAME, target_path);
			#else
			system_runtime_root_path = target_path;
			#endif
			ploginfo("[VFS] Detected .mcca.root, set virtual root: %s, runtime root: %s", target_path, system_runtime_root_path.reference());
		}
	}
	
	return true;
}

bool Filesys::Unmount(const char* target_path) {
	SharedPtr<VFSMountState> mount_state;
	{
		MutexLocal guard(&vfs_lock);
		vfs_dentry* target = _Index_unlocked(target_path, nullptr);
		if (target && !target->d_mounts && target->d_mounted_on) {
			target = target->d_mounted_on;
		}
		if (!target || !target->d_mounts) return false;

		vfs_dentry* s_root = target->d_mounts;
		if (HasChildMount(s_root)) return false;
		vfs_super_block* sb = s_root->d_inode->i_sb;
		mount_state = sb->mount_state;
		if (mount_state) mount_state->detached = true;

		// Remove from global superblock list.
		if (super_blocks == sb) {
			super_blocks = sb->next;
		}
		else {
			vfs_super_block* p = super_blocks;
			while (p && p->next != sb) p = p->next;
			if (p) p->next = sb->next;
		}

		// Detach the namespace before releasing its inode references.
		target->d_mounts = nullptr;
		_Prune_unlocked(s_root);
		delete sb;
	}
	// The backend is released here only when no detached inode still owns the mount state.
	mount_state.reset();
	return true;
}


file_system_type* Filesys::Mount(StorageTrait& storage, stduint dev, const char* target_path,
	DeviceNode* source_device_node, VFSMountPermissions permissions) {
	for (file_system_type* fs_type = registered_filesystems; fs_type; fs_type = fs_type->next) {
		// probe() checks sys_id and calls loadfs() internally; non-null means ready to mount
		FilesysTrait* fs = fs_type->probe(storage, dev);
		if (fs) {
			if (!Filesys::MountFilesys(fs, fs_type, target_path, source_device_node,
				dev, VFSMountOwnership::FilesystemAndStorage, permissions)) return nullptr;
			if (Filesys::GetSystemVirtualRootPath().getByteCount()) {
				#if (_MCCA & 0xFF00) == 0x8600
				if (Taskman::Locate(Task_FileSys)) {
					if (syssend_async(Task_FileSys, nullptr, 0,
						_IMM(FilemanMsg::INITIALIZE_FREETYPE))) {
						plogwarn("[VFS] failed to queue FreeType initialization");
					}
				}
				#endif
				if (Taskman::Locate(Task_Init) && Taskman::Locate(Task_Devsman)) {
					if (syssend_async(Task_Devsman, nullptr, 0,
						_IMM(DevsmanMsg::LOAD_DRIVER_DIRECTORY))) {
						plogwarn("[VFS] failed to queue driver directory scan");
					}
				}
			}
			return fs_type;
		}
	}
	return nullptr;
}

struct PathHarvest {
	char name[256] = {};
	bool is_dir = false;
	PathHarvest* next = nullptr;
};

struct EnumContext {
	ProcessBlock* pb;
	void* buffer_addr;        // User-space address of dirent_t array, or kernel address for RING_M
	stduint max_count;        // Maximum number of entries to read
	uint64 skip_count;       // Entries to skip (file->f_pos)
	uint64 current_idx;      // Current item being enumerated in VFS call
	stduint filled_count;     // Number of entries successfully copied to user space or a kernel buffer
	bool copy_failed;
	bool kernel_buffer;
};
static EnumContext g_enum_cxt;

static void enumer_buffer_callback(void* is_dir, void* name) {
	if (g_enum_cxt.copy_failed ||
		g_enum_cxt.filled_count >= g_enum_cxt.max_count) return;

	// Check if we need to skip this entry
	if (g_enum_cxt.current_idx < g_enum_cxt.skip_count) {
		g_enum_cxt.current_idx++;
		return;
	}

	g_enum_cxt.current_idx++;

	dirent_t kde;
	kde.is_dir = (stduint)is_dir;
	// Copy name and terminate it safely
	stduint name_len = StrLength((const char*)name);
	if (name_len >= 64) name_len = 63;
	MemCopyN(kde.name, (const char*)name, name_len);
	kde.name[name_len] = '\0';

	// Copy to user space memory or a RING_M kernel buffer
	stduint offset = g_enum_cxt.filled_count * sizeof(dirent_t);
	if (MccaMemCopyPPrepared((void*)((stduint)g_enum_cxt.buffer_addr + offset),
		g_enum_cxt.kernel_buffer ? nullptr : g_enum_cxt.pb,
		g_enum_cxt.kernel_buffer, &kde, nullptr, true,
		sizeof(dirent_t)) != sizeof(dirent_t)) {
		g_enum_cxt.copy_failed = true;
		return;
	}

	g_enum_cxt.filled_count++;
}

static PathHarvest** g_harvest_tail = nullptr;

static void tree_callback(void* is_dir, void* name) {
	if (!g_harvest_tail) return;
	PathHarvest* n = new PathHarvest();
	if (!n) return;
	StrCopy(n->name, (const char*)name);
	n->is_dir = (bool)(stduint)is_dir;
	n->next = nullptr;
	*g_harvest_tail = n;
	g_harvest_tail = &n->next;
}

void vfs_tree_physical(FilesysTrait* fs, const char* path, int depth) {
	if (depth > 6) return; // Hard depth limit for kernel stack safety

	PathHarvest* head = nullptr;
	PathHarvest** old_tail = g_harvest_tail;
	g_harvest_tail = &head;

	stduint handle_size = 0;
	if (QueryHandleSize(fs, handle_size) < 0) { g_harvest_tail = old_tail; return; }
	auto handle = AllocateHandle(handle_size);
	if (!handle) { g_harvest_tail = old_tail; return; }
	FilesysSearchArgs args = { handle.get(), nullptr, nullptr, nullptr };
	void* handler = fs->search(path, &args);
	if (handler) {
		fs->enumer(handler, (_tocall_ft)tree_callback);
	}

	g_harvest_tail = old_tail; // Restore global state for recursion safety

	PathHarvest* curr = head;
	int count = 0;
	while (curr) {
		PathHarvest* next = curr->next;

		// If we exceed display limit, DO NOT break immediately. 
		// We MUST continue iterating just to delete the remaining nodes to prevent memory leak!
		if (++count > 100) {
			plogwarn("vfs_tree_physical: Exceeded display limit\n\r");
			free(curr);
			curr = next;
			continue;
		}

		// Trim trailing spaces for FAT 8.3 compatibility
		// FAT returns names like ".       ". We must trim to "." before comparing
		int nlen = 0;
		while (curr->name[nlen] != '\0') nlen++;
		while (nlen > 0 && curr->name[nlen - 1] == ' ') {
			curr->name[nlen - 1] = '\0';
			nlen--;
		}

		// Now it safely filters out "." and ".."
		if (StrCompare(curr->name, ".") && StrCompare(curr->name, "..")) {
			for (int i = 0; i < depth; i++) Console.OutFormat("  ");
			Console.OutFormat("|- %s\n\r", curr->name);

			if (curr->is_dir) {
				char* subpath = new char[512];
				if (subpath) {
					if (!StrCompare(path, "/")) {
						String(subpath, 512).Format("/%s", curr->name);
					}
					else {
						String(subpath, 512).Format("%s/%s", path, curr->name);
					}
					vfs_tree_physical(fs, subpath, depth + 1);
					free(subpath);
				}
			}
		}

		// Safely delete processed node
		free(curr);
		curr = next;
	}
}

void vfs_tree_node(uni::OstreamTrait& os, vfs_dentry* node, int depth, bool mount_expand) {
	if (!node) return;
	
	for (int i = 0; i < depth; i++) {
		os.OutFormat("  ");
	}
	
	os.OutFormat("|- %s", node->d_name[0] ? node->d_name : "/");
	if (node->d_mounts) {
		const char* type_name = "unknown/internal";
		if (node->d_mounts->d_inode && node->d_mounts->d_inode->i_sb && node->d_mounts->d_inode->i_sb->type) {
			type_name = node->d_mounts->d_inode->i_sb->type->name;
		}
		os.OutFormat(" (Mount: %s)\n\r", type_name);
		// Recurse into physical filesystem if mounted
		if (mount_expand && node->d_mounts->d_inode && node->d_mounts->d_inode->i_sb && node->d_mounts->d_inode->i_sb->fs) {
			vfs_tree_physical(node->d_mounts->d_inode->i_sb->fs, "/", depth + 1);
		}

		vfs_tree_node(os, node->d_mounts->d_first_child, depth + 1, mount_expand);
	} else {
		os.OutFormat("\n\r");
		vfs_tree_node(os, node->d_first_child, depth + 1, mount_expand);
	}
	
	vfs_tree_node(os, node->d_next_sibling, depth, mount_expand);
}

void Filesys::Tree(uni::OstreamTrait& os, bool mount_expand) {
	MutexLocal guard(&vfs_lock);
	os.OutFormat("VFS Virtual Tree Structure:\n\r");
	vfs_tree_node(os, vfs_root, 0, mount_expand);
}

// Hold vfs_lock until the authorized inode is retained, so later loading uses the same file.
int Filesys::OpenExecutable(const char* pathname, vfs_file** out_file,
	const ProcessCredentials& credentials, vfs_dentry* base, uint64 cwd_identity,
	ProcessCredentials* next_credentials, uint64* content_version) {
	if (!out_file) return -EINVAL;
	*out_file = nullptr;
	MutexLocal guard(&vfs_lock);
	if (pathname && *pathname != '/' && !IsLinkedWorkingDirectory(base, cwd_identity))
		return -ESTALE;
	vfs_dentry* entry = nullptr;
	const int status = ResolvePath(pathname, base, &credentials, entry);
	if (status < 0) return status;
	if (!entry->d_inode || (entry->d_inode->i_mode & I_TYPE_MASK) != I_REGULAR)
		return -EACCES;
	if (entry->d_inode->mount_state && entry->d_inode->mount_state->no_execute) return -EACCES;
	// Execution requires x; the kernel's ELF reader does not require the caller to have r.
	if (!MayAccess(*entry->d_inode, &credentials, AccessExecute)) return -EACCES;
	if (!GetInodeFilesystem(entry->d_inode.get())) return -ENOENT;
	auto* file = new vfs_file();
	if (!file) return -ENOMEM;
	file->f_inode = entry->d_inode;
	file->f_mode = O_RDONLY;
	if (next_credentials) {
		*next_credentials = credentials;
		if (entry->d_inode->mount_state && !entry->d_inode->mount_state->no_set_id) {
			if (entry->d_inode->i_mode & 04000) {
				if (entry->d_inode->i_uid > UID_MAX) { delete file; return -EOVERFLOW; }
				next_credentials->efct.uid = entry->d_inode->i_uid;
			}
			if (entry->d_inode->i_mode & 02000) {
				if (entry->d_inode->i_gid > GID_MAX) { delete file; return -EOVERFLOW; }
				next_credentials->efct.gid = entry->d_inode->i_gid;
			}
		}
		next_credentials->save = next_credentials->efct;
	}
	if (content_version) *content_version = entry->d_inode->content_version;
	*out_file = file;
	return 0;
}

// Compute a retained-file grant without repeating pathname or UID checks for an already opened descriptor.
int Filesys::GetMappingPermissions(vfs_file* file, int open_mode, bool shared, stduint& allowed) {
	allowed = 0;
	MutexLocal guard(&vfs_lock);
	if (!file || !file->f_inode) return -EBADF;
	const int access = open_mode & O_ACCMODE;
	if (access != O_RDONLY && access != O_RDWR) return -EACCES;
	auto& inode = *file->f_inode;
	if ((inode.i_mode & I_TYPE_MASK) != I_REGULAR) return -ENODEV;
	if (!inode.mount_state || !inode.mount_state->filesystem) return -ENODEV;
	allowed = PROT_READ;
	if (!shared || (access == O_RDWR && !inode.mount_state->read_only &&
		inode.mount_state->filesystem->getFaultState() == FilesysFaultState::Healthy)) allowed |= PROT_WRITE;
	if (!inode.mount_state->no_execute) allowed |= PROT_EXEC;
	return 0;
}

int Filesys::Open(const char* pathname, int flags, vfs_file** out_file, vfs_dentry* base,
	const ProcessCredentials* credentials, uint64 cwd_identity, const FilesysCreateAttributes* creation, const SharedPtr<vfs_file>& directory) {
	if (!out_file) return -EINVAL;
	*out_file = nullptr;
	const int mode = flags & O_ACCMODE;
	if (mode == O_ACCMODE) return -EINVAL;
	const stduint access = mode == O_RDONLY ? AccessRead :
		mode == O_WRONLY ? AccessWrite : AccessRead | AccessWrite;
	// Serialize truncation with shared-file copying before taking vfs_lock.
	OptionalWriteRequestLock request_guard(flags & O_TRUNC);
	OptionalSharedFileCopyLock copy_guard(flags & O_TRUNC);
	MutexLocal guard(&vfs_lock);
	const int base_status = ResolveDirectoryAt(pathname, directory, base, cwd_identity);
	if (base_status < 0) return base_status;
	if (credentials && pathname && *pathname != '/' &&
		!IsLinkedWorkingDirectory(base, cwd_identity)) return -ESTALE;
	vfs_dentry* dentry = nullptr;
	auto missing_name = uni::make_unique<char[]>(VFS_MAX_FILENAME);
	if (!missing_name) return -ENOMEM;
	vfs_dentry* missing_parent = nullptr;
	const int lookup = ResolvePath(pathname, base, credentials, dentry,
		!((flags & O_CREAT) && (flags & O_EXCL)), &missing_parent, missing_name.get());
	// Only an absent entry is eligible for creation.
	if (lookup < 0 && (lookup != -ENOENT || !(flags & O_CREAT))) return lookup;
	uni::UniquePtr<vfs_file> file(new vfs_file());
	if (!file) return -ENOMEM;

	if (lookup == 0) {
		if (!dentry->d_inode) return -ENOENT;
		auto& inode = *dentry->d_inode;
		const stduint type = inode.i_mode & I_TYPE_MASK;
		if ((flags & O_CREAT) && (flags & O_EXCL)) return -EEXIST;
		// O_DIRECTORY: If pathname refers to a non-directory file, open() shall fail.
		if ((flags & O_DIRECTORY) && type != I_DIRECTORY) return -ENOTDIR;
		if ((access & AccessWrite) && type == I_DIRECTORY) return -EISDIR;
		if ((access & AccessWrite) && inode.i_sb && inode.i_sb->permissions.read_only)
			return -EROFS;
		if ((access & AccessWrite) && type == I_REGULAR) {
			auto* fs = GetInodeFilesystem(&inode);
			if (fs && fs->getFaultState() != FilesysFaultState::Healthy) return -EIO;
		}
		if (!MayAccess(inode, credentials, access)) return -EACCES;
		// O_TRUNC only applies to regular files, never device nodes or FIFOs.
		if ((flags & O_TRUNC) && (access & AccessWrite) && type == I_REGULAR) {
			const int status = TruncateInode(&inode, 0, credentials);
			if (status < 0) return status;
		}
		file->f_inode = dentry->d_inode;
	}
	else {
		vfs_dentry* parent = nullptr;
		const char* name = nullptr;
		if (!missing_parent) return -ENOENT;
		parent = missing_parent;
		name = missing_name.get();
		if (!parent->d_inode || (parent->d_inode->i_mode & I_TYPE_MASK) != I_DIRECTORY)
			return -ENOTDIR;
		auto* sb = parent->d_inode->i_sb;
		if (!sb || !sb->fs) return -ENOENT;
		if (sb->permissions.read_only) return -EROFS;
		if (sb->fs->getFaultState() != FilesysFaultState::Healthy) return -EIO;
		if (!MayAccess(*parent->d_inode, credentials, AccessWrite | AccessSearch))
			return -EACCES;

		const stduint type = flags & O_DIRECTORY ? I_DIRECTORY : I_REGULAR;
		if (type == I_DIRECTORY && (access & AccessWrite)) return -EISDIR;
		if (type == I_DIRECTORY && parent->d_inode->i_nlink_valid && parent->d_inode->i_nlink == ~uint32(0)) return -EMLINK;
		auto inode = alloc_inode(sb);
		// Parent permissions authorize creation; the new mode applies to later opens, not the initial fd.
		FilesysCreateAttributes attributes;
		attributes.uid = credentials ? credentials->efct.uid : sb->permissions.uid;
		attributes.gid = credentials ? credentials->efct.gid : sb->permissions.gid;
		attributes.mode = creation ? creation->mode & 0777 : InodeMode(*sb, type) & 0777;
		if (parent->d_inode->i_mode & 02000) {
			attributes.gid = parent->d_inode->i_gid;
			if (type == I_DIRECTORY) attributes.mode |= 02000;
		}
		inode->i_mode = InodeMode(*sb, type);
		dentry = alloc_dentry(nullptr, name);
		if (!dentry) return -ENOMEM;

		// Pass only the leaf name and the parent directory handle to the backend.
		FilesysCreateParameter parameter;
		parameter.handler = parent->d_inode->handle_owner;
		parameter.attributes = &attributes;
		if (!sb->fs->create(name, flags, parameter)) {
			delete dentry;
			return -(sb->fs->error == FilesysError::Success ? EIO : Filesys::GetErrorNumber(sb->fs->error));
		}
		inode->handle_owner = parameter.handler;
		inode->internal_handler = inode->handle_owner.get();
		if (sb->fs == &global_rootfs_driver) {
			auto* node = reinterpret_cast<RootFsNode*>(parameter.handler.get());
			node->entry = type == I_DIRECTORY ? dentry : nullptr;
			inode->i_nlink = type == I_DIRECTORY ? 2 : 1;
			inode->i_nlink_valid = true;
			inode->i_uid = attributes.uid;
			inode->i_gid = attributes.gid;
			inode->i_mode = type | attributes.mode;
		}
		dentry->d_inode = inode;
		AppendDentry(parent, dentry);
		UpdateInodeTimesUnlocked(parent->d_inode.get(), FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED);
		if (type == I_DIRECTORY && parent->d_inode->i_nlink_valid) ++parent->d_inode->i_nlink;
		UpdateInodeTimesUnlocked(inode.get(), FILESYS_METADATA_ACCESSED | FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED);
		file->f_inode = inode;
	}
	file->f_directory = (dentry->d_inode->i_mode & I_TYPE_MASK) == I_DIRECTORY ? dentry : nullptr;
	file->f_mode = flags;
	
	// O_APPEND: The file offset shall be set to the end of the file prior to each write.
	if (flags & O_APPEND) {
		file->f_pos = file->f_inode->i_size;
	} else {
		file->f_pos = 0;
	}
	*out_file = file.release();
	return 0;
}

int Filesys::Read(vfs_file* file, void* buf, stduint count) {
	if (!file || !file->f_inode) return -1;
	if ((file->f_inode->i_mode & I_TYPE_MASK) == I_NAMED_PIPE) {
		return Filesys::ReadPipe(file, buf, count);
	}
	if ((file->f_inode->i_mode & I_TYPE_MASK) == I_SOCK) {
		auto* socket = Filesys::GetSocket(file);
		if (!socket) return -1;
		const stduint io_flags = (file->f_mode & O_NONBLOCK) ? 0 : syscall_net_io_flag_wait;
		return Filesys::RecvSocket(file, buf, count, nullptr, nullptr, io_flags);
	}
	#if CONFIG_ENABLE_MMU
	if ((file->f_inode->i_mode & I_TYPE_MASK) == I_REGULAR) {
		return ReadCachedRegularFile(file, buf, count);
	}
	#endif
	MutexLocal guard(&vfs_lock);
	FilesysTrait* fs = GetInodeFilesystem(file->f_inode.get());
	if (!fs) return -1;
	if (fs == &global_devfs) {
		if (auto* node = DevFs::GetDeviceNode(file->f_inode->internal_handler)) {
			if (uint64(stduint(file->f_pos)) != file->f_pos) return -EOVERFLOW;
			const stdsint bytes = Devsman::Read(node, buf, count, stduint(file->f_pos));
			if (bytes > 0) file->f_pos += stduint(bytes);
			return bytes;
		}
	}
	
	stduint bytes = fs->readfl(file->f_inode->internal_handler, Slice64 { file->f_pos, count }, (byte*)buf);
	const auto read_error = fs->error;
	if (!bytes && read_error != FilesysError::Success) return -Filesys::GetErrorNumber(read_error);
	file->f_pos += bytes;
	if (bytes) UpdateInodeTimesUnlocked(file->f_inode.get(), FILESYS_METADATA_ACCESSED);
	return bytes;
}

int Filesys::Write(vfs_file* file, const void* buf, stduint count, bool request_locked, const ProcessCredentials* credentials) {
	if (!file || !file->f_inode) return -1;
	if ((file->f_inode->i_mode & I_TYPE_MASK) == I_NAMED_PIPE) {
		return Filesys::WritePipe(file, buf, count);
	}
	if ((file->f_inode->i_mode & I_TYPE_MASK) == I_SOCK) {
		auto* socket = Filesys::GetSocket(file);
		if (!socket) return -1;
		return Filesys::SendSocket(file, buf, count, nullptr);
	}
	const bool regular = (file->f_inode->i_mode & I_TYPE_MASK) == I_REGULAR;
	OptionalWriteRequestLock request_guard(regular && !request_locked);
	OptionalSharedFileCopyLock copy_guard(regular);
	MutexLocal guard(&vfs_lock);
	#if CONFIG_ENABLE_MMU
	if (regular && count && ExecutableFilePinned(file->f_inode.get())) return -1;
	#endif
	FilesysTrait* fs = GetInodeFilesystem(file->f_inode.get());
	if (!fs) return -1;
	if (regular && !count) return 0;
	if (regular && fs->getFaultState() != FilesysFaultState::Healthy) return -EIO;
	if (fs == &global_devfs) {
		if (auto* node = DevFs::GetDeviceNode(file->f_inode->internal_handler)) {
			if (uint64(stduint(file->f_pos)) != file->f_pos) return -EOVERFLOW;
			const stdsint bytes = Devsman::Send(node, buf, count, stduint(file->f_pos));
			if (bytes > 0) file->f_pos += stduint(bytes);
			return bytes;
		}
	}

	if (regular && count && credentials && credentials->efct.uid) {
		const int cleared = ClearSetIdForWrite(file->f_inode.get());
		if (cleared < 0) return cleared;
	}

	if (regular && (file->f_mode & O_APPEND)) file->f_pos = file->f_inode->i_size;
	if (regular && (file->f_pos > uint64(INT64_MAX) || uint64(count) > uint64(INT64_MAX) - file->f_pos)) return -EFBIG;
	const uint64 write_position = file->f_pos;
	const uint64 old_size = file->f_inode->i_size;
	const bool fill_gap = regular && count && write_position > old_size;
	#if CONFIG_ENABLE_MMU
	if (fill_gap && !PrepareSharedFileTruncate(file->f_inode.get())) return -1;
	if (regular && !PrepareSharedFileWrite(file->f_inode.get(), write_position,
		count)) return -1;
	#endif
	if (fill_gap) {
		// Do not expose stale backend sectors when a regular-file write skips EOF.
		if (!fs->truncate(file->f_inode->internal_handler, write_position))
			return -(fs->error == FilesysError::Overflow ? EFBIG : fs->error == FilesysError::Success ? EIO : Filesys::GetErrorNumber(fs->error));
		#if CONFIG_ENABLE_MMU
		CompleteSharedFileTruncate(file->f_inode.get(), old_size, write_position);
		#endif
		file->f_inode->i_size = write_position;
		UpdateInodeTimesUnlocked(file->f_inode.get(), FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED);
		AdvanceContentVersion(file->f_inode.get());
	}
	stduint bytes = fs->writfl(file->f_inode->internal_handler, Slice64 { file->f_pos, count }, (const byte*)buf);
	const auto write_error = fs->error;
	if (!bytes && write_error != FilesysError::Success) return -(regular && write_error == FilesysError::Overflow ? EFBIG : Filesys::GetErrorNumber(write_error));
	if (bytes) UpdateInodeTimesUnlocked(file->f_inode.get(), FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED);
	if (!bytes && fs->getFaultState() != FilesysFaultState::Healthy) {
		if (fill_gap) AdvanceContentVersion(file->f_inode.get());
		return -EIO;
	}
	if (bytes > count || uint64(bytes) > UINT64_MAX - write_position) {
		if (fill_gap) AdvanceContentVersion(file->f_inode.get());
		return -1;
	}
	#if CONFIG_ENABLE_MMU
	if (regular && bytes) {
		if (write_position + bytes > file->f_inode->i_size)
			CompleteSharedFileTruncate(file->f_inode.get(), file->f_inode->i_size,
				write_position + bytes);
		UpdateSharedFilePages(file->f_inode.get(), write_position,
			(const byte*)buf, bytes);
	}
	#endif
	file->f_pos += bytes;
	if (file->f_pos > file->f_inode->i_size) {
		file->f_inode->i_size = file->f_pos;
	}
	if (regular && (bytes || fill_gap)) {
		AdvanceContentVersion(file->f_inode.get());
	}
	return bytes;
}

int Filesys::Truncate(vfs_file* file, uint64 size, const ProcessCredentials* credentials) {
	if (!file || !file->f_inode) return -EBADF;
	OptionalWriteRequestLock request_guard(true);
	OptionalSharedFileCopyLock copy_guard(true);
	MutexLocal guard(&vfs_lock);
	int mode = file->f_mode & O_ACCMODE;
	if (mode != O_WRONLY && mode != O_RDWR) return -EINVAL;
	return TruncateInode(file->f_inode.get(), size, credentials);
}

// POSIX truncate: https://pubs.opengroup.org/onlinepubs/9799919799/functions/truncate.html.
int Filesys::TruncatePath(const char* path, uint64 size, const ProcessCredentials& credentials, vfs_dentry* base, uint64 identity) {
	OptionalWriteRequestLock request_guard(true);
	OptionalSharedFileCopyLock copy_guard(true);
	MutexLocal guard(&vfs_lock);
	if (path && *path != '/' && !IsLinkedWorkingDirectory(base, identity)) return -ESTALE;
	vfs_dentry* entry = nullptr;
	const int lookup = ResolvePath(path, base, &credentials, entry);
	if (lookup < 0) return lookup;
	if (!entry->d_inode) return -ENOENT;
	if (!MayAccess(*entry->d_inode, &credentials, AccessWrite)) return -EACCES;
	return TruncateInode(entry->d_inode.get(), size, &credentials);
}

// POSIX access uses real IDs unless AT_EACCESS selects effective IDs.
int Filesys::AccessAt(const char* path, int mode, int flags, const SharedPtr<vfs_file>& directory,
	const ProcessCredentials& credentials, vfs_dentry* base, uint64 identity) {
	if ((mode & ~7) || (flags & ~AT_EACCESS)) return -EINVAL;
	auto checked = credentials;
	if (!(flags & AT_EACCESS)) checked.efct = checked.real;
	MutexLocal guard(&vfs_lock);
	const int selected = ResolveDirectoryAt(path, directory, base, identity);
	if (selected < 0) return selected;
	if (*path != '/' && !IsLinkedWorkingDirectory(base, identity)) return -ESTALE;
	vfs_dentry* entry = nullptr;
	const int lookup = ResolvePath(path, base, &checked, entry);
	if (lookup < 0) return lookup;
	if (!entry->d_inode) return -ENOENT;
	const auto& inode = *entry->d_inode;
	if ((mode & 2) && inode.mount_state && inode.mount_state->read_only) return -EROFS;
	if (mode & 2) {
		auto* fs = GetInodeFilesystem(entry->d_inode.get());
		if (!fs) return -EIO;
		FilesysPermissionResult native;
		if (!fs->permit(inode.internal_handler, native)) {
			if (native.status != FilesysPermissionStatus::Unsupported) return PermissionError(native.status);
		}
		else if (native.fields.mode && native.mode_mask != 07777 &&
			(native.mode_mask & 0222) == 0222 && !(native.mode & 0222)) return -EACCES;
	}
	if ((mode & 1) && (inode.i_mode & I_TYPE_MASK) == I_REGULAR) {
		if (inode.mount_state && inode.mount_state->no_execute) return -EACCES;
		if (!checked.efct.uid && !(inode.i_mode & 0111)) return -EACCES;
	}
	return MayAccess(inode, &checked, stduint(mode)) ? 0 : -EACCES;
}

#ifdef _FILESYS_DATETIME
bool Filesys::GetInfo(vfs_file* file, FilesysFileInfo& info) {
	if (!file || !file->f_inode) return false;
	MutexLocal guard(&vfs_lock);
	FilesysTrait* fs = GetInodeFilesystem(file->f_inode.get());
	if (!fs || file->f_inode->is_unlinked) return false;
	return fs->proper(file->f_inode->internal_handler, (stduint)FilesysCmd::FS_CMD_GET_INFO, &info);
}
#endif

stdsint Filesys::Ctrl(vfs_file* file, stduint cmd, void* args) {
	if (!file || !file->f_inode) return -1;
	MutexLocal guard(&vfs_lock);
	if (GetInodeFilesystem(file->f_inode.get()) != &global_devfs) return -1;
	auto* node = DevFs::GetDeviceNode(file->f_inode->internal_handler);
	return node ? Devsman::Ctrl(node, cmd, args, file->f_mode) : -1;
}

int Filesys::Close(vfs_file* file) {
	if (!file || !file->f_inode) return -1;
	if ((file->f_inode->i_mode & I_TYPE_MASK) == I_NAMED_PIPE) {
		return Filesys::ClosePipe(file);
	}
	if ((file->f_inode->i_mode & I_TYPE_MASK) == I_SOCK) {
		return Filesys::CloseSocket(file);
	}
	SharedPtr<vfs_inode> inode;
	{
		MutexLocal guard(&vfs_lock);
		inode = static_cast<SharedPtr<vfs_inode>&&>(file->f_inode);
		inode.reset();
	}
	delete file;
	return 0;
}

int Filesys::Enumer(vfs_file* file, void* buf, stduint count, ProcessBlock* pb) {
	if (!file || !file->f_inode) {
		plogwarn("[Enumer] file inode unavailable pid=%u", pb ? pb->pid : 0);
		return -1;
	}
	if ((file->f_inode->i_mode & I_TYPE_MASK) != I_DIRECTORY) return -ENOTDIR;
	if ((file->f_mode & O_ACCMODE) == O_WRONLY) return -EBADF;
	if (count == 0) return 0;
	#if CONFIG_ENABLE_MMU
	if (!pb || !buf || count > ~_IMM0 / sizeof(dirent_t) ||
		(stduint)buf > ~_IMM0 - count * sizeof(dirent_t) ||
		(pb->ring != RING_M && !PrepareUserBuffer(pb, (stduint)buf,
			count * sizeof(dirent_t), true))) {
		plogwarn("[Enumer] buffer preparation failed pid=%u ring=%u addr=%[x] count=%u",
			pb ? pb->pid : 0, pb ? pb->ring : 0, (stduint)buf, count);
		return -1;
	}
	#endif
	MutexLocal guard(&vfs_lock);
	FilesysTrait* fs = GetInodeFilesystem(file->f_inode.get());
	if (!fs) {
		plogwarn("[Enumer] filesystem unavailable pid=%u", pb ? pb->pid : 0);
		return -1;
	}
	if (file->f_inode->is_unlinked) { file->f_enum_state.mark_finished(); return 0; }
	file->f_enum_state.begin(count);

	g_enum_cxt.pb = pb;
	g_enum_cxt.buffer_addr = buf;
	// Kernel services supply kernel buffers; other rings need prepared user pages.
	g_enum_cxt.kernel_buffer = pb && pb->ring == RING_M;
	g_enum_cxt.max_count = count;
	g_enum_cxt.skip_count = 0;
	g_enum_cxt.current_idx = 0;
	g_enum_cxt.filled_count = 0;
	g_enum_cxt.copy_failed = false;

	if (fs->enumer(file->f_inode->internal_handler, (_tocall_ft)enumer_buffer_callback, &file->f_enum_state))
		UpdateInodeTimesUnlocked(file->f_inode.get(), FILESYS_METADATA_ACCESSED);

	file->f_pos = file->f_enum_state.position;
	if (g_enum_cxt.copy_failed)
		plogwarn("[Enumer] result copy failed pid=%u addr=%[x] filled=%u",
			pb ? pb->pid : 0, (stduint)buf, g_enum_cxt.filled_count);
	return g_enum_cxt.copy_failed ? -1 : int(g_enum_cxt.filled_count);
}

struct FullEnumHarvest {
	char name[VFS_MAX_FILENAME] = {};
	int error = 0;
	bool seen = false;
};
static FullEnumHarvest* full_enum_harvest = nullptr;

// Harvest first, then resolve metadata after enumer() returns to avoid re-entering the backend.
static void HarvestFullEntry(void*, void* value) {
	auto* result = full_enum_harvest;
	if (!result || result->seen || result->error) return;
	const char* name = static_cast<const char*>(value);
	if (!name || !*name) { result->error = -EIO; return; }
	if (StrLength(name) >= VFS_MAX_FILENAME) { result->error = -ENAMETOOLONG; return; }
	StrCopy(result->name, name);
	result->seen = true;
}

// The caller holds the open description's position_lock.
int Filesys::EnumerFull(vfs_file* file, directory_entry_full_t& result) {
	if (!file || !file->f_inode) return -EBADF;
	MutexLocal guard(&vfs_lock);
	auto inode = file->f_inode;
	if ((inode->i_mode & I_TYPE_MASK) != I_DIRECTORY) return -ENOTDIR;
	if ((file->f_mode & O_ACCMODE) == O_WRONLY) return -EBADF;
	if (inode->is_unlinked) return 0;
	if (!inode->i_sb || !file->f_directory || file->f_directory->d_inode.get() != inode.get()) return -ESTALE;
	auto* fs = GetInodeFilesystem(inode.get());
	if (!fs) return -EIO;
	auto saved = uni::make_unique<FilesysEnumState>(file->f_enum_state);
	auto harvest = uni::make_unique<FullEnumHarvest>();
	if (!saved || !harvest) return -ENOMEM;
	file->f_enum_state.begin(1);
	full_enum_harvest = harvest.get();
	const bool enumerated = fs->enumer(inode->internal_handler, (_tocall_ft)HarvestFullEntry, &file->f_enum_state);
	if (enumerated) UpdateInodeTimesUnlocked(inode.get(), FILESYS_METADATA_ACCESSED);
	full_enum_harvest = nullptr;
	if (!enumerated || harvest->error) {
		file->f_enum_state = *saved;
		return harvest->error ? harvest->error : -EIO;
	}
	if (!harvest->seen) {
		file->f_pos = file->f_enum_state.position;
		return 0;
	}
	auto* parent = file->f_directory;
	vfs_dentry* child = nullptr;
	int status = 0;
	if (!StrCompare(harvest->name, ".")) child = parent;
	else if (!StrCompare(harvest->name, "..")) child = parent->d_parent ? parent->d_parent : parent;
	else status = LookupChild(parent, harvest->name, int(StrLength(harvest->name)), child);
	if (status < 0 || !child || !child->d_inode) {
		file->f_enum_state = *saved;
		return status < 0 ? status : -EIO;
	}
	MemSet(&result, 0, sizeof(result));
	result.ino = child->d_inode->i_no;
	result.next_cookie = file->f_enum_state.position;
	result.type = byte((child->d_inode->i_mode & I_TYPE_MASK) >> 12);
	StrCopy(result.name, harvest->name);
	file->f_pos = file->f_enum_state.position;
	return 1;
}

static void DiscardDirectoryEntry(void*, void*) {}

// Rebuild the backend cursor by replaying entries, not by assigning position to an empty cursor.
int Filesys::DirectoryPosition(vfs_file* file, bool set, uint64& cookie) {
	if (!file || !file->f_inode) return -EBADF;
	MutexLocal guard(&vfs_lock);
	if ((file->f_inode->i_mode & I_TYPE_MASK) != I_DIRECTORY) return -ENOTDIR;
	if ((file->f_mode & O_ACCMODE) == O_WRONLY) return -EBADF;
	if (set) {
		if (cookie > uint64(~stduint(0))) return -EOVERFLOW;
		if (!file->f_inode->is_unlinked && (!file->f_inode->i_sb || !file->f_directory)) return -ESTALE;
		if (file->f_inode->is_unlinked && cookie) return -EINVAL;
		auto saved = uni::make_unique<FilesysEnumState>(file->f_enum_state);
		if (!saved) return -ENOMEM;
		file->f_enum_state = {};
		if (cookie) {
			auto* fs = GetInodeFilesystem(file->f_inode.get());
			file->f_enum_state.begin(stduint(cookie));
			if (!fs || !fs->enumer(file->f_inode->internal_handler, (_tocall_ft)DiscardDirectoryEntry, &file->f_enum_state)) {
				file->f_enum_state = *saved;
				return -EIO;
			}
			if (file->f_enum_state.position != cookie) {
				file->f_enum_state = *saved;
				return -EINVAL;
			}
		}
		file->f_pos = stduint(cookie);
	}
	else cookie = file->f_enum_state.position;
	return 0;
}

bool Filesys::Remove(const char* pathname, vfs_dentry* base,
	const ProcessCredentials* credentials, uint64 cwd_identity) {
	return Unlink(pathname, base, credentials, cwd_identity) == 0;
}

int Filesys::Unlink(const char* pathname, vfs_dentry* base,
	const ProcessCredentials* credentials, uint64 cwd_identity, const SharedPtr<vfs_file>& directory) {
	if (!pathname || !*pathname) return -ENOENT;
	MutexLocal guard(&vfs_lock);
	const int selected = ResolveDirectoryAt(pathname, directory, base, cwd_identity);
	if (selected < 0) return selected;
	if (credentials && pathname && *pathname != '/' &&
		!IsLinkedWorkingDirectory(base, cwd_identity)) return -ESTALE;
	vfs_dentry* dentry = nullptr;
	const int lookup = ResolveEntryPath(pathname, base, credentials, dentry);
	if (lookup < 0) return lookup;
	if (!dentry->d_inode) return -ENOENT;
	if (!dentry->d_parent || dentry->d_mounts || dentry->d_mounted_on) return -EBUSY;
	if ((dentry->d_inode->i_mode & I_TYPE_MASK) == I_DIRECTORY) return -EISDIR;
	if ((dentry->d_inode->i_mode & I_TYPE_MASK) != I_REGULAR && (dentry->d_inode->i_mode & I_TYPE_MASK) != I_LNK) return -ENOTSUP;
	// Unlink changes the parent directory entry, so its permissions govern removal.
	if (!dentry->d_parent->d_inode ||
		!MayAccess(*dentry->d_parent->d_inode, credentials, AccessWrite | AccessSearch))
		return -EACCES;
	if (!MayRemoveStickyEntry(*dentry->d_parent->d_inode, *dentry->d_inode, credentials))
		return -EPERM;

	auto inode = dentry->d_inode;
	if (!inode->i_sb) return -ESTALE;
	if (inode->i_sb->permissions.read_only) return -EROFS;
	FilesysTrait* fs = GetInodeFilesystem(inode.get());
	char relative_path[256];
	if (!fs) return -EIO;
	if (!BuildMountRelativePath(dentry, relative_path, sizeof(relative_path))) return -ENAMETOOLONG;
	const int metadata_status = RefreshInodeMetadataUnlocked(inode.get());
	if (metadata_status < 0) return metadata_status;
	if (fs->getFaultState() != FilesysFaultState::Healthy) return -EIO;
	if (!PrepareReclaimUnlocked(*inode)) return -ENOMEM;
	if (!fs->unlink(relative_path, inode->internal_handler)) return -(fs->error == FilesysError::Success ? EIO : Filesys::GetErrorNumber(fs->error));
	UpdateInodeTimesUnlocked(dentry->d_parent->d_inode.get(), FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED);

	KASSERT(DetachDentry(dentry));
	RetireNameUnlocked(*inode);
	UpdateInodeTimesUnlocked(inode.get(), FILESYS_METADATA_CHANGED);
	dentry->d_inode.reset();
	delete dentry;
	return 0;
}

// Serialize final inode destruction with namespace and allocation updates.
void Filesys::ReleaseInode(SharedPtr<vfs_inode>& inode) {
	if (!inode) return;
	MutexLocal guard(&vfs_lock);
	inode.reset();
}

// Remove a directory name only after its backend has verified emptiness without dropping vfs_lock.
int Filesys::RemoveDirectory(const char* pathname, vfs_dentry* base, const ProcessCredentials* credentials, uint64 cwd_identity, const SharedPtr<vfs_file>& directory) {
	if (!pathname || !*pathname) return -ENOENT;
	const char* end = pathname + StrLength(pathname);
	while (end > pathname && end[-1] == '/') --end;
	const char* leaf = end;
	while (leaf > pathname && leaf[-1] != '/') --leaf;
	const auto length = end - leaf;
	// Inspect the original leaf before ResolvePath folds dot components.
	if (length == 1 && leaf[0] == '.') return -EINVAL;
	if (length == 2 && leaf[0] == '.' && leaf[1] == '.') return -EINVAL;

	MutexLocal guard(&vfs_lock);
	const int selected = ResolveDirectoryAt(pathname, directory, base, cwd_identity);
	if (selected < 0) return selected;
	if (*pathname != '/' && !IsLinkedWorkingDirectory(base, cwd_identity)) return -ESTALE;
	vfs_dentry* entry = nullptr;
	const int status = ResolveEntryPath(pathname, base, credentials, entry);
	if (status < 0) return status;
	if (!entry->d_inode || (entry->d_inode->i_mode & I_TYPE_MASK) != I_DIRECTORY) return -ENOTDIR;
	if (entry == vfs_root || !entry->d_parent || entry->d_mounts || entry->d_mounted_on) return -EBUSY;
	auto* parent = entry->d_parent;
	if (!parent->d_inode) return -EIO;
	const int refreshed = RefreshPermissionsUnlocked(*parent->d_inode);
	if (refreshed < 0) return refreshed;
	if (!MayAccess(*parent->d_inode, credentials, AccessWrite | AccessSearch)) return -EACCES;
	if (!MayRemoveStickyEntry(*parent->d_inode, *entry->d_inode, credentials)) return -EPERM;
	auto inode = entry->d_inode;
	if (!inode->i_sb) return -ESTALE;
	if (inode->i_sb->permissions.read_only) return -EROFS;
	if (entry->d_first_child) return -ENOTEMPTY;
	auto* fs = GetInodeFilesystem(inode.get());
	if (!fs) return -EIO;
	auto relative = uni::make_unique<char[]>(256);
	if (!relative) return -ENOMEM;
	if (!BuildMountRelativePath(entry, relative.get(), 256)) return -ENAMETOOLONG;
	if (fs->getFaultState() != FilesysFaultState::Healthy) return -EIO;
	const int metadata_status = RefreshInodeMetadataUnlocked(inode.get());
	if (metadata_status < 0) return metadata_status;
	if (!PrepareReclaimUnlocked(*inode)) return -ENOMEM;
	switch (fs->rmdir(relative.get(), inode->internal_handler)) {
	case FilesysDirectoryRemoveResult::Success: break;
	case FilesysDirectoryRemoveResult::NotEmpty: return -ENOTEMPTY;
	case FilesysDirectoryRemoveResult::Unsupported: return -EOPNOTSUPP;
	default: return -EIO;
	}
	KASSERT(DetachDentry(entry));
	UpdateInodeTimesUnlocked(parent->d_inode.get(), FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED);
	if (parent->d_inode->i_nlink_valid) {
		KASSERT(parent->d_inode->i_nlink > 2);
		--parent->d_inode->i_nlink;
	}
	RetireNameUnlocked(*inode);
	UpdateInodeTimesUnlocked(inode.get(), FILESYS_METADATA_CHANGED);
	entry->d_inode.reset();
	delete entry;
	return 0;
}

int Filesys::Rename(const char* source, const char* destination, vfs_dentry* base, const ProcessCredentials* credentials, uint64 cwd_identity, const SharedPtr<vfs_file>& source_directory, const SharedPtr<vfs_file>& destination_directory) {
	if (!source || !*source || !destination || !*destination) return -ENOENT;
	MutexLocal guard(&vfs_lock);
	vfs_dentry* destination_base = base;
	uint64 destination_identity = cwd_identity;
	int selected = ResolveDirectoryAt(source, source_directory, base, cwd_identity);
	if (selected < 0) return selected;
	selected = ResolveDirectoryAt(destination, destination_directory, destination_base, destination_identity);
	if (selected < 0) return selected;
	if (credentials && ((*source != '/' && !IsLinkedWorkingDirectory(base, cwd_identity)) ||
		(*destination != '/' && !IsLinkedWorkingDirectory(destination_base, destination_identity)))) return -ESTALE;
	vfs_dentry* source_dentry = nullptr;
	const int source_lookup = ResolveEntryPath(source, base, credentials, source_dentry);
	if (source_lookup < 0) return source_lookup;
	if (!source_dentry->d_inode || source_dentry == vfs_root || !source_dentry->d_parent ||
		source_dentry->d_mounts || source_dentry->d_mounted_on) return -EBUSY;
	const char* source_end = source + StrLength(source);
	while (source_end > source && source_end[-1] == '/') --source_end;
	const char* source_name = source_end;
	while (source_name > source && source_name[-1] != '/') --source_name;
	const stduint source_length = source_end - source_name;
	if ((source_length == 1 && source_name[0] == '.') || (source_length == 2 && source_name[0] == '.' && source_name[1] == '.')) return -EINVAL;
	vfs_dentry* destination_parent = nullptr;
	const char* destination_name = nullptr;
	const int parent_lookup = ResolveParentAndName(destination, destination_base, credentials, &destination_parent, &destination_name);
	if (parent_lookup < 0) return parent_lookup;
	if (!destination_parent->d_inode || !destination_parent->d_inode->i_sb ||
		(destination_parent->d_inode->i_mode & I_TYPE_MASK) != I_DIRECTORY) return -ENOTDIR;
	vfs_dentry* existing_destination = nullptr;
	const int destination_lookup = ResolveEntryPath(destination, destination_base, credentials, existing_destination);
	if (destination_lookup < 0 && destination_lookup != -ENOENT) return destination_lookup;
	// Keep references inside the lock's lifetime so final reclamation cannot race namespace updates.
	auto source_inode = source_dentry->d_inode;
	SharedPtr<vfs_inode> target_inode;
	if (destination_lookup == 0) {
		if (!existing_destination->d_inode) return -EIO;
		if (existing_destination == source_dentry || existing_destination->d_inode.get() == source_inode.get()) return 0;
		if (existing_destination == vfs_root || !existing_destination->d_parent ||
			existing_destination->d_mounts || existing_destination->d_mounted_on) return -EBUSY;
		if (existing_destination->d_parent != destination_parent) return -EIO;
		target_inode = existing_destination->d_inode;
	}
	if (!source_inode->i_sb || source_inode->i_sb != destination_parent->d_inode->i_sb ||
		(target_inode && target_inode->i_sb != source_inode->i_sb)) return -EXDEV;
	if (source_inode->i_sb->permissions.read_only) return -EROFS;
	auto* source_parent = source_dentry->d_parent;
	if (!source_parent->d_inode) return -ENOENT;
	const int source_permissions = RefreshPermissionsUnlocked(*source_parent->d_inode);
	if (source_permissions < 0) return source_permissions;
	const int destination_permissions = RefreshPermissionsUnlocked(*destination_parent->d_inode);
	if (destination_permissions < 0) return destination_permissions;
	if (!MayAccess(*source_parent->d_inode, credentials, AccessWrite | AccessSearch) ||
		!MayAccess(*destination_parent->d_inode, credentials, AccessWrite | AccessSearch)) return -EACCES;
	const int source_attributes = RefreshPermissionsUnlocked(*source_inode);
	if (source_attributes < 0) return source_attributes;
	if (!MayRemoveStickyEntry(*source_parent->d_inode, *source_inode, credentials)) return -EPERM;
	const stduint source_type = source_inode->i_mode & I_TYPE_MASK;
	if (source_type != I_REGULAR && source_type != I_DIRECTORY && source_type != I_LNK) return -ENOTSUP;
	FilesysTrait* fs = GetInodeFilesystem(source_inode.get());
	if (!fs || fs == &global_devfs || !source_inode->internal_handler) return -ENOTSUP;
	if (fs->getFaultState() != FilesysFaultState::Healthy) return -EIO;
	if (target_inode) {
		const int target_attributes = RefreshPermissionsUnlocked(*target_inode);
		if (target_attributes < 0) return target_attributes;
		if (!MayRemoveStickyEntry(*destination_parent->d_inode, *target_inode, credentials)) return -EPERM;
		const stduint target_type = target_inode->i_mode & I_TYPE_MASK;
		if (source_type == I_DIRECTORY && target_type != I_DIRECTORY) return -ENOTDIR;
		if (source_type != I_DIRECTORY && target_type == I_DIRECTORY) return -EISDIR;
		if (target_type != I_REGULAR && target_type != I_DIRECTORY && target_type != I_LNK) return -ENOTSUP;
		if (!target_inode->internal_handler) return -EIO;
		if (target_type == I_DIRECTORY) {
			if (existing_destination->d_first_child) return -ENOTEMPTY;
			switch (fs->InspectDirectory(target_inode->internal_handler)) {
			case FilesysDirectoryState::Empty: break;
			case FilesysDirectoryState::NotEmpty: return -ENOTEMPTY;
			case FilesysDirectoryState::Unsupported: return -EOPNOTSUPP;
			default: return -EIO;
			}
		}
	}
	for (auto* ancestor = destination_parent; ancestor; ancestor = ancestor->d_parent)
		if (ancestor == source_dentry) return -EINVAL;
	// Copy the destination name before retiring its dentry, and prepare all fallible memory before disk commit.
	auto scratch = uni::make_unique<char[]>(512 + VFS_MAX_FILENAME);
	if (!scratch) return -ENOMEM;
	char* source_path = scratch.get();
	char* destination_path = source_path + 256;
	char* final_name = destination_path + 256;
	StrCopy(final_name, existing_destination ? existing_destination->d_name : destination_name);
	if (!BuildMountRelativePath(source_dentry, source_path, 256) ||
		!BuildMountRelativeChildPath(destination_parent, final_name, destination_path, 256)) return -ENAMETOOLONG;
	if (source_type == I_DIRECTORY && source_parent != destination_parent && !target_inode &&
		destination_parent->d_inode->i_nlink_valid && destination_parent->d_inode->i_nlink == ~uint32(0)) return -EMLINK;
	FilesysRenameParameter parameter;
	parameter.handler = source_inode->internal_handler;
	parameter.replaced_handler = target_inode ? target_inode->internal_handler : nullptr;
	if (target_inode) {
		const int metadata_status = RefreshInodeMetadataUnlocked(target_inode.get());
		if (metadata_status < 0) return metadata_status;
	}
	if (target_inode && !PrepareReclaimUnlocked(*target_inode)) return -ENOMEM;
	if (!fs->rename(source_path, destination_path, parameter)) return -(fs->error == FilesysError::Success ? EIO : Filesys::GetErrorNumber(fs->error));
	// Backend commit is complete; publish links without reallocating or transferring either inode's identity.
	if (target_inode) {
		KASSERT(DetachDentry(existing_destination));
		if ((target_inode->i_mode & I_TYPE_MASK) == I_DIRECTORY && destination_parent->d_inode->i_nlink_valid) {
			KASSERT(destination_parent->d_inode->i_nlink > 2);
			--destination_parent->d_inode->i_nlink;
		}
		RetireNameUnlocked(*target_inode);
		UpdateInodeTimesUnlocked(target_inode.get(), FILESYS_METADATA_CHANGED);
		existing_destination->d_inode.reset();
		delete existing_destination;
	}
	if (source_parent != destination_parent) {
		KASSERT(DetachDentry(source_dentry));
		AppendDentry(destination_parent, source_dentry);
		if (source_type == I_DIRECTORY) {
			if (source_parent->d_inode->i_nlink_valid) {
				KASSERT(source_parent->d_inode->i_nlink > 2);
				--source_parent->d_inode->i_nlink;
			}
			if (destination_parent->d_inode->i_nlink_valid) ++destination_parent->d_inode->i_nlink;
		}
	}
	StrCopy(source_dentry->d_name, final_name);
	UpdateInodeTimesUnlocked(source_inode.get(), FILESYS_METADATA_CHANGED);
	UpdateInodeTimesUnlocked(source_parent->d_inode.get(), FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED);
	if (source_parent != destination_parent) UpdateInodeTimesUnlocked(destination_parent->d_inode.get(), FILESYS_METADATA_MODIFIED | FILESYS_METADATA_CHANGED);
	return 0;
}

//{} single mount level only
String Filesys::getAbsolutePath(vfs_dentry* dentry) {
	String res;
	if (!dentry) return res;

	char path[512];
	path[0] = '\0';
	vfs_dentry* curr = dentry;

	while (curr) {
		if (curr == vfs_root) break;

		char temp[512];
		StrCopy(temp, path);
		String(path, 512).Format("/%s%s", curr->d_name, temp);

		if (curr->d_parent == nullptr && curr->d_mounted_on != nullptr) {
			curr = curr->d_mounted_on->d_parent;
		}
		else {
			curr = curr->d_parent;
		}
	}
	if (path[0] == '\0') {
		StrCopy(path, "/");
	}
	res.Format("%s", path);
	return res;
}

// -------------------------------------------------------------
// DevFs Implementation
// -------------------------------------------------------------

uni::DevFs uni::global_devfs;

static uint32 _tty_id_bits[8] = {};
static Bitmap tty_id_allocator(&_tty_id_bits, 4 * 8);

namespace {
	constexpr uint32 DevFsDeviceHandleMarker = 0x44455648u;
	constexpr uint32 DevFsDeviceHandleMarkerInverse = ~DevFsDeviceHandleMarker;

	struct DevFsDeviceHandle {
		uint32 marker = 0;
		uint32 marker_inverse = 0;
		DeviceNode* node = nullptr;
	};

	DevFsDeviceHandle* devfs_set_device_handle(void* buffer, DeviceNode* node) {
		if (!buffer || !node) return nullptr;
		auto* handle = reinterpret_cast<DevFsDeviceHandle*>(buffer);
		handle->marker = DevFsDeviceHandleMarker;
		handle->marker_inverse = DevFsDeviceHandleMarkerInverse;
		handle->node = node;
		return handle;
	}

	DeviceNode* devfs_device_node(void* handler) {
		if (!handler || stduint(handler) < 0x10000u || handler == (void*)~0) return nullptr;
		auto* handle = reinterpret_cast<DevFsDeviceHandle*>(handler);
		return handle->marker == DevFsDeviceHandleMarker &&
			handle->marker_inverse == DevFsDeviceHandleMarkerInverse ? handle->node : nullptr;
	}

	uint64 devfs_device_size(DeviceNode* node) {
		uint64 byte_size = 0;
		if (!node || Devsman::Ctrl(node,
			(stduint)DeviceCtrlCommand::GetByteSize, &byte_size) != 0) return 0;
		return byte_size;
	}

	bool devfs_enumerate_aliases(DeviceNode* node, _tocall_ft callback, FilesysEnumState* state) {
		for (auto* crt = node; crt; crt = reinterpret_cast<DeviceNode*>(crt->link.next)) {
			if (const char* alias = Devsman::GetDevAlias(crt)) {
				if (!uni::EmitDirectoryEntry(state, callback, false, alias)) return false;
			}
			if (crt->link.subf && !devfs_enumerate_aliases(
				reinterpret_cast<DeviceNode*>(crt->link.subf), callback, state)) return false;
		}
		return true;
	}
}

int DevFs::allocate_tty_id() {
	for (int i = 0; i < 32; i++) {
		if (!tty_id_allocator.bitof(i)) {
			tty_id_allocator.setof(i, true);
			return i;
		}
	}
	plogerro("[TTYID] allocate failed bits=%[x] offs=%[x]", _tty_id_bits, tty_id_allocator.offs);
	return -1;
}

void DevFs::free_tty_id(int id) {
	if (id < 0 || id >= (int)bitsof(_tty_id_bits)) {
		plogerro("[TTYID] free invalid id=%d (0x%[x]) bits=%[x] offs=%[x]",
			id, (stduint)id, _tty_id_bits, tty_id_allocator.offs);
	}
	tty_id_allocator.setof(id, false);
}

bool DevFs::makefs(rostr vol_label, void* moreinfo) { return true; }
bool DevFs::loadfs(void* moreinfo) { return true; }
bool DevFs::create(rostr fullpath, stduint flags, FilesysCreateParameter& parameter) { return false; }
bool DevFs::remove(rostr pathname) { return false; }

void* DevFs::search(rostr fullpath, FilesysSearchArgs* args) {

	error = FilesysError::Success;
	if (StrCompare(fullpath, "/tty") == 0) {
		if (args->on_segment) args->on_segment((void*)~0, "tty", 2, 0, args->user_data);
		return (void*)~0; // Special handler for /dev/tty
	}
	if (StrCompare(fullpath, "/pts") == 0) {
		if (args->on_segment) args->on_segment((void*)0x1000, "pts", 1, 0, args->user_data);
		return (void*)0x1000; // Marker for pts directory
	}
	if (StrCompareN(fullpath, "/pts/", 5) == 0) {
		const char* s = fullpath + 5;
		stduint id = 0;
		while (*s >= '0' && *s <= '9') {
			id = id * 10 + (*s - '0');
			s++;
		}
		if (*s == '\0') {
			// Verify ID exists
			for (auto nod = vttys.Root(); nod; nod = nod->next) {
				if (((vtty_type_t*)nod->type)->id == id) {
					char name[16]; String(name, 16).Format("%u", id);
					if (args->on_segment) {
						args->on_segment((void*)0x1000, "pts", 1, 0, args->user_data);
						args->on_segment((void*)id, name, 2, 0, args->user_data);
					}
					return (void*)id;
				}
			}
		}
	}
	const char* alias_end = fullpath[0] == '/' ? fullpath + 1 : fullpath;
	while (*alias_end && *alias_end != '/') ++alias_end;
	if (fullpath[0] == '/' && fullpath[1] && *alias_end == '\0') {
		if (auto* node = Devsman::FindByDevAlias(fullpath + 1)) {
			auto* handle = devfs_set_device_handle(args ? args->handle_buffer : nullptr, node);
			if (!handle) return nullptr;
			const bool is_block = DeviceNodeType(node->fields.node_type) == DeviceNodeType::StorageDevice;
			const uint64 size = is_block ? devfs_device_size(node) : 0;
			if (args && args->on_segment &&
				!args->on_segment(handle, fullpath + 1, is_block ? 3 : 4, size, args->user_data))
				return handle;
			return handle;
		}
	}
	return nullptr;
}

DeviceNode* DevFs::GetDeviceNode(void* handler) {
	return devfs_device_node(handler);
}

// Device permissions are synthesized by VFS policy and have no backing filesystem metadata.
bool DevFs::permit(void* handler, FilesysPermissionResult& result, bool set_or_get) {
	return FilesysTrait::permit(handler, result, set_or_get);
}

bool DevFs::proper(void* handler, stduint cmd, const void* moreinfo) {
	if (cmd == (stduint)FilesysCmd::FS_CMD_GET_ISDIR) {
		bool* p_isdir = (bool*)moreinfo;
		if (handler == (void*)0x1000) *p_isdir = true;
		else *p_isdir = false;
		return true;
	}
	if (cmd == (stduint)FilesysCmd::FS_CMD_GET_SIZE) {
		if (auto* p_size = (uint64*)moreinfo) {
			*p_size = devfs_device_size(devfs_device_node(handler));
		}
		return true;
	}
	if (cmd == stduint(FilesysCmd::FS_CMD_GET_HANDLE_SIZE)) {
		if (!moreinfo) { error = FilesysError::InvalidArgument; return false; }
		*static_cast<stduint*>(const_cast<void*>(moreinfo)) = sizeof(DevFsDeviceHandle);
		return true;
	}
	return false;
}

bool DevFs::enumer(void* dir_handler, _tocall_ft _fn, FilesysEnumState* state) {
	if (!_fn) return false;
	if (state && (state->finished || state->full())) return true;
	if (dir_handler == (void*)~0 || dir_handler == nullptr) { // Root of /dev
		if (!uni::EmitDirectoryEntry(state, _fn, false, "tty")) return true;
		if (!uni::EmitDirectoryEntry(state, _fn, true, "pts")) return true;
		if (!devfs_enumerate_aliases(Devsman::Root(), _fn, state)) return true;
		if (state) state->mark_finished();
		return true;
	}
	if (dir_handler == (void*)0x1000) { // /dev/pts
		for (auto nod = vttys.Root(); nod; nod = nod->next) {
			char name[16];
			String(name, 16).Format("%u", ((vtty_type_t*)nod->type)->id);
			if (!uni::EmitDirectoryEntry(state, _fn, false, name)) return true;
		}
		if (state) state->mark_finished();
		return true;
	}
	return false;
}

stduint DevFs::readfl(void* fil_handler, Slice64 file_slice, byte* dst) {
	error = FilesysError::Success;
	if (auto* node = devfs_device_node(fil_handler)) {
		if (uint64(stduint(file_slice.address)) != file_slice.address) { error = FilesysError::Overflow; return 0; }
		const stdsint bytes = Devsman::Read(node, dst, file_slice.length, stduint(file_slice.address));
		return bytes > 0 ? stduint(bytes) : 0;
	}
	stduint tty_id = (stduint)fil_handler;
	Dnode* tty_node = nullptr;

	if (tty_id == (stduint)~0) { // Unbound Magic TTY
		return 0;
	} else {
		tty_node = (Dnode*)fil_handler;
	}

	if (!tty_node) {
		return 0;
	}

	uni::Queue<uni::Pair<byte, byte>>* input_queue = VTTY_INNQ(tty_node);
	if (!input_queue) {
		plogwarn("tty %u input queue not found", tty_id);
		return 0;
	}

	Console_t* con = (Console_t*)tty_node->offs;

	stduint bytes_read = 0;
	while (bytes_read < file_slice.length) {
		uni::Pair<byte, byte> pair;
		if (!input_queue->Dequeue(pair)) break;
		if (pair.second && (pair.first & _VTTY_MASK_INN_UP)) continue;
		int ch = pair.second ? (pair.first & _VTTY_MASK_INN_CH) : pair.first;
		if (!ch) continue;
		if (ch == '\b' || ch == 0x7F) {
			if (bytes_read > 0) {
				bytes_read--;
				asserv(con)->out("\b \b", 3);
			}
			continue;
		}
		dst[bytes_read++] = (byte)ch;
		if (con) {
			con->OutChar(ch);
		}
		if (ch == '\n') {
			// con->OutChar('\r');
			break;
		}
	}

	return bytes_read;
}

stduint DevFs::writfl(void* fil_handler, Slice64 file_slice, const byte* src) {
	error = FilesysError::Success;
	if (auto* node = devfs_device_node(fil_handler)) {
		if (uint64(stduint(file_slice.address)) != file_slice.address) { error = FilesysError::Overflow; return 0; }
		const stdsint bytes = Devsman::Send(node, src, stduint(file_slice.length), stduint(file_slice.address));
		return bytes > 0 ? stduint(bytes) : 0;
	}
	stduint tty_id = (stduint)fil_handler;
	Dnode* tty_node = nullptr;

	if (tty_id == (stduint)~0) { // Unbound Magic TTY
		return 0;
	} else {
		tty_node = (Dnode*)fil_handler;
	}

	if (!tty_node) return 0;

	Console_t* con = (Console_t*)tty_node->offs;
	if (!con) return 0;
	con->out((rostr)src, file_slice.length);
	return file_slice.length;
}

// FS
#include <c/format/filesys/FAT.h>
#include <c/format/filesys/CD.h>


#if CONFIG_FILESYS_UDF
file_system_type fs_udf = { "udf", [](StorageTrait& storage, stduint dev) -> FilesysTrait* {
		DiscPartition part(storage, dev);
		if (part.Block_Size != 2048) {
			return nullptr;
		}
		plogtrac("[UDF] probe dev=%u block=%u", dev, part.Block_Size);
		PartitionSlice slice = part.getSlice();
		ploginfo("[UDF] slice addr=%u len=%u type=%x", slice.address, slice.length, slice.sys_id);
		if (slice.length == 0) {
			ploginfo("[UDF] skip: empty slice");
			return nullptr;
		}

		DiscPartition* p_part = new DiscPartition(storage, dev);
		p_part->getSlice();
		byte* sec_buf = new byte[p_part->Block_Size];
		FilesysUDF* fs = new FilesysUDF(*p_part, sec_buf);

		if (fs->loadfs()) {
			return fs;
		}

		delete fs;
		delete p_part;
		return nullptr;
	},
	nullptr
};
#endif

#if CONFIG_FILESYS_ISO9660
file_system_type fs_iso9660 = { "iso9660", [](StorageTrait& storage, stduint dev) -> FilesysTrait* {
		DiscPartition part(storage, dev);
		if (part.Block_Size != 2048) {
			return nullptr;
		}
		ploginfo("[ISO9660] probe dev=%u block=%u", dev, part.Block_Size);
		PartitionSlice slice = part.getSlice();
		ploginfo("[ISO9660] slice addr=%u len=%u type=%x", slice.address, slice.length, slice.sys_id);
		if (slice.length == 0) {
			ploginfo("[ISO9660] skip: empty slice");
			return nullptr;
		}

		DiscPartition* p_part = new DiscPartition(storage, dev);
		p_part->getSlice();
		byte* sec_buf = new byte[p_part->Block_Size];
		FilesysISO9660* fs = new FilesysISO9660(*p_part, sec_buf);

		if (fs->loadfs()) {
			return fs;
		}

		delete fs;
		delete p_part;
		return nullptr;
	},
	nullptr
};
#endif

file_system_type fs_fat = { "fat", [](StorageTrait& storage, stduint dev) -> FilesysTrait* {
		DiscPartition part(storage, dev);
		if (part.getSlice().length == 0) return nullptr;
		ClassicFilesysType sys_id = part.getSlice().sys_id;
		auto try_fat = [&](int fat_ver) -> FilesysTrait* {
			DiscPartition* p_part = new DiscPartition(storage, dev);
			p_part->getSlice(); // initialize internal slice

			stduint sec_size = p_part->Block_Size > 0 ? p_part->Block_Size : 512;
			byte* fat_sec_buf = new byte[sec_size];
			byte* fat_buf = new byte[0x1000];
			FilesysFAT* fs = new FilesysFAT(fat_ver, *p_part, fat_sec_buf, fat_buf);
			fs->allow_allocate = true;

			if (fs->loadfs()) {
				return fs;
			}

			delete fs;
			delete p_part;
			delete[] fat_buf;
			delete[] fat_sec_buf;
			return nullptr;
		};

		// Prefer explicit type declaration. ESP is allowed to directly try FAT.
		if (sys_id == ClassicFilesysType::FAT12) return try_fat(12);
		if (sys_id == ClassicFilesysType::FAT16_CHS || sys_id == ClassicFilesysType::FAT16_CHSX || sys_id == ClassicFilesysType::FAT16_LBA) return try_fat(16);
		if (sys_id == ClassicFilesysType::FAT32_CHS || sys_id == ClassicFilesysType::FAT32_LBA) return try_fat(32);
		if (sys_id == ClassicFilesysType::EFI_SYS) {
			if (auto fs = try_fat(32)) return fs;
			if (auto fs = try_fat(16)) return fs;
			if (auto fs = try_fat(12)) return fs;
		}
		return nullptr;
	},
	nullptr
};


// ---- VFS Pipe Implementation ----

static Spinlock pipe_channel_list_lock;
static PipeChannel* pipe_channel_list = nullptr;
static void PipeAddWaiter(ThreadBlock*& head, PipeChannel* chan, ThreadBlock* th);
static bool PipeRemoveWaiter(ThreadBlock*& head, ThreadBlock* th);
static ThreadBlock* PipeTakeWaitList(ThreadBlock*& head);
static void PipeWakeList(ThreadBlock* head, ThreadBlock::BlockReason reason);
static bool PipeInterrupted(ThreadBlock* th);

int Filesys::CreatePipe(vfs_file** out_reader, vfs_file** out_writer) {
	MutexLocal guard(&vfs_lock);
	
	// Allocate PipeChannel on heap
	PipeChannel* chan = new PipeChannel();
	if (!chan) return -1;
	
	// Allocate a 4KB memory buffer for the ring buffer
	char* buf = new char[4096];
	if (!buf) {
		delete chan;
		return -1;
	}
	chan->buffer = QueueLimited(Slice{ (stduint)buf, 4096 });
	chan->reader_count = 1;
	chan->writer_count = 1;
	
	// Allocate VFS Inode for the pipe
	auto inode = alloc_inode(nullptr);
	if (!inode) {
		delete[] buf;
		delete chan;
		return -1;
	}
	inode->i_mode = I_NAMED_PIPE;
	inode->internal_handler = chan;
	inode->i_size = 0;
	
	// Allocate vfs_file for reader
	vfs_file* file_r = new vfs_file();
	if (!file_r) {
		delete[] buf;
		delete chan;
		return -1;
	}
	file_r->f_inode = inode;
	file_r->f_pos = 0;
	file_r->f_mode = O_RDONLY;
	
	// Allocate vfs_file for writer
	vfs_file* file_w = new vfs_file();
	if (!file_w) {
		delete file_r;
		delete[] buf;
		delete chan;
		return -1;
	}
	file_w->f_inode = inode;
	file_w->f_pos = 0;
	file_w->f_mode = O_WRONLY;

	{
		SpinlockLocal guard(&pipe_channel_list_lock);
		chan->global_next = pipe_channel_list;
		pipe_channel_list = chan;
	}
	
	*out_reader = file_r;
	*out_writer = file_w;
	return 0;
}

int Filesys::CreateSocket(vfs_file** out_file, Network::SocketDomain domain,
	Network::SocketType type, Network::SocketProtocol protocol) {
	if (!out_file) return -1;
	MutexLocal guard(&vfs_lock);

	SocketHandle* socket = new SocketHandle();
	if (!socket) return -1;
	socket->domain = domain;
	socket->type = type;
	socket->protocol = protocol;

	auto inode = alloc_inode(nullptr);
	if (!inode) {
		delete socket;
		return -1;
	}
	inode->i_mode = I_SOCK;
	inode->internal_handler = socket;
	inode->i_size = 0;

	vfs_file* file = new vfs_file();
	if (!file) {
		delete socket;
		return -1;
	}
	file->f_inode = inode;
	file->f_pos = 0;
	file->f_mode = 0;

	*out_file = file;
	return 0;
}

SocketHandle* Filesys::GetSocket(vfs_file* file) {
	if (!file || !file->f_inode) return nullptr;
	if ((file->f_inode->i_mode & I_TYPE_MASK) != I_SOCK) return nullptr;
	return reinterpret_cast<SocketHandle*>(file->f_inode->internal_handler);
}

int Filesys::BindSocket(vfs_file* file, const Network::SocketAddress& address) {
	SocketHandle* socket = Filesys::GetSocket(file);
	if (!socket || socket->is_bound) return -1;
	if (socket->domain != Network::SocketDomain::IPv4) return -1;
	if (address.domain != uint16(Network::SocketDomain::IPv4)) return -1;
	if (address.length < sizeof(Network::SocketAddressIPv4)) return -1;

	const auto& ipv4 = reinterpret_cast<const Network::SocketAddressIPv4&>(address);
	if (!IsLocalBindIPv4AddressAllowed(ipv4.address)) return -1;
	#if (_MCCA & 0xFF00) != 0x8600
	(void)ipv4;
	return -1;
	#else
	if (socket->type == Network::SocketType::Stream) {
		if (socket->protocol != Network::SocketProtocol::Default &&
			socket->protocol != Network::SocketProtocol::TCP) return -1;
		uint16 local_port = ipv4.port;
		if (!local_port && !Devsman::AllocateTcpPort(ipv4.address, local_port)) {
			SetSocketError(socket, ENOBUFS);
			return -1;
		}
		if (Devsman::IsTcpPortListening(ipv4.address, local_port)) {
			SetSocketError(socket, EADDRINUSE);
			return -1;
		}
		socket->local_ipv4.address = ipv4.address;
		socket->local_ipv4.port = local_port;
		if (ipv4.port) socket->flags &= ~SocketHandleFlagLocalAddressAuto;
		else socket->flags |= SocketHandleFlagLocalAddressAuto;
		socket->protocol = Network::SocketProtocol::TCP;
		socket->is_bound = true;
		return 0;
	}
	if (socket->type != Network::SocketType::Datagram) return -1;
	if (socket->protocol != Network::SocketProtocol::Default &&
		socket->protocol != Network::SocketProtocol::UDP) return -1;
	stduint inbox_id = stduint(-1);
	const bool reuse_address = (socket->flags & SocketHandleFlagReuseAddress) != 0;
	uint16 local_port = ipv4.port;
	if (local_port) {
		if (!Devsman::BindUdpPort(ipv4.address, local_port, reuse_address, inbox_id)) {
			SetSocketError(socket, EADDRINUSE);
			return -1;
		}
	}
	else {
		if (!Devsman::AllocateUdpPort(ipv4.address, local_port, inbox_id)) {
			SetSocketError(socket, ENOBUFS);
			return -1;
		}
	}

	socket->local_ipv4.address = ipv4.address;
	socket->local_ipv4.port = local_port;
	socket->udp_inbox_id = inbox_id;
	if (ipv4.port) socket->flags &= ~SocketHandleFlagLocalAddressAuto;
	else socket->flags |= SocketHandleFlagLocalAddressAuto;
	socket->protocol = Network::SocketProtocol::UDP;
	socket->is_bound = true;
	return 0;
	#endif
}

int Filesys::ListenSocket(vfs_file* file, stduint backlog) {
	SocketHandle* socket = Filesys::GetSocket(file);
	if (!socket || !socket->is_bound || socket->is_connected || socket->is_listening) return -1;
	if (socket->domain != Network::SocketDomain::IPv4) return -1;
	if (socket->type != Network::SocketType::Stream) return -1;
	if (socket->protocol != Network::SocketProtocol::Default &&
		socket->protocol != Network::SocketProtocol::TCP) return -1;
	if (!socket->local_ipv4.port) return -1;

	#if (_MCCA & 0xFF00) != 0x8600
	(void)backlog;
	return -1;
	#else
	if (!Devsman::ListenTcpPort(socket->local_ipv4.address, socket->local_ipv4.port, backlog)) return -1;
	socket->protocol = Network::SocketProtocol::TCP;
	socket->is_listening = true;
	return 0;
	#endif
}

static bool ThreadHasUnblockedSignal(ThreadBlock* th) {
	return th && (_sigset_raw(&th->pending_signals) & ~_sigset_raw(&th->blocked_signals));
}

static stduint TimeoutTicksFromMs(stduint timeout_ms) {
	return (timeout_ms * CONFIG_SysTickFreq + 999) / 1000;
}

static bool TimeoutExpired(stduint start_tick, stduint timeout_ms) {
	return timeout_ms && tick - start_tick >= TimeoutTicksFromMs(timeout_ms);
}

static void SleepSocketPollStep(stduint start_tick, stduint timeout_ms) {
	stduint sleep_ms = 10;
	if (timeout_ms) {
		const stduint timeout_ticks = TimeoutTicksFromMs(timeout_ms);
		const stduint elapsed_ticks = tick - start_tick;
		const stduint remaining_ticks = elapsed_ticks < timeout_ticks ? timeout_ticks - elapsed_ticks : 0;
		const stduint remaining_ms = (remaining_ticks * 1000 + CONFIG_SysTickFreq - 1) / CONFIG_SysTickFreq;
		if (remaining_ms < sleep_ms) sleep_ms = remaining_ms ? remaining_ms : 1;
	}
	syscall(syscall_t::REST, 1, sleep_ms);
}

static bool RefreshTcpConnect(SocketHandle* socket) {
	if (!socket || !socket->is_connecting) return socket && socket->is_connected;
	#if (_MCCA & 0xFF00) != 0x8600
	return false;
	#else
	Network::TCPConnectionContext context{
		{ socket->local_ipv4.address, socket->local_ipv4.port },
		{ socket->remote_ipv4.address, socket->remote_ipv4.port },
	};
	const stdsint status = Devsman::CheckTcpConnect(context);
	if (status > 0) {
		ResetSocketError(socket);
		socket->is_connecting = false;
		socket->is_connected = true;
		return true;
	}
	if (status < 0) {
		SetSocketError(socket, int(-status));
		socket->is_connecting = false;
	}
	return false;
	#endif
}

int Filesys::AcceptSocket(vfs_file* file, vfs_file** out_file,
	Network::SocketAddress* address, stduint* address_length) {
	if (!out_file) return -1;
	*out_file = nullptr;
	SocketHandle* socket = Filesys::GetSocket(file);
	if (!socket || !socket->is_bound || !socket->is_listening) return -1;
	if (socket->domain != Network::SocketDomain::IPv4) return -1;
	if (socket->type != Network::SocketType::Stream) return -1;
	if (socket->protocol != Network::SocketProtocol::TCP &&
		socket->protocol != Network::SocketProtocol::Default) return -1;

	#if (_MCCA & 0xFF00) != 0x8600
	(void)address;
	(void)address_length;
	return -1;
	#else
	Network::TCPConnectionContext context{};
	stdsint accepted = Devsman::AcceptTcpConnection(socket->local_ipv4.address, socket->local_ipv4.port, context);
	if (accepted == 0 && !(file->f_mode & O_NONBLOCK)) {
		if (!socket->receive_timeout_ms) {
			if (!Devsman::WaitTcpAccept(socket->local_ipv4.address, socket->local_ipv4.port)) {
				return ThreadHasUnblockedSignal(Taskman::CurrentTB()) ? -EINTR : -1;
			}
		}
		else {
			const stduint start_tick = tick;
			while (!Devsman::HasTcpAccept(socket->local_ipv4.address, socket->local_ipv4.port)) {
				if (ThreadHasUnblockedSignal(Taskman::CurrentTB())) return -EINTR;
				if (TimeoutExpired(start_tick, socket->receive_timeout_ms)) {
					RecordSocketTimeoutError();
					return -EAGAIN;
				}
				SleepSocketPollStep(start_tick, socket->receive_timeout_ms);
			}
		}
		accepted = Devsman::AcceptTcpConnection(socket->local_ipv4.address, socket->local_ipv4.port, context);
	}
	if (accepted <= 0) return accepted < 0 ? accepted : -EAGAIN;

	vfs_file* accepted_file = nullptr;
	if (Filesys::CreateSocket(&accepted_file, Network::SocketDomain::IPv4,
		Network::SocketType::Stream, Network::SocketProtocol::TCP) < 0 || !accepted_file) {
		return -1;
	}
	SocketHandle* accepted_socket = Filesys::GetSocket(accepted_file);
	if (!accepted_socket) {
		Filesys::Close(accepted_file);
		return -1;
	}
	accepted_socket->local_ipv4 = { context.local.address, context.local.port };
	accepted_socket->remote_ipv4 = { context.remote.address, context.remote.port };
	accepted_socket->protocol = Network::SocketProtocol::TCP;
	accepted_socket->is_bound = true;
	accepted_socket->is_connected = true;
	accepted_socket->receive_timeout_ms = socket->receive_timeout_ms;
	accepted_socket->send_timeout_ms = socket->send_timeout_ms;
	accepted_socket->keepalive_idle_seconds = socket->keepalive_idle_seconds;
	accepted_socket->keepalive_interval_seconds = socket->keepalive_interval_seconds;
	accepted_socket->keepalive_probe_limit = socket->keepalive_probe_limit;
	if (socket->flags & SocketHandleFlagKeepAlive) {
		accepted_socket->flags |= SocketHandleFlagKeepAlive;
	}
	if (!ApplyTcpKeepAlive(accepted_socket)) {
		Filesys::Close(accepted_file);
		return -1;
	}

	if (address && address_length && *address_length >= sizeof(Network::SocketAddressIPv4)) {
		auto* ipv4 = reinterpret_cast<Network::SocketAddressIPv4*>(address);
		Network::SocketWriteAddress(*ipv4, context.remote.address, context.remote.port);
		*address_length = sizeof(Network::SocketAddressIPv4);
	}
	*out_file = accepted_file;
	return 1;
	#endif
}

int Filesys::ConnectSocket(vfs_file* file, const Network::SocketAddress& address) {
	SocketHandle* socket = Filesys::GetSocket(file);
	if (!socket) return -1;
	if (socket->domain != Network::SocketDomain::IPv4) return -1;
	if (address.domain != uint16(Network::SocketDomain::IPv4)) return -1;
	if (address.length < sizeof(Network::SocketAddressIPv4)) return -1;

	const auto& target = reinterpret_cast<const Network::SocketAddressIPv4&>(address);
	if (!target.port || target.address.isZero()) return -1;

	#if (_MCCA & 0xFF00) != 0x8600
	(void)target;
	return -1;
	#else
	if (socket->type == Network::SocketType::Stream) {
		if (socket->protocol != Network::SocketProtocol::Default &&
			socket->protocol != Network::SocketProtocol::TCP) return -1;
		if (socket->is_connecting) {
			if (RefreshTcpConnect(socket)) return 0;
			return socket->last_error ? -socket->last_error : -EALREADY;
		}
		if (socket->is_connected) return -EISCONN;
		if (socket->is_listening) return -EOPNOTSUPP;
		uint16 local_port = socket->is_bound ? socket->local_ipv4.port : 0;
		Network::TCPConnectionContext context{};
		const bool nonblock = (file->f_mode & O_NONBLOCK) != 0;
		const auto local_address = socket->is_bound ? socket->local_ipv4.address : Network::IPv4Address{};
		const stdsint started = Devsman::StartTcpConnect(local_address,
			target.address, target.port, local_port, context);
		if (started <= 0) {
			const int error = started < 0 ? int(-started) : ETIMEDOUT;
			SetSocketError(socket, error);
			return -error;
		}
		socket->local_ipv4.address = context.local.address;
		socket->local_ipv4.port = context.local.port;
		socket->remote_ipv4.address = context.remote.address;
		socket->remote_ipv4.port = context.remote.port;
		ResetSocketError(socket);
		if (!socket->is_bound) socket->flags |= SocketHandleFlagLocalAddressAuto;
		socket->protocol = Network::SocketProtocol::TCP;
		socket->is_bound = true;
		socket->is_connected = false;
		socket->is_connecting = true;
		if (!ApplyTcpKeepAlive(socket)) {
			Devsman::CancelTcpConnect(context);
			socket->is_connected = false;
			socket->is_connecting = false;
			return -1;
		}
		if (nonblock) return -EINPROGRESS;
		const stduint start_tick = tick;
		for (;;) {
			const stdsint status = Devsman::CheckTcpConnect(context);
			if (status > 0) {
				ResetSocketError(socket);
				socket->is_connecting = false;
				socket->is_connected = true;
				return 0;
			}
			if (status < 0) {
				const int error = int(-status);
				SetSocketError(socket, error);
				socket->is_connecting = false;
				return -error;
			}
			if (ThreadHasUnblockedSignal(Taskman::CurrentTB())) {
				Devsman::CancelTcpConnect(context);
				socket->is_connecting = false;
				return -EINTR;
			}
			if (socket->send_timeout_ms && TimeoutExpired(start_tick, socket->send_timeout_ms)) {
				Devsman::CancelTcpConnect(context, ETIMEDOUT);
				SetSocketError(socket, ETIMEDOUT);
				RecordSocketTimeoutError();
				socket->is_connecting = false;
				return -ETIMEDOUT;
			}
			SleepSocketPollStep(start_tick, socket->send_timeout_ms);
		}
	}
	if (socket->type != Network::SocketType::Datagram) return -1;
	if (socket->protocol != Network::SocketProtocol::Default &&
		socket->protocol != Network::SocketProtocol::UDP) return -1;
	if (!socket->is_bound) {
		uint16 local_port = 0;
		stduint inbox_id = stduint(-1);
		if (!Devsman::AllocateUdpPort(socket->local_ipv4.address, local_port, inbox_id)) {
			SetSocketError(socket, ENOBUFS);
			return -1;
		}
		socket->local_ipv4.port = local_port;
		socket->udp_inbox_id = inbox_id;
		socket->flags |= SocketHandleFlagLocalAddressAuto;
		socket->protocol = Network::SocketProtocol::UDP;
		socket->is_bound = true;
	}

	socket->remote_ipv4.address = target.address;
	socket->remote_ipv4.port = target.port;
	socket->protocol = Network::SocketProtocol::UDP;
	socket->is_connected = true;
	return 0;
	#endif
}

int Filesys::SendSocket(vfs_file* file, const void* payload, stduint length, const Network::SocketAddress* address) {
	SocketHandle* socket = Filesys::GetSocket(file);
	if (!socket) return -1;
	if (socket->domain != Network::SocketDomain::IPv4) return -1;
	if (socket->type == Network::SocketType::Stream) {
		if (address) return -1;
		if (socket->is_connecting && !RefreshTcpConnect(socket)) {
			return socket->last_error ? -socket->last_error : -EINPROGRESS;
		}
		if (!socket->is_connected) return socket->last_error ? -socket->last_error : -ENOTCONN;
		if (!length) return 0;
		if (socket->flags & SocketHandleFlagWriteShutdown) {
			SetSocketError(socket, EPIPE);
			RecordSocketShutdownError();
			return -EPIPE;
		}
		if (socket->protocol != Network::SocketProtocol::TCP &&
			socket->protocol != Network::SocketProtocol::Default) return -1;
		#if (_MCCA & 0xFF00) != 0x8600
		(void)payload;
		(void)length;
		return -1;
		#else
		Network::TCPConnectionContext context{
			{ socket->local_ipv4.address, socket->local_ipv4.port },
			{ socket->remote_ipv4.address, socket->remote_ipv4.port },
		};
		if (Devsman::HasTcpError(context)) {
			const int error = Devsman::TcpErrorCode(context);
			SetSocketError(socket, error);
			return -error;
		}
		if (Devsman::IsTcpSendClosed(context)) {
			SetSocketError(socket, EPIPE);
			RecordSocketShutdownError();
			return -EPIPE;
		}
		if (!Devsman::HasTcpSendSpace(context)) {
			if (file->f_mode & O_NONBLOCK) {
				return -EAGAIN;
			}
			const stduint start_tick = tick;
			while (!Devsman::HasTcpSendSpace(context)) {
				if (Devsman::HasTcpError(context)) {
					const int error = Devsman::TcpErrorCode(context);
					SetSocketError(socket, error);
					return -error;
				}
				if (Devsman::IsTcpSendClosed(context)) {
					SetSocketError(socket, EPIPE);
					RecordSocketShutdownError();
					return -EPIPE;
				}
				if (ThreadHasUnblockedSignal(Taskman::CurrentTB())) return -EINTR;
				if (socket->send_timeout_ms && TimeoutExpired(start_tick, socket->send_timeout_ms)) {
					RecordSocketTimeoutError();
					return -EAGAIN;
				}
				SleepSocketPollStep(start_tick, socket->send_timeout_ms);
			}
		}
		const auto* bytes = reinterpret_cast<const uint8*>(payload);
		stduint total = 0;
		const stduint start_tick = tick;
		while (total < length) {
			const stdsint sent = Devsman::SendTcp(context, bytes + total, length - total);
			if (sent < 0) {
				int error = EPIPE;
				if (Devsman::HasTcpError(context)) {
					error = Devsman::TcpErrorCode(context);
					SetSocketError(socket, error);
				}
				else {
					SetSocketError(socket, EPIPE);
					RecordSocketShutdownError();
				}
				return total ? stdsint(total) : -error;
			}
			if (sent > 0) {
				total += stduint(sent);
				continue;
			}
			if (file->f_mode & O_NONBLOCK) {
				return total ? stdsint(total) : -EAGAIN;
			}
			if (socket->send_timeout_ms && TimeoutExpired(start_tick, socket->send_timeout_ms)) {
				RecordSocketTimeoutError();
				return total ? stdsint(total) : -EAGAIN;
			}
			while (!Devsman::HasTcpSendSpace(context)) {
				if (Devsman::HasTcpError(context)) {
					const int error = Devsman::TcpErrorCode(context);
					SetSocketError(socket, error);
					return total ? stdsint(total) : -error;
				}
				if (Devsman::IsTcpSendClosed(context)) {
					SetSocketError(socket, EPIPE);
					RecordSocketShutdownError();
					return total ? stdsint(total) : -EPIPE;
				}
				if (ThreadHasUnblockedSignal(Taskman::CurrentTB())) return total ? stdsint(total) : -EINTR;
				if (socket->send_timeout_ms && TimeoutExpired(start_tick, socket->send_timeout_ms)) {
					RecordSocketTimeoutError();
					return total ? stdsint(total) : -EAGAIN;
				}
				SleepSocketPollStep(start_tick, socket->send_timeout_ms);
			}
		}
		return stdsint(total);
		#endif
	}
	if (socket->type != Network::SocketType::Datagram) return -1;
	if (socket->protocol != Network::SocketProtocol::Default &&
		socket->protocol != Network::SocketProtocol::UDP) return -1;

	Network::SocketAddressIPv4 target = {};
	if (address) {
		if (address->domain != uint16(Network::SocketDomain::IPv4)) return -1;
		if (address->length < sizeof(Network::SocketAddressIPv4)) return -1;
		target = reinterpret_cast<const Network::SocketAddressIPv4&>(*address);
	}
	else {
		if (!socket->is_connected) return -1;
		Network::SocketWriteAddress(target, socket->remote_ipv4.address, socket->remote_ipv4.port);
	}
	if (!target.port || target.address.isZero()) return -1;
	if (socket->flags & SocketHandleFlagWriteShutdown) {
		SetSocketError(socket, EPIPE);
		RecordSocketShutdownError();
		return -1;
	}

	#if (_MCCA & 0xFF00) != 0x8600
	(void)payload;
	(void)length;
	return -1;
	#else
	if (!socket->is_bound) {
		uint16 local_port = 0;
		stduint inbox_id = stduint(-1);
		if (!Devsman::AllocateUdpPort(socket->local_ipv4.address, local_port, inbox_id)) {
			SetSocketError(socket, ENOBUFS);
			return -1;
		}
		socket->local_ipv4.port = local_port;
		socket->udp_inbox_id = inbox_id;
		socket->flags |= SocketHandleFlagLocalAddressAuto;
		socket->protocol = Network::SocketProtocol::UDP;
		socket->is_bound = true;
	}
	if (socket->is_connected) {
		const int error = Devsman::ConsumeUdpError(socket->local_ipv4.port,
			socket->remote_ipv4.address, socket->remote_ipv4.port);
		if (error) {
			SetSocketError(socket, error);
			return -1;
		}
	}

	const stdsint sent = Devsman::SendUdp(socket->local_ipv4.address, target.address,
		socket->local_ipv4.port, target.port, payload, length);
	if (sent < 0) {
		SetSocketError(socket, UDPTransportError(sent));
		return -1;
	}
	return sent;
	#endif
}

int Filesys::RecvSocket(vfs_file* file, void* payload, stduint capacity,
	Network::SocketAddress* address, stduint* address_length, stduint flags) {
	SocketHandle* socket = Filesys::GetSocket(file);
	if (!socket || !socket->is_bound) return -1;
	if (socket->domain != Network::SocketDomain::IPv4) return -1;
	if (socket->type == Network::SocketType::Stream) {
		if (socket->is_connecting && !RefreshTcpConnect(socket)) {
			return socket->last_error ? -socket->last_error : -EINPROGRESS;
		}
		if (!socket->is_connected) return socket->last_error ? -socket->last_error : -ENOTCONN;
		if (socket->protocol != Network::SocketProtocol::TCP &&
			socket->protocol != Network::SocketProtocol::Default) return -1;
		if (!capacity) return 0;
		#if (_MCCA & 0xFF00) != 0x8600
		(void)payload;
		(void)capacity;
		(void)address;
		(void)address_length;
		return -1;
		#else
		Network::TCPConnectionContext context{
			{ socket->local_ipv4.address, socket->local_ipv4.port },
			{ socket->remote_ipv4.address, socket->remote_ipv4.port },
		};
		if (socket->flags & (SocketHandleFlagReadShutdown | SocketHandleFlagPeerEof)) return 0;
		if (file->f_mode & O_NONBLOCK) flags &= ~syscall_net_io_flag_wait;
		stdsint received = Devsman::ReceiveTcp(context, payload, capacity);
		if (received < 0 && Devsman::HasTcpError(context)) {
			const int error = Devsman::TcpErrorCode(context);
			SetSocketError(socket, error);
			return -error;
		}
		else if (received < 0) {
			SetSocketError(socket, ECONNRESET);
			return -ECONNRESET;
		}
		if (received == 0 && (flags & syscall_net_io_flag_wait)) {
			if (!socket->receive_timeout_ms) {
				if (!Devsman::WaitTcpReceive(context)) {
					if (ThreadHasUnblockedSignal(Taskman::CurrentTB())) return -EINTR;
					if (Devsman::HasTcpError(context)) {
						const int error = Devsman::TcpErrorCode(context);
						SetSocketError(socket, error);
						return -error;
					}
					if (Devsman::IsTcpReceiveClosed(context)) {
						socket->flags |= SocketHandleFlagPeerEof;
						return 0;
					}
					return -ECONNRESET;
				}
			}
			else {
				const stduint start_tick = tick;
				while (!Devsman::HasTcpReceive(context)) {
					if (Devsman::HasTcpError(context)) {
						const int error = Devsman::TcpErrorCode(context);
						SetSocketError(socket, error);
						return -error;
					}
					if (ThreadHasUnblockedSignal(Taskman::CurrentTB())) return -EINTR;
					if (TimeoutExpired(start_tick, socket->receive_timeout_ms)) {
						RecordSocketTimeoutError();
						return -EAGAIN;
					}
					SleepSocketPollStep(start_tick, socket->receive_timeout_ms);
				}
			}
			received = Devsman::ReceiveTcp(context, payload, capacity);
			if (received < 0 && Devsman::HasTcpError(context)) {
				const int error = Devsman::TcpErrorCode(context);
				SetSocketError(socket, error);
				return -error;
			}
			else if (received < 0) {
				SetSocketError(socket, ECONNRESET);
				return -ECONNRESET;
			}
		}
		if (received == 0 && !(flags & syscall_net_io_flag_wait) &&
			!Devsman::IsTcpReceiveClosed(context)) return -EAGAIN;
		if (received == 0 && Devsman::IsTcpReceiveClosed(context)) {
			socket->flags |= SocketHandleFlagPeerEof;
		}
		(void)address;
		(void)address_length;
		return received;
		#endif
	}
	if (socket->type != Network::SocketType::Datagram) return -1;
	if (socket->flags & SocketHandleFlagReadShutdown) return 0;
	if (socket->protocol != Network::SocketProtocol::UDP &&
		socket->protocol != Network::SocketProtocol::Default) return -1;

	#if (_MCCA & 0xFF00) != 0x8600
	(void)payload;
	(void)capacity;
	(void)address;
	(void)address_length;
	return -1;
	#else
	Network::UDPDatagramContext context{};
	if (file->f_mode & O_NONBLOCK) flags &= ~syscall_net_io_flag_wait;

	stdsint received = 0;
	const stduint start_tick = tick;
	for (;;) {
		if (socket->is_connected) {
			const int error = Devsman::ConsumeUdpError(socket->local_ipv4.port,
				socket->remote_ipv4.address, socket->remote_ipv4.port);
			if (error) {
				SetSocketError(socket, error);
				return -1;
			}
		}
		received = Devsman::ReceiveUdp(socket->local_ipv4.port,
			socket->udp_inbox_id, context, payload, capacity);
		// Zero is a successfully received empty datagram; WouldBlock means no datagram.
		if (received >= 0) {
			if (socket->is_connected &&
				!(context.source.address == socket->remote_ipv4.address &&
					context.source.port == socket->remote_ipv4.port)) continue;
			break;
		}
		if (received != stdsint(Network::TransportError::WouldBlock) ||
			!(flags & syscall_net_io_flag_wait)) {
			SetSocketError(socket, UDPTransportError(received));
			return -1;
		}
		if (ThreadHasUnblockedSignal(Taskman::CurrentTB())) return -EINTR;
		if (!socket->receive_timeout_ms) {
			if (!Devsman::WaitUdp(socket->local_ipv4.port, socket->udp_inbox_id)) {
				if (ThreadHasUnblockedSignal(Taskman::CurrentTB())) return -EINTR;
				if (socket->is_connected) {
					const int error = Devsman::ConsumeUdpError(socket->local_ipv4.port,
						socket->remote_ipv4.address, socket->remote_ipv4.port);
					if (error) { SetSocketError(socket, error); return -1; }
				}
				SetSocketError(socket, ENOTCONN);
				return -1;
			}
		}
		else {
			if (TimeoutExpired(start_tick, socket->receive_timeout_ms)) {
				SetSocketError(socket, EAGAIN);
				RecordSocketTimeoutError();
				return -1;
			}
			SleepSocketPollStep(start_tick, socket->receive_timeout_ms);
		}
	}

	if (address && address_length && *address_length >= sizeof(Network::SocketAddressIPv4)) {
		auto* ipv4 = reinterpret_cast<Network::SocketAddressIPv4*>(address);
		Network::SocketWriteAddress(*ipv4, context.source.address, context.source.port);
		*address_length = sizeof(Network::SocketAddressIPv4);
	}
	return received;
	#endif
}

int Filesys::Poll(vfs_file* file, stduint events, stduint* revents) {
	if (!revents) return -1;
	*revents = 0;
	if (!file || !file->f_inode) return -1;
	const stduint type = file->f_inode->i_mode & I_TYPE_MASK;

	if (type == I_NAMED_PIPE) {
		PipeChannel* chan = (PipeChannel*)file->f_inode->internal_handler;
		if (!chan) return -1;
		bool old_if = chan->lock.Acquire();
		if ((events & syscall_poll_in) && (!chan->buffer.is_empty() || chan->writer_count == 0)) {
			*revents |= syscall_poll_in;
		}
		if ((events & syscall_poll_out) && !chan->buffer.is_full() && chan->reader_count != 0) {
			*revents |= syscall_poll_out;
		}
		if (chan->writer_count == 0) *revents |= syscall_poll_hangup;
		if (chan->reader_count == 0) *revents |= syscall_poll_error;
		chan->lock.Release(old_if);
		return 0;
	}

	if (type != I_SOCK) {
		const int access = file->f_mode & O_ACCMODE;
		if ((events & syscall_poll_in) && access != O_WRONLY) *revents |= syscall_poll_in;
		if ((events & syscall_poll_out) && access != O_RDONLY) *revents |= syscall_poll_out;
		return 0;
	}

	SocketHandle* socket = Filesys::GetSocket(file);
	if (!socket) return -1;
	if (socket->domain != Network::SocketDomain::IPv4) return -1;
	if (socket->type == Network::SocketType::Stream) {
		if (socket->protocol != Network::SocketProtocol::TCP &&
			socket->protocol != Network::SocketProtocol::Default) return -1;
		#if (_MCCA & 0xFF00) != 0x8600
		(void)events;
		return -1;
		#else
		if ((events & syscall_poll_in) && socket->is_listening &&
			Devsman::HasTcpAccept(socket->local_ipv4.address, socket->local_ipv4.port)) {
			*revents |= syscall_poll_in;
		}
		if (socket->last_error && !socket->is_connected) {
			*revents |= syscall_poll_error | syscall_poll_hangup;
			return 0;
		}
		if (socket->is_connecting) {
			if (RefreshTcpConnect(socket)) {
				if (events & syscall_poll_out) *revents |= syscall_poll_out;
			}
			else if (socket->last_error) {
				*revents |= syscall_poll_error | syscall_poll_hangup;
			}
			return 0;
		}
		if (socket->is_connected) {
			Network::TCPConnectionContext context{
				{ socket->local_ipv4.address, socket->local_ipv4.port },
				{ socket->remote_ipv4.address, socket->remote_ipv4.port },
			};
			const bool tcp_error = Devsman::HasTcpError(context);
			const bool tcp_receive = Devsman::HasTcpReceive(context);
			if (socket->last_error || (tcp_error && !(socket->flags & SocketHandleFlagTcpErrorConsumed))) {
				if (!socket->last_error) {
					SetSocketError(socket, Devsman::TcpErrorCode(context));
				}
				if ((events & syscall_poll_in) && tcp_receive) *revents |= syscall_poll_in;
				*revents |= syscall_poll_error | syscall_poll_hangup;
				return 0;
			}
			if (tcp_error) {
				if ((events & syscall_poll_in) && tcp_receive) *revents |= syscall_poll_in;
				*revents |= syscall_poll_hangup;
				return 0;
			}
			if (socket->flags & (SocketHandleFlagReadShutdown | SocketHandleFlagPeerEof)) {
				if (events & syscall_poll_in) *revents |= syscall_poll_in;
				*revents |= syscall_poll_hangup;
			}
			else {
				const bool receive_closed = Devsman::IsTcpReceiveClosed(context);
				if ((events & syscall_poll_in) && (tcp_receive || receive_closed)) {
					*revents |= syscall_poll_in;
				}
				if (receive_closed) *revents |= syscall_poll_hangup;
			}
			if (events & syscall_poll_out) {
				if (socket->flags & SocketHandleFlagWriteShutdown) {
					*revents |= syscall_poll_hangup;
				}
				else if (Devsman::IsTcpSendClosed(context)) {
					*revents |= syscall_poll_hangup;
				}
				else if (Devsman::HasTcpSendSpace(context)) {
					*revents |= syscall_poll_out;
				}
			}
		}
		return 0;
		#endif
	}
	if (socket->type != Network::SocketType::Datagram) return -1;
	if (socket->protocol != Network::SocketProtocol::UDP &&
		socket->protocol != Network::SocketProtocol::Default) return -1;

	#if (_MCCA & 0xFF00) != 0x8600
	(void)events;
	return -1;
	#else
	if (socket->last_error) {
		*revents |= syscall_poll_error;
		return 0;
	}
	if (socket->is_bound && socket->is_connected) {
		const int error = Devsman::ConsumeUdpError(socket->local_ipv4.port,
			socket->remote_ipv4.address, socket->remote_ipv4.port);
		if (error) {
			SetSocketError(socket, error);
			*revents |= syscall_poll_error;
			return 0;
		}
	}
	if ((events & syscall_poll_in) && socket->is_bound) {
		const bool udp_ready = socket->is_connected ?
			Devsman::HasUdpFrom(socket->local_ipv4.port, socket->udp_inbox_id,
				socket->remote_ipv4.address, socket->remote_ipv4.port) :
			Devsman::HasUdp(socket->local_ipv4.port, socket->udp_inbox_id);
		if (udp_ready) *revents |= syscall_poll_in;
	}
	if (events & syscall_poll_out) {
		*revents |= syscall_poll_out;
	}
	return 0;
	#endif
}

int Filesys::GetSocketAddress(vfs_file* file, bool peer,
	Network::SocketAddress* address, stduint* address_length) {
	SocketHandle* socket = Filesys::GetSocket(file);
	if (!socket || !address || !address_length) return -1;
	if (socket->domain != Network::SocketDomain::IPv4) return -1;
	if (*address_length < sizeof(Network::SocketAddressIPv4)) return -1;

	Network::SocketEndpointIPv4 endpoint{};
	if (peer) {
		if (!socket->is_connected) return -1;
		endpoint = socket->remote_ipv4;
	}
	else {
		if (socket->is_bound) endpoint = socket->local_ipv4;
		#if (_MCCA & 0xFF00) == 0x8600
		if (endpoint.address.isZero() && (socket->flags & SocketHandleFlagLocalAddressAuto)) {
			syscall_net_route_ipv4_t route{};
			syscall_net_interface_ipv4_t iface{};
			if (Devsman::GetDefaultIPv4Route(&route, sizeof(route)) &&
				Devsman::GetIPv4Interface(route.link_index, &iface, sizeof(iface))) {
				for0(i, Network::IPv4AddressLength) endpoint.address.octet[i] = iface.address[i];
			}
		}
		#endif
	}
	if (peer && !endpoint.port) return -1;

	auto* ipv4 = reinterpret_cast<Network::SocketAddressIPv4*>(address);
	Network::SocketWriteAddress(*ipv4, endpoint.address, endpoint.port);
	*address_length = sizeof(Network::SocketAddressIPv4);
	return 0;
}

int Filesys::SetSocketOption(vfs_file* file, stduint level, stduint option_name, int value) {
	SocketHandle* socket = Filesys::GetSocket(file);
	if (!socket) return -1;
	if (level == syscall_net_socket_level_socket) {
		switch (option_name) {
		case syscall_net_socket_option_reuse_address:
			if (socket->is_bound) return -1;
			if (value) socket->flags |= SocketHandleFlagReuseAddress;
			else socket->flags &= ~SocketHandleFlagReuseAddress;
			return 0;
		case syscall_net_socket_option_receive_timeout:
			if (value < 0) return -1;
			socket->receive_timeout_ms = stduint(value);
			return 0;
		case syscall_net_socket_option_send_timeout:
			if (value < 0) return -1;
			socket->send_timeout_ms = stduint(value);
			return 0;
		case syscall_net_socket_option_keepalive:
			if (socket->type != Network::SocketType::Stream) return -1;
			if (value) socket->flags |= SocketHandleFlagKeepAlive;
			else socket->flags &= ~SocketHandleFlagKeepAlive;
			return ApplyTcpKeepAlive(socket) ? 0 : -1;
		default:
			return -1;
		}
	}
	if (level != syscall_net_socket_level_tcp ||
		socket->type != Network::SocketType::Stream || value <= 0 ||
		stduint(value) > stduint(-1) / CONFIG_SysTickFreq) return -1;
	switch (option_name) {
	case syscall_net_tcp_option_keep_idle:
		socket->keepalive_idle_seconds = stduint(value);
		break;
	case syscall_net_tcp_option_keep_interval:
		socket->keepalive_interval_seconds = stduint(value);
		break;
	case syscall_net_tcp_option_keep_count:
		socket->keepalive_probe_limit = stduint(value);
		break;
	default:
		return -1;
	}
	return ApplyTcpKeepAlive(socket) ? 0 : -1;
}

int Filesys::GetSocketOption(vfs_file* file, stduint level, stduint option_name, int* value) {
	SocketHandle* socket = Filesys::GetSocket(file);
	if (!socket || !value) return -1;
	if (level == syscall_net_socket_level_tcp) {
		if (socket->type != Network::SocketType::Stream) return -1;
		switch (option_name) {
		case syscall_net_tcp_option_keep_idle:
			*value = int(socket->keepalive_idle_seconds);
			return 0;
		case syscall_net_tcp_option_keep_interval:
			*value = int(socket->keepalive_interval_seconds);
			return 0;
		case syscall_net_tcp_option_keep_count:
			*value = int(socket->keepalive_probe_limit);
			return 0;
		default:
			return -1;
		}
	}
	if (level != syscall_net_socket_level_socket) return -1;
	switch (option_name) {
	case syscall_net_socket_option_reuse_address:
		*value = (socket->flags & SocketHandleFlagReuseAddress) ? 1 : 0;
		return 0;
	case syscall_net_socket_option_type:
		*value = int(socket->type);
		return 0;
	case syscall_net_socket_option_receive_timeout:
		*value = int(socket->receive_timeout_ms);
		return 0;
	case syscall_net_socket_option_send_timeout:
		*value = int(socket->send_timeout_ms);
		return 0;
	case syscall_net_socket_option_keepalive:
		*value = (socket->flags & SocketHandleFlagKeepAlive) ? 1 : 0;
		return 0;
	case syscall_net_socket_option_error: {
		if (socket->is_connecting) RefreshTcpConnect(socket);
		*value = socket->last_error;
		#if (_MCCA & 0xFF00) == 0x8600
		bool has_tcp_error = false;
		if (!*value &&
			socket->domain == Network::SocketDomain::IPv4 &&
			socket->type == Network::SocketType::Stream &&
			socket->protocol == Network::SocketProtocol::TCP &&
			socket->is_connected) {
			Network::TCPConnectionContext context{
				{ socket->local_ipv4.address, socket->local_ipv4.port },
				{ socket->remote_ipv4.address, socket->remote_ipv4.port },
			};
			has_tcp_error = Devsman::HasTcpError(context);
			if (has_tcp_error && !(socket->flags & SocketHandleFlagTcpErrorConsumed)) {
				*value = Devsman::TcpErrorCode(context);
			}
		}
		else if (*value &&
			socket->domain == Network::SocketDomain::IPv4 &&
			socket->type == Network::SocketType::Stream &&
			socket->protocol == Network::SocketProtocol::TCP &&
			socket->is_connected) {
			Network::TCPConnectionContext context{
				{ socket->local_ipv4.address, socket->local_ipv4.port },
				{ socket->remote_ipv4.address, socket->remote_ipv4.port },
			};
			has_tcp_error = Devsman::HasTcpError(context);
		}
		if (*value && has_tcp_error) socket->flags |= SocketHandleFlagTcpErrorConsumed;
		if (!*value &&
			socket->domain == Network::SocketDomain::IPv4 &&
			socket->type == Network::SocketType::Datagram &&
			socket->protocol == Network::SocketProtocol::UDP &&
			socket->is_bound && socket->is_connected) {
			*value = Devsman::ConsumeUdpError(socket->local_ipv4.port,
				socket->remote_ipv4.address, socket->remote_ipv4.port);
		}
		#endif
		socket->last_error = 0;
		return 0;
	}
	default:
		return -1;
	}
}

int Filesys::ShutdownSocket(vfs_file* file, stduint how) {
	SocketHandle* socket = Filesys::GetSocket(file);
	if (!socket || !socket->is_connected) return -1;
	if (how != syscall_net_shutdown_read &&
		how != syscall_net_shutdown_write &&
		how != syscall_net_shutdown_both) return -1;
	if (socket->domain != Network::SocketDomain::IPv4) return -1;

	if (how == syscall_net_shutdown_write || how == syscall_net_shutdown_both) {
		if (!(socket->flags & SocketHandleFlagWriteShutdown)) {
			if (socket->type == Network::SocketType::Stream &&
				socket->protocol == Network::SocketProtocol::TCP) {
				#if (_MCCA & 0xFF00) == 0x8600
				Network::TCPConnectionContext context{
					{ socket->local_ipv4.address, socket->local_ipv4.port },
					{ socket->remote_ipv4.address, socket->remote_ipv4.port },
				};
				if (!Devsman::ShutdownTcpWrite(context)) return -1;
				#else
				return -1;
				#endif
			}
			socket->flags |= SocketHandleFlagWriteShutdown;
		}
	}
	if (how == syscall_net_shutdown_read || how == syscall_net_shutdown_both) {
		if (!(socket->flags & SocketHandleFlagReadShutdown)) {
			if (socket->type == Network::SocketType::Stream &&
				socket->protocol == Network::SocketProtocol::TCP &&
				socket->is_connected) {
				#if (_MCCA & 0xFF00) == 0x8600
				Network::TCPConnectionContext context{
					{ socket->local_ipv4.address, socket->local_ipv4.port },
					{ socket->remote_ipv4.address, socket->remote_ipv4.port },
				};
				if (!Devsman::ShutdownTcpReceive(context)) return -1;
				#else
				return -1;
				#endif
			}
			socket->flags |= SocketHandleFlagReadShutdown;
		}
	}
	return 0;
}

int Filesys::ReadPipe(PipeChannel* chan, void* buf, stduint count) {
	if (!chan) return -1;
	stduint bytes_read = 0;
	byte* dst = (byte*)buf;
	
	while (bytes_read < count) {
		bool old_if = chan->lock.Acquire();
		
		if (chan->buffer.is_empty()) {
			if (chan->writer_count == 0) {
				// EOF
				chan->lock.Release(old_if);
				break;
			}
			ThreadBlock* th = Taskman::CurrentTB();
			PipeAddWaiter(chan->read_wait_head, chan, th);
			chan->lock.Release(old_if);
			// Block() takes scheduler_lock, so it must run after pipe Spinlock
			// release. If an event wins this window, Unblock() records pending_wake;
			// if a signal wins while the thread is still Running, cancel the waiter here.
			if (PipeInterrupted(th)) {
				Filesys::CancelPipeWait(th);
				return bytes_read ? bytes_read : -4;
			}
			th->Block(ThreadBlock::BlockReason::BR_RecvPipe);
			if (th->state != ThreadBlock::State::Pended) {
				continue;
			}
			if (PipeInterrupted(th)) {
				Filesys::CancelPipeWait(th);
				th->Unblock(ThreadBlock::BlockReason::BR_RecvPipe);
				return bytes_read ? bytes_read : -4;
			}
			Taskman::Schedule(true);
			if (PipeInterrupted(th)) return bytes_read ? bytes_read : -4;
			// Woken up, loop again
			continue;
		}
		
		// Read as much as possible
		while (bytes_read < count && !chan->buffer.is_empty()) {
			int ch = chan->buffer.inn();
			if (ch == -1) break;
			dst[bytes_read++] = (byte)ch;
		}
		
		ThreadBlock* wake_list = PipeTakeWaitList(chan->write_wait_head);
		chan->lock.Release(old_if);
		
		PipeWakeList(wake_list, ThreadBlock::BlockReason::BR_SendPipe);
	}
	
	return bytes_read;
}

int Filesys::WritePipe(PipeChannel* chan, const void* buf, stduint count) {
	if (!chan) return -1;
	stduint bytes_written = 0;
	const byte* src = (const byte*)buf;
	
	while (bytes_written < count) {
		bool old_if = chan->lock.Acquire();
		
		if (chan->reader_count == 0) {
			// POSIX: write to pipe with no readers -> SIGPIPE
			chan->lock.Release(old_if);
			// Send SIGPIPE to current process
			ThreadBlock* th = Taskman::CurrentTB();
			sys_kill(th->parent_process->pid, SIGPIPE, 0);
			return -1; // -EPIPE
		}
		
		if (chan->buffer.is_full()) {
			ThreadBlock* th = Taskman::CurrentTB();
			PipeAddWaiter(chan->write_wait_head, chan, th);
			chan->lock.Release(old_if);
			// Block() takes scheduler_lock, so it must run after pipe Spinlock
			// release. If an event wins this window, Unblock() records pending_wake;
			// if a signal wins while the thread is still Running, cancel the waiter here.
			if (PipeInterrupted(th)) {
				Filesys::CancelPipeWait(th);
				return bytes_written ? bytes_written : -4;
			}
			th->Block(ThreadBlock::BlockReason::BR_SendPipe);
			if (th->state != ThreadBlock::State::Pended) {
				continue;
			}
			if (PipeInterrupted(th)) {
				Filesys::CancelPipeWait(th);
				th->Unblock(ThreadBlock::BlockReason::BR_SendPipe);
				return bytes_written ? bytes_written : -4;
			}
			Taskman::Schedule(true);
			if (PipeInterrupted(th)) return bytes_written ? bytes_written : -4;
			
			continue;
		}
		
		// Write as much as possible
		stduint chunk = count - bytes_written;
		int written = chan->buffer.out((const char*)(src + bytes_written), chunk);
		bytes_written += written;
		
		ThreadBlock* wake_list = PipeTakeWaitList(chan->read_wait_head);
		chan->lock.Release(old_if);
		
		PipeWakeList(wake_list, ThreadBlock::BlockReason::BR_RecvPipe);
	}
	
	return bytes_written;
}

static void PipeClearWaiter(ThreadBlock* th) {
	if (!th) return;
	th->pipe_wait_channel = nullptr;
	th->pipe_wait_prev = nullptr;
	th->pipe_wait_next = nullptr;
}

static void PipeAddWaiter(ThreadBlock*& head, PipeChannel* chan, ThreadBlock* th) {
	if (!th) return;
	PipeClearWaiter(th);
	th->pipe_wait_channel = chan;
	th->pipe_wait_next = head;
	if (head) head->pipe_wait_prev = th;
	head = th;
}

static bool PipeRemoveWaiter(ThreadBlock*& head, ThreadBlock* th) {
	if (!th) return false;
	ThreadBlock* crt = head;
	while (crt && crt != th) crt = crt->pipe_wait_next;
	if (!crt) return false;
	if (crt->pipe_wait_prev) crt->pipe_wait_prev->pipe_wait_next = crt->pipe_wait_next;
	else head = crt->pipe_wait_next;
	if (crt->pipe_wait_next) crt->pipe_wait_next->pipe_wait_prev = crt->pipe_wait_prev;
	PipeClearWaiter(crt);
	return true;
}

static ThreadBlock* PipeTakeWaitList(ThreadBlock*& head) {
	ThreadBlock* wake_head = nullptr;
	while (head) {
		ThreadBlock* th = head;
		head = th->pipe_wait_next;
		PipeClearWaiter(th);
		th->pipe_wait_next = wake_head;
		wake_head = th;
	}
	return wake_head;
}

static void PipeWakeList(ThreadBlock* head, ThreadBlock::BlockReason reason) {
	while (head) {
		ThreadBlock* th = head;
		head = th->pipe_wait_next;
		th->pipe_wait_next = nullptr;
		th->Unblock(reason);
	}
}

static bool PipeInterrupted(ThreadBlock* th) {
	return ThreadHasUnblockedSignal(th);
}

static void DestroyPipeChannel(PipeChannel* chan) {
	if (!chan) return;
	{
		SpinlockLocal guard(&pipe_channel_list_lock);
		PipeChannel* prev = nullptr;
		PipeChannel* crt = pipe_channel_list;
		while (crt && crt != chan) {
			prev = crt;
			crt = crt->global_next;
		}
		if (crt) {
			if (prev) prev->global_next = crt->global_next;
			else pipe_channel_list = crt->global_next;
		}
		chan->global_next = nullptr;
	}
	delete[] (char*)chan->buffer.slice.address;
	delete chan;
}

PipeChannel* Filesys::AcquirePipeChannel(vfs_file* file) {
	if (!file || !file->f_inode) return nullptr;
	PipeChannel* chan = (PipeChannel*)file->f_inode->internal_handler;
	if (!chan) return nullptr;
	ThreadBlock* th = Taskman::CurrentTB();
	bool old_if = chan->lock.Acquire();
	if (chan->closing) {
		chan->lock.Release(old_if);
		return nullptr;
	}
	chan->active_io++;
	if (th) th->pipe_io_channel = chan;
	chan->lock.Release(old_if);
	return chan;
}

void Filesys::ReleasePipeChannel(PipeChannel* chan) {
	if (!chan) return;
	ThreadBlock* th = Taskman::CurrentTB();
	bool old_if = chan->lock.Acquire();
	if (chan->active_io) chan->active_io--;
	if (th && th->pipe_io_channel == chan) th->pipe_io_channel = nullptr;
	const bool destroy = chan->closing && chan->active_io == 0;
	chan->lock.Release(old_if);
	if (destroy) DestroyPipeChannel(chan);
}

int Filesys::ReadPipe(vfs_file* file, void* buf, stduint count) {
	PipeChannel* chan = AcquirePipeChannel(file);
	if (!chan) return -1;
	int ret = ReadPipe(chan, buf, count);
	ReleasePipeChannel(chan);
	return ret;
}

int Filesys::WritePipe(vfs_file* file, const void* buf, stduint count) {
	PipeChannel* chan = AcquirePipeChannel(file);
	if (!chan) return -1;
	int ret = WritePipe(chan, buf, count);
	ReleasePipeChannel(chan);
	return ret;
}

void Filesys::CancelPipeWait(::ThreadBlock* th, bool release_io) {
	if (!th) return;
	// pipe_wait_channel is only non-null while the thread is linked in a pipe
	// wait list; pipe_io_channel covers the dying-thread window after wake.
	PipeChannel* chan = th->pipe_wait_channel ? th->pipe_wait_channel : th->pipe_io_channel;
	if (!chan) return;
	PipeChannel* destroy_chan = nullptr;
	bool old_if = chan->lock.Acquire();
	PipeRemoveWaiter(chan->read_wait_head, th);
	PipeRemoveWaiter(chan->write_wait_head, th);
	// release_io is only for process/thread death: the interrupted thread will
	// never return to its pipe frame and therefore cannot call ReleasePipeChannel.
	if (release_io && th->pipe_io_channel == chan && chan->active_io) {
		chan->active_io--;
		th->pipe_io_channel = nullptr;
		if (chan->closing && chan->active_io == 0) destroy_chan = chan;
	}
	chan->lock.Release(old_if);
	if (destroy_chan) DestroyPipeChannel(destroy_chan);
}

int Filesys::ClosePipe(vfs_file* file) {
	PipeChannel* chan = (PipeChannel*)file->f_inode->internal_handler;
	if (!chan) return -1;
	SharedPtr<vfs_inode> inode = static_cast<SharedPtr<vfs_inode>&&>(file->f_inode);
	
	bool old_if = chan->lock.Acquire();
	ThreadBlock* wake_list = nullptr;
	ThreadBlock::BlockReason wake_reason = ThreadBlock::BlockReason::BR_None;
	if ((file->f_mode & O_ACCMODE) == O_RDONLY) {
		chan->reader_count--;
		if (chan->reader_count == 0) {
			wake_list = PipeTakeWaitList(chan->write_wait_head);
			wake_reason = ThreadBlock::BlockReason::BR_SendPipe;
		}
	} else if ((file->f_mode & O_ACCMODE) == O_WRONLY) {
		chan->writer_count--;
		if (chan->writer_count == 0) {
			wake_list = PipeTakeWaitList(chan->read_wait_head);
			wake_reason = ThreadBlock::BlockReason::BR_RecvPipe;
		}
	}
	
	bool destroy = (chan->reader_count == 0 && chan->writer_count == 0);
	if (destroy) {
		chan->closing = true;
		inode->internal_handler = nullptr;
		destroy = chan->active_io == 0;
	}
	chan->lock.Release(old_if);
	
	// Unblock waiters outside the pipe lock to avoid lock-order inversion
	// (Unblock acquires scheduler_lock; keep pipe Spinlock out of that path).
	PipeWakeList(wake_list, wake_reason);
	
	if (destroy) DestroyPipeChannel(chan);
	delete file;
	return 0;
}

int Filesys::CloseSocket(vfs_file* file) {
	SocketHandle* socket = Filesys::GetSocket(file);
	if (!socket) return -1;

	bool destroy = false;
	Network::SocketDomain domain = Network::SocketDomain::Unspec;
	Network::SocketProtocol protocol = Network::SocketProtocol::Default;
	stduint udp_inbox_id = stduint(-1);
	bool is_bound = false;
	bool is_connected = false;
	bool is_listening = false;
	Network::SocketEndpointIPv4 local_ipv4 = {};
	Network::SocketEndpointIPv4 remote_ipv4 = {};
	SharedPtr<vfs_inode> inode;
	{
		MutexLocal guard(&vfs_lock);
		inode = static_cast<SharedPtr<vfs_inode>&&>(file->f_inode);
		destroy = inode.unique();
		if (destroy) {
			domain = socket->domain;
			protocol = socket->protocol;
			udp_inbox_id = socket->udp_inbox_id;
			is_bound = socket->is_bound;
			is_connected = socket->is_connected;
			is_listening = socket->is_listening;
			local_ipv4 = socket->local_ipv4;
			remote_ipv4 = socket->remote_ipv4;
		}
		else inode.reset();
	}
	delete file;

	if (destroy) {
		#if (_MCCA & 0xFF00) == 0x8600
		if (domain == Network::SocketDomain::IPv4 &&
			is_bound && protocol == Network::SocketProtocol::UDP && local_ipv4.port) {
			Devsman::CloseUdpPort(local_ipv4.port, udp_inbox_id);
		}
		if (domain == Network::SocketDomain::IPv4 &&
			is_connected && !is_listening &&
			protocol == Network::SocketProtocol::TCP && local_ipv4.port) {
			Network::TCPConnectionContext context{
				{ local_ipv4.address, local_ipv4.port },
				{ remote_ipv4.address, remote_ipv4.port },
			};
			Devsman::CloseTcpConnection(context);
		}
		if (domain == Network::SocketDomain::IPv4 &&
			is_listening && protocol == Network::SocketProtocol::TCP && local_ipv4.port) {
			Devsman::CloseTcpPort(local_ipv4.address, local_ipv4.port);
		}
		#endif
		delete socket;
		inode->internal_handler = nullptr;
	}
	return 0;
}


int Filesys::GetErrorNumber(FilesysError error) {
	switch (error) {
	case FilesysError::Success: return 0;
	case FilesysError::NotFound: return ENOENT;
	case FilesysError::AlreadyExists: return EEXIST;
	case FilesysError::NotDirectory: return ENOTDIR;
	case FilesysError::IsDirectory: return EISDIR;
	case FilesysError::DirectoryNotEmpty: return ENOTEMPTY;
	case FilesysError::AccessDenied: return EACCES;
	case FilesysError::OperationNotPermitted: return EPERM;
	case FilesysError::ReadOnly: return EROFS;
	case FilesysError::NoSpace: return ENOSPC;
	case FilesysError::QuotaExceeded: return EDQUOT;
	case FilesysError::NoMemory: return ENOMEM;
	case FilesysError::InvalidArgument: return EINVAL;
	case FilesysError::Unsupported: return EOPNOTSUPP;
	case FilesysError::Overflow: return EOVERFLOW;
	default: return EIO;
	}
}
