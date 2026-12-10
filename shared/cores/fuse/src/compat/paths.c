/* P4: Fuse's search paths: built-in files first (compat/file.c), then system_dir. */
#include <string.h>
#include <externs.h>
#include <ui/ui.h>
#include <compat.h>

const char *compat_get_temp_path(void) { return ""; }
const char *compat_get_config_path(void) { return ""; }

int compat_is_absolute_path(const char *path)
{
   return path && path[0] == '/';
}

int compat_get_next_path(path_context *ctx)
{
   switch (ctx->state++) {
   case 0:
      ctx->path[0] = 0;
      return 1;
   case 1:
      if (!system_dir[0]) return 0;
      strncpy(ctx->path, system_dir, sizeof(ctx->path) - 1);
      ctx->path[sizeof(ctx->path) - 1] = 0;
      return 1;
   }
   return 0;
}
