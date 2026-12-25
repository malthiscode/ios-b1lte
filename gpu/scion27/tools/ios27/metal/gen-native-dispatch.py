#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The frontend's per-process driver switch (docs/ios27/NATIVE-METAL.md, §7), generated from the bridge's header.

  gen-native-dispatch.py NativeMetalObjects.h OUTDIR

writes OUTDIR/NativeMetalDispatch.h and OUTDIR/NativeMetalDispatch.c. The header holds one function pointer per nmb_* of
the ABI (struct nmd_table, the live table `nmd`) and, unless NMD_NO_MACROS is defined, `#define nmb_x (nmd.x)` for each, so
the frontend's 160-odd call sites go through the table without changing. The table starts as metal2vulkan's bridge (the
nmb_* functions themselves). nmd_device_open() decides once per process, before the first object exists:

  - /var/local/mtl2-native absent, or this process not listed in it (mtl2-clients' syntax: names, "*", "-name"): the
    bridge, and nothing is logged (the default);
  - listed, but /var/local/mtl2-native-refused/<process> exists (mali-metal refused something on an earlier launch): the
    bridge, logged with the marker's reason (delete the marker to try mali-metal again). A marker holds for the build of
    libmali_metal.dylib that wrote it (its LC_UUID): another build tries again. With b2l_gpu=native no marker is heeded;
  - listed: the marker is written first ("armed": this launch on mali-metal has not ended cleanly yet; when it cannot be
    written, the bridge), then libmali_metal.dylib beside the loader (the bundle's PanVK) is opened, its mmd_abi[] table
    fills ours by name (a library that lacks any call of this frontend's ABI is not used, and the marker is removed), and
    its device is opened. When that device is refused, this launch uses the bridge and the marker says why.

From then on, the first refusal of any call (mali-metal's "not supported", through mm_set_refusal_hook) or the first
command buffer that failed on the GPU is logged once, with the call and the reason, and rewrites the marker: the process
carries on with mali-metal for the rest of its life (no switch in the middle of a frame or with live objects) and gets
the bridge from its next launch. A failed command buffer (N10) also ends the process once it is marked (_exit(70)): a
GPU that does not finish a frame's jobs left N9's backboardd alive on a black screen; launchd starts it again, on the
bridge. MTL2_NATIVE_FAILED_EXIT=0 keeps it running instead. mali-metal's lines that are not refusals but must be seen (its
report of a hung job) come to the same log through mm_set_log_hook, where the library has it.

The armed marker is removed by a clean exit (exit() or a return from main) with no refusal and no failed command
buffer, or once the launch is proven: MTL2_NATIVE_PROVEN_CBS command buffers (600 by default, about 10 s of frames) have
completed on mali-metal and MTL2_NATIVE_PROVEN_S seconds (15) have passed since the device opened, with no refusal and no
failed command buffer. A proven launch is not armed again. A daemon such as backboardd never exits cleanly: it is
killed at a shutdown, a reboot or a launchctl kickstart, so without the proof every ordinary reboot would send its next
launch to the bridge. Before the proof, whatever ends the process - a crash, a kill, a hang the watchdog ends, a kernel
panic, a reboot - leaves the marker, so the next launch is the bridge's, and says so. After it, a refusal or a failed
command buffer still marks (and a failed one still ends the process); only a crash or kill without either no longer
does. While the process runs and is not proven, the marker counts the command buffers that completed on mali-metal (at
1, 10, 100, ...), so the next launch's line says how far the last one got. Deleting the marker is how mali-metal is
tried again.

No code of metal2vulkan's is copied here: the bridge is called through its own C ABI, as the frontend always has.
"""
import importlib.util
import os
import sys

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location(
    "gen_stubs", os.path.join(here, "..", "..", "..", "mali-metal", "tools", "gen-stubs.py"))
gen_stubs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gen_stubs)

RUNTIME = r'''
#ifndef NMD_VAR
#define NMD_VAR "/var/local"
#endif
#ifndef NMD_LIBRARY_NAME
#define NMD_LIBRARY_NAME "libmali_metal.dylib"
#endif

/* The plug-in's log (HotMetal2.mm: the system log, and /var/local/mtl2.log when that exists). */
extern void sm2_logs(const char *s);

static void
nmd_log(const char *fmt, ...)
{
   char text[768];
   va_list ap;
   va_start(ap, fmt);
   vsnprintf(text, sizeof(text), fmt, ap);
   va_end(ap);
   sm2_logs(text);
}

static const char *
nmd_process(void)
{
#ifdef __APPLE__
   return getprogname();
#else
   return program_invocation_short_name;
#endif
}

/* mtl2-clients' syntax: names, "*" = all, "-NAME" = never NAME (wins over "*"). */
static bool
nmd_listed(const char *path)
{
   FILE *f = fopen(path, "r");
   if (!f)
      return false;
   char text[2048] = {0};
   size_t n = fread(text, 1, sizeof(text) - 1, f);
   fclose(f);
   text[n] = 0;
   char *save = NULL;
   bool yes = false;
   for (char *name = strtok_r(text, " ,\t\r\n", &save); name; name = strtok_r(NULL, " ,\t\r\n", &save)) {
      if (name[0] == '-' && !strcmp(name + 1, nmd_process()))
         return false;
      if (!strcmp(name, "*") || !strcmp(name, nmd_process()))
         yes = true;
   }
   return yes;
}

static void
nmd_marker_path(char *out, size_t size)
{
   snprintf(out, size, "%s/mtl2-native-refused/%s", NMD_VAR, nmd_process());
}

static int nmd_refused;
static int nmd_is_native;
static int nmd_forced;     /* b2l_gpu=native: the markers are written, and send no launch to the bridge */
static char nmd_build[33]; /* the library's LC_UUID: a marker holds for the build that wrote it */

/* The UUID of the library at PATH, out of its file: a marker is read before the library is loaded. "" when it has none. */
static void
nmd_read_build(const char *path)
{
   static union {
      char bytes[16384];
      uint32_t words[4096];
   } head;
   int fd = open(path, O_RDONLY);
   ssize_t n = fd < 0 ? -1 : read(fd, head.bytes, sizeof(head));
   uint32_t at = 0;
   if (n >= 28 && head.words[0] == 0xbebafeca) { /* a universal library: its first slice */
      at = __builtin_bswap32(head.words[4]);
      n = pread(fd, head.bytes, sizeof(head), at);
   }
   if (fd >= 0)
      close(fd);
   if (n < 32 || head.words[0] != 0xfeedfacf)
      return;
   uint32_t o = 32;
   for (uint32_t i = 0; i < head.words[4] && o + 24 <= (uint32_t)n; i++) {
      uint32_t cmd[2];
      memcpy(cmd, head.bytes + o, sizeof(cmd));
      if (cmd[0] == 0x1b /* LC_UUID */) {
         for (unsigned b = 0; b < 16; b++)
            snprintf(nmd_build + 2 * b, 3, "%02X", (unsigned char)head.bytes[o + 8 + b]);
         return;
      }
      if (cmd[1] < 8 || cmd[1] > (uint32_t)n - o)
         return;
      o += cmd[1];
   }
}
/* Writes to the marker: the refusal, the armed line and its count, and the clean exit's removal. */
static pthread_mutex_t nmd_marker_lock = PTHREAD_MUTEX_INITIALIZER;
static char nmd_launch[64];
static unsigned long nmd_completed;
/* The proof (see the header): from here a crash or a kill of this launch no longer sends the next one to the bridge. */
static int nmd_proven;
static unsigned long nmd_proven_cbs = 600, nmd_proven_s = 15;
static struct timespec nmd_t0;

static unsigned long
nmd_env_ul(const char *name, unsigned long dflt)
{
   const char *v = getenv(name);
   char *end = NULL;
   if (!v || !*v)
      return dflt;
   unsigned long x = strtoul(v, &end, 10);
   return end && !*end ? x : dflt;
}

static unsigned long
nmd_seconds(void)
{
   struct timespec now;
   clock_gettime(CLOCK_MONOTONIC, &now);
   return (unsigned long)(now.tv_sec - nmd_t0.tv_sec);
}

static void
nmd_mark(const char *call, const char *reason)
{
   char dir[256], path[512];
   snprintf(dir, sizeof(dir), "%s/mtl2-native-refused", NMD_VAR);
   mkdir(dir, 0777);
   chmod(dir, 0777);
   nmd_marker_path(path, sizeof(path));
   pthread_mutex_lock(&nmd_marker_lock);
   int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
   if (fd < 0) {
      pthread_mutex_unlock(&nmd_marker_lock);
      nmd_log("native-metal: cannot write %s (%s): this process will try mali-metal again on its next launch", path,
              strerror(errno));
      return;
   }
   dprintf(fd, "nmb_%s: %s\nbuild %s\n", call ? call : "?", reason ? reason : "", nmd_build);
   close(fd);
   pthread_mutex_unlock(&nmd_marker_lock);
}

/* The armed marker: this launch is on mali-metal and has not ended cleanly yet. Called with nmd_marker_lock held, or
 * before the process is native. False when it cannot be written. */
static bool
nmd_arm(unsigned long completed)
{
   char dir[256], path[512];
   snprintf(dir, sizeof(dir), "%s/mtl2-native-refused", NMD_VAR);
   mkdir(dir, 0777);
   chmod(dir, 0777);
   nmd_marker_path(path, sizeof(path));
   int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
   if (fd < 0)
      return false;
   int n = dprintf(fd, "nmb_device_open: the launch of %s (pid %d) on mali-metal did not end cleanly (a crash, a kill, "
                   "a hang, a panic or a reboot); %lu command buffers had completed\nbuild %s\n", nmd_launch,
                   (int)getpid(), completed, nmd_build);
   return close(fd) == 0 && n > 0;
}

/* mali-metal's refusal hook: the first refusal of the process is logged and marked; the rest only counted. */
static void
nmd_on_refusal(const char *call, const char *reason)
{
   if (__atomic_exchange_n(&nmd_refused, 1, __ATOMIC_SEQ_CST))
      return;
   char path[512];
   nmd_marker_path(path, sizeof(path));
   nmd_log("native-metal: refused: nmb_%s: %s; this process stays on mali-metal, %s from its next launch (%s)",
           call ? call : "?", reason ? reason : "", nmd_forced ? "and mali-metal again (b2l_gpu=native)" : "metal2vulkan",
           path);
   nmd_mark(call, reason);
}

/* mali-metal's command buffers, as the frontend releases them: a failed one is a refusal of the process, a completed one
 * is counted in the armed marker (at 1, 10, 100, ...). */
static void (*nmd_mm_release)(NmbCommandBuffer *);
static uint64_t (*nmd_mm_status)(const NmbCommandBuffer *);
static size_t (*nmd_mm_error)(const NmbCommandBuffer *, char *, size_t);
static int (*nmd_mm_wait)(NmbCommandBuffer *, uint64_t);

/* mali-metal's lines that must reach the log whatever MM_VERBOSE says (mm_set_log_hook): the report of a hung job */
static void
nmd_log_line(const char *line)
{
   nmd_log("%s", line);
}

/* N10: a command buffer that failed on the GPU (N9: a job that never finished, every frame, a black screen for good)
 * ends the process once it is marked, so that launchd starts it again on metal2vulkan; MTL2_NATIVE_FAILED_EXIT=0 (an
 * mtl2-env line) keeps it running on mali-metal, as before N10, for experiments that want more than the first. */
#define NMD_FAILED_EXIT_STATUS 70
static void
nmd_failed_exit(void)
{
   const char *stay = getenv("MTL2_NATIVE_FAILED_EXIT");
   if (stay && !strcmp(stay, "0")) {
      static int said;
      if (!__atomic_exchange_n(&said, 1, __ATOMIC_SEQ_CST))
         nmd_log("native-metal: MTL2_NATIVE_FAILED_EXIT=0: this process stays on mali-metal after its failed command "
                 "buffer");
      return;
   }
   nmd_log("native-metal: a command buffer failed on the GPU: %s exits (status %d) so that it is started again, on "
           "metal2vulkan (the marker)", nmd_process(), NMD_FAILED_EXIT_STATUS);
   _exit(NMD_FAILED_EXIT_STATUS);
}

static void
nmd_command_buffer_release(NmbCommandBuffer *cb)
{
   uint64_t status = cb ? nmd_mm_status(cb) : 0;
   if (status == 2 || status == 3) { /* committed, still running: mali-metal's release waits for it anyway (but on
                                      * its queue's own threads, from a handler, it does not: P1; nor does this) */
      nmd_mm_wait(cb, UINT64_MAX);
      status = nmd_mm_status(cb);
   }
   if (status == 5) {
      char why[256] = "", reason[320];
      nmd_mm_error(cb, why, sizeof(why));
      snprintf(reason, sizeof(reason), "mali-metal: a command buffer failed on the GPU: %s",
               why[0] ? why : "no reason given");
      nmd_on_refusal("command_buffer_commit", reason);
      nmd_failed_exit();
   } else if (status == 4) {
      unsigned long n = __atomic_add_fetch(&nmd_completed, 1, __ATOMIC_SEQ_CST), p = 1;
      while (p < n && p <= (unsigned long)-1 / 10)
         p *= 10;
      if (!__atomic_load_n(&nmd_proven, __ATOMIC_SEQ_CST) && n >= nmd_proven_cbs && nmd_seconds() >= nmd_proven_s) {
         char path[512];
         unsigned long secs = nmd_seconds();
         int now_proven = 0;
         pthread_mutex_lock(&nmd_marker_lock);
         if (!__atomic_load_n(&nmd_refused, __ATOMIC_SEQ_CST) && !__atomic_exchange_n(&nmd_proven, 1, __ATOMIC_SEQ_CST)) {
            nmd_marker_path(path, sizeof(path));
            unlink(path);
            now_proven = 1;
         }
         pthread_mutex_unlock(&nmd_marker_lock);
         if (now_proven)
            nmd_log("native-metal: this launch is proven (%lu command buffers completed in %lu s): %s is removed, so a "
                    "reboot, a kill or a crash from here does not send the next launch to metal2vulkan (a refusal or a "
                    "failed command buffer still does)", n, secs, path);
      } else if (p == n) {
         pthread_mutex_lock(&nmd_marker_lock);
         if (!__atomic_load_n(&nmd_refused, __ATOMIC_SEQ_CST) && !__atomic_load_n(&nmd_proven, __ATOMIC_SEQ_CST))
            nmd_arm(n);
         pthread_mutex_unlock(&nmd_marker_lock);
      }
   }
   nmd_mm_release(cb);
}

/* A clean exit with no refusal and no failed command buffer: the armed marker goes, the next launch tries again. */
static void
nmd_clean_exit(void)
{
   char path[512];
   pthread_mutex_lock(&nmd_marker_lock);
   if (__atomic_load_n(&nmd_is_native, __ATOMIC_SEQ_CST) && !__atomic_load_n(&nmd_refused, __ATOMIC_SEQ_CST)) {
      nmd_marker_path(path, sizeof(path));
      unlink(path);
   }
   pthread_mutex_unlock(&nmd_marker_lock);
}

int (*nmd_b2l_import_surface)(uint32_t, const void *);
bool (*nmd_b2l_command_buffer_sent)(const NmbCommandBuffer *);
bool (*nmd_texture_set_swizzle)(NmbTexture *, const uint8_t[4]);
NmbLibrary *(*nmd_library_new_stitched)(NmbDevice *, const char *const *, const char *const *, uint32_t, NmbFunction *const *,
                                        uint32_t);
bool (*nmd_render_draw_indirect)(NmbEncoder *, uint64_t, NmbBuffer *, uint64_t, uint64_t, NmbBuffer *, uint64_t);
bool (*nmd_compute_dispatch_indirect)(NmbEncoder *, NmbBuffer *, uint64_t, const uint64_t[3]);

int
nmd_native(void)
{
   return nmd_is_native;
}

/* B2L: the GPU driver: 1 "panvk", 2 "native", 0 anything else. kern.b2l_gpu (0512: the boot menu's choice, or B2L
 * Diag's since), else the boot-arg b2l_gpu= (an older kernel). */
static int
nmd_b2l_gpu(void)
{
   char now[16] = {0};
   size_t nl = sizeof(now) - 1;
   if (sysctlbyname("kern.b2l_gpu", now, &nl, NULL, 0) == 0 && now[0])
      return !strcmp(now, "panvk") ? 1 : !strcmp(now, "native") ? 2 : 0;
   char args[1024];
   size_t n = sizeof(args) - 1;
   if (sysctlbyname("kern.bootargs", args, &n, NULL, 0) != 0)
      return 0;
   args[n < sizeof(args) ? n : sizeof(args) - 1] = 0;
   char *save = NULL;
   for (char *t = strtok_r(args, " \t", &save); t; t = strtok_r(NULL, " \t", &save)) {
      if (!strcmp(t, "b2l_gpu=panvk"))
         return 1;
      if (!strcmp(t, "b2l_gpu=native"))
         return 2;
   }
   return 0;
}

/* metal2vulkan's device. The runtime says "LoaderNotFound" whatever the reason: the library is opened here first, and dyld's
 * own words logged. B2L_PANVK= in mtl2-env: another PanVK, pushed to the phone, in place of the bundle's. */
static NmbDevice *
nmd_bridge_open(const char *loader, const char *cache)
{
   const char *other = getenv("B2L_PANVK");
   if (other && other[0])
      loader = other;
   if (loader)
      nmd_log("panvk: %s: %s", loader, dlopen(loader, RTLD_NOW | RTLD_LOCAL) ? "loaded" : dlerror());
   return nmb_device_open(loader, cache);
}

NmbDevice *
nmd_device_open(const char *loader, const char *cache)
{
   char path[512];
   if (__atomic_load_n(&nmd_is_native, __ATOMIC_SEQ_CST))
      return nmd.device_open("starbite", cache); /* a second device of the process: mali-metal's, as the first */
   /* B2L: b2l_gpu=panvk: always the bridge; b2l_gpu=native without /var/local/mtl2-native: every process listed (as
    * "*"), the refusal markers below still sending a process that failed back to the bridge; otherwise Scion's switch. */
   const int b2l_gpu = nmd_b2l_gpu();
   if (b2l_gpu == 1)
      return nmd_bridge_open(loader, cache);
   if (!(b2l_gpu == 2 && access(NMD_VAR "/mtl2-native", F_OK) != 0) && !nmd_listed(NMD_VAR "/mtl2-native"))
      return nmd_bridge_open(loader, cache);
   const char *slash = loader ? strrchr(loader, '/') : NULL;
   char lib[512];
   snprintf(lib, sizeof(lib), "%.*s%s", slash ? (int)(slash - loader + 1) : 0, slash ? loader : "", NMD_LIBRARY_NAME);
   nmd_read_build(lib);
   nmd_forced = b2l_gpu == 2;
   nmd_marker_path(path, sizeof(path));
   /* 0512, the owner's decision: with native chosen, an earlier failure does not send this launch to the bridge */
   FILE *m = b2l_gpu == 2 ? NULL : fopen(path, "r");
   if (m) {
      char why[512] = {0}, build[64] = {0};
      if (!fgets(why, sizeof(why), m))
         why[0] = 0;
      if (!fgets(build, sizeof(build), m) || strncmp(build, "build ", 6))
         build[0] = 0;
      fclose(m);
      why[strcspn(why, "\n")] = 0;
      build[strcspn(build, "\n")] = 0;
      if (!nmd_build[0] || !strcmp(build[0] ? build + 6 : "", nmd_build)) {
         nmd_log("native-metal: listed in mtl2-native, but mali-metal refused on an earlier launch, or that launch did not "
                 "end cleanly (%s: %s): metal2vulkan; delete the file to try mali-metal again", path, why);
         return nmd_bridge_open(loader, cache);
      }
      nmd_log("native-metal: %s is not this build's (%s; this one is %s): mali-metal again; it said: %s", path,
              build[0] ? build : "it names none", nmd_build, why);
   }
   /* armed before the first call into mali-metal: from here a crash anywhere, the library's load included, leaves it */
   const time_t now = time(NULL);
   struct tm tm;
   strftime(nmd_launch, sizeof(nmd_launch), "%Y-%m-%d %H:%M:%S UTC", gmtime_r(&now, &tm));
   clock_gettime(CLOCK_MONOTONIC, &nmd_t0);
   nmd_proven_cbs = nmd_env_ul("MTL2_NATIVE_PROVEN_CBS", 600);
   nmd_proven_s = nmd_env_ul("MTL2_NATIVE_PROVEN_S", 15);
   if (!nmd_arm(0)) {
      nmd_log("native-metal: listed in mtl2-native, but %s cannot be written (%s): metal2vulkan (without it a crash on "
              "mali-metal would come back at every launch)", path, strerror(errno));
      return nmd_bridge_open(loader, cache);
   }
   void *h = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
   if (!h) {
      nmd_log("native-metal: listed in mtl2-native, but %s does not load (%s): metal2vulkan", lib, dlerror());
      unlink(path);
      return nmd_bridge_open(loader, cache);
   }
   struct nmd_abi_entry {
      const char *name;
      void (*fn)(void);
      bool implemented;
   };
   const struct nmd_abi_entry *abi = (const struct nmd_abi_entry *)dlsym(h, "mmd_abi");
   const unsigned *count = (const unsigned *)dlsym(h, "mmd_abi_count");
   void (*hook)(void (*)(const char *, const char *)) =
      (void (*)(void (*)(const char *, const char *)))dlsym(h, "mm_set_refusal_hook");
   if (!abi || !count || !hook) {
      nmd_log("native-metal: %s has no mmd_abi/mm_set_refusal_hook: metal2vulkan", lib);
      unlink(path);
      dlclose(h);
      return nmd_bridge_open(loader, cache);
   }
   struct nmd_table t = nmd;
   unsigned implemented = 0;
   for (unsigned i = 0; i < sizeof(nmd_names) / sizeof(nmd_names[0]); i++) {
      unsigned j = 0;
      while (j < *count && strcmp(abi[j].name, nmd_names[i].name))
         j++;
      if (j == *count) {
         /* a library built from an older header than this frontend's: not used */
         nmd_log("native-metal: %s lacks %s (built from another NativeMetalObjects.h): metal2vulkan", lib,
                 nmd_names[i].name);
         unlink(path);
         dlclose(h);
         return nmd_bridge_open(loader, cache);
      }
      memcpy((char *)&t + nmd_names[i].offset, &abi[j].fn, sizeof(abi[j].fn));
      implemented += abi[j].implemented;
   }
   hook(nmd_on_refusal);
   /* B2L: the next no-copy import is this IOSurface (HakiosMali's request 0x7e), not the caller's cached pages */
   nmd_b2l_import_surface = (int (*)(uint32_t, const void *))dlsym(h, "mm_b2l_import_surface");
   nmd_b2l_command_buffer_sent = (bool (*)(const NmbCommandBuffer *))dlsym(h, "mm_b2l_command_buffer_sent");
   nmd_texture_set_swizzle = (bool (*)(NmbTexture *, const uint8_t[4]))dlsym(h, "mm_texture_set_swizzle");
   nmd_library_new_stitched = (NmbLibrary *(*)(NmbDevice *, const char *const *, const char *const *, uint32_t,
                                               NmbFunction *const *, uint32_t))dlsym(h, "mm_library_new_stitched");
   nmd_render_draw_indirect = (bool (*)(NmbEncoder *, uint64_t, NmbBuffer *, uint64_t, uint64_t, NmbBuffer *,
                                        uint64_t))dlsym(h, "mm_render_draw_indirect");
   nmd_compute_dispatch_indirect = (bool (*)(NmbEncoder *, NmbBuffer *, uint64_t, const uint64_t[3]))dlsym(
      h, "mm_compute_dispatch_indirect");
   /* N10: mali-metal's must-say lines (its hang report) to our log; a library from before N10 has no such hook */
   void (*log_hook)(void (*)(const char *)) = (void (*)(void (*)(const char *)))dlsym(h, "mm_set_log_hook");
   if (log_hook)
      log_hook(nmd_log_line);
   else
      nmd_log("native-metal: %s exports no mm_set_log_hook: its report of a hung job goes to its standard error "
              "(MM_LOG_FILE= in mtl2-env keeps a copy)", lib);
   NmbDevice *d = t.device_open("starbite", cache);
   if (!d) {
      const char *why = t.last_error();
      if (!__atomic_load_n(&nmd_refused, __ATOMIC_SEQ_CST)) {
         /* a device that does not open is a refusal of the process, whatever its reason: marked */
         __atomic_store_n(&nmd_refused, 1, __ATOMIC_SEQ_CST);
         nmd_log("native-metal: mali-metal refused the device (%s): metal2vulkan for this launch and the next", why);
         nmd_mark("device_open", why);
      } else {
         nmd_log("native-metal: mali-metal refused the device: metal2vulkan for this launch and the next");
      }
      hook(NULL);
      if (log_hook)
         log_hook(NULL);
      return nmd_bridge_open(loader, cache);
   }
   nmd_mm_release = t.command_buffer_release;
   nmd_mm_status = t.command_buffer_status;
   nmd_mm_error = t.command_buffer_error;
   nmd_mm_wait = t.command_buffer_wait;
   t.command_buffer_release = nmd_command_buffer_release;
   nmd = t;
   __atomic_store_n(&nmd_is_native, 1, __ATOMIC_SEQ_CST);
   atexit(nmd_clean_exit);
   /* N10.2: where the library is loaded, so a crash report's addresses symbolize (atos -l <this>) */
   Dl_info where;
   const void *base = dladdr((const void *)abi, &where) ? where.dli_fbase : NULL;
   nmd_log("native-metal: mali-metal for this process (%s at %p; %u of %u calls implemented, the rest refuse); %s stays "
           "until a clean exit or until this launch is proven (%lu command buffers and %lu s)%s", lib, base, implemented,
           (unsigned)(sizeof(nmd_names) / sizeof(nmd_names[0])), path, nmd_proven_cbs, nmd_proven_s,
           nmd_forced ? "; b2l_gpu=native: no launch heeds it" : ", so a crash, a kill or a reboot before then makes the "
           "next launch metal2vulkan's");
   return d;
}
'''


def main():
    header, outdir = sys.argv[1:3]
    protos = gen_stubs.prototypes(header)
    with open(os.path.join(outdir, "NativeMetalDispatch.h"), "w") as h:
        h.write("/* Generated by tools/ios27/metal/gen-native-dispatch.py from NativeMetalObjects.h: do not edit. */\n")
        h.write("#ifndef NATIVE_METAL_DISPATCH_H\n#define NATIVE_METAL_DISPATCH_H\n#include \"bridge/NativeMetalObjects.h\"\n")
        h.write("#ifdef __cplusplus\nextern \"C\" {\n#endif\n")
        h.write("/* One entry per nmb_* call: metal2vulkan's bridge, or mali-metal's mmd_* when nmd_device_open picked it. */\n")
        h.write("struct nmd_table {\n")
        for ret, name, args in protos:
            sep = "" if ret.endswith("*") else " "
            h.write(f"   {ret}{sep}(*{name[4:]})({args});\n")
        h.write("};\nextern struct nmd_table nmd;\n")
        h.write("/* The device, from the driver /var/local/mtl2-native picks for this process (the bridge by default). */\n")
        h.write("NmbDevice *nmd_device_open(const char *loader, const char *cache);\n")
        h.write("/* 1 when this process runs on mali-metal. */\nint nmd_native(void);\n")
        h.write("/* B2L: mali-metal's mm_b2l_import_surface, when it has one (NULL otherwise). */\n"
                "extern int (*nmd_b2l_import_surface)(uint32_t, const void *);\n"
                "extern bool (*nmd_b2l_command_buffer_sent)(const NmbCommandBuffer *);\n"
                "/* The same of mm_texture_set_swizzle: the bridge has no swizzles. */\n"
                "extern bool (*nmd_texture_set_swizzle)(NmbTexture *, const uint8_t[4]);\n"
                "/* The same of mm_library_new_stitched: the bridge makes no stitched library. */\n"
                "extern NmbLibrary *(*nmd_library_new_stitched)(NmbDevice *, const char *const *, const char *const *, uint32_t,\n"
                "                                               NmbFunction *const *, uint32_t);\n"
                "/* The same of mm_render_draw_indirect and mm_compute_dispatch_indirect. */\n"
                "extern bool (*nmd_render_draw_indirect)(NmbEncoder *, uint64_t, NmbBuffer *, uint64_t, uint64_t, NmbBuffer *,\n"
                "                                        uint64_t);\n"
                "extern bool (*nmd_compute_dispatch_indirect)(NmbEncoder *, NmbBuffer *, uint64_t, const uint64_t[3]);\n")
        h.write("#ifdef __cplusplus\n}\n#endif\n")
        h.write("#ifndef NMD_NO_MACROS\n")
        for _, name, _ in protos:
            h.write(f"#define {name} (nmd.{name[4:]})\n")
        h.write("#endif\n#endif\n")
    with open(os.path.join(outdir, "NativeMetalDispatch.c"), "w") as c:
        c.write("/* Generated by tools/ios27/metal/gen-native-dispatch.py from NativeMetalObjects.h: do not edit. */\n")
        c.write("#define _GNU_SOURCE\n#define NMD_NO_MACROS\n")
        c.write("#include <dlfcn.h>\n#include <errno.h>\n#include <fcntl.h>\n#include <stdarg.h>\n#include <stdio.h>\n")
        c.write("#include <pthread.h>\n#include <stdlib.h>\n#include <string.h>\n#include <sys/stat.h>\n#include <time.h>\n")
        c.write("#include <unistd.h>\n#include <sys/sysctl.h>\n")  # B2L: kern.bootargs (b2l_gpu=)
        c.write("#include \"NativeMetalDispatch.h\"\n\n")
        c.write("struct nmd_table nmd = {\n")
        for _, name, _ in protos:
            c.write(f"   {name},\n")
        c.write("};\n\n")
        c.write("static const struct {\n   const char *name;\n   size_t offset;\n} nmd_names[] = {\n")
        for _, name, _ in protos:
            c.write(f"   {{\"{name}\", offsetof(struct nmd_table, {name[4:]})}},\n")
        c.write("};\n")
        c.write(RUNTIME)
    print(f"gen-native-dispatch: {len(protos)} nmb_* calls in the switch", file=sys.stderr)


main()
