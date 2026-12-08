#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <c/format/ELF.h>

static volatile int dynamic_program_data = 0x1234;

static int TestSetIdProbe(char* argv[], char* envp[]) {
	const uid_t expected_uid = uid_t(atoi(argv[2]));
	const gid_t expected_gid = gid_t(atoi(argv[3]));
	if (getuid() != 1000 || geteuid() != expected_uid || getgid() != 1000 ||
		getegid() != expected_gid || getgroups(0, nullptr) != 0) return 1;
	while (*envp) envp++;
	const auto* auxv = (const stduint*)(envp + 1);
	stduint uid = ~stduint(0), euid = ~stduint(0), gid = ~stduint(0), egid = ~stduint(0), secure = ~stduint(0);
	for (; auxv[0] != AT_NULL; auxv += 2) {
		if (auxv[0] == AT_UID) uid = auxv[1];
		if (auxv[0] == AT_EUID) euid = auxv[1];
		if (auxv[0] == AT_GID) gid = auxv[1];
		if (auxv[0] == AT_EGID) egid = auxv[1];
		if (auxv[0] == AT_SECURE) secure = auxv[1];
	}
	if (uid != 1000 || euid != stduint(expected_uid) || gid != 1000 ||
		egid != stduint(expected_gid) || secure != stduint(expected_uid != 1000 || expected_gid != 1000)) return 2;
	if (seteuid(1000) || setegid(1000) || setegid(expected_gid)) return 3;
	errno = 0;
	if (setuid(1234) != -1 || errno != EPERM) return 4;
	if (!expected_uid) {
		if (seteuid(0) || getuid() != 1000 || geteuid() != 0) return 5;
		if (setgid(1000) || setuid(1000)) return 6;
		errno = 0;
		if (seteuid(0) != -1 || errno != EPERM) return 7;
		errno = 0;
		if (setegid(1001) != -1 || errno != EPERM) return 8;
	}
	else {
		errno = 0;
		if (seteuid(0) != -1 || errno != EPERM) return 9;
	}
	const char passed = 'S';
	return write(atoi(argv[4]), &passed, 1) == 1 ? 0 : 10;
}

int main(int argc, char* argv[], char* envp[]) {
	if (argc == 5 && !strcmp(argv[1], "--setid-probe")) return TestSetIdProbe(argv, envp);
	if (argc == 5 && !strcmp(argv[1], "--stage15-hold")) {
		const int ready_fd = atoi(argv[2]);
		const int release_fd = atoi(argv[3]);
		const int marker = atoi(argv[4]);
		if (ready_fd < 0 || release_fd < 0 || marker < 1 || marker > 2)
			return 2;
		errno = 0x500 + marker;
		const char ready = 'R';
		if (write(ready_fd, &ready, 1) != 1) return 3;
		close(ready_fd);
		char release = 0;
		if (read(release_fd, &release, 1) != 1 || release != 'G')
			return 4;
		close(release_fd);
		if (errno != 0x500 + marker) return 5;
		printf("Stage 15 libc worker %d released.\n", marker);
		return 0;
	}
	if (argc == 5 && !strcmp(argv[1], "--stage14-hold")) {
		const int ready_fd = atoi(argv[2]);
		const int release_fd = atoi(argv[3]);
		const int marker = atoi(argv[4]);
		if (ready_fd < 0 || release_fd < 0 || marker < 1 || marker > 2)
			return 2;
		dynamic_program_data = marker;
		const char ready = 'R';
		if (write(ready_fd, &ready, 1) != 1) return 3;
		close(ready_fd);
		char release = 0;
		if (read(release_fd, &release, 1) != 1 || release != 'G')
			return 4;
		close(release_fd);
		if (dynamic_program_data != marker) return 5;
		printf("Stage 14 worker %d released.\n", marker);
		return 0;
	}
    if (argc <= 1) {
        printf("\n");
        return 0;
    }
    for (int i = 1; i < argc; i++) {
        printf("%s", argv[i]);
        if (i < argc - 1) {
            printf(" ");
        }
    }
    printf("\n");
    return 0;
}
