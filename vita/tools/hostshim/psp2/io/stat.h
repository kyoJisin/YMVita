/* Host-only shim: src/config.c calls sceIoMkdir from psp2/io/stat.h. */
#ifndef HOST_SHIM_PSP2_IO_STAT_H
#define HOST_SHIM_PSP2_IO_STAT_H

#include <psp2/io/fcntl.h>

int sceIoMkdir(const char *dir, SceMode mode);

#endif
