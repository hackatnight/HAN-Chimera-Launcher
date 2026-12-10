/*
 * P4 glue for Fuse: replaces the libretro core's libretro.c (2,900 lines of core options, overlay keyboard,
 * disk control, cheats, two 737 KB frame buffers). Content handling follows libretro.c: the file is opened
 * by Fuse as "*.ext" from memory (compat/file.c), 128K tapes are spotted from TZX hardware blocks or a
 * "128" in the name, the frame runs until Fuse ends a frame, states are SZX snapshots.
 */
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdio.h>
#include <externs.h>
#include <fuse.h>
#include <machine.h>
#include <utils.h>
#include <display.h>
#include <tape.h>
#include <sound.h>
#include <snapshot.h>
#include <peripherals/joystick.h>
#include <machines/specplus3.h>
#include <periph.h>
#include "p4_fuse.h"
#include "papp/papp.h"

double total_time_ms;
uint16_t *image_buffer;
unsigned hard_width = P4_FUSE_W;
int show_frame, some_audio;
void *snapshot_buffer;
size_t snapshot_size;
void *tape_data;
size_t tape_size;
char tape_wildcard[32];
char system_dir[256];

const char *p4_fuse_start_machine = "48";
int p4_fuse_joystick = JOYSTICK_TYPE_KEMPSTON;
int p4_fuse_beta128;
void (*p4_fuse_sound)(const int16_t *s, int n);

/* Fuse's own palette (libretro "Fuse Standard"), RGB565 */
static uint16_t s_palette[16] = {
   0x0000, 0x0018, 0xc000, 0xc018, 0x0600, 0x0618, 0xc600, 0xc618,
   0x0000, 0x001f, 0xf800, 0xf81f, 0x07e0, 0x07ff, 0xffe0, 0xffff,
};
uint16_t *palette = s_palette;

void p4_log(const char *fmt, ...)
{
   char b[256];
   va_list a;
   va_start(a, fmt);
   vsnprintf(b, sizeof b, fmt, a);
   va_end(a);
   papp_log("%s", b);
}

void p4_sound_out(const libspectrum_signed_word *data, int len)
{
   if (p4_fuse_sound) p4_fuse_sound((const int16_t *)data, len);
}

void libretro_snapshot_periph_override(void) {}     /* no frontend-owned peripherals (mouse, Fuller) */

keysyms_map_t keysyms_map[] = { { 0, INPUT_KEY_NONE } };   /* no native keysyms: ui.c sends Fuse keys */

/* Port handlers of the machines not built (machine.c): still named in machines_periph.c's tables and
   memory_from_snapshot(), never reached since those machines cannot be selected */
void pentagon1024_memoryport_write(libspectrum_word port, libspectrum_byte b) { (void)port; (void)b; }
void pentagon1024_v22_memoryport_write(libspectrum_word port, libspectrum_byte b) { (void)port; (void)b; }
libspectrum_byte tc2068_ay_registerport_read(libspectrum_word port, libspectrum_byte *attached)
{
   (void)port; (void)attached;
   return 0xff;
}
libspectrum_byte tc2068_ay_dataport_read(libspectrum_word port, libspectrum_byte *attached)
{
   (void)port; (void)attached;
   return 0xff;
}

