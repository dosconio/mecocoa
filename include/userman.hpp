#ifndef USERMAN_HPP_
#define USERMAN_HPP_

#include <c/stdinc.h>
#include <cpp/vector>
#include <cpp/ISO_IEC_STD/memory>

#define UID_MAX 0x7FFFFFFFu
#define GID_MAX 0x7FFFFFFFu

// Published sets expose values only; Userman builds and normalizes replacements before publication.
class SupplementaryGroups {
	friend class Userman;
	uni::Vector<uint32> ids;
public:
	stduint Count() const { return ids.Count(); }
	uint32 At(stduint index) const { return *static_cast<const uint32*>(ids.Locate(index)); }
	bool Contains(uint32 gid) const;
};

// Numeric credentials are independent of account names, storage, and authentication.
struct UserCredential {
	uint32 uid = 0;
	uint32 gid = 0;
};

struct ProcessCredentials {
	UserCredential real;
	UserCredential efct;// effective
	UserCredential save;
	uni::SharedPtr<const SupplementaryGroups> groups;
};

struct ProcessCreationContext {
	ProcessCredentials credentials;
	uint32 mask = 0022;
};

class ProcessBlock;

struct UserRecord {
	uint32 uid;
	uint32 gid;
	const char* name;
	const char* home;
	const char* shell;
};

struct GroupRecord {
	uint32 gid;
	const char* name;
	const uint32* members;
	stduint member_count;
};

class Userman {
public:
	// Built-in records are immutable and their strings remain valid for the kernel lifetime.
	static const UserRecord* FindUser(uint32 uid);
	static const UserRecord* FindUser(const char* name);
	static const GroupRecord* FindGroup(uint32 gid);
	static const GroupRecord* FindGroup(const char* name);
	// Return one coherent value and release the identity lock before entering another subsystem.
	static ProcessCredentials GetCredentials(ProcessBlock& process);
	// Snapshot identity and creation policy under one lock; umask only removes rwx bits on creation.
	static ProcessCreationContext GetCreationContext(ProcessBlock& process);
	static uint32 ExchangeCreationMask(ProcessBlock& process, uint32 mask);
	static void InitializeCreationMask(ProcessBlock& process, uint32 mask);
	// The destination must be unpublished; initialization never acquires a second process lock.
	static void InitializeCredentials(ProcessBlock& process, const ProcessCredentials& credentials);
	static void InheritCredentials(ProcessBlock& process, ProcessBlock& parent);
	// Effective root may replace all IDs; unprivileged changes follow real and saved IDs.
	static int SetUserID(ProcessBlock& process, uint32 uid);
	static int SetGroupID(ProcessBlock& process, uint32 gid);
	static int SetEffectiveUserID(ProcessBlock& process, uint32 uid);
	static int SetEffectiveGroupID(ProcessBlock& process, uint32 gid);
	static void CommitExecCredentials(ProcessBlock& process, const ProcessCredentials& credentials);
	// User arrays are copied before entry; only root may replace its current process group set.
	static int SetGroups(ProcessBlock& process, const stdsint* groups, stduint count);
	// Resolve explicit account memberships plus the supplied base GID without changing any process.
	static int AccountGroups(const char* name, uint32 base, uni::SharedPtr<const SupplementaryGroups>& result);
	// Permission checks match the primary GID or a member of the immutable supplementary set.
	static bool HasGroup(const ProcessCredentials& credentials, uint32 gid);
	static bool IsRoot(ProcessBlock& process);
	static bool MayControl(ProcessBlock& caller, ProcessBlock& target);
	// Authenticate and replace both IDs and the account group set together; the prototype password is deliberately fixed to p.
	static int Login(ProcessBlock& process, const char* name, const char* password);
private:
	static void NormalizeGroups(SupplementaryGroups& groups);
};

#endif
