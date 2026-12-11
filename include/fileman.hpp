#ifndef FILEMAN_HPP_
#define FILEMAN_HPP_

#include <cpp/vector>
#include <cpp/ISO_IEC_STD/memory>
#include <cpp/trait/StorageTrait.hpp>
#include <c/storage/harddisk.h>
// The version just consider primary IDE

const stduint DEFAULT_FILES_LIMIT = 128;

// for 2 disks
#define	DRV_OF_DEV(dev) (dev <= MAX_PRIM ? \
	dev / NR_PRIM_PER_DRIVE : \
	(dev - MINOR_hd1a) / NR_SUB_PER_DRIVE)

#define MAX_DRIVES 4 // both primary and secondary IDE

#define MAX_PRIM        (MAX_DRIVES * NR_PRIM_PER_DRIVE - 1) // 9. prim_dev ranges in hd[0-9] (h[0] h[1~4], h[5], h[6~9])
#define MAX_SUBPARTITIONS    (NR_SUB_PER_DRIVE * MAX_DRIVES)

// 0:0
#define MINOR_hd1a       0x10// should greater than MAX_PRIM
#define MINOR_hd2a       (MINOR_hd1a+NR_SUB_PER_PART)
#define MINOR_hd3a       (MINOR_hd1a+NR_SUB_PER_PART*2)
#define MINOR_hd4a       (MINOR_hd1a+NR_SUB_PER_PART*3)
// 0:1
#define MINOR_hd5a       (MINOR_hd1a+NR_SUB_PER_DRIVE)
#define MINOR_hd6a       (MINOR_hd1a+NR_SUB_PER_DRIVE+NR_SUB_PER_PART*1)
#define MINOR_hd7a       (MINOR_hd1a+NR_SUB_PER_DRIVE+NR_SUB_PER_PART*2)
#define MINOR_hd8a       (MINOR_hd1a+NR_SUB_PER_DRIVE+NR_SUB_PER_PART*3)
#define DEVS_PER2D       (MINOR_hd1a+NR_SUB_PER_DRIVE*2)
// 1:0
#define MINOR_hd9a       (DEVS_PER2D*1 + MINOR_hd1a + NR_SUB_PER_PART*0)

/* 2disc-group method
fixed2.vhd1        0x01
    fixed2.vhd2    0x02
    ├─fixed2.vhd5  0x20
    ├─fixed2.vhd6  0x21
    └─fixed2.vhd7  0x22
*/


enum MajorDevice {
	DEV_NULL = 0,
	DEV_FLOPPY,
	DEV_CDROM,
	DEV_HDD,
	DEV_TTY,
	DEV_SCSI,
	//
	DEV_MAX
};


extern uni::Harddisk_PATA* disks[MAX_DRIVES];

// for IDE0:0 and IDE0:1
// Should be done by syscall. But here is linked as one program
inline static uni::Harddisk_PATA* IndexDisk(unsigned dev) {
	unsigned drv_id = DRV_OF_DEV(dev);
	if (drv_id >= MAX_DRIVES) return NULL;
	return disks[drv_id];
}

enum class FiledevMsg {
	TEST,
	RUPT,
	CLOSE,//(diskno) noreturn
	READ, //I(diskno, lba) O:1 O:data_sector
	WRITE,//I(diskno, lba) O:1 O:data_sector
	GETPS,// legacy geometry query slot, no longer used by PATA runtime path
	OPEN,//(...) -> new_device_id
};// for fileman-hd

enum class FilemanMsg {
	TEST, // Test the service.
	RUPT, // Handle a device interrupt.
	OPEN, // Open or create a file or directory.
	CLOSE, // Close a descriptor.
	READ, // Read file contents.
	WRITE, // Write file contents.
	REMOVE, // Remove a file or directory entry.
	ENUMER, // Read directory entries.
	SETD, // Change the working directory.
	GETD, // Read the working-directory path.
	STAT, // Read status; [tid, path, output, query] selects the result layout and symlink handling.
	PERMIT, // Set file permissions or ownership.
	RENAME, // Rename a directory entry.
	SYMLINK, // Create a symbolic link.
	LINK, // Create a hard link.
	READLINK, // Read a symbolic-link target.
	DIRECTORY_POSITION, // Query or set the directory-stream position.

	STORAGE_READY, // Notify that storage is ready.
	USB_MSC_PROBE, // Probe a USB mass-storage device.
	USB_MSC_MOUNT, // Mount a USB mass-storage device.
	USB_MSC_UNMOUNT, // Unmount a USB mass-storage device.
	LOAD_DRIVER_FILE, // Load a driver image.
	INITIALIZE_FREETYPE, // Initialize the font library.
	START_SERIAL_COT, // Start a shell for a serial terminal.

	EXTEND, // Execute FILE operations; [operation, argument, request].
	TEMP, // Run temporary diagnostics.
};

#include <c/API-POSIX/fcntl.h>

struct inode;
namespace uni { struct vfs_dentry; struct vfs_inode; }
namespace uni { struct vfs_file; }
struct FileDescriptor {
	uni::SharedPtr<uni::vfs_file> owner;
	uni::vfs_file* vfile = nullptr; // Borrowed alias, valid while owner is retained.
	bool reserved = false;
};

#define	INVALID_INODE 0
#define	ROOT_INODE    1

#define dev_domain_bits 16
#define	MAKE_DEV(a,b)		((a << dev_domain_bits) | b)
inline static stduint get_drv_pid(u32 dev) {
	// 0b1111 is for
	u32 drv = dev >> dev_domain_bits;
	return drv;
}

FileDescriptor* FileDescriptor_Clone(FileDescriptor* src);

#ifndef _ACCM
struct ProcFiles {
	~ProcFiles();
	uni::Vector<FileDescriptor*> pfiles;
	uni::vfs_dentry* cwd = nullptr;  // Current Working Directory
	// Retain directory storage after its namespace entry has been removed.
	uni::SharedPtr<uni::vfs_inode> cwd_inode;
	uint64 cwd_identity = 0; // Root uses zero; other directories must still belong to a live mount.
	uni::vfs_dentry* root = nullptr; // Root for chroot
};
#endif

#endif