/* ── content type and 128K hints (libretro.c's tzx_needs_128k / name_says_128k) ── */
static int tzx_needs_128k(const unsigned char *p, size_t size)
{
   static const unsigned char sig[8] = { 'Z', 'X', 'T', 'a', 'p', 'e', '!', 0x1a };
   size_t pos = 10;
   if (!p || size < pos || memcmp(p, sig, 8)) return 0;
#define AVAIL   (size - pos)
#define NEED(n) do { if (AVAIL < (size_t)(n)) return 0; } while (0)
#define RD8(o)  ((size_t)p[pos + (o)])
#define RD16(o) (RD8(o) | (RD8((o) + 1) << 8))
#define RD24(o) (RD16(o) | (RD8((o) + 2) << 16))
#define RD32(o) (RD24(o) | (RD8((o) + 3) << 24))
   while (pos < size) {
      unsigned char id = p[pos++];
      size_t len;
      switch (id) {
      case 0x10: NEED(4);  len = 4 + RD16(2);      break;
      case 0x11: NEED(18); len = 18 + RD24(15);    break;
      case 0x12:           len = 4;                break;
      case 0x13: NEED(1);  len = 1 + 2 * RD8(0);   break;
      case 0x14: NEED(10); len = 10 + RD24(7);     break;
      case 0x15: NEED(8);  len = 8 + RD24(5);      break;
      case 0x18: NEED(4);  len = 4 + RD32(0);      break;
      case 0x19: NEED(4);  len = 4 + RD32(0);      break;
      case 0x20:           len = 2;                break;
      case 0x21: NEED(1);  len = 1 + RD8(0);       break;
      case 0x22:           len = 0;                break;
      case 0x23:           len = 2;                break;
      case 0x24:           len = 2;                break;
      case 0x25:           len = 0;                break;
      case 0x26: NEED(2);  len = 2 + 2 * RD16(0);  break;
      case 0x27:           len = 0;                break;
      case 0x28: NEED(2);  len = 2 + RD16(0);      break;
      case 0x2B: NEED(4);  len = 4 + RD32(0);      break;
      case 0x30: NEED(1);  len = 1 + RD8(0);       break;
      case 0x31: NEED(2);  len = 2 + RD8(1);       break;
      case 0x32: NEED(2);  len = 2 + RD16(0);      break;
      case 0x33: NEED(1);  len = 1 + 3 * RD8(0);   break;
      case 0x35: NEED(20); len = 20 + RD32(16);    break;
      case 0x5a:           len = 9;                break;
      case 0x2a: return 1;                         /* "stop the tape if in 48K mode" */
      default:   NEED(4);  len = 4 + RD32(0);      break;
      }
      NEED(len);
      if (id == 0x33)
         for (size_t i = 0, n = RD8(0); i < n; i++) {
            size_t type = RD8(1 + 3 * i), hw = RD8(2 + 3 * i), v = RD8(3 + 3 * i);
            if (type) continue;
            if (hw <= 2 && v == 3) return 1;               /* does not run on 16/48K */
            if (hw >= 3 && hw <= 5 && v == 1) return 1;    /* uses 128K / +2 / +3 hardware */
         }
      pos += len;
   }
   return 0;
#undef AVAIL
#undef NEED
#undef RD8
#undef RD16
#undef RD24
#undef RD32
}

static int name_says_128k(const char *path)
{
   const char *name = strrchr(path, '/');
   name = name ? name + 1 : path;
   for (const char *p = name; (p = strstr(p, "128")) != NULL; p += 3) {
      char b = p == name ? 0 : p[-1], a = p[3];
      if ((b >= '0' && b <= '9') || (a >= '0' && a <= '9')) continue;
      return 1;
   }
   return 0;
}

static int ext_is(const char *name, const char *e)
{
   const char *d = strrchr(name, '.');
   return d && !strcasecmp(d, e);
}

