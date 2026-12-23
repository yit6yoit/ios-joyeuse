/* SPDX-License-Identifier: MIT */
/*
 * hfsgrow [--go]: let the iOS volume use the whole userdata partition.
 *
 * The root image is 16 GiB, the partition 50 to 110. XNU can grow a mounted, journaled HFS+ volume
 * (HFSIOC_RESIZE_VOLUME); Apple's installers used the same call. The last GiB stays free: the kernel keeps its log
 * and the test pictures at the very end of the partition. Without --go it only says what it would do.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <unistd.h>

#define RESIZE_VOLUME _IOW('h', 2, uint64_t)    /* hfs_fsctl.h */
#define BLOCK_SIZE    _IOR('d', 24, uint32_t)   /* sys/disk.h */
#define BLOCK_COUNT   _IOR('d', 25, uint64_t)
extern int fsctl(const char *, unsigned long, void *, unsigned int);

static int size_now(uint64_t *total, uint64_t *left, char *from, char *type)
{
	struct statfs s;
	if (statfs("/", &s)) return -1;
	*total = (uint64_t)s.f_blocks * s.f_bsize; *left = (uint64_t)s.f_bavail * s.f_bsize;
	strlcpy(from, s.f_mntfromname, MAXPATHLEN); strlcpy(type, s.f_fstypename, 32);
	return 0;
}

int main(int argc, char **argv)
{
	uint64_t total, left, count = 0, want; uint32_t bs = 0; char from[MAXPATHLEN], type[32], raw[MAXPATHLEN + 8];
	if (size_now(&total, &left, from, type)) { perror("statfs /"); return 1; }
	if (strcmp(type, "hfs") || strncmp(from, "/dev/ufsroot", 12)) {
		fprintf(stderr, "/ is %s on %s, not iOS on the phone's own storage\n", type, from); return 1;
	}
	snprintf(raw, sizeof(raw), "/dev/r%s", from + 5);
	int fd = open(raw, O_RDONLY);
	if (fd < 0 || ioctl(fd, BLOCK_SIZE, &bs) || ioctl(fd, BLOCK_COUNT, &count)) { perror(raw); return 1; }
	close(fd);
	uint64_t disk = count * bs, keep = 1ull << 30;
	printf("volume %llu MiB, %llu free; partition %llu MiB\n", total >> 20, left >> 20, disk >> 20);
	want = disk > keep ? (disk - keep) & ~((1ull << 20) - 1) : 0;
	if (want <= total) { puts("nothing to gain"); return 0; }
	if (want >> 44) { fprintf(stderr, "unbelievable partition size\n"); return 1; }
	printf("new size %llu MiB\n", want >> 20);
	if (argc < 2 || strcmp(argv[1], "--go")) { puts("say --go to do it"); return 0; }
	sync();
	if (fsctl("/", RESIZE_VOLUME, &want, 0)) { fprintf(stderr, "resize: %s\n", strerror(errno)); return 1; }
	sync();
	if (size_now(&total, &left, from, type)) return 1;
	printf("volume %llu MiB, %llu free\n", total >> 20, left >> 20);
	return 0;
}
