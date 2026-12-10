/* Trap snapshot_write's file write so a state lands in snapshot_buffer (the glue writes the file);
   snapshots are written uncompressed (no zlib in this build). From the libretro core. */
#include <externs.h>
#include <string.h>
#include <stdlib.h>

libspectrum_error fuse_libspectrum_snap_write( libspectrum_byte **buffer, size_t *length, int *out_flags, libspectrum_snap *snap, libspectrum_id_t type, libspectrum_creator *creator, int in_flags );
int fuse_write_snapshot(const char *filename, const unsigned char *buffer, size_t length);

#define libspectrum_snap_write fuse_libspectrum_snap_write
#define utils_write_file fuse_write_snapshot
#include <fuse/snapshot.c>
#undef libspectrum_snap_write
#undef utils_write_file

int fuse_write_snapshot(const char *filename, const unsigned char *buffer, size_t length)
{
   (void)filename;
   if (snapshot_size < length) {
      void *nb = realloc(snapshot_buffer, length);
      if (!nb) {
         free(snapshot_buffer);
         snapshot_buffer = NULL;
         snapshot_size = 0;
         return 1;
      }
      snapshot_buffer = nb;
   }
   snapshot_size = length;      /* P4: the size written, not the largest so far */
   memcpy(snapshot_buffer, buffer, length);
   return 0;
}

libspectrum_error fuse_libspectrum_snap_write( libspectrum_byte **buffer, size_t *length, int *out_flags, libspectrum_snap *snap, libspectrum_id_t type, libspectrum_creator *creator, int in_flags )
{
   return libspectrum_snap_write( buffer, length, out_flags, snap, type, creator, in_flags | LIBSPECTRUM_FLAG_SNAPSHOT_NO_COMPRESSION );
}
