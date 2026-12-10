/* P4: Fuse's UI layer. ui_event() turns the glue's input for this frame (p4_input: joystick bits and the
   Spectrum keys held) into press/release events; everything else Fuse asks a desktop UI is answered
   "no" or ignored, as in the libretro core. */
#include <externs.h>
#include <input.h>
#include <ui/ui.h>
#include <string.h>
#include "p4_fuse.h"

p4_input_t p4_input;
static p4_input_t s_prev;

int ui_init(int *argc, char ***argv)
{
   (void)argc; (void)argv;
   return 0;
}

static void key_event(input_event_type t, input_key k)
{
   input_event_t e;
   e.type = t;
   e.types.key.native_key = e.types.key.spectrum_key = k;
   input_event(&e);
}

static int held(const p4_input_t *in, uint16_t k)
{
   for (int i = 0; i < in->nkeys; i++) if (in->keys[i] == k) return 1;
   return 0;
}

int ui_event(void)
{
   static const input_key joy[5] = { INPUT_JOYSTICK_UP, INPUT_JOYSTICK_DOWN, INPUT_JOYSTICK_LEFT,
                                     INPUT_JOYSTICK_RIGHT, INPUT_JOYSTICK_FIRE_1 };
   const p4_input_t *in = &p4_input;
   uint32_t ch = in->joy ^ s_prev.joy;
   for (int b = 0; b < 5; b++)
      if (ch & (1u << b)) {
         input_event_t e;
         e.type = in->joy & (1u << b) ? INPUT_EVENT_JOYSTICK_PRESS : INPUT_EVENT_JOYSTICK_RELEASE;
         e.types.joystick.which = 0;
         e.types.joystick.button = joy[b];
         input_event(&e);
      }
   for (int i = 0; i < s_prev.nkeys; i++)
      if (!held(in, s_prev.keys[i])) key_event(INPUT_EVENT_KEYRELEASE, (input_key)s_prev.keys[i]);
   for (int i = 0; i < in->nkeys; i++)
      if (!held(&s_prev, in->keys[i])) key_event(INPUT_EVENT_KEYPRESS, (input_key)in->keys[i]);
   s_prev = *in;
   return 0;
}

void p4_input_forget(void)          /* after a reset or a state load: nothing counts as held */
{
   memset(&s_prev, 0, sizeof s_prev);
}

int ui_error_specific(ui_error_level severity, const char *message)
{
   p4_log("Fuse %s: %s\n", severity == UI_ERROR_ERROR ? "error" : severity == UI_ERROR_WARNING ? "warning" : "info",
          message);
   return 0;
}

int ui_statusbar_update(ui_statusbar_item item, ui_statusbar_state state) { (void)item; (void)state; return 0; }
int ui_statusbar_update_speed(float speed) { (void)speed; return 0; }
int ui_menu_item_set_active(const char *path, int active) { (void)path; (void)active; return 0; }
int ui_tape_browser_update(ui_tape_browser_update_type change, libspectrum_tape_block *block)
{
   (void)change; (void)block;
   return 0;
}
char *ui_get_open_filename(const char *title) { (void)title; return NULL; }
char *ui_get_save_filename(const char *title) { (void)title; return NULL; }
int ui_query(const char *message) { (void)message; return 0; }
ui_confirm_save_t ui_confirm_save_specific(const char *message) { (void)message; return UI_CONFIRM_SAVE_DONTSAVE; }
ui_confirm_joystick_t ui_confirm_joystick(libspectrum_joystick libspectrum_type, int inputs)
{
   (void)libspectrum_type;
   return inputs & LIBSPECTRUM_JOYSTICK_INPUT_JOYSTICK_1 ? UI_CONFIRM_JOYSTICK_JOYSTICK_1 : UI_CONFIRM_JOYSTICK_NONE;
}
int ui_widgets_reset(void) { return 0; }
void ui_pokemem_selector(const char *filename) { (void)filename; }
int ui_get_rollback_point(GSList *points) { (void)points; return -1; }
void ui_breakpoints_updated(void) {}
int ui_debugger_activate(void) { return 0; }
int ui_debugger_deactivate(int interruptable) { (void)interruptable; return 0; }
int ui_debugger_update(void) { return 0; }
int ui_debugger_disassemble(libspectrum_word address) { (void)address; return 0; }
int ui_end(void) { return 0; }

/* the rest of the libretro core's small stubs (keyboard.c, joystick.c, mouse.c, osname.c, dir.c) */
int ui_keyboard_init(void) { return 0; }
void ui_keyboard_end(void) {}
int ui_joystick_init(void) { return 0; }
void ui_joystick_end(void) {}
void ui_joystick_poll(void) {}
int ui_mouse_grab(int startup) { (void)startup; return 1; }
int ui_mouse_release(int suspend) { return !suspend; }
int compat_osname(char *buffer, size_t length)
{
   strncpy(buffer, "P4", length);
   buffer[length - 1] = 0;
   return 0;
}
