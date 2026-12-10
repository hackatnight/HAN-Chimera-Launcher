/* P4 builds of gngeo (apps/hn_neogeo, forced in with -include): declarations the core uses without
 * including them (the old app's build let implicit declarations through). */
#pragma once
#include <unistd.h>
#include <libgen.h>
#include <sys/stat.h>
#ifdef _WIN32                      /* Windows (MinGW) */
#include <io.h>
#define fsync _commit
#endif
#ifndef lstat
#define lstat stat
#endif
int compress(unsigned char *dest, unsigned long *destLen, const unsigned char *source, unsigned long sourceLen);
void update_p1_key(void);
void update_p2_key(void);
void update_start(void);
void update_coin(void);
