/* SPDX-License-Identifier: MIT */
/*
 * mm-cachekeys: shader cache keys (mali-metal/<key>.bin) computed on the host with the driver's own mm_air_cache_key,
 * to tie a phone's cache entries to the functions and constant values that made them (nothing of the library is
 * printed but names and values).
 *
 *   mm-cachekeys LIBRARY info FUNCTION
 *       the function's constants: index, type (MTLDataType), required, name
 *   mm-cachekeys LIBRARY vertex-enum CACHEDIR VERTEX FRAGMENT
 *       every specialisation of VERTEX over small domains (an optional constant also left unsupplied; bools 0/1,
 *       8-bit integers 0..MM_CACHEKEYS_MAX, default 8; other types 0; at most 2^24), linked to FRAGMENT (unspecialised:
 *       its noperspective inputs), keyed as the G76 phone keys it; prints the values of each key found in CACHEDIR (a
 *       phone's mali-metal directory) and the count.
 *
 * Exit: 0 when it ran, 2 on a usage or input error.
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mali_metal.h"
#include "mm_private.h"
#include "nir_air.h"
#include "util/mesa-blake3.h"

static void *
slurp(const char *path, size_t *size)
{
   FILE *f = fopen(path, "rb");
   if (!f)
      return NULL;
   fseek(f, 0, SEEK_END);
   *size = (size_t)ftell(f);
   fseek(f, 0, SEEK_SET);
   void *p = malloc(*size);
   if (p && fread(p, 1, *size, f) != *size) {
      free(p);
      p = NULL;
   }
   fclose(f);
   return p;
}

static char (*names)[65];
static unsigned nnames;

static void
load_names(const char *dir)
{
   DIR *d = opendir(dir);
   struct dirent *e;
   while (d && (e = readdir(d))) {
      if (strlen(e->d_name) != 68 || strcmp(e->d_name + 64, ".bin"))
         continue;
      names = realloc(names, (nnames + 1) * sizeof(*names));
      memcpy(names[nnames], e->d_name, 64);
      names[nnames++][64] = 0;
   }
   if (d)
      closedir(d);
}

static bool
known(const uint8_t key[32])
{
   char hex[BLAKE3_HEX_LEN];
   _mesa_blake3_format(hex, key);
   for (unsigned i = 0; i < nnames; i++)
      if (!memcmp(names[i], hex, 64))
         return true;
   return false;
}

int
main(int argc, char **argv)
{
   if (argc < 4) {
      fprintf(stderr, "usage: mm-cachekeys LIBRARY info FUNCTION | LIBRARY vertex-enum CACHEDIR VERTEX FRAGMENT\n");
      return 2;
   }
   size_t size;
   void *bytes = slurp(argv[1], &size);
   struct mm_air_library *lib = bytes ? mm_air_library_new(bytes, size, false) : NULL;
   if (!lib) {
      fprintf(stderr, "mm-cachekeys: cannot read %s: %s\n", argv[1], mm_last_error());
      return 2;
   }
   const bool info = !strcmp(argv[2], "info");
   struct mm_air_function *fn = mm_air_function_new(lib, info ? argv[3] : argc > 4 ? argv[4] : "");
   if (!fn) {
      fprintf(stderr, "mm-cachekeys: %s\n", mm_last_error());
      return 2;
   }
   size_t bsize;
   const void *bc = mm_air_function_bitcode(fn, &bsize);
   struct air_function_constant_info *ci = NULL;
   const unsigned n = air_module_function_constant_info(NULL, bc, bsize, &ci, NULL);
   if (info) {
      for (unsigned i = 0; i < n; i++)
         printf("%u %u %d %s\n", ci[i].index, ci[i].type, ci[i].required, ci[i].name ? ci[i].name : "-");
      printf("%u constants\n", n);
      return 0;
   }
   if (strcmp(argv[2], "vertex-enum") || argc != 6)
      return 2;
   load_names(argv[3]);
   struct mm_air_function *fs = mm_air_function_new(lib, argv[5]);
   if (!fs) {
      fprintf(stderr, "mm-cachekeys: %s\n", mm_last_error());
      return 2;
   }
   /* each constant's domain: not supplied (an optional one), then its values: a bool 0..1, a small integer
    * 0..MM_CACHEKEYS_MAX (default 8), anything else 0 */
   const unsigned umax = getenv("MM_CACHEKEYS_MAX") ? (unsigned)atoi(getenv("MM_CACHEKEYS_MAX")) : 8;
   unsigned dom[64];
   uint64_t total = 1;
   for (unsigned i = 0; i < n && i < 64; i++) {
      const bool b = ci[i].type >= 53 && ci[i].type <= 56;
      const bool small = ci[i].type >= 45 && ci[i].type <= 52;
      dom[i] = (ci[i].required ? 0 : 1) + (b ? 2 : small ? umax + 1 : 1);
      total *= dom[i];
   }
   if (n > 64 || total > (1ull << 24)) {
      fprintf(stderr, "mm-cachekeys: %llu specialisations: too many\n", (unsigned long long)total);
      return 2;
   }
   struct mm_function_constant *v = calloc(n ? n : 1, sizeof(*v));
   unsigned found = 0;
   for (uint64_t m = 0; m < total; m++) {
      unsigned count = 0;
      uint64_t r = m;
      char text[512] = "";
      for (unsigned i = 0; i < n; i++) {
         unsigned c = (unsigned)(r % dom[i]);
         r /= dom[i];
         if (!ci[i].required && c-- == 0)
            continue; /* not supplied */
         v[count] = (struct mm_function_constant){.index = ci[i].index, .type = ci[i].type};
         v[count].bytes[0] = (uint8_t)c;
         count++;
         snprintf(text + strlen(text), sizeof(text) - strlen(text), " %s=%u", ci[i].name ? ci[i].name : "?", c);
      }
      struct mm_air_function *s = mm_air_function_specialize(lib, argv[4], v, count);
      if (!s)
         continue;
      uint8_t key[32];
      mm_air_cache_key(MM_G72_GPU_ID, s, fs, NULL, NULL, 1, key);
      if (known(key)) {
         char hex[BLAKE3_HEX_LEN];
         _mesa_blake3_format(hex, key);
         printf("%s:%s\n", hex, text);
         found++;
      }
      mm_air_function_destroy(s);
   }
   printf("%u of %llu specialisations of %s found among %u entries\n", found, (unsigned long long)total, argv[4],
          nnames);
   return 0;
}
