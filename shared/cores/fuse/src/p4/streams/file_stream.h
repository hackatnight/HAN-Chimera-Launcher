/* P4: the few libretro-common file_stream calls Fuse's printer, PSG and SVG writers make, on stdio.
   (Those features are off in this build; they only need to compile.) */
#pragma once
#include <stdio.h>
#include <stdint.h>
#include <stdarg.h>

typedef FILE RFILE;

#define RETRO_VFS_FILE_ACCESS_READ            (1 << 0)
#define RETRO_VFS_FILE_ACCESS_WRITE           (1 << 1)
#define RETRO_VFS_FILE_ACCESS_READ_WRITE      (RETRO_VFS_FILE_ACCESS_READ | RETRO_VFS_FILE_ACCESS_WRITE)
#define RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING (1 << 2)
#define RETRO_VFS_FILE_ACCESS_HINT_NONE       0
#define RETRO_VFS_SEEK_POSITION_START         SEEK_SET
#define RETRO_VFS_SEEK_POSITION_CURRENT       SEEK_CUR
#define RETRO_VFS_SEEK_POSITION_END           SEEK_END

static inline RFILE *filestream_open(const char *path, unsigned mode, unsigned hints)
{
   (void)hints;
   const char *m = (mode & RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING) ? "r+b"
                 : (mode & RETRO_VFS_FILE_ACCESS_WRITE) ? "wb" : "rb";
   return fopen(path, m);
}
static inline int filestream_close(RFILE *f) { return fclose(f); }
static inline int64_t filestream_read(RFILE *f, void *p, int64_t n) { return (int64_t)fread(p, 1, (size_t)n, f); }
static inline int64_t filestream_write(RFILE *f, const void *p, int64_t n) { return (int64_t)fwrite(p, 1, (size_t)n, f); }
static inline int64_t filestream_seek(RFILE *f, int64_t off, int whence) { return fseek(f, (long)off, whence); }
static inline int64_t filestream_tell(RFILE *f) { return ftell(f); }
static inline int filestream_putc(RFILE *f, int c) { return fputc(c, f); }
static inline int filestream_printf(RFILE *f, const char *fmt, ...)
{
   va_list a;
   va_start(a, fmt);
   int r = vfprintf(f, fmt, a);
   va_end(a);
   return r;
}
