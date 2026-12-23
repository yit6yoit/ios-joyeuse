/* The iOS SDK leaves this header out; toybox needs only these two (values from XNU's bsd/sys/disk.h). */
#include <stdint.h>
#include <sys/ioctl.h>
#define DKIOCGETBLOCKSIZE  _IOR('d', 24, uint32_t)
#define DKIOCGETBLOCKCOUNT _IOR('d', 25, uint64_t)