static libspectrum_id_t identify(const char *name, const void *data, size_t size, const char **ext)
{
   libspectrum_id_t type;
   if (libspectrum_identify_file(&type, name, (const unsigned char *)data, size) != LIBSPECTRUM_ERROR_NONE ||
       type == LIBSPECTRUM_ID_UNKNOWN)
      type = LIBSPECTRUM_ID_DISK_TRD;                   /* as libretro: raw TRD images have no signature */
   switch (type) {
   case LIBSPECTRUM_ID_SNAPSHOT_SNA:  *ext = ".sna"; break;
   case LIBSPECTRUM_ID_SNAPSHOT_Z80:  *ext = ".z80"; break;
   case LIBSPECTRUM_ID_SNAPSHOT_SZX:  *ext = ".szx"; break;
   case LIBSPECTRUM_ID_SNAPSHOT_SP:   *ext = ".sp";  break;
   case LIBSPECTRUM_ID_SNAPSHOT_SNP:  *ext = ".snp"; break;
   case LIBSPECTRUM_ID_TAPE_TAP:
   case LIBSPECTRUM_ID_TAPE_WARAJEVO: *ext = ".tap"; break;
   case LIBSPECTRUM_ID_TAPE_TZX:      *ext = ".tzx"; break;
   case LIBSPECTRUM_ID_TAPE_PZX:      *ext = ".pzx"; break;
   case LIBSPECTRUM_ID_TAPE_CSW:      *ext = ".csw"; break;
   case LIBSPECTRUM_ID_DISK_SCL:      *ext = ".scl"; break;
   case LIBSPECTRUM_ID_DISK_TRD:      *ext = ".trd"; break;
   case LIBSPECTRUM_ID_DISK_DSK:
   case LIBSPECTRUM_ID_DISK_CPC:
   case LIBSPECTRUM_ID_DISK_ECPC:     *ext = ".dsk"; break;
   case LIBSPECTRUM_ID_DISK_UDI:      *ext = ".udi"; break;
   case LIBSPECTRUM_ID_CARTRIDGE_IF2: *ext = ".rom"; break;
   default:                           *ext = "";     break;
   }
   return type;
}

/* a UDI image holds raw MFM tracks and says nothing about the system. UDI is a Russian scene format (all 5 on
   the card are TR-DOS, some with 1 KB sectors or packed tracks), so TR-DOS unless the first sector ID on the
   first track has 512 B sectors (N = 2) as a +3 disk */
static int udi_is_trdos(const unsigned char *p, size_t size)
{
   if (size < 19) return 1;
   size_t bpt = p[17] | p[18] << 8, end = 19 + bpt;
   if (end > size) end = size;
   for (size_t i = 19; i + 8 < end; i++)
      if (p[i] == 0xa1 && p[i + 1] == 0xa1 && p[i + 2] == 0xa1 && p[i + 3] == 0xfe) return p[i + 7] != 2;
   return 1;
}

static int s_started;

static void open_content(int autoload)
{
   libspectrum_id_t type;
   fuse_emulation_pause();
   utils_open_file(tape_wildcard, autoload, &type);
   display_refresh_all();
   fuse_emulation_unpause();
   p4_input_forget();
}

int p4_fuse_load(const char *name, void *data, size_t size, const char *sys_dir, char *err, size_t errn)
{
   snprintf(system_dir, sizeof system_dir, "%s", sys_dir ? sys_dir : "");
   tape_data = data;
   tape_size = size;

   const char *ext;
   libspectrum_id_t type = identify(name, data, size, &ext);
   libspectrum_class_t cls;
   libspectrum_identify_class(&cls, type);
   snprintf(tape_wildcard, sizeof tape_wildcard, "*%s", ext);

   /* the machine Fuse starts on: snapshots switch to their own machine by themselves */
   p4_fuse_beta128 = 0;
   int trdos = cls == LIBSPECTRUM_CLASS_DISK_TRDOS ||
               (cls == LIBSPECTRUM_CLASS_DISK_GENERIC && udi_is_trdos((const unsigned char *)data, size));
   if (cls == LIBSPECTRUM_CLASS_DISK_PLUS3 || (cls == LIBSPECTRUM_CLASS_DISK_GENERIC && !trdos))
      p4_fuse_start_machine = "plus3";
   else if (trdos) {
      char p[300];
      snprintf(p, sizeof p, "%s/trdos.rom", system_dir);
      FILE *f = fopen(p, "rb");
      if (!f) { snprintf(err, errn, "TR-DOS disks need trdos.rom in %s.", system_dir); return -1; }
      fclose(f);
      p4_fuse_start_machine = "128";
      p4_fuse_beta128 = 1;
   } else if (cls == LIBSPECTRUM_CLASS_TAPE &&
              (tzx_needs_128k((const unsigned char *)data, size) || name_says_128k(name)))
      p4_fuse_start_machine = "128";
   else p4_fuse_start_machine = "48";

   char *argv[] = { "fuse" };
   if (fuse_init(1, argv)) { snprintf(err, errn, "Fuse did not start."); return -1; }
   s_started = 1;

   /* a 720 KB +3 image needs the 80-track drive (libretro.c) */
   if ((type == LIBSPECTRUM_ID_DISK_CPC || type == LIBSPECTRUM_ID_DISK_ECPC) && size > 0x30 &&
       ((uint8_t *)data)[0x30] > 40) {
      settings_current.drive_plus3a_type = utils_safe_strdup("Double-sided 80 track");
      specplus3_765_reset();
   }
   open_content(settings_current.auto_load);
   (void)ext_is;
   return 0;
}

