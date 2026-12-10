/* P4: Fuse's file access. The Sinclair ROMs and the auto-load snapshots are built in (only the machines the
   app offers: 16/48K, 128K, +2, +2A/+3, Pentagon's snapshot); "*.ext" = the loaded content (tape_data);
   anything else is read from the card with stdio (absolute paths, or system_dir + name: trdos.rom ...).
   Nothing is ever written (disk writes are refused, as in the libretro core). */
#include <externs.h>
#include <compat.h>
#include <ui/ui.h>
#include <utils.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <fuse/roms/48.h>
#include <fuse/roms/128-0.h>
#include <fuse/roms/128-1.h>
#include <fuse/roms/plus2-0.h>
#include <fuse/roms/plus2-1.h>
#include <fuse/roms/plus3-0.h>
#include <fuse/roms/plus3-1.h>
#include <fuse/roms/plus3-2.h>
#include <fuse/roms/plus3-3.h>

#include <fuse/lib/compressed/tape_16.h>
#include <fuse/lib/compressed/tape_48.h>
#include <fuse/lib/compressed/tape_128.h>
#include <fuse/lib/compressed/tape_plus2.h>
#include <fuse/lib/compressed/tape_plus2a.h>
#include <fuse/lib/compressed/tape_plus3.h>
#include <fuse/lib/compressed/tape_pentagon.h>

typedef struct { const char *name; const unsigned char *ptr; size_t size; } entry_t;

#define E(n, a) { n, a, sizeof(a) }
static const entry_t mem_entries[] = {
   E("48.rom", fuse_roms_48_rom),         E("128-0.rom", fuse_roms_128_0_rom),     E("128-1.rom", fuse_roms_128_1_rom),
   E("plus2-0.rom", fuse_roms_plus2_0_rom), E("plus2-1.rom", fuse_roms_plus2_1_rom),
   E("plus3-0.rom", fuse_roms_plus3_0_rom), E("plus3-1.rom", fuse_roms_plus3_1_rom),
   E("plus3-2.rom", fuse_roms_plus3_2_rom), E("plus3-3.rom", fuse_roms_plus3_3_rom),
   E("tape_16.szx", fuse_lib_compressed_tape_16_szx),       E("tape_48.szx", fuse_lib_compressed_tape_48_szx),
   E("tape_128.szx", fuse_lib_compressed_tape_128_szx),     E("tape_plus2.szx", fuse_lib_compressed_tape_plus2_szx),
   E("tape_plus2a.szx", fuse_lib_compressed_tape_plus2a_szx), E("tape_plus3.szx", fuse_lib_compressed_tape_plus3_szx),
   E("tape_pentagon.szx", fuse_lib_compressed_tape_pentagon_szx),
};
#undef E

static const entry_t *find_entry(const char *path)
{
   static entry_t content;
   if (path[0] == '*') {          /* the loaded content, under the exact synthetic name (not "*.pok" probes) */
      if (!tape_data || !tape_wildcard[0] || strcmp(path, tape_wildcard)) return NULL;
      content.ptr = (const unsigned char *)tape_data;
      content.size = tape_size;
      return &content;
   }
   const char *base = strrchr(path, '/');
   base = base ? base + 1 : path;
   for (size_t i = 0; i < sizeof mem_entries / sizeof mem_entries[0]; i++)
      if (!strcmp(base, mem_entries[i].name)) return &mem_entries[i];
   return NULL;
}

typedef struct { const unsigned char *ptr; size_t length, remain; FILE *fp; } compat_fd_internal;

const compat_fd COMPAT_FILE_OPEN_FAILED = NULL;

compat_fd compat_file_open(const char *path, int write)
{
   if (write) return COMPAT_FILE_OPEN_FAILED;
   const entry_t *e = find_entry(path);
   FILE *fp = NULL;
   char full[300];
   if (!e) {
      if (path[0] == '/') fp = fopen(path, "rb");
      else if (system_dir[0]) {
         snprintf(full, sizeof full, "%s/%s", system_dir, path);
         fp = fopen(full, "rb");
      }
      if (!fp) return COMPAT_FILE_OPEN_FAILED;
   }
   compat_fd_internal *fd = (compat_fd_internal *)malloc(sizeof *fd);
   if (!fd) { if (fp) fclose(fp); return COMPAT_FILE_OPEN_FAILED; }
   fd->fp = fp;
   fd->ptr = e ? e->ptr : NULL;
   if (e) fd->length = e->size;
   else { fseek(fp, 0, SEEK_END); long n = ftell(fp); fseek(fp, 0, SEEK_SET); fd->length = n > 0 ? (size_t)n : 0; }
   fd->remain = fd->length;
   return (compat_fd)fd;
}

off_t compat_file_get_length(compat_fd cfd)
{
   return (off_t)((compat_fd_internal *)cfd)->length;
}

int compat_file_read(compat_fd cfd, utils_file *file)
{
   compat_fd_internal *fd = (compat_fd_internal *)cfd;
   size_t n = file->length < fd->remain ? file->length : fd->remain;
   if (fd->fp) n = fread(file->buffer, 1, n, fd->fp);
   else { memcpy(file->buffer, fd->ptr, n); fd->ptr += n; }
   fd->remain -= n;
   if (n == file->length) return 0;
   ui_error(UI_ERROR_ERROR, "error reading file: expected %lu bytes, but read only %lu",
            (unsigned long)file->length, (unsigned long)n);
   return 1;
}

int compat_file_write(compat_fd cfd, const unsigned char *buffer, size_t length)
{
   (void)cfd; (void)buffer; (void)length;
   return 1;
}

int compat_file_close(compat_fd cfd)
{
   compat_fd_internal *fd = (compat_fd_internal *)cfd;
   if (!fd) return 0;
   if (fd->fp) fclose(fd->fp);
   free(fd);
   return 0;
}

int compat_file_exists(const char *path)
{
   compat_fd fd = compat_file_open(path, 0);
   if (fd == COMPAT_FILE_OPEN_FAILED) return 0;
   compat_file_close(fd);
   return 1;
}
