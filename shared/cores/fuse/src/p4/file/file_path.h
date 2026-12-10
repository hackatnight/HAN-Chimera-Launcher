/* P4: the one libretro-common path helper Fuse's settings.c uses (is there a config file? never). */
#pragma once
#include <stdbool.h>
static inline bool path_is_valid(const char *path) { (void)path; return false; }