int p4_fuse_frame(uint16_t *px, int stride, int buffer)
{
   image_buffer = px;
   hard_width = (unsigned)stride;
   display_p4_frame(buffer);

   /* Fuse turns sound off while it fast-loads and back on when the tape stops; a reset in the middle drops
      the "on" (libretro.c re-arms it every frame too) */
   if (!sound_enabled) sound_unpause();

   total_time_ms += 1000.0 * machine_current->timings.tstates_per_frame / machine_current->timings.processor_speed;
   show_frame = some_audio = 0;
   int guard = 20000;
   do {
      z80_do_opcodes();
      event_do_events();
   } while (!show_frame && --guard > 0);
   image_buffer = NULL;                         /* menus and states never draw into a stale surface */
   return !sound_enabled && tape_is_playing();
}

void p4_fuse_redraw(void) { display_refresh_all(); }

int p4_fuse_insert(const char *name, void *data, size_t size)
{
   const char *ext;
   identify(name, data, size, &ext);
   void *old = tape_data;
   size_t old_size = tape_size;
   char old_wild[sizeof tape_wildcard];
   memcpy(old_wild, tape_wildcard, sizeof old_wild);
   tape_data = data;
   tape_size = size;
   snprintf(tape_wildcard, sizeof tape_wildcard, "*%s", ext);
   libspectrum_id_t type;
   fuse_emulation_pause();
   int r = utils_open_file(tape_wildcard, 0, &type);      /* no auto-load: the game asks for the next part */
   fuse_emulation_unpause();
   p4_input_forget();
   if (r) {                                               /* keep the old content for Reset */
      tape_data = old;
      tape_size = old_size;
      memcpy(tape_wildcard, old_wild, sizeof old_wild);
      return -1;
   }
   return 0;
}

void p4_fuse_reset(void) { open_content(1); }

void p4_fuse_set_joystick(int type)
{
   p4_fuse_joystick = type;
   settings_current.joystick_1_output = type;
}

const char *p4_fuse_machine_name(void)
{
   return libspectrum_machine_name(machine_current->machine);
}

int p4_fuse_state_save(const uint8_t **data, size_t *n)
{
   if (snapshot_update() || !snapshot_buffer) return -1;
   *data = (const uint8_t *)snapshot_buffer;
   *n = snapshot_size;
   return 0;
}

int p4_fuse_state_load(const uint8_t *data, size_t n)
{
   /* our states are SZX; the launcher's old spectrum app wrote .z80 snapshots */
   libspectrum_id_t type = n >= 4 && !memcmp(data, "ZXST", 4) ? LIBSPECTRUM_ID_SNAPSHOT_SZX : LIBSPECTRUM_ID_SNAPSHOT_Z80;
   int r = snapshot_read_buffer(data, n, type);
   display_refresh_all();
   p4_input_forget();
   return r ? -1 : 0;
}
