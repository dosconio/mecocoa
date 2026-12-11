// ASCII g++ TAB4 LF
// AllAuthor: @ArinaMgk
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"

#include <c/format/filesys/FAT.h>
#include <c/format/filesys/CD.h>
#include <c/format/filesys/exFAT.hpp>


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

#if CONFIG_FILESYS_EXFAT
file_system_type fs_exfat = { "exfat", [](StorageTrait& storage, stduint dev) -> FilesysTrait* {
		auto partition = make_unique<DiscPartition>(storage, dev);
		if (!partition) return nullptr;
		const auto slice = partition->getSlice();
		if (!slice.length || slice.address > stduint(-1) - (slice.length - 1)) return nullptr;
		ploginfo("[exFAT] probe dev=%u start=%u blocks=%u block-bytes=%u type=%[8H]", dev, slice.address, slice.length, partition->Block_Size, stduint(slice.sys_id));
		auto filesystem = make_unique<FilesysExFAT>(*partition);
		if (!filesystem) { plogwarn("[exFAT] probe allocation failed dev=%u", dev); return nullptr; }
		SystemTimeInfo time_info{};
		Systime::GetSystemTimeInfo(time_info);
		ExFAT_LoadOptions options;
		options.writable = options.writable && partition->writable;
		options.utc_offset_minutes = time_info.config.utc_offset_minutes;
		if (!filesystem->loadfs(&options)) {
			if (filesystem->error == FilesysError::NotFound)
				ploginfo("[exFAT] no signature dev=%u", dev);
			else
				plogwarn("[exFAT] load failed dev=%u errno=%u", dev, stduint(Filesys::GetErrorNumber(filesystem->error)));
			return nullptr;
		}
		ploginfo("[exFAT] %s backend ready dev=%u", options.writable ? "read/write" : "read-only", dev);
		partition.release();
		return filesystem.release();
	},
	nullptr
};
#endif
