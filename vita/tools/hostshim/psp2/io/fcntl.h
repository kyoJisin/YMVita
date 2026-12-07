/* Host-only shim: the slice of psp2/io/fcntl.h that src/config.c compiles
 * against, so the config parser can be unit-tested on a PC.
 * NEVER used in the Vita build (that one gets the real SDK headers). */
#ifndef HOST_SHIM_PSP2_IO_FCNTL_H
#define HOST_SHIM_PSP2_IO_FCNTL_H

#include <stdlib.h>

typedef int SceUID;
typedef long SceSSize;
typedef unsigned int SceSize;
typedef unsigned int SceMode;

#define SCE_O_RDONLY 0x0001
#define SCE_O_WRONLY 0x0002
#define SCE_O_CREAT  0x0200
#define SCE_O_TRUNC  0x0400

SceUID   sceIoOpen(const char *file, int flags, SceMode mode);
int      sceIoClose(SceUID fd);
SceSSize sceIoRead(SceUID fd, void *buf, SceSize nbyte);
SceSSize sceIoWrite(SceUID fd, const void *buf, SceSize nbyte);
int      sceIoRemove(const char *file);
int      sceIoRename(const char *oldname, const char *newname);

#endif
