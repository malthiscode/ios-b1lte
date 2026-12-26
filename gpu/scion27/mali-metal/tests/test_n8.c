/* SPDX-License-Identifier: MIT */
/*
 * What the desk found reading the present path for N8 (backboardd's first frames on mali-metal), with twins:
 *
 *   - Core Animation's server commits a frame with commitAndWaitUntilSubmitted (the frontend: a commit, then a wait
 *     until scheduled) and then names the frame's surface in its swap; the kernel's present waits for the chains in
 *     its queue when the swap came (docs/ios27/PRESENT.md). mali-metal said "scheduled" before it submitted anything,
 *     so a swap could name a surface none of whose passes the kernel had. Scheduled now comes once the last pass is
 *     submitted, and earlier only before an event wait (the CPU may set the event once it is scheduled: test_sync);
 *   - instanced draws: QuartzCore's path_blit, buffer_image_blit and image_rect_blit vertex functions read
 *     [[instance_id]] (N7.1 built 11 path_blit pipelines), and mali-metal refused every draw of more than one
 *     instance or a base instance. As PanVK's and Gallium's v6 draws: the vertex job shades range x instances, each
 *     instance a padded vertex count apart (instance_size), per-vertex buffers repeat with that period (1D_MODULUS),
 *     and the base instance is FAU word 7, which the front end adds to [[instance_id]];
 *   - 3D textures: QuartzCore's colour cubes (fixed_frag_*_cp*, 24 of N7.1's pipelines, sample a texture3d), refused
 *     at creation ("texture type 7"); now PanVK's linear 3D image, filled z slice by z slice, and an empty texture3d
 *     slot reads a 3D null texture;
 *   - the extended-range formats: N8.2's backboardd built pipelines whose colour 0 is 550, the private
 *     RGB10A8_2P_XR10 Core Animation renders XR layers into, and mali-metal refused them ("unknown MTLPixelFormat");
 *     the bridge holds 550-555 in a format it has. mali-metal holds all six as RGBA16Float (SWEET_MTL2_DEXR's choice
 *     for 552-555): a pipeline's colour format, a texture's memory and the views of it; the CPU's access to such a
 *     texture refuses by name, its bytes being RGBA16Float's;
 *   - the format audit against what the bridge accepts: ARGB8 (84, 85) and the RGBX family (300-325), private formats
 *     metal2vulkan holds as RGBA with a rotated or x-channel view, are formats v6 has (A8R8G8B8, R8G8B8X8, ...); mali-metal
 *     refused them as unknown;
 *   - a pipeline's colour format, by the same standard: Core Animation builds pipelines for formats before any texture
 *     of them exists (N8.2's 550 came right after its five probe textures), and the bridge makes one for every
 *     two-plane YCbCr format (rendering the converted colour, its pass refused where it cannot) and the bfloat ones;
 *     mali-metal makes them too, with a stand-in target (RGBA16Float for YCbCr, float32 for bfloat); a YCbCr texture
 *     stays refused by name, so no pass renders into one.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mm_private.h"
#include "mm_test.h"
#include "mmd_abi.h"
#include "mm_tri_air.h"
#include "lib/pan_encoder.h"

static struct mm_fake_gpu *sched_gpu;
static unsigned sched_submits[4], nr_sched;
static bool sched_sent;
bool mm_b2l_command_buffer_sent(const NmbCommandBuffer *); /* the frontend's, by dlsym */

static void
on_sched(void *ctx)
{
   sched_sent = mm_b2l_command_buffer_sent(ctx);
   if (nr_sched < 4)
      sched_submits[nr_sched] = sched_gpu->nr_submits, __atomic_store_n(&nr_sched, nr_sched + 1, __ATOMIC_RELEASE);
}

static bool
clear_pass(NmbCommandBuffer *cb, NmbTexture *target)
{
   struct NmbRenderPassDescriptor pass = {0};
   pass.colors[0] = (struct NmbPassAttachment){.texture = target, .load = 2, .store = 1};
   pass.width = pass.height = 64;
   NmbEncoder *e = mmd_render_encoder_new(cb, &pass);
   return e && mmd_encoder_end(e);
}

static void
test_scheduled_after_submit(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   sched_gpu = mm_objects_fake_gpu(dev);
   NmbQueue *q = mmd_queue_new(dev);
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *t = mmd_texture_new(dev, &td);
   NmbEvent *ev = mmd_event_new(dev, true);
   /* 0: a frame of three passes, as commitAndWaitUntilSubmitted commits it; 1, the twin: a wait for an event between
    * pass 0 and pass 1, which the CPU sets only once the command buffer is scheduled */
   for (unsigned run = 0; run < 2 && t && ev; run++) {
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      nr_sched = 0;
      const unsigned before = sched_gpu->nr_submits;
      bool ok = clear_pass(cb, t) && (!run || mmd_command_buffer_wait_event(cb, ev, 1)) && clear_pass(cb, t) &&
                clear_pass(cb, t) && mmd_command_buffer_on_scheduled(cb, on_sched, cb) &&
                mmd_command_buffer_commit(cb) && mmd_command_buffer_wait_scheduled(cb);
      CHECK(ok, "%s: committed and scheduled: %s", run ? "twin" : "frame", mmd_last_error());
      /* the handler runs on the completion thread just after the waiter is woken */
      for (int i = 0; i < 200 && ok && !__atomic_load_n(&nr_sched, __ATOMIC_ACQUIRE); i++)
         nanosleep(&(struct timespec){0, 5000000}, NULL);
      if (!run)
         CHECK(nr_sched == 1 && sched_submits[0] == before + 3 && sched_sent,
               "scheduled, and said so, once all 3 passes were in the kernel's queue (%u of them; before M4: 0)",
               nr_sched ? sched_submits[0] - before : 0);
      else {
         CHECK(nr_sched == 1 && sched_submits[0] == before + 1,
               "twin: scheduled before the event wait, after pass 0 (%u submitted), so the CPU can set the event",
               nr_sched ? sched_submits[0] - before : 0);
         CHECK(!sched_sent, "twin: and it says that not all are sent");
         CHECK(mmd_shared_event_set_value(ev, 1), "the CPU sets the event");
      }
      CHECK(mmd_command_buffer_wait(cb, 1000) == 0 && mmd_command_buffer_status(cb) == 4 &&
               sched_gpu->nr_submits == before + 3,
            "%s: completes, 3 passes submitted", run ? "twin" : "frame");
      mmd_command_buffer_release(cb);
   }
   mmd_event_release(ev);
   mmd_texture_release(t);
   mmd_queue_release(q);
   mmd_device_release(dev);
}

static int sig_b_scheduled;

static void
on_sig_b_scheduled(void *ctx)
{
   (void)ctx;
   __atomic_store_n(&sig_b_scheduled, 1, __ATOMIC_RELEASE);
}

/* P8: frame A ends with an event signal and nothing else to do on the CPU; frame B follows. With A's GPU work still
 * running (the fake GPU held), B is scheduled at once, and A's event is set only once A is done. Twin
 * (MM_QM_SIGNALS_SYNCED: P7's, A run synced): B's commitAndWaitUntilSubmitted waits for A's GPU work. */
static void
test_signals_after(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   NmbQueue *q = mmd_queue_new(dev);
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *t = mmd_texture_new(dev, &td);
   NmbEvent *ev = mmd_event_new(dev, true);
   for (unsigned twin = 0; twin < 2 && t && ev && q; twin++) {
      if (twin)
         mm_queue_mutation |= MM_QM_SIGNALS_SYNCED;
      __atomic_store_n(&sig_b_scheduled, 0, __ATOMIC_RELEASE);
      const uint64_t value = 1 + twin;
      mm_fake_gpu_hold(f, true);
      NmbCommandBuffer *a = mmd_command_buffer_new(q), *b = mmd_command_buffer_new(q);
      bool ok = a && b && clear_pass(a, t) && mmd_command_buffer_signal_event(a, ev, value) &&
                mmd_command_buffer_commit(a) && clear_pass(b, t) &&
                mmd_command_buffer_on_scheduled(b, on_sig_b_scheduled, NULL) && mmd_command_buffer_commit(b);
      CHECK(ok, "signals after: committed: %s", mmd_last_error());
      int sched = 0;
      for (int i = 0; i < 40 && ok && !(sched = __atomic_load_n(&sig_b_scheduled, __ATOMIC_ACQUIRE)); i++)
         nanosleep(&(struct timespec){0, 5000000}, NULL);
      const uint64_t held_value = mmd_shared_event_value(ev);
      mm_fake_gpu_hold(f, false);
      const bool done = ok && mmd_command_buffer_wait(a, 1000) == 0 && mmd_command_buffer_wait(b, 1000) == 0 &&
                        mmd_command_buffer_status(a) == 4 && mmd_command_buffer_status(b) == 4;
      const uint64_t after = mmd_shared_event_value(ev);
      mm_queue_mutation &= ~(unsigned)MM_QM_SIGNALS_SYNCED;
      printf("mali-metal: signals after the passes%s: with A on the GPU, B scheduled %s, the event %llu; after: %llu\n",
             twin ? " (twin: A synced)" : "", sched ? "yes" : "no (200 ms)", (unsigned long long)held_value,
             (unsigned long long)after);
      if (!twin)
         CHECK(sched && held_value == value - 1 && done && after == value,
               "P8: B scheduled while A runs, A's event set once A is done (%d, %llu, %llu)", sched,
               (unsigned long long)held_value, (unsigned long long)after);
      else
         CHECK(!sched && held_value == value - 1 && done && after == value,
               "P8 twin: B waits for A's GPU work to be scheduled (%d)", sched);
      if (a)
         mmd_command_buffer_release(a);
      if (b)
         mmd_command_buffer_release(b);
   }
   mm_fake_gpu_hold(f, false);
   if (ev)
      mmd_event_release(ev);
   if (t)
      mmd_texture_release(t);
   if (q)
      mmd_queue_release(q);
   mmd_device_release(dev);
}

/* ---- instanced draws ---------------------------------------------------------------------------------------------- */

static const void *
n8_cpu(struct mm_fake_gpu *f, uint64_t gpu, uint64_t size)
{
   const struct mm_bo *bo = mm_fake_gpu_find(f, gpu, size);
   return bo ? (const char *)bo->cpu + (gpu - bo->gpu) : NULL;
}

struct n8_jobs {
   const void *vertex, *tiler;
};

/* the first vertex and tiler jobs past submission FROM */
static bool
n8_jobs(struct mm_fake_gpu *f, unsigned from, struct n8_jobs *j)
{
   j->vertex = j->tiler = NULL;
   for (unsigned s = from; s < f->nr_submits; s++)
      for (uint64_t jc = f->submits[s % MM_FAKE_MAX_SUBMITS].vtc_jc; jc;) {
         const void *job = n8_cpu(f, jc, pan_size(COMPUTE_JOB));
         if (!job)
            return false;
         pan_section_unpack(job, COMPUTE_JOB, HEADER, h);
         if (h.type == MALI_JOB_TYPE_TILER && !n8_cpu(f, jc, pan_size(TILER_JOB)))
            return false;
         if (h.type == MALI_JOB_TYPE_VERTEX && !j->vertex)
            j->vertex = job;
         else if (h.type == MALI_JOB_TYPE_TILER && !j->tiler)
            j->tiler = job;
         if (j->vertex && j->tiler)
            return true;
         jc = h.next;
      }
   return false;
}

/* one draw of PRIMITIVE through RP: plain (indexed false) or of IB's three 16-bit indices. The command buffer
 * comes back in *CBP: its chains live until the caller releases it. */
static bool
n8_draw(NmbDevice *dev, NmbQueue *q, NmbTexture *target, NmbRenderPipeline *rp, bool indexed, NmbBuffer *ib,
        NmbBuffer *vbo, uint32_t instances, uint32_t base_instance, unsigned *subs, NmbCommandBuffer **cbp)
{
   (void)dev;
   struct NmbRenderPassDescriptor pass = {0};
   pass.colors[0] = (struct NmbPassAttachment){.texture = target, .load = 2, .store = 1};
   pass.width = pass.height = 64;
   NmbCommandBuffer *cb = mmd_command_buffer_new(q);
   NmbEncoder *e = mmd_render_encoder_new(cb, &pass);
   const float offset[2] = {0, 0}, tint[4] = {1, 1, 1, 1};
   *subs = mm_objects_fake_gpu(dev)->nr_submits;
   bool ok = e && mmd_render_set_pipeline(e, rp) &&
             (!vbo || (mmd_encoder_set_buffer(e, 1, vbo, 0, 0) && mmd_encoder_set_bytes(e, 1, offset, 8, 1) &&
                       mmd_encoder_set_bytes(e, 2, tint, sizeof(tint), 0))) &&
             (indexed ? mmd_render_draw_indexed(e, 3, 3, 0 /* UInt16 */, ib, 0, instances, 2, base_instance)
                      : mmd_render_draw(e, 3, 5, 3, instances, base_instance)) &&
             mmd_encoder_end(e) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0;
   *cbp = cb;
   return ok;
}

static void
test_instanced(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   NmbLibrary *vl = mmd_library_new(dev, mm_vid_vs_bc, mm_vid_vs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_np_fs_bc, mm_np_fs_bc_size, true);
   NmbLibrary *tvl = mmd_library_new(dev, mm_tint_vs_bc, mm_tint_vs_bc_size, true);
   NmbLibrary *tfl = mmd_library_new(dev, mm_tint_fs_bc, mm_tint_fs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_vid_vs") : NULL;
   NmbFunction *fs = fl ? mmd_function_new(fl, "mm_np_fs") : NULL;
   NmbFunction *tvs = tvl ? mmd_function_new(tvl, "mm_tint_vs") : NULL;
   NmbFunction *tfs = tfl ? mmd_function_new(tfl, "mm_tint_fs") : NULL;
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
   NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   rpd->vertex = tvs;
   rpd->fragment = tfs;
   rpd->vertex_inputs = 1;
   rpd->attributes[0] = (struct NmbVertexAttribute){29, 0, 0};
   rpd->attributes[1] = (struct NmbVertexAttribute){29, 8, 0};
   rpd->layouts[0] = (struct NmbVertexLayout){16, 1, 1};
   NmbRenderPipeline *trp = tvs && tfs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   CHECK(rp && trp, "pipelines of mm_vid_vs ([[instance_id]]) and mm_tint_vs (a vertex buffer): %s", mmd_last_error());
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *target = mmd_texture_new(dev, &td);
   const uint16_t idx[3] = {7, 9, 8};
   NmbBuffer *ib = mmd_buffer_new(dev, sizeof(idx), 0, idx);
   float pos[64];
   for (unsigned i = 0; i < 64; i++)
      pos[i] = (float)(i % 4) / 4;
   NmbBuffer *vbo = mmd_buffer_new(dev, sizeof(pos), 0, pos);
   NmbQueue *q = mmd_queue_new(dev);

   /* 0: 4 instances from 2, plain; 1: indexed, 2 instances from 1; 2, the twin: one instance, as before */
   const struct {
      bool indexed;
      uint32_t instances, base, range, first;
   } runs[3] = {{false, 4, 2, 3, 5}, {true, 2, 1, 3, 7 + 2}, {false, 1, 0, 3, 5}};
   for (unsigned r = 0; r < 3 && rp; r++) {
      unsigned subs = 0;
      NmbCommandBuffer *cb = NULL;
      CHECK(n8_draw(dev, q, target, rp, runs[r].indexed, ib, NULL, runs[r].instances, runs[r].base, &subs, &cb),
            "run %u: %u instance(s) from %u%s (before: \"not supported: instanced draws\"): %s", r, runs[r].instances,
            runs[r].base, runs[r].indexed ? ", indexed" : "", mmd_last_error());
      struct n8_jobs j;
      if (!n8_jobs(f, subs, &j)) {
         CHECK(false, "run %u: the vertex and tiler jobs", r);
         mmd_command_buffer_release(cb);
         continue;
      }
      const unsigned padded = runs[r].instances > 1 ? pan_padded_vertex_count(runs[r].range) : runs[r].range;
      struct mali_invocation_packed want;
      pan_pack_work_groups_compute(&want, 1, runs[r].range, runs[r].instances, 1, 1, 1, true, false);
      pan_section_unpack(j.vertex, COMPUTE_JOB, DRAW, vd);
      pan_section_unpack(j.tiler, TILER_JOB, DRAW, td2);
      CHECK(!memcmp(pan_section_ptr(j.vertex, COMPUTE_JOB, INVOCATION), &want, pan_size(INVOCATION)) &&
               !memcmp(pan_section_ptr(j.tiler, TILER_JOB, INVOCATION), &want, pan_size(INVOCATION)),
            "run %u: both jobs shade %u vertices x %u instances (pan_pack_work_groups_compute's invocation)", r,
            runs[r].range, runs[r].instances);
      CHECK(vd.instance_size == (runs[r].instances > 1 ? padded : 1) && td2.instance_size == vd.instance_size &&
               vd.offset_start == runs[r].first && td2.offset_start == runs[r].first,
            "run %u: instance size %u (want %u, the padded count), offset %lld", r, vd.instance_size,
            runs[r].instances > 1 ? padded : 1, (long long)vd.offset_start);
      const uint32_t *w = vd.push_uniforms ? n8_cpu(f, vd.push_uniforms, 32) : NULL;
      CHECK(w && w[7] == runs[r].base && w[3] == runs[r].first,
            "run %u: FAU word 7, the base instance the front end adds to [[instance_id]], is %u (%u)", r,
            runs[r].base, w ? w[7] : 0);
      /* the positions: one 16-byte record a vertex of every instance */
      const struct mali_attribute_buffer_packed *vb =
         td2.varying_buffers ? n8_cpu(f, td2.varying_buffers, 2 * pan_size(ATTRIBUTE_BUFFER)) : NULL;
      bool sized = false;
      for (unsigned b = 0; vb && b < 2; b++) {
         pan_unpack(&vb[b], ATTRIBUTE_BUFFER, ab);
         sized |= ab.pointer == td2.position && ab.size >= 16 * (runs[r].first + padded * runs[r].instances);
      }
      CHECK(sized, "run %u: the position buffer holds %u instances of %u vertices", r, runs[r].instances, padded);
      char *text = NULL;
      CHECK(mm_test_decode(f, f->submits[subs % MM_FAKE_MAX_SUBMITS].vtc_jc, &text), "run %u: pandecode:\n%s", r,
            text ? text : "");
      free(text);
      mmd_command_buffer_release(cb);
   }

   /* a vertex buffer: per vertex, repeating every padded count when instanced (1D_MODULUS), plain otherwise */
   for (unsigned r = 0; r < 2 && trp; r++) {
      const uint32_t instances = r ? 1 : 3;
      unsigned subs = 0;
      NmbCommandBuffer *cb = NULL;
      CHECK(n8_draw(dev, q, target, trp, false, NULL, vbo, instances, 0, &subs, &cb), "stage_in, %u instance(s): %s",
            instances, mmd_last_error());
      struct n8_jobs j;
      if (!n8_jobs(f, subs, &j)) {
         CHECK(false, "stage_in, %u instance(s): the vertex and tiler jobs", instances);
         mmd_command_buffer_release(cb);
         continue;
      }
      pan_section_unpack(j.vertex, COMPUTE_JOB, DRAW, vd);
      const struct mali_attribute_buffer_packed *ab0 =
         vd.attribute_buffers ? n8_cpu(f, vd.attribute_buffers, pan_size(ATTRIBUTE_BUFFER)) : NULL;
      if (!ab0) {
         CHECK(false, "the vertex job's attribute buffers");
         mmd_command_buffer_release(cb);
         continue;
      }
      pan_unpack(ab0, ATTRIBUTE_BUFFER, a);
      if (!r)
         CHECK(a.type == MALI_ATTRIBUTE_TYPE_1D_MODULUS && a.divisor == pan_padded_vertex_count(3) && a.stride == 16,
               "3 instances: buffer 0 repeats every %u vertices (type %u, divisor %u)", pan_padded_vertex_count(3),
               a.type, a.divisor);
      else
         CHECK(a.type == MALI_ATTRIBUTE_TYPE_1D && a.stride == 16, "twin, one instance: buffer 0 is plain 1D (%u)",
               a.type);
      char *text = NULL;
      CHECK(mm_test_decode(f, f->submits[subs % MM_FAKE_MAX_SUBMITS].vtc_jc, &text), "stage_in: pandecode:\n%s",
            text ? text : "");
      free(text);
      mmd_command_buffer_release(cb);
   }

   /* no instance: Metal draws nothing */
   unsigned subs = 0;
   struct n8_jobs j;
   NmbCommandBuffer *cb = NULL;
   CHECK(rp && n8_draw(dev, q, target, rp, false, NULL, NULL, 0, 0, &subs, &cb) && !n8_jobs(f, subs, &j),
         "0 instances: no vertex job: %s", mmd_last_error());
   mmd_command_buffer_release(cb);

   mmd_queue_release(q);
   mmd_buffer_release(vbo);
   mmd_buffer_release(ib);
   mmd_texture_release(target);
   mmd_render_pipeline_release(rp);
   mmd_render_pipeline_release(trp);
   free(rpd);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_function_release(tvs);
   mmd_function_release(tfs);
   mmd_library_release(vl);
   mmd_library_release(fl);
   mmd_library_release(tvl);
   mmd_library_release(tfl);
   mmd_device_release(dev);
}

/* QuartzCore's colour cubes: fixed_frag_lph_cph and _cpf (24 of N7.1's backboardd pipelines, fc_has_color_cube0/1
 * set) sample a texture3d, and mali-metal refused every 3D texture ("texture type 7"). As PanVK's linear
 * VK_IMAGE_TYPE_3D image: Mesa's layout, each level's z slices surface_stride_B apart, a 3D view of every slice; filled
 * by replaceRegion or a blit, z slices bytes_per_image apart in the caller's bytes; an empty texture3d slot reads a
 * 1x1x1 3D null image, so the descriptor's dimension is the sample instruction's. */
static void
test_texture_3d(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   enum { W = 4, H = 3, D = 5 };
   struct NmbTextureDescriptor td = {.type = 7, .format = 70 /* RGBA8Unorm */, .width = W, .height = H, .depth = D,
                                     .levels = 1, .samples = 1, .array_length = 1, .usage = 1};
   NmbTexture *t = mmd_texture_new(dev, &td);
   struct NmbTextureDescriptor got = {0};
   if (t)
      mmd_texture_describe(t, &got);
   CHECK(t && got.type == 7 && got.depth == D, "a %ux%ux%u RGBA8 3D texture (before: \"texture type 7\"): %s", W, H, D,
         mmd_last_error());
   struct NmbTextureDescriptor big = td;
   big.depth = 2049;
   CHECK(!mmd_texture_new(dev, &big) && strstr(mmd_last_error(), "not supported: texture type 7"),
         "twin: 2049 deep, past Metal's 3D limit: refused by name");
   NmbBuffer *onb = mmd_buffer_new(dev, 4096, 0, NULL);
   CHECK(onb && !mmd_texture_new_on_buffer(onb, &td, 0, 64, false) && strstr(mmd_last_error(), "texture type 7"),
         "twin: a 3D texture over a buffer's bytes stays refused (Mesa's layout only)");

   /* replaceRegion of every texel, z slices 80 bytes apart in the caller's bytes; read back 96 apart */
   uint8_t in[D * 80], out[D * 96];
   memset(in, 0, sizeof(in));
   for (unsigned z = 0; z < D; z++)
      for (unsigned y = 0; y < H; y++)
         for (unsigned x = 0; x < W; x++)
            memcpy(in + z * 80 + y * 20 + x * 4, (uint8_t[4]){(uint8_t)x, (uint8_t)y, (uint8_t)z, 0x5a}, 4);
   const uint64_t all[6] = {0, 0, 0, W, H, D};
   bool same = t && mmd_texture_replace(t, all, 0, 0, in, 20, 80, sizeof(in)) &&
               mmd_texture_get_bytes(t, out, 24, 96, sizeof(out), all, 0, 0);
   for (unsigned z = 0; same && z < D; z++)
      for (unsigned y = 0; y < H; y++)
         same = same && !memcmp(out + z * 96 + y * 24, in + z * 80 + y * 20, W * 4);
   CHECK(same, "replaceRegion and getBytes of every z slice, bytes_per_image apart: %s", mmd_last_error());
   const uint64_t past[6] = {0, 0, 3, W, H, 3};
   CHECK(t && !mmd_texture_replace(t, past, 0, 0, in, 20, 80, sizeof(in)), "twin: z 3, 3 deep, past 5 slices: refused");
   CHECK(t && !mmd_texture_replace(t, all, 0, 0, in, 20, 40, sizeof(in)),
         "twin: bytes_per_image 40, less than 3 rows of 20: refused");

   /* a blit of z slices 1..2 from a buffer, and back out to another */
   uint8_t z12[2 * 64];
   for (unsigned i = 0; i < sizeof(z12); i++)
      z12[i] = (uint8_t)(0x80 + i);
   NmbBuffer *src = mmd_buffer_new(dev, sizeof(z12), 0, z12), *dst = mmd_buffer_new(dev, D * 48, 0, NULL);
   NmbQueue *q = mmd_queue_new(dev);
   NmbCommandBuffer *cb = mmd_command_buffer_new(q);
   NmbEncoder *e = mmd_blit_encoder_new(cb);
   const uint64_t o12[3] = {0, 0, 1}, s12[3] = {W, H, 2}, o0[3] = {0, 0, 0}, sall[3] = {W, H, D};
   bool blit = t && src && dst && e && mmd_blit_buffer_to_texture(e, src, 0, 16, 64, s12, t, 0, 0, o12) &&
               mmd_blit_texture_to_buffer(e, t, 0, 0, o0, sall, dst, 0, 16, 48) && mmd_encoder_end(e) &&
               mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0;
   const uint8_t *back = dst ? mmd_buffer_contents(dst) : NULL;
   for (unsigned z = 0; blit && back && z < D; z++)
      for (unsigned y = 0; y < H; y++)
         blit = blit && !memcmp(back + z * 48 + y * 16, z == 1 || z == 2 ? z12 + (z - 1) * 64 + y * 16 : in + z * 80 + y * 20,
                                16);
   CHECK(blit && back, "a buffer blit into z 1..2 (64 bytes an image), the whole texture back out (48): %s",
         mmd_last_error());
   mmd_command_buffer_release(cb);
   struct NmbTextureDescriptor td2 = td;
   td2.type = 2;
   td2.depth = 1;
   NmbTexture *flat = mmd_texture_new(dev, &td2);
   cb = mmd_command_buffer_new(q);
   e = mmd_blit_encoder_new(cb);
   CHECK(flat && e && !mmd_blit_buffer_to_texture(e, src, 0, 16, 64, s12, flat, 0, 0, o12) &&
            strstr(mmd_last_error(), "z 1, depth 2"),
         "twin: z slices of a 2D texture: refused by name");
   if (e)
      mmd_encoder_end(e);
   mmd_command_buffer_release(cb);
   cb = mmd_command_buffer_new(q);
   e = mmd_blit_encoder_new(cb);
   CHECK(t && e && !mmd_blit_generate_mipmaps(e, t), "twin: a 3D texture's mipmaps stay refused (slice 0 only)");
   if (e)
      mmd_encoder_end(e);
   mmd_command_buffer_release(cb);

   /* a draw sampling texture3d 1: the bound texture's descriptor is 3D, an empty slot 1 the 3D null image's */
   NmbLibrary *vl = mmd_library_new(dev, mm_tint_vs_bc, mm_tint_vs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_tex3d_fs_bc, mm_tex3d_fs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_tint_vs") : NULL;
   NmbFunction *fs = fl ? mmd_function_new(fl, "mm_tex3d_fs") : NULL;
   CHECK(vs && fs, "mm_tex3d_fs (a texture3d at texture 1): %s", mmd_last_error());
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
   rpd->vertex_inputs = 1;
   rpd->attributes[0] = (struct NmbVertexAttribute){29, 0, 0};
   rpd->attributes[1] = (struct NmbVertexAttribute){29, 8, 0};
   rpd->layouts[0] = (struct NmbVertexLayout){16, 1, 1};
   NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   CHECK(rp, "the pipeline builds: %s", mmd_last_error());
   struct NmbTextureDescriptor ttd = {.type = 2, .format = 80, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *target = mmd_texture_new(dev, &ttd);
   struct NmbSamplerDescriptor sd = {.min_filter = 1, .mag_filter = 1, .normalized = 1, .lod_max = 1000};
   NmbSampler *smp = mmd_sampler_new(dev, &sd);
   const float pos[16] = {-1, -1, 0, 0, 1, -1, 1, 0, -1, 1, 0, 1, 1, 1, 1, 1};
   NmbBuffer *vbo = mmd_buffer_new(dev, sizeof(pos), 0, pos);
   const float offset[2] = {0, 0};
   struct NmbRenderPassDescriptor *pass = calloc(1, sizeof(*pass));
   pass->colors[0] = (struct NmbPassAttachment){.texture = target, .load = 2, .store = 1};
   pass->width = pass->height = 64;
   for (unsigned run = 0; run < 2 && rp; run++) {
      cb = mmd_command_buffer_new(q);
      e = mmd_render_encoder_new(cb, pass);
      const unsigned subs = f->nr_submits;
      const bool ok = e && mmd_render_set_pipeline(e, rp) && mmd_encoder_set_buffer(e, 1, vbo, 0, 0) &&
                      mmd_encoder_set_bytes(e, 1, offset, sizeof(offset), 1) && mmd_encoder_set_sampler(e, 2, smp, 0) &&
                      (run || mmd_encoder_set_texture(e, 2, t, 1));
      CHECK(ok && mmd_render_draw(e, 4, 0, 4, 1, 0) && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) &&
               mmd_command_buffer_wait(cb, 1000) == 0,
            "%s: a draw sampling texture3d 1, %s: %s", run ? "twin" : "draw", run ? "unbound" : "bound",
            mmd_last_error());
      struct n8_jobs j;
      const struct mali_texture_packed *tex = NULL;
      if (n8_jobs(f, subs, &j)) {
         pan_section_unpack(j.tiler, TILER_JOB, DRAW, dd);
         tex = dd.textures ? n8_cpu(f, dd.textures, 2 * pan_size(TEXTURE)) : NULL;
      }
      if (!tex) {
         CHECK(false, "%s: the draw's texture table", run ? "twin" : "draw");
         mmd_command_buffer_release(cb);
         continue;
      }
      pan_unpack(&tex[0], TEXTURE, t0);
      pan_unpack(&tex[1], TEXTURE, t1);
      CHECK(t0.dimension == MALI_TEXTURE_DIMENSION_2D && t0.width == 1, "%s: empty slot 0 is the 2D null texture (%u)",
            run ? "twin" : "draw", t0.dimension);
      if (!run) {
         CHECK(t1.dimension == MALI_TEXTURE_DIMENSION_3D && t1.width == W && t1.height == H && t1.depth == D,
               "slot 1 is the bound %ux%ux%u texture, 3D (dimension %u, %ux%ux%u)", W, H, D, t1.dimension, t1.width,
               t1.height, t1.depth);
         /* what the GPU reads: texel (1, 2, 3) three surface strides and two rows in, as replaceRegion put it */
         const void *sws = t1.surfaces ? n8_cpu(f, t1.surfaces, pan_size(SURFACE_WITH_STRIDE)) : NULL;
         bool texel = false;
         if (sws) {
            pan_unpack((const struct mali_surface_with_stride_packed *)sws, SURFACE_WITH_STRIDE, sf);
            const uint8_t *px = n8_cpu(f, sf.pointer + 3 * (uint64_t)sf.surface_stride + 2 * (uint64_t)sf.row_stride + 4, 4);
            texel = sf.surface_stride >= sf.row_stride * H && px && px[0] == 1 && px[1] == 2 && px[2] == 3 &&
                    px[3] == 0x5a;
         }
         CHECK(texel, "the GPU's texel (1, 2, 3): z slices one surface stride apart in the bound memory");
      }
      else
         CHECK(t1.dimension == MALI_TEXTURE_DIMENSION_3D && t1.width == 1 && t1.height == 1 && t1.depth == 1,
               "twin: slot 1 unbound reads the 1x1x1 3D null texture (before: the 2D one; dimension %u)",
               t1.dimension);
      char *text = NULL;
      CHECK(mm_test_decode(f, f->submits[subs % MM_FAKE_MAX_SUBMITS].vtc_jc, &text), "%s: pandecode:\n%s",
            run ? "twin" : "draw", text ? text : "");
      free(text);
      mmd_command_buffer_release(cb);
   }
   /* a 3D texture's z slices are targets (test_texture_layers), those it has */
   pass->colors[0].texture = t;
   pass->colors[0].depth_plane = D;
   cb = mmd_command_buffer_new(q);
   CHECK(t && !mmd_render_encoder_new(cb, pass), "twin: a pass into z slice 5 of 5: refused");
   mmd_command_buffer_release(cb);

   free(pass);
   free(rpd);
   mmd_render_pipeline_release(rp);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(vl);
   mmd_library_release(fl);
   mmd_sampler_release(smp);
   mmd_buffer_release(vbo);
   mmd_texture_release(target);
   mmd_texture_release(flat);
   mmd_queue_release(q);
   mmd_buffer_release(src);
   mmd_buffer_release(dst);
   mmd_buffer_release(onb);
   mmd_texture_release(t);
   mmd_device_release(dev);
}

/* ---- extended-range formats held as RGBA16Float ------------------------------------------------------------------ */

static char n8_refused_call[64];

static void
n8_on_refusal(const char *call, const char *reason)
{
   (void)reason;
   snprintf(n8_refused_call, sizeof(n8_refused_call), "%s", call ? call : "(encoder)");
}

/* the first colour target of the fragment job submitted SUBS-th */
static bool
n8_target_of(struct mm_fake_gpu *f, unsigned subs, struct MALI_RGB_RENDER_TARGET *rt)
{
   const void *job = f->nr_submits > subs
                        ? n8_cpu(f, f->submits[subs % MM_FAKE_MAX_SUBMITS].frag_jc, pan_size(FRAGMENT_JOB)) : NULL;
   const uint8_t *fbd = NULL;
   if (job) {
      pan_section_unpack(job, FRAGMENT_JOB, PAYLOAD, p);
      fbd = n8_cpu(f, p.framebuffer & ~63ull, pan_size(FRAMEBUFFER) + pan_size(RENDER_TARGET));
   }
   if (fbd) {
      pan_cast_and_unpack(fbd + pan_size(FRAMEBUFFER), RGB_RENDER_TARGET, t);
      *rt = t;
   }
   return fbd;
}

/* The depth and stencil target of the fragment job submitted SUBS-th, and its frame shaders' DRAWs */
static bool
n8_zs_of(struct mm_fake_gpu *f, unsigned subs, struct MALI_ZS_CRC_EXTENSION *zs, struct MALI_FRAMEBUFFER_PARAMETERS *fb)
{
   const void *job = f->nr_submits > subs
                        ? n8_cpu(f, f->submits[subs % MM_FAKE_MAX_SUBMITS].frag_jc, pan_size(FRAGMENT_JOB)) : NULL;
   if (!job)
      return false;
   pan_section_unpack(job, FRAGMENT_JOB, PAYLOAD, p);
   const uint8_t *fbd = n8_cpu(f, p.framebuffer & ~63ull, pan_size(FRAMEBUFFER) + pan_size(ZS_CRC_EXTENSION));
   if (!fbd)
      return false;
   pan_section_unpack(fbd, FRAMEBUFFER, PARAMETERS, params);
   pan_cast_and_unpack(fbd + pan_size(FRAMEBUFFER), ZS_CRC_EXTENSION, ext);
   *zs = ext;
   *fb = params;
   return params.has_zs_crc_extension;
}

/* where a texture descriptor's first surface is */
static uint64_t
n8_surface(struct mm_fake_gpu *f, const struct mali_texture_packed *t)
{
   pan_unpack(t, TEXTURE, d);
   const struct mali_surface_with_stride_packed *s = n8_cpu(f, d.surfaces, pan_size(SURFACE_WITH_STRIDE));
   if (!s)
      return 0;
   pan_unpack(s, SURFACE_WITH_STRIDE, u);
   return u.pointer;
}

/* Depth and stencil with memory: stored by a pass that draws nothing, loaded by the next one, compared and read by a
 * fragment function (a shadow map), copied, viewed. */
static void
test_depth_textures(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   NmbQueue *q = mmd_queue_new(dev);
   enum { S = 64 };
   for (unsigned k = 0; k < 5; k++) {
      static const struct {
         uint64_t format, samples;
         bool z, s;
      } kinds[] = {{260, 1, true, true}, {252, 1, true, false}, {250, 1, true, false}, {253, 1, false, true},
                   {260, 4, true, true}};
      const uint64_t samples = kinds[k].samples;
      struct NmbTextureDescriptor td = {.type = samples > 1 ? 4 : 2, .format = kinds[k].format, .width = S, .height = S,
                                        .levels = 1, .samples = samples, .usage = 5, .options = 2 << 4 /* private */};
      NmbTexture *t = mmd_texture_new(dev, &td);
      struct NmbTextureDescriptor got = {0};
      if (t)
         mmd_texture_describe(t, &got);
      CHECK(t && got.format == kinds[k].format, "a texture of format %u: %s", (unsigned)kinds[k].format,
            mmd_last_error());
      if (!t)
         continue;
      struct NmbRenderPassDescriptor pass = {.width = S, .height = S};
      uint64_t z_at = 0, s_at = 0;
      for (unsigned load = 0; load < 2; load++) { /* cleared and stored; then loaded, not stored */
         const struct NmbPassAttachment a = {.texture = t, .load = load ? 1 : 2, .store = !load, .clear = {load ? 0 : 0.25}};
         if (kinds[k].z)
            pass.depth = a;
         if (kinds[k].s) {
            pass.stencil = a;
            pass.stencil.clear[0] = 7;
         }
         NmbCommandBuffer *cb = mmd_command_buffer_new(q);
         const unsigned subs = f->nr_submits;
         NmbEncoder *e = mmd_render_encoder_new(cb, &pass);
         struct MALI_ZS_CRC_EXTENSION zs;
         struct MALI_FRAMEBUFFER_PARAMETERS fb;
         const bool ok = e && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) &&
                         mmd_command_buffer_wait(cb, 1000) == 0 && n8_zs_of(f, subs, &zs, &fb);
         CHECK(ok, "format %u, %s: %s", (unsigned)kinds[k].format, load ? "loaded" : "stored", mmd_last_error());
         if (ok && !load) {
            z_at = kinds[k].z ? zs.zs.base : 0;
            s_at = kinds[k].s ? zs.s.base : 0;
            CHECK(fb.z_write_enable == kinds[k].z && fb.s_write_enable == kinds[k].s && !fb.frame_shader_dcds,
                  "what it has is written, nothing loaded");
            CHECK((!kinds[k].z || (fb.z_clear == 0.25f && zs.zs.clean_tile_write_enable &&
                                   n8_cpu(f, z_at, S * S * samples * (kinds[k].format == 250 ? 2 : 4)))) &&
                     (!kinds[k].s || (fb.s_clear == 7 && zs.s.clean_tile_write_enable && n8_cpu(f, s_at, S * S * samples))),
                  "cleared, in every tile, into memory of its own");
            CHECK(!kinds[k].z || !kinds[k].s || z_at + S * S * 4 * samples <= s_at || s_at + S * S * samples <= z_at,
                  "the planes do not overlap");
         } else if (ok) {
            CHECK(!fb.z_write_enable && !fb.s_write_enable && fb.frame_shader_dcds &&
                     fb.pre_frame_1 == MALI_PRE_POST_FRAME_SHADER_MODE_EARLY_ZS_ALWAYS && !fb.pre_frame_0,
                  "a depth and stencil frame shader, no colour one");
            const void *dcds = n8_cpu(f, fb.frame_shader_dcds, 3 * pan_size(DRAW));
            if (dcds) {
               pan_cast_and_unpack((const char *)dcds + pan_size(DRAW), DRAW, d);
               const unsigned n = kinds[k].z + kinds[k].s;
               const struct mali_texture_packed *tex = n8_cpu(f, d.textures, n * pan_size(TEXTURE));
               const struct mali_renderer_state_packed *rsd = n8_cpu(f, d.state, pan_size(RENDERER_STATE));
               CHECK(tex && rsd, "its textures and state");
               if (tex && rsd) {
                  pan_unpack(rsd, RENDERER_STATE, r);
                  CHECK(r.multisample_misc.depth_write_mask == kinds[k].z && r.stencil_mask_misc.stencil_enable == kinds[k].s,
                        "it writes depth and stencil");
                  CHECK((!kinds[k].z || n8_surface(f, &tex[0]) == z_at) && (!kinds[k].s || n8_surface(f, &tex[n - 1]) == s_at),
                        "out of the memory the first pass wrote");
               }
            }
         }
         char *text = NULL;
         CHECK(f->nr_submits > subs && mm_test_decode(f, f->submits[subs % MM_FAKE_MAX_SUBMITS].frag_jc, &text),
               "pandecode:\n%s", text ? text : "");
         free(text);
         mmd_command_buffer_release(cb);
      }
      mmd_texture_release(t);
   }

   /* the shadow map: compared, sampled, its stencil through a view; copied with both planes */
   struct NmbTextureDescriptor td = {.type = 2, .format = 260, .width = S, .height = S, .levels = 1, .samples = 1, .usage = 5};
   NmbTexture *map = mmd_texture_new(dev, &td), *copy = mmd_texture_new(dev, &td);
   NmbTexture *view = map ? mmd_texture_new_view(map, 261 /* X32_Stencil8 */, 2, (uint64_t[]){0, 1}, (uint64_t[]){0, 1}, true) : NULL;
   CHECK(map && copy && view, "a view of the stencil: %s", mmd_last_error());
   NmbLibrary *vl = mmd_library_new(dev, mm_vtex_vs_bc, mm_vtex_vs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_shadow_fs_bc, mm_shadow_fs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_vtex_vs") : NULL, *fs = fl ? mmd_function_new(fl, "mm_shadow_fs") : NULL;
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
   NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   CHECK(rp, "mm_shadow_fs's pipeline: %s", mmd_last_error());
   struct NmbTextureDescriptor ttd = {.type = 2, .format = 80, .width = S, .height = S, .levels = 1, .samples = 1};
   NmbTexture *target = mmd_texture_new(dev, &ttd);
   if (rp && view && copy) {
      struct NmbRenderPassDescriptor pass = {.width = S, .height = S};
      pass.colors[0] = (struct NmbPassAttachment){.texture = target, .load = 2, .store = 1};
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      NmbEncoder *e = mmd_render_encoder_new(cb, &pass);
      const unsigned subs = f->nr_submits;
      const bool ok = e && mmd_render_set_pipeline(e, rp) && mmd_encoder_set_texture(e, 2, map, 0) &&
                      mmd_encoder_set_texture(e, 2, view, 1) && mmd_render_draw(e, 4, 0, 4, 1, 0) && mmd_encoder_end(e) &&
                      mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0;
      struct n8_jobs j;
      const bool jobs = ok && n8_jobs(f, subs, &j);
      CHECK(jobs, "a draw that reads depth and stencil: %s", mmd_last_error());
      uint64_t planes[2] = {0};
      if (jobs) {
         pan_section_unpack(j.tiler, TILER_JOB, DRAW, dd);
         const struct mali_texture_packed *tex = n8_cpu(f, dd.textures, 2 * pan_size(TEXTURE));
         const struct mali_sampler_packed *smp = n8_cpu(f, dd.samplers, 2 * pan_size(SAMPLER));
         CHECK(tex && smp, "its textures and samplers");
         if (tex && smp) {
            planes[0] = n8_surface(f, &tex[0]);
            planes[1] = n8_surface(f, &tex[1]);
            pan_unpack(&smp[0], SAMPLER, s0);
            pan_unpack(&smp[1], SAMPLER, s1);
            /* Mali compares the texel with the reference, Metal the reference with the texel: less is greater */
            CHECK(s0.compare_function == MALI_FUNC_GREATER || s1.compare_function == MALI_FUNC_GREATER,
                  "the comparison, turned round (%u, %u)", s0.compare_function, s1.compare_function);
         }
      }
      mmd_command_buffer_release(cb);
      uint8_t *z = (uint8_t *)n8_cpu(f, planes[0], S * S * 4), *s = (uint8_t *)n8_cpu(f, planes[1], S * S);
      CHECK(z && s && planes[0] != planes[1], "two planes");
      if (z && s) {
         memset(z, 0x3e, S * S * 4);
         memset(s, 9, S * S);
         cb = mmd_command_buffer_new(q);
         e = mmd_blit_encoder_new(cb);
         const uint64_t o[3] = {0, 0, 0}, size[3] = {S, S, 1}, corner[6] = {S - 1, S - 1, 0, 1, 1, 1};
         CHECK(e && mmd_blit_copy_texture(e, map, 0, 0, o, size, copy, 0, 0, o) && mmd_encoder_end(e) &&
                  mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0,
               "a copy: %s", mmd_last_error());
         mmd_command_buffer_release(cb);
         NmbTexture *cz = mmd_texture_new_view(copy, 252, 2, (uint64_t[]){0, 1}, (uint64_t[]){0, 1}, true);
         uint8_t px[4] = {0};
         CHECK(cz && mmd_texture_get_bytes(cz, px, 4, 0, 4, corner, 0, 0) && px[3] == 0x3e, "the depth copied: %s",
               mmd_last_error());
         mmd_texture_release(cz);
         CHECK(!mmd_texture_get_bytes(copy, px, 4, 0, 4, corner, 0, 0), "twin: the bytes of both at once: refused");
      }
   }
   /* what has no memory is not loaded, stored or read */
   td.options = 3 << 4;
   NmbTexture *tile = mmd_texture_new(dev, &td);
   struct NmbRenderPassDescriptor pass = {.width = S, .height = S};
   pass.depth = (struct NmbPassAttachment){.texture = tile, .load = 1};
   NmbCommandBuffer *cb = mmd_command_buffer_new(q);
   CHECK(tile && !mmd_render_encoder_new(cb, &pass) && strstr(mmd_last_error(), "memoryless"),
         "twin: a memoryless depth loaded: %s", mmd_last_error());
   pass.depth.load = 2;
   pass.depth.store = 2;
   pass.depth.texture = map;
   CHECK(!mmd_render_encoder_new(cb, &pass) && strstr(mmd_last_error(), "not resolved"), "twin: a depth resolve: %s",
         mmd_last_error());
   mmd_command_buffer_release(cb);
   free(rpd);
   mmd_render_pipeline_release(rp);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(vl);
   mmd_library_release(fl);
   mmd_texture_release(target);
   mmd_texture_release(tile);
   mmd_texture_release(view);
   mmd_texture_release(copy);
   mmd_texture_release(map);
   mmd_queue_release(q);
   mmd_device_release(dev);
}

/* Arrays, cubes and cube arrays (Maps' VectorKit aborts without its 8x8 RGBA8 cube: "VectorKit received null texture
 * from Metal"): every slice of every level its own memory, by the CPU, a blit, a view, a render pass and the
 * descriptor the GPU samples through. */
static void
test_texture_layers(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   NmbQueue *q = mmd_queue_new(dev);
   enum { S = 8, LEVELS = 4 };
   static const struct {
      unsigned type, length, slices;
   } kinds[] = {{3, 5, 5}, {5, 1, 6}, {6, 2, 12}};
   NmbTexture *cube = NULL;
   for (unsigned k = 0; k < 3; k++) {
      struct NmbTextureDescriptor td = {.type = kinds[k].type, .format = 70 /* RGBA8Unorm */, .width = S, .height = S,
                                        .depth = 1, .levels = LEVELS, .samples = 1, .array_length = kinds[k].length,
                                        .usage = 5};
      NmbTexture *t = mmd_texture_new(dev, &td);
      struct NmbTextureDescriptor got = {0};
      if (t)
         mmd_texture_describe(t, &got);
      CHECK(t && got.type == td.type && got.array_length == td.array_length, "type %u: %s", kinds[k].type,
            mmd_last_error());
      if (!t)
         continue;
      /* slice s of level l holds 16 s + l + 1 all over */
      uint8_t px[S * S * 4];
      bool ok = true;
      for (unsigned s = 0; s < kinds[k].slices; s++)
         for (unsigned l = 0; l < LEVELS; l++) {
            const uint64_t all[6] = {0, 0, 0, S >> l, S >> l, 1};
            memset(px, 16 * s + l + 1, sizeof(px));
            ok = ok && mmd_texture_replace(t, all, l, s, px, (S >> l) * 4, 0, sizeof(px));
         }
      for (unsigned s = 0; s < kinds[k].slices; s++)
         for (unsigned l = 0; l < LEVELS; l++) {
            const uint64_t all[6] = {0, 0, 0, S >> l, S >> l, 1};
            memset(px, 0, sizeof(px));
            ok = ok && mmd_texture_get_bytes(t, px, (S >> l) * 4, 0, sizeof(px), all, l, s) &&
                 px[0] == 16 * s + l + 1 && px[(S >> l) * (S >> l) * 4 - 1] == 16 * s + l + 1;
         }
      CHECK(ok, "type %u: each slice of each level keeps its own bytes: %s", kinds[k].type, mmd_last_error());
      const uint64_t all[6] = {0, 0, 0, S, S, 1};
      CHECK(!mmd_texture_replace(t, all, 0, kinds[k].slices, px, S * 4, 0, sizeof(px)),
            "twin: type %u, a slice past the last: refused", kinds[k].type);

      /* slice 4 as a 2D view, from level 1 */
      const uint64_t lv[2] = {1, 2}, sl[2] = {4, 1}, l1[6] = {0, 0, 0, S / 2, S / 2, 1};
      NmbTexture *v = mmd_texture_new_view(t, 70, 2, lv, sl, false);
      CHECK(v && mmd_texture_get_bytes(v, px, S * 2, 0, sizeof(px), l1, 0, 0) && px[0] == 16 * 4 + 2,
            "type %u: a 2D view of slice 4, level 1 (0x%02x): %s", kinds[k].type, px[0], mmd_last_error());
      mmd_texture_release(v);
      const uint64_t far[2] = {4, kinds[k].slices};
      CHECK(!mmd_texture_new_view(t, 70, 3, lv, far, false) && strstr(mmd_last_error(), "slices"),
            "twin: type %u, a view past the last slice: refused", kinds[k].type);

      /* a pass into slice 4 (a cube's +Z), level 1: the GPU's target is that slice's memory */
      struct NmbRenderPassDescriptor pass = {0};
      pass.colors[0] = (struct NmbPassAttachment){.texture = t, .level = 1, .slice = 4, .load = 1, .store = 1};
      pass.width = pass.height = S / 2;
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      const unsigned subs = f->nr_submits;
      NmbEncoder *e = mmd_render_encoder_new(cb, &pass);
      struct MALI_RGB_RENDER_TARGET rt = {0};
      ok = e && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0 &&
           n8_target_of(f, subs, &rt);
      const uint8_t *mem = ok ? n8_cpu(f, rt.writeback_buffer.base, 4) : NULL;
      CHECK(mem && mem[0] == 16 * 4 + 2, "type %u: a pass into slice 4, level 1 (0x%02x): %s", kinds[k].type,
            mem ? mem[0] : 0, mmd_last_error());
      mmd_command_buffer_release(cb);
      pass.colors[0].slice = kinds[k].slices;
      cb = mmd_command_buffer_new(q);
      CHECK(!mmd_render_encoder_new(cb, &pass), "twin: type %u, a pass past the last slice: refused", kinds[k].type);
      mmd_command_buffer_release(cb);

      /* a blit into slice 2 from slice 1, then every slice's mipmaps from its own level 0 */
      cb = mmd_command_buffer_new(q);
      e = mmd_blit_encoder_new(cb);
      const uint64_t o[3] = {0, 0, 0}, size[3] = {S, S, 1};
      ok = e && mmd_blit_copy_texture(e, t, 1, 0, o, size, t, 2, 0, o) && mmd_blit_generate_mipmaps(e, t) &&
           mmd_encoder_end(e) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0;
      for (unsigned s = 0; ok && s < kinds[k].slices; s++) {
         const uint64_t last[6] = {0, 0, 0, 1, 1, 1};
         const unsigned want = 16 * (s == 2 ? 1 : s) + 1;
         ok = mmd_texture_get_bytes(t, px, 4, 0, sizeof(px), last, LEVELS - 1, s) && px[0] == want;
      }
      CHECK(ok, "type %u: slice 1 copied to 2, and the mipmaps of each slice: %s", kinds[k].type, mmd_last_error());
      mmd_command_buffer_release(cb);
      if (kinds[k].type == 5)
         cube = t;
      else
         mmd_texture_release(t);
   }
   struct NmbTextureDescriptor bad = {.type = 5, .format = 70, .width = 8, .height = 4, .levels = 1, .samples = 1};
   CHECK(!mmd_texture_new(dev, &bad), "twin: a cube of 8x4 faces: refused");
   bad = (struct NmbTextureDescriptor){.type = 3, .format = 70, .width = 8, .height = 8, .levels = 1, .samples = 1,
                                       .array_length = 2049};
   CHECK(!mmd_texture_new(dev, &bad), "twin: 2049 layers: refused");

   /* a z slice of a 3D texture as a target */
   struct NmbTextureDescriptor td3 = {.type = 7, .format = 70, .width = 4, .height = 4, .depth = 3, .levels = 1,
                                      .samples = 1, .usage = 5};
   NmbTexture *t3 = mmd_texture_new(dev, &td3);
   uint8_t z3[3 * 64];
   for (unsigned i = 0; i < sizeof(z3); i++)
      z3[i] = 0x30 + i / 64;
   const uint64_t whole[6] = {0, 0, 0, 4, 4, 3};
   struct NmbRenderPassDescriptor p3 = {.width = 4, .height = 4};
   p3.colors[0] = (struct NmbPassAttachment){.texture = t3, .depth_plane = 2, .load = 1, .store = 1};
   NmbCommandBuffer *c3 = mmd_command_buffer_new(q);
   const unsigned subs3 = f->nr_submits;
   bool ok3 = t3 && mmd_texture_replace(t3, whole, 0, 0, z3, 16, 64, sizeof(z3));
   NmbEncoder *e3 = ok3 ? mmd_render_encoder_new(c3, &p3) : NULL;
   struct MALI_RGB_RENDER_TARGET rt3 = {0};
   ok3 = e3 && mmd_encoder_end(e3) && mmd_command_buffer_commit(c3) && mmd_command_buffer_wait(c3, 1000) == 0 &&
         n8_target_of(f, subs3, &rt3);
   const uint8_t *m3 = ok3 ? n8_cpu(f, rt3.writeback_buffer.base, 4) : NULL;
   CHECK(m3 && m3[0] == 0x32, "a pass into z slice 2 of a 3D texture (0x%02x): %s", m3 ? m3[0] : 0, mmd_last_error());
   mmd_command_buffer_release(c3);
   mmd_texture_release(t3);

   /* a draw sampling texturecube 1, bound and not */
   NmbLibrary *vl = mmd_library_new(dev, mm_tint_vs_bc, mm_tint_vs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_cube_fs_bc, mm_cube_fs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_tint_vs") : NULL;
   NmbFunction *fs = fl ? mmd_function_new(fl, "mm_cube_fs") : NULL;
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
   rpd->vertex_inputs = 1;
   rpd->attributes[0] = (struct NmbVertexAttribute){29, 0, 0};
   rpd->attributes[1] = (struct NmbVertexAttribute){29, 8, 0};
   rpd->layouts[0] = (struct NmbVertexLayout){16, 1, 1};
   NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   CHECK(rp, "mm_cube_fs's pipeline: %s", mmd_last_error());
   struct NmbTextureDescriptor ttd = {.type = 2, .format = 80, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *target = mmd_texture_new(dev, &ttd);
   struct NmbSamplerDescriptor sd = {.min_filter = 1, .mag_filter = 1, .normalized = 1, .lod_max = 1000};
   NmbSampler *smp = mmd_sampler_new(dev, &sd);
   const float pos[16] = {-1, -1, 0, 0, 1, -1, 1, 0, -1, 1, 0, 1, 1, 1, 1, 1}, offset[2] = {0, 0};
   NmbBuffer *vbo = mmd_buffer_new(dev, sizeof(pos), 0, pos);
   struct NmbRenderPassDescriptor pass = {.width = 64, .height = 64};
   pass.colors[0] = (struct NmbPassAttachment){.texture = target, .load = 2, .store = 1};
   for (unsigned run = 0; run < 2 && rp && cube; run++) {
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      NmbEncoder *e = mmd_render_encoder_new(cb, &pass);
      const unsigned subs = f->nr_submits;
      bool ok = e && mmd_render_set_pipeline(e, rp) && mmd_encoder_set_buffer(e, 1, vbo, 0, 0) &&
                mmd_encoder_set_bytes(e, 1, offset, sizeof(offset), 1) && mmd_encoder_set_sampler(e, 2, smp, 0) &&
                (run || mmd_encoder_set_texture(e, 2, cube, 1)) && mmd_render_draw(e, 4, 0, 4, 1, 0) &&
                mmd_encoder_end(e) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0;
      struct n8_jobs j;
      const struct mali_texture_packed *tex = NULL;
      if (ok && n8_jobs(f, subs, &j)) {
         pan_section_unpack(j.tiler, TILER_JOB, DRAW, dd);
         tex = dd.textures ? n8_cpu(f, dd.textures, 2 * pan_size(TEXTURE)) : NULL;
      }
      CHECK(tex, "a draw sampling texturecube 1, %s: %s", run ? "unbound" : "bound", mmd_last_error());
      if (tex) {
         pan_unpack(&tex[1], TEXTURE, t1);
         CHECK(t1.dimension == MALI_TEXTURE_DIMENSION_CUBE && t1.width == (run ? 1 : S) && t1.array_size == 1,
               "slot 1 is a cube (dimension %u, %u wide, %u cubes)", t1.dimension, t1.width, t1.array_size);
         /* the faces in Metal's order, each with its levels: face 3's level 0 holds 16 * 3 + 1 */
         const struct mali_surface_with_stride_packed *sws =
            run ? NULL : n8_cpu(f, t1.surfaces, 6 * LEVELS * pan_size(SURFACE_WITH_STRIDE));
         bool faces = sws;
         for (unsigned i = 0; faces && i < 6 * LEVELS; i++) {
            pan_unpack(&sws[i], SURFACE_WITH_STRIDE, sf);
            const uint8_t *m = n8_cpu(f, sf.pointer, 4);
            faces = m && m[0] == 16 * (i / LEVELS == 2 ? 1 : i / LEVELS) + 1; /* generate_mipmaps: level 0's value */
         }
         CHECK(run || faces, "the GPU's six faces of four levels are the bytes put there");
      }
      char *text = NULL;
      CHECK(mm_test_decode(f, f->submits[subs % MM_FAKE_MAX_SUBMITS].vtc_jc, &text), "pandecode:\n%s", text ? text : "");
      free(text);
      mmd_command_buffer_release(cb);
   }
   /* a vertex function that samples: texture 1 and sampler 0 are its own, not the fragment function's, whose texture 1
    * is the cube */
   NmbLibrary *tl = mmd_library_new(dev, mm_vtex_vs_bc, mm_vtex_vs_bc_size, true);
   NmbFunction *tvs = tl ? mmd_function_new(tl, "mm_vtex_vs") : NULL;
   rpd->vertex = tvs;
   rpd->vertex_inputs = 0;
   NmbRenderPipeline *trp = tvs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   CHECK(trp, "a vertex function that samples: %s", mmd_last_error());
   struct NmbTextureDescriptor vtd = {.type = 2, .format = 80, .width = 20, .height = 12, .levels = 1, .samples = 1,
                                      .usage = 1};
   NmbTexture *vt = mmd_texture_new(dev, &vtd);
   for (unsigned run = 0; run < 2 && trp && vt; run++) { /* 1: unbound, the null texture; the encoder kept nothing */
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      NmbEncoder *e = mmd_render_encoder_new(cb, &pass);
      const unsigned subs = f->nr_submits;
      const bool ok = e && mmd_render_set_pipeline(e, trp) && mmd_encoder_set_texture(e, 2, cube, 1) &&
                      mmd_encoder_set_sampler(e, 2, smp, 0) && mmd_encoder_set_sampler(e, 1, smp, 0) &&
                      (run || mmd_encoder_set_texture(e, 1, vt, 1)) && mmd_render_draw(e, 4, 0, 4, 1, 0) &&
                      mmd_encoder_end(e) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0;
      struct n8_jobs j;
      const bool jobs = ok && n8_jobs(f, subs, &j);
      CHECK(jobs, "a draw whose vertex function samples: %s", mmd_last_error());
      if (jobs) {
         pan_section_unpack(j.vertex, COMPUTE_JOB, DRAW, vd);
         pan_section_unpack(j.tiler, TILER_JOB, DRAW, dd);
         const struct mali_texture_packed *a = n8_cpu(f, vd.textures, 2 * pan_size(TEXTURE));
         const struct mali_texture_packed *b = n8_cpu(f, dd.textures, 2 * pan_size(TEXTURE));
         const struct mali_sampler_packed *s = n8_cpu(f, vd.samplers, 2 * pan_size(SAMPLER));
         CHECK(a && b && s && vd.textures != dd.textures, "each stage has its tables");
         if (a && b && s) {
            pan_unpack(&a[1], TEXTURE, v1);
            pan_unpack(&b[1], TEXTURE, f1);
            pan_unpack(&s[0], SAMPLER, s0);
            pan_unpack(&s[1], SAMPLER, s1);
            CHECK(v1.dimension == MALI_TEXTURE_DIMENSION_2D && v1.width == (run ? 1 : 20) &&
                     f1.dimension == MALI_TEXTURE_DIMENSION_CUBE,
                  "texture 1: the vertex function's is 2D, %u wide, the fragment function's a cube", v1.width);
            CHECK(!s0.magnify_nearest && s1.magnify_nearest, "the bound sampler is linear, the function's own nearest");
         }
         /* the size it asks for: texture 1's words of the driver's table */
         const struct mali_uniform_buffer_packed *ub = n8_cpu(f, vd.uniform_buffers, pan_size(UNIFORM_BUFFER));
         bool size = false;
         if (ub) {
            pan_unpack(&ub[0], UNIFORM_BUFFER, u);
            const uint32_t *w = u.entries == MM_KT_BYTES / 16 ? n8_cpu(f, u.pointer, MM_KT_BYTES) : NULL;
            size = w && w[(MM_KT_TEXTURES + 16) / 4] == (run ? 1 : 20);
         }
         CHECK(size, "the vertex function's table holds its texture's width");
      }
      char *text = NULL;
      CHECK(mm_test_decode(f, f->submits[subs % MM_FAKE_MAX_SUBMITS].vtc_jc, &text), "pandecode:\n%s", text ? text : "");
      free(text);
      mmd_command_buffer_release(cb);
   }
   {
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      NmbEncoder *e = mmd_render_encoder_new(cb, &pass);
      CHECK(e && !mmd_encoder_set_texture(e, 0, vt, 0) &&
               strstr(mmd_last_error(), "texture 0 of a kernel function in a render encoder"),
            "twin: a kernel's texture in a render encoder: %s", mmd_last_error());
      CHECK(e && !mmd_encoder_set_texture(e, 1, vt, 16) && strstr(mmd_last_error(), "vertex texture 16 (0..15)"),
            "twin: a vertex texture past the last: %s", mmd_last_error());
      mmd_command_buffer_release(cb);
   }
   mmd_render_pipeline_release(trp);
   mmd_function_release(tvs);
   mmd_library_release(tl);
   mmd_texture_release(vt);

   free(rpd);
   mmd_render_pipeline_release(rp);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(vl);
   mmd_library_release(fl);
   mmd_sampler_release(smp);
   mmd_buffer_release(vbo);
   mmd_texture_release(target);
   mmd_texture_release(cube);
   mmd_queue_release(q);
   mmd_device_release(dev);
}

/* the render target a clear pass into TARGET packs */
static bool
n8_target(NmbDevice *dev, NmbQueue *q, NmbTexture *target, struct MALI_RGB_RENDER_TARGET *rt)
{
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   NmbCommandBuffer *cb = mmd_command_buffer_new(q);
   const unsigned subs = f->nr_submits;
   const bool ok = clear_pass(cb, target) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0 &&
                   n8_target_of(f, subs, rt);
   mmd_command_buffer_release(cb);
   return ok;
}

static void
test_held_xr(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   NmbQueue *q = mmd_queue_new(dev);
   NmbLibrary *vl = mmd_library_new(dev, mm_vid_vs_bc, mm_vid_vs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_np_fs_bc, mm_np_fs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_vid_vs") : NULL;
   NmbFunction *fs = fl ? mmd_function_new(fl, "mm_np_fs") : NULL;
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 115, .write_mask = 0xf};
   NmbRenderPipeline *f16 = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   CHECK(f16, "a pipeline into RGBA16Float: %s", mmd_last_error());
   struct NmbTextureDescriptor ftd = {.type = 2, .format = 115, .width = 64, .height = 64, .depth = 1, .levels = 1,
                                      .samples = 1};
   NmbTexture *ft = mmd_texture_new(dev, &ftd);
   struct MALI_RGB_RENDER_TARGET want = {0}, got = {0};
   CHECK(ft && n8_target(dev, q, ft, &want), "a pass into an RGBA16Float texture: %s", mmd_last_error());

   /* every held format: the pipeline, the texture and a draw into it are RGBA16Float's */
   static const uint64_t held[] = {550, 551, 552, 553, 554, 555};
   for (unsigned i = 0; i < sizeof(held) / sizeof(held[0]); i++) {
      rpd->colors[0].format = held[i];
      NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
      CHECK(rp, "a pipeline whose colour 0 is %llu builds (N8.2: 550 refused, unknown MTLPixelFormat): %s",
            (unsigned long long)held[i], mmd_last_error());
      struct NmbTextureDescriptor td = ftd;
      td.format = held[i];
      td.levels = 2;
      td.usage = 5; /* ShaderRead | RenderTarget */
      NmbTexture *t = mmd_texture_new(dev, &td);
      struct NmbTextureDescriptor d = {0};
      if (t)
         mmd_texture_describe(t, &d);
      CHECK(t && d.format == held[i], "a texture of %llu is made and keeps its format (%llu): %s",
            (unsigned long long)held[i], (unsigned long long)d.format, mmd_last_error());
      memset(&got, 0xa5, sizeof(got));
      CHECK(t && n8_target(dev, q, t, &got) && got.internal_format == want.internal_format &&
               got.writeback_format == want.writeback_format && got.swizzle == want.swizzle,
            "a pass into %llu writes RGBA16Float (internal %u, writeback %u; RGBA16Float: %u, %u)",
            (unsigned long long)held[i], got.internal_format, got.writeback_format, want.internal_format,
            want.writeback_format);
      if (t && rp) {
         NmbCommandBuffer *cb = mmd_command_buffer_new(q);
         struct NmbRenderPassDescriptor pass = {0};
         pass.colors[0] = (struct NmbPassAttachment){.texture = t, .load = 2, .store = 1};
         pass.width = pass.height = 64;
         NmbEncoder *e = mmd_render_encoder_new(cb, &pass);
         CHECK(e && mmd_render_set_pipeline(e, rp) && mmd_render_draw(e, 3, 0, 3, 1, 0) && mmd_encoder_end(e) &&
                  mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0,
               "a draw through the %llu pipeline into the %llu texture: %s", (unsigned long long)held[i],
               (unsigned long long)held[i], mmd_last_error());
         mmd_command_buffer_release(cb);
         /* a held texture's mipmaps are RGBA16Float's */
         cb = mmd_command_buffer_new(q);
         e = mmd_blit_encoder_new(cb);
         CHECK(e && mmd_blit_generate_mipmaps(e, t) && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) &&
                  mmd_command_buffer_wait(cb, 1000) == 0,
               "mipmaps of a %llu texture: %s", (unsigned long long)held[i], mmd_last_error());
         mmd_command_buffer_release(cb);
      }
      mmd_texture_release(t);
      mmd_render_pipeline_release(rp);
   }

   /* the views: held on both sides is RGBA16Float memory either way, and DEXR's view of an RGBA16Float texture as
    * XR; a held texture as anything else, or a texture that is not RGBA16Float as XR, refused */
   struct NmbTextureDescriptor xtd = ftd;
   xtd.format = 550;
   NmbTexture *xt = mmd_texture_new(dev, &xtd);
   struct NmbTextureDescriptor btd = ftd;
   btd.format = 105; /* RG32Float: 8 bytes, not RGBA16Float */
   NmbTexture *bt = mmd_texture_new(dev, &btd);
   const uint64_t lv[2] = {0, 1}, sl[2] = {0, 1};
   const struct {
      NmbTexture *of;
      uint64_t as;
      bool ok;
      const char *what;
   } views[] = {
      {xt, 115, true, "550 as RGBA16Float"},  {xt, 554, true, "550 as BGR10_XR"},
      {ft, 552, true, "RGBA16Float as 552"},  {ft, 551, true, "RGBA16Float as 551"},
      {xt, 105, false, "twin: 550 as RG32Float"}, {xt, 113, false, "twin: 550 as RGBA16Uint"},
      {bt, 554, false, "twin: RG32Float as 554"},
   };
   for (unsigned i = 0; i < sizeof(views) / sizeof(views[0]); i++) {
      NmbTexture *v = views[i].of ? mmd_texture_new_view(views[i].of, views[i].as, 2, lv, sl, false) : NULL;
      struct NmbTextureDescriptor d = {0};
      if (v)
         mmd_texture_describe(v, &d);
      CHECK(views[i].of && !v == !views[i].ok && (!v || d.format == views[i].as), "a view of %s: %s (%s)",
            views[i].what, views[i].ok ? "made" : "refused", v ? "made" : mmd_last_error());
      if (v && views[i].as != 105 && views[i].as != 113) {
         memset(&got, 0xa5, sizeof(got));
         CHECK(n8_target(dev, q, v, &got) && got.internal_format == want.internal_format &&
                  got.writeback_format == want.writeback_format,
               "a pass into the view of %s writes RGBA16Float", views[i].what);
      }
      mmd_texture_release(v);
   }

   /* the CPU's access and buffer blits: refused by name (RGBA16Float's bytes are not Metal's XR bytes); a
    * texture-to-texture copy moves RGBA16Float to RGBA16Float */
   mm_set_refusal_hook(n8_on_refusal);
   uint8_t bytes[64 * 8] = {0};
   const uint64_t region[6] = {0, 0, 0, 8, 1, 1}, origin[3] = {0, 0, 0}, size[3] = {8, 1, 1};
   CHECK(xt && !mmd_texture_replace(xt, region, 0, 0, bytes, 64, 0, sizeof(bytes)) &&
            strstr(mmd_last_error(), "held as RGBA16Float") && !strcmp(n8_refused_call, "texture_replace"),
         "twin: replaceRegion of a 550 texture refused by name (%s: %s)", n8_refused_call, mmd_last_error());
   CHECK(xt && !mmd_texture_get_bytes(xt, bytes, 64, 0, sizeof(bytes), region, 0, 0) &&
            strstr(mmd_last_error(), "held as RGBA16Float") && !strcmp(n8_refused_call, "texture_get_bytes"),
         "twin: getBytes of a 550 texture refused by name (%s: %s)", n8_refused_call, mmd_last_error());
   CHECK(ft && mmd_texture_replace(ft, region, 0, 0, bytes, 64, 0, sizeof(bytes)),
         "replaceRegion of the RGBA16Float texture: %s", mmd_last_error());
   NmbBuffer *buf = mmd_buffer_new(dev, sizeof(bytes), 0, bytes);
   NmbCommandBuffer *cb = mmd_command_buffer_new(q);
   NmbEncoder *e = mmd_blit_encoder_new(cb);
   CHECK(e && !mmd_blit_buffer_to_texture(e, buf, 0, 64, 0, size, xt, 0, 0, origin) &&
            strstr(mmd_last_error(), "held as RGBA16Float"),
         "twin: a buffer into a 550 texture refused by name (%s)", mmd_last_error());
   CHECK(e && !mmd_blit_texture_to_buffer(e, xt, 0, 0, origin, size, buf, 0, 64, 0) &&
            strstr(mmd_last_error(), "held as RGBA16Float"),
         "twin: a 550 texture into a buffer refused by name (%s)", mmd_last_error());
   CHECK(e && mmd_blit_copy_texture(e, ft, 0, 0, origin, size, xt, 0, 0, origin) &&
            mmd_blit_copy_texture(e, xt, 0, 0, origin, size, ft, 0, 0, origin) && mmd_encoder_end(e) &&
            mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0,
         "texture copies between RGBA16Float and 550: %s", mmd_last_error());
   mmd_command_buffer_release(cb);

   /* a heap's texture of a held format: sized and made as RGBA16Float (backboardd's heaps, N8.2: one of 80) */
   NmbHeap *heap = mmd_heap_new(dev, 0, 1 << 20, 0);
   uint64_t sa[2] = {0}, fsa[2] = {0};
   NmbTexture *ht = heap && mmd_device_heap_texture_size_and_align(dev, &xtd, sa) &&
                          mmd_device_heap_texture_size_and_align(dev, &ftd, fsa) && sa[0] == fsa[0]
                       ? mmd_heap_new_texture(heap, &xtd, UINT64_MAX)
                       : NULL;
   CHECK(ht, "a heap's 550 texture, RGBA16Float's size (%llu, %llu): %s", (unsigned long long)sa[0],
         (unsigned long long)fsa[0], mmd_last_error());
   mmd_texture_release(ht);
   mmd_heap_release(heap);

   /* twins: a format nobody holds stays refused by name */
   rpd->colors[0].format = 549;
   NmbRenderPipeline *bad = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   CHECK(!bad && strstr(mmd_last_error(), "colour format 549"), "twin: colour format 549 refused (%s)",
         mmd_last_error());
   mmd_render_pipeline_release(bad);
   mm_set_refusal_hook(NULL);

   mmd_buffer_release(buf);
   mmd_texture_release(bt);
   mmd_texture_release(xt);
   mmd_texture_release(ft);
   mmd_render_pipeline_release(f16);
   free(rpd);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(vl);
   mmd_library_release(fl);
   mmd_queue_release(q);
   mmd_device_release(dev);
}

/* the private formats v6 has: textures, a cleared pass into each, and a blended draw through a pipeline of each float
 * one (mm_np_fs writes floats) */
static void
test_private_formats(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   NmbQueue *q = mmd_queue_new(dev);
   NmbLibrary *vl = mmd_library_new(dev, mm_vid_vs_bc, mm_vid_vs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_np_fs_bc, mm_np_fs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_vid_vs") : NULL;
   NmbFunction *fs = fl ? mmd_function_new(fl, "mm_np_fs") : NULL;
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   static const struct {
      uint64_t format;
      bool floats;
   } fmts[] = {{84, true},  {85, true},  {300, true},  {301, true},  {302, false}, {303, false}, {304, false},
               {313, false}, {314, false}, {315, true}, {323, false}, {324, false}, {325, true}};
   for (unsigned i = 0; i < sizeof(fmts) / sizeof(fmts[0]); i++) {
      const unsigned long long fm = (unsigned long long)fmts[i].format;
      struct NmbTextureDescriptor td = {.type = 2, .format = fmts[i].format, .width = 16, .height = 16, .depth = 1,
                                        .levels = 1, .samples = 1, .usage = 5};
      NmbTexture *t = mmd_texture_new(dev, &td);
      CHECK(t, "a texture of format %llu (before: unknown MTLPixelFormat): %s", fm, mmd_last_error());
      const bool renders = fmts[i].format != 302; /* RGBX8Snorm: v6 renders no snorm 8-bit target, as RGBA8Snorm */
      if (t && renders) {
         NmbCommandBuffer *cb = mmd_command_buffer_new(q);
         struct NmbRenderPassDescriptor pass = {0};
         pass.colors[0] = (struct NmbPassAttachment){.texture = t, .load = 2, .store = 1};
         pass.width = pass.height = 16;
         NmbRenderPipeline *rp = NULL;
         if (fmts[i].floats) {
            rpd->colors[0] = (struct NmbColorAttachment){.format = fmts[i].format, .write_mask = 0xf, .blending = 1,
                                                          .source_rgb = 4, .destination_rgb = 5, .source_alpha = 1,
                                                          .destination_alpha = 5};
            rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
            CHECK(rp, "a blending pipeline into %llu: %s", fm, mmd_last_error());
         }
         const unsigned subs = f->nr_submits;
         NmbEncoder *e = mmd_render_encoder_new(cb, &pass);
         CHECK(e && (!rp || (mmd_render_set_pipeline(e, rp) && mmd_render_draw(e, 3, 0, 3, 1, 0))) &&
                  mmd_encoder_end(e) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0,
               "a pass into %llu%s: %s", fm, rp ? " with a blended draw" : "", mmd_last_error());
         char *vtext = NULL, *ftext = NULL;
         if (f->nr_submits > subs)
            CHECK((!rp || mm_test_decode(f, f->submits[subs % MM_FAKE_MAX_SUBMITS].vtc_jc, &vtext)) &&
                     mm_test_decode(f, f->submits[subs % MM_FAKE_MAX_SUBMITS].frag_jc, &ftext),
                  "%llu: pandecode:\n%s%s", fm, vtext ? vtext : "", ftext ? ftext : "");
         free(vtext);
         free(ftext);
         mmd_command_buffer_release(cb);
         mmd_render_pipeline_release(rp);
      }
      mmd_texture_release(t);
   }
   /* twin: a private format v6 has none of (A1BGR5, metal2vulkan's candidates both missing on this GPU) stays refused */
   struct NmbTextureDescriptor td = {.type = 2, .format = 41, .width = 16, .height = 16, .depth = 1, .levels = 1,
                                     .samples = 1};
   NmbTexture *t = mmd_texture_new(dev, &td);
   CHECK(!t && strstr(mmd_last_error(), "not supported"), "twin: A1BGR5Unorm refused by name (%s)", mmd_last_error());
   mmd_texture_release(t);
   free(rpd);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(vl);
   mmd_library_release(fl);
   mmd_queue_release(q);
   mmd_device_release(dev);
}

static void
test_pipeline_formats(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   NmbLibrary *vl = mmd_library_new(dev, mm_vid_vs_bc, mm_vid_vs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_np_fs_bc, mm_np_fs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_vid_vs") : NULL;
   NmbFunction *fs = fl ? mmd_function_new(fl, "mm_np_fs") : NULL;
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   /* every colour format the bridge makes a float pipeline for, by Metal's numbers: the uncompressed float/unorm
    * targets, the private ARGB8/RGBX ones, the held XR ones, the two-plane YCbCr ones and bfloat */
   static const uint16_t accepted[] = {
      1,   10,  11,  12,  20,  22,  25,  26,  30,  31,  32,  40,  42,  43,  55,  60,  62,  65,  66,  70,  71,  72,
      80,  81,  84,  85,  90,  92,  94,  105, 110, 112, 115, 116, 125, 300, 301, 302, 315, 325, 500, 502, 503, 505,
      506, 507, 508, 509, 510, 520, 522, 523, 525, 526, 527, 528, 529, 530, 542, 545, 546, 547,
      548, 550, 551, 552, 553, 554, 555, 564, 565, 566, 567, 568, 569, 570, 571, 572, 573, 574, 575, 576, 577, 578,
      579, 580, 581, 582, 583, 584, 585, 591, 592, 593, 594, 595, 596, 597, 598, 599, 600, 601, 602, 608, 609, 610,
      611, 612, 613, 615, 616, 617, 618, 619, 620};
   unsigned made = 0;
   for (unsigned i = 0; i < sizeof(accepted) / sizeof(accepted[0]); i++) {
      rpd->colors[0] = (struct NmbColorAttachment){.format = accepted[i], .write_mask = 0xf, .blending = 1,
                                                    .source_rgb = 4, .destination_rgb = 5, .source_alpha = 1,
                                                    .destination_alpha = 5};
      NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
      CHECK(rp, "a pipeline whose colour 0 is %u (the bridge makes one): %s", accepted[i], mmd_last_error());
      made += rp != NULL;
      mmd_render_pipeline_release(rp);
   }
   CHECK(made == sizeof(accepted) / sizeof(accepted[0]), "%u of %zu pipelines made", made,
         sizeof(accepted) / sizeof(accepted[0]));
   /* twins: formats the bridge makes no colour target of (or this GPU has none of) stay refused by name */
   static const uint16_t refused[] = {41 /* A1BGR5 */, 93 /* RGB9E5 */, 160 /* PVRTC */, 180 /* ETC2 */,
                                      252 /* Depth32Float */, 501 /* one-plane 4:2:2 */, 556 /* RGBA16Float_XR */,
                                      540, 541, 543, 544 /* YCbCr codes, subsampled */,
                                      603 /* R12Unorm_X4 */, 624 /* RGB10A8_2P */, 699 /* nothing */};
   for (unsigned i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
      rpd->colors[0] = (struct NmbColorAttachment){.format = refused[i], .write_mask = 0xf};
      NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
      CHECK(!rp && strstr(mmd_last_error(), "not supported: colour format"), "twin: colour format %u refused (%s)",
            refused[i], mmd_last_error());
      mmd_render_pipeline_release(rp);
   }
   /* no pass renders into a YCbCr target: a YCbCr texture is refused by name where it is made (bind its planes) */
   struct NmbTextureDescriptor yd = {.type = 2, .format = 500, .width = 64, .height = 64, .depth = 1, .levels = 1,
                                     .samples = 1, .usage = 5};
   NmbTexture *yt = mmd_texture_new(dev, &yd);
   CHECK(!yt && strstr(mmd_last_error(), "not supported"), "twin: a YCbCr texture refused by name (%s)",
         mmd_last_error());
   mmd_texture_release(yt);
   free(rpd);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(vl);
   mmd_library_release(fl);
   mmd_device_release(dev);
}

/* [[clip_distance]]: six distances leave the vertex function as two varyings, and the fragment function (the driver's own
 * when the pipeline has none) drops the pixels where one is negative. */
static void
test_clip_distances(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   NmbQueue *q = mmd_queue_new(dev);
   NmbLibrary *vl = mmd_library_new(dev, mm_clip_vs_bc, mm_clip_vs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_pos_fs_bc, mm_pos_fs_bc_size, true);
   NmbLibrary *pl = mmd_library_new(dev, mm_vid_vs_bc, mm_vid_vs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_clip_vs") : NULL, *fs = fl ? mmd_function_new(fl, "mm_pos_fs") : NULL;
   NmbFunction *plain = pl ? mmd_function_new(pl, "mm_vid_vs") : NULL;
   CHECK(vs && fs && plain, "the functions: %s", mmd_last_error());
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *target = mmd_texture_new(dev, &td);
   for (unsigned i = 0; i < 3 && vs && fs && plain && target; i++) { /* 2: a twin without clip distances */
      struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
      rpd->vertex = i == 2 ? plain : vs;
      rpd->fragment = i == 1 ? NULL : fs;
      rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
      NmbRenderPipeline *rp = mmd_render_pipeline_new(dev, rpd);
      CHECK(rp, "pipeline %u: %s", i, mmd_last_error());
      unsigned subs = 0;
      NmbCommandBuffer *cb = NULL;
      struct n8_jobs j;
      const bool jobs = rp && n8_draw(dev, q, target, rp, false, NULL, NULL, 1, 0, &subs, &cb) && n8_jobs(f, subs, &j);
      CHECK(jobs, "draw %u: %s", i, mmd_last_error());
      if (jobs) {
         pan_section_unpack(j.vertex, COMPUTE_JOB, DRAW, vd);
         pan_section_unpack(j.tiler, TILER_JOB, DRAW, dd);
         const struct mali_renderer_state_packed *rsd = n8_cpu(f, dd.state, pan_size(RENDERER_STATE));
         CHECK(rsd, "its renderer state");
         if (rsd) {
            pan_unpack(rsd, RENDERER_STATE, r);
            CHECK(r.properties.shader_modifies_coverage == (i < 2) && r.shader.varying_count == (i < 2 ? 2 : 0),
                  "%u: drops pixels %d, reads %u varyings", i, r.properties.shader_modifies_coverage,
                  r.shader.varying_count);
         }
         if (i < 2) { /* each distance vector read where the vertex function writes it */
            const struct mali_attribute_packed *w = n8_cpu(f, vd.varyings, 3 * pan_size(ATTRIBUTE));
            const struct mali_attribute_packed *rd = n8_cpu(f, dd.varyings, 2 * pan_size(ATTRIBUTE));
            unsigned same = 0;
            for (unsigned a = 0; w && rd && a < 2; a++) {
               pan_unpack(&rd[a], ATTRIBUTE, ra);
               for (unsigned b = 0; b < 3; b++) {
                  pan_unpack(&w[b], ATTRIBUTE, wa);
                  same += ra.offset == wa.offset && ra.buffer_index == wa.buffer_index && ra.format == wa.format;
               }
            }
            CHECK(same == 2, "%u: the two vectors are linked (%u)", i, same);
         }
      }
      mmd_command_buffer_release(cb);
      mmd_render_pipeline_release(rp);
      free(rpd);
   }
   /* tile memory behind a false function constant is not there; behind a true one it is refused by name */
   NmbLibrary *tl = mmd_library_new(dev, mm_tile_fs_bc, mm_tile_fs_bc_size, true);
   for (unsigned on = 0; on < 2; on++) {
      const uint8_t value = (uint8_t)on;
      const struct NmbConstant k = {.type = 53 /* bool */, .index = 0, .bytes = &value, .length = 1};
      NmbFunction *tile = tl ? mmd_function_new_specialized(tl, "mm_tile_fs", &k, 1) : NULL;
      struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
      rpd->vertex = plain;
      rpd->fragment = tile;
      rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
      NmbRenderPipeline *rp = plain && tile ? mmd_render_pipeline_new(dev, rpd) : NULL;
      CHECK(on ? !rp && strstr(mmd_last_error(), "imageblock_data") : rp != NULL, "tile memory %u: %s", on,
            mmd_last_error());
      mmd_render_pipeline_release(rp);
      mmd_function_release(tile);
      free(rpd);
   }
   mmd_library_release(tl);
   mmd_texture_release(target);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_function_release(plain);
   mmd_library_release(vl);
   mmd_library_release(fl);
   mmd_library_release(pl);
   mmd_queue_release(q);
   mmd_device_release(dev);
}

/* Indirect draws and dispatches: their arguments are read once the passes before are done, whatever was in the buffer when
 * they were encoded; they give the jobs the same draw gives with its arguments known. */
static void
test_indirect(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   NmbQueue *q = mmd_queue_new(dev);
   NmbLibrary *vl = mmd_library_new(dev, mm_vid_vs_bc, mm_vid_vs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_pos_fs_bc, mm_pos_fs_bc_size, true);
   NmbLibrary *kl = mmd_library_new(dev, mm_tg_cs_bc, mm_tg_cs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_vid_vs") : NULL, *fs = fl ? mmd_function_new(fl, "mm_pos_fs") : NULL;
   NmbFunction *ks = kl ? mmd_function_new(kl, "mm_tg_cs") : NULL;
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
   NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   NmbComputePipeline *cp = ks ? mmd_compute_pipeline_new(dev, ks) : NULL;
   CHECK(rp && cp, "the pipelines: %s", mmd_last_error());
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *target = mmd_texture_new(dev, &td);
   struct NmbRenderPassDescriptor pass = {.width = 64, .height = 64};
   pass.colors[0] = (struct NmbPassAttachment){.texture = target, .load = 2, .store = 1};
   const uint16_t idx[5] = {0, 0, 7, 9, 8};
   NmbBuffer *ib = mmd_buffer_new(dev, sizeof(idx), 0, idx), *args = mmd_buffer_new(dev, 64, 0, NULL);
   NmbBuffer *final = mmd_buffer_new(dev, 64, 0, NULL), *out = mmd_buffer_new(dev, 4096, 0, NULL);
   uint32_t *a = mmd_buffer_contents(args), *w = mmd_buffer_contents(final);
   memset(a, 0xff, 64); /* what the draws are encoded over */
   const uint32_t plain[4] = {3, 4, 5, 2}, indexed[5] = {3, 2, 2, 1, 1}, groups[3] = {4, 3, 2};
   memcpy(w, plain, sizeof(plain));
   memcpy(w + 4, indexed, sizeof(indexed));
   memcpy(w + 9, groups, sizeof(groups));

   /* the arguments are copied in by the command buffer itself; then each kind, and the draw after an indirect one */
   for (unsigned r = 0; r < 4 && rp && cp && target; r++) {
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      memset(a, 0xff, 64);
      NmbEncoder *e = mmd_blit_encoder_new(cb);
      bool ok = e && mmd_blit_copy_buffer(e, final, 0, args, 0, 48) && mmd_encoder_end(e);
      const unsigned subs = f->nr_submits;
      const uint64_t l16[3] = {16, 1, 1};
      const uint32_t c = 7;
      if (r < 3) {
         e = mmd_render_encoder_new(cb, &pass);
         ok = ok && e && mmd_render_set_pipeline(e, rp);
         if (r == 2) /* a count of 0: only the plain draw after it is there */
            ok = ok && mm_render_draw_indirect(e, 3, NULL, 0, 0, args, 48) && mmd_render_draw(e, 3, 5, 3, 4, 2);
         else
            ok = ok && mm_render_draw_indirect(e, 3, r ? ib : NULL, 0, 0, args, r ? 16 : 0);
      } else {
         e = mmd_compute_encoder_new(cb);
         ok = ok && e && mmd_compute_set_pipeline(e, cp) && mmd_encoder_set_buffer(e, 0, out, 0, 0) &&
              mmd_encoder_set_bytes(e, 0, &c, 4, 1) && mmd_encoder_set_buffer(e, 0, out, 2048, 2) &&
              mmd_compute_set_threadgroup_memory(e, 2048, 0) && mm_compute_dispatch_indirect(e, args, 36, l16);
         const uint32_t other = 9; /* the encoder's copy is used again: the dispatch keeps its own */
         ok = ok && mmd_encoder_set_bytes(e, 0, &other, 4, 1);
      }
      CHECK(ok && mmd_encoder_end(e), "%u: encoded: %s", r, mmd_last_error());
      memset(a + 12, 0, 16); /* 48..63, after the encoding */
      CHECK(f->nr_submits == subs, "%u: nothing went before the commit", r);
      CHECK(mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0 && mmd_command_buffer_status(cb) == 4,
            "%u: done", r);
      struct mali_invocation_packed want;
      if (r < 3) {
         struct n8_jobs j;
         const bool jobs = n8_jobs(f, subs, &j);
         CHECK(jobs, "%u: the draw's jobs", r);
         if (jobs) {
            pan_pack_work_groups_compute(&want, 1, 3, r == 1 ? 2 : 4, 1, 1, 1, true, false);
            pan_section_unpack(j.vertex, COMPUTE_JOB, DRAW, vd);
            CHECK(!memcmp(pan_section_ptr(j.vertex, COMPUTE_JOB, INVOCATION), &want, pan_size(INVOCATION)) &&
                     vd.offset_start == (r == 1 ? 7 + 1 : 5),
                  "%u: the arguments' vertices and instances, from %lld", r, (long long)vd.offset_start);
         }
      } else {
         bool found = false;
         for (unsigned s = subs; s < f->nr_submits; s++) {
            const void *job = n8_cpu(f, f->submits[s % MM_FAKE_MAX_SUBMITS].vtc_jc, pan_size(COMPUTE_JOB));
            if (!job)
               continue;
            pan_pack_work_groups_compute(&want, 4, 3, 2, 16, 1, 1, false, false);
            found |= !memcmp(pan_section_ptr(job, COMPUTE_JOB, INVOCATION), &want, pan_size(INVOCATION));
            pan_section_unpack(job, COMPUTE_JOB, DRAW, dd);
            const struct mali_uniform_buffer_packed *ub = n8_cpu(f, dd.uniform_buffers, 2 * pan_size(UNIFORM_BUFFER));
            if (ub) {
               pan_unpack(&ub[1], UNIFORM_BUFFER, u);
               const uint32_t *v = n8_cpu(f, u.pointer, 4);
               CHECK(v && *v == 7, "the dispatch has the bytes set before it (%u)", v ? *v : 0);
            }
         }
         CHECK(found, "a grid of 4x3x2 groups of 16 threads");
      }
      mmd_command_buffer_release(cb);
   }
   /* twins: arguments past the buffer are refused at once; indices past theirs, an error of the command buffer */
   NmbCommandBuffer *cb = mmd_command_buffer_new(q);
   NmbEncoder *e = mmd_render_encoder_new(cb, &pass);
   CHECK(e && mmd_render_set_pipeline(e, rp) && !mm_render_draw_indirect(e, 3, NULL, 0, 0, args, 52) &&
            !mm_render_draw_indirect(e, 3, NULL, 0, 0, args, 2),
         "arguments past the buffer, or not aligned");
   a[0] = 6;
   a[1] = 1;
   a[2] = a[3] = a[4] = 0;
   CHECK(mm_render_draw_indirect(e, 3, ib, 0, 0, args, 0) && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) &&
            mmd_command_buffer_wait(cb, 1000) >= 0 && mmd_command_buffer_status(cb) == 5,
         "six indices of five: the command buffer fails (%llu)", (unsigned long long)mmd_command_buffer_status(cb));
   mmd_command_buffer_release(cb);
   cb = mmd_command_buffer_new(q); /* never committed */
   e = mmd_render_encoder_new(cb, &pass);
   CHECK(e && mmd_render_set_pipeline(e, rp) && mm_render_draw_indirect(e, 3, NULL, 0, 0, args, 0) && mmd_encoder_end(e),
         "one never committed");
   mmd_command_buffer_release(cb);

   mmd_buffer_release(ib);
   mmd_buffer_release(args);
   mmd_buffer_release(final);
   mmd_buffer_release(out);
   mmd_texture_release(target);
   mmd_render_pipeline_release(rp);
   mmd_compute_pipeline_release(cp);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_function_release(ks);
   mmd_library_release(vl);
   mmd_library_release(fl);
   mmd_library_release(kl);
   free(rpd);
   mmd_queue_release(q);
   mmd_device_release(dev);
}

/* A private texture is in the GPU's tiled layout: every copy into, out of and inside it gives the bytes a shared (linear)
 * one gives, and a pass that loads, samples and stores one says so to the GPU. */
static void
test_tiled(void)
{
   enum { W = 61, H = 45, LEVELS = 6, BYTES = 1 << 18 };
   static const uint16_t formats[] = {80 /* BGRA8Unorm */, 81, 115 /* RGBA16Float */, 10 /* R8Unorm */, 40 /* B5G6R5Unorm */};
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   NmbQueue *q = mmd_queue_new(dev);
   uint8_t *up = malloc(BYTES);
   for (unsigned i = 0; i < BYTES; i++)
      up[i] = (uint8_t)(i * 31 + (i >> 7) * 5) & 0x3b; /* halves: small and finite */
   NmbBuffer *upload = mmd_buffer_new(dev, BYTES, 0, up);
   const uint64_t o0[3] = {0, 0, 0}, all[3] = {W, H, 1}, src[3] = {3, 5, 0}, part[3] = {37, 21, 1}, to[3] = {18, 17, 0}, inside[3] = {18, 17, 1};
   for (unsigned k = 0; k < sizeof(formats) / sizeof(formats[0]); k++) {
      const unsigned bpp = formats[k] == 115 ? 8 : formats[k] == 10 ? 1 : formats[k] == 40 ? 2 : 4;
      NmbBuffer *back[2];
      const uint8_t *mem[2] = {NULL};
      for (unsigned tiled = 0; tiled < 2; tiled++) {
         const struct NmbTextureDescriptor td = {.type = 2, .format = formats[k], .width = W, .height = H,
                                                 .levels = LEVELS, .samples = 1, .usage = 5,
                                                 .options = tiled ? 2 << 4 : 0};
         struct NmbTextureDescriptor ld = td;
         ld.options = 0;
         ld.levels = 1;
         back[tiled] = mmd_buffer_new(dev, BYTES, 0, NULL);
         NmbTexture *t = mmd_texture_new(dev, &td), *u = mmd_texture_new(dev, &td), *l = mmd_texture_new(dev, &ld);
         CHECK(t && u && l && mm_image_is_tiled(mm_objects_texture_image(t)) == tiled &&
                  !mm_image_is_tiled(mm_objects_texture_image(l)), "format %u: the layouts: %s", formats[k],
               mmd_last_error());
         NmbCommandBuffer *cb = mmd_command_buffer_new(q);
         NmbEncoder *e = mmd_blit_encoder_new(cb);
         CHECK(e && mmd_blit_buffer_to_texture(e, upload, 0, W * bpp + 12, 0, all, t, 0, 0, o0) &&
                  mmd_blit_buffer_to_texture(e, upload, 77 * bpp, W * bpp, 0, all, u, 0, 0, o0) && mmd_encoder_end(e) &&
                  mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0,
               "format %u: the uploads: %s", formats[k], mmd_last_error());
         mmd_command_buffer_release(cb);
         /* into another, inside one, to and from a linear one, by the CPU, then the levels */
         uint8_t row[W * 8];
         uint64_t at = 0;
         uint8_t *out = mmd_buffer_contents(back[tiled]);
         const uint64_t r[6] = {7, 9, 0, 40, 33, 1};
         cb = mmd_command_buffer_new(q);
         e = mmd_blit_encoder_new(cb);
         CHECK(mmd_texture_replace(t, r, 0, 0, up + 99, 64 * bpp, 0, 64 * bpp * 33) &&
                  mmd_blit_copy_texture(e, t, 0, 0, src, part, u, 0, 0, to) &&
                  mmd_blit_copy_texture(e, u, 0, 0, o0, inside, u, 0, 0, to) &&
                  mmd_blit_copy_texture(e, u, 0, 0, o0, all, l, 0, 0, o0) &&
                  mmd_blit_copy_texture(e, l, 0, 0, src, part, t, 0, 0, to) && mmd_blit_generate_mipmaps(e, t) &&
                  mmd_blit_texture_to_buffer(e, t, 0, 0, src, part, back[tiled], 3 << 16, W * bpp, 0) &&
                  mmd_encoder_end(e) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0,
               "format %u: copies and mipmaps: %s", formats[k], mmd_last_error());
         mmd_command_buffer_release(cb);
         for (unsigned v = 0; v < LEVELS; v++) {
            const uint64_t w = u_minify(W, v), h = u_minify(H, v);
            for (uint64_t y = 0; y < h; y++, at += w * bpp) {
               const uint64_t line[6] = {0, y, 0, w, 1, 1};
               CHECK(mmd_texture_get_bytes(t, row, w * bpp, 0, sizeof(row), line, v, 0), "level %u row %llu: %s", v,
                     (unsigned long long)y, mmd_last_error());
               memcpy(out + at, row, w * bpp);
            }
         }
         const uint64_t whole[6] = {0, 0, 0, W, H, 1};
         CHECK(mmd_texture_get_bytes(u, out + at, W * bpp, 0, W * H * bpp, whole, 0, 0) &&
                  mmd_texture_get_bytes(l, out + at + W * H * bpp, W * bpp, 0, W * H * bpp, whole, 0, 0),
               "format %u: read back: %s", formats[k], mmd_last_error());
         mem[tiled] = out;
         mmd_texture_release(t);
         mmd_texture_release(u);
         mmd_texture_release(l);
      }
      CHECK(!memcmp(mem[0], mem[1], BYTES), "format %u: the tiled texture's bytes are the linear one's", formats[k]);
      CHECK(mem[0][4 * W * bpp] || mem[0][4 * W * bpp + 1], "format %u: there are bytes to compare", formats[k]);
      mmd_buffer_release(back[0]);
      mmd_buffer_release(back[1]);
   }

   /* a pass loading one and drawing into it, sampling another */
   NmbLibrary *vl = mmd_library_new(dev, mm_vid_vs_bc, mm_vid_vs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_pos_fs_bc, mm_pos_fs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_vid_vs") : NULL, *fs = fl ? mmd_function_new(fl, "mm_pos_fs") : NULL;
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
   NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   for (unsigned tiled = 0; tiled < 2 && rp; tiled++) {
      const struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = W, .height = H, .levels = 1, .samples = 1,
                                              .usage = 5, .options = tiled ? 2 << 4 : 0};
      NmbTexture *t = mmd_texture_new(dev, &td);
      struct NmbRenderPassDescriptor pass = {.width = W, .height = H};
      pass.colors[0] = (struct NmbPassAttachment){.texture = t, .load = 1, .store = 1};
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      const unsigned subs = f->nr_submits;
      NmbEncoder *e = t ? mmd_render_encoder_new(cb, &pass) : NULL;
      CHECK(e && mmd_render_set_pipeline(e, rp) && mmd_render_draw(e, 3, 0, 3, 1, 0) && mmd_encoder_end(e) &&
               mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0, "the pass: %s", mmd_last_error());
      bool target = false, sampled = false;
      for (unsigned s = subs; s < f->nr_submits; s++) {
         const struct mm_fake_submit *sub = &f->submits[s % MM_FAKE_MAX_SUBMITS];
         const uint64_t jcs[2] = {sub->vtc_jc, sub->frag_jc};
         for (unsigned j = 0; j < 2; j++) {
            char *text = NULL;
            if (!jcs[j])
               continue;
            CHECK(mm_test_decode(f, jcs[j], &text), "tiled %u: pandecode:\n%s", tiled, text ? text : "");
            target |= text && strstr(text, "Block Format: Tiled U-Interleaved");
            sampled |= text && strstr(text, "Texel ordering: Tiled") != NULL;
            free(text);
         }
      }
      CHECK(target == tiled && sampled == tiled, "tiled %u: the target %u and its load %u are in tiles", tiled, target,
            sampled);
      mmd_command_buffer_release(cb);
      mmd_texture_release(t);
   }
   mmd_render_pipeline_release(rp);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(vl);
   mmd_library_release(fl);
   free(rpd);
   free(up);
   mmd_buffer_release(upload);
   mmd_queue_release(q);
   mmd_device_release(dev);
}

/* MM_EAGER: passes sent before the commit, once each and in order; the rest at the commit; an event wait, a command buffer
 * dropped and one committed before it. */
static bool
eager_sent(const struct mm_fake_gpu *f, unsigned n)
{
   for (int i = 0; i < 400 && __atomic_load_n(&f->nr_submits, __ATOMIC_ACQUIRE) < n; i++)
      nanosleep(&(struct timespec){0, 5000000}, NULL);
   return __atomic_load_n(&f->nr_submits, __ATOMIC_ACQUIRE) == n;
}

static void
test_eager(void)
{
   const unsigned was = mm_sw.eager;
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   NmbQueue *q = mmd_queue_new(dev);
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *t = mmd_texture_new(dev, &td);
   NmbEvent *ev = mmd_event_new(dev, true);
   CHECK(q && t && ev, "a queue, a target, an event");
   /* 0: off; 1: a frame; 2: a wait for an event after pass 6; 3: dropped */
   for (unsigned run = 0; run < 4; run++) {
      mm_sw.eager = run ? 2 : 0;
      const unsigned before = f->nr_submits;
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      bool ok = cb;
      for (unsigned i = 0; ok && i < 5; i++)
         ok = clear_pass(cb, t);
      CHECK(ok, "five passes: %s", mmd_last_error());
      if (run)
         CHECK(eager_sent(f, before + 4), "run %u: four of them sent before the commit (%u)", run, f->nr_submits - before);
      ok = ok && clear_pass(cb, t);
      if (run == 2)
         ok = ok && mmd_command_buffer_wait_event(cb, ev, 1);
      for (unsigned i = 0; ok && i < 34; i++) /* (more than the pass list holds at first) */
         ok = clear_pass(cb, t);
      if (run == 3) {
         mmd_command_buffer_release(cb);
         CHECK(ok && f->nr_submits >= before + 4, "dropped after %u passes went", f->nr_submits - before);
         continue;
      }
      if (run != 1) {
         nanosleep(&(struct timespec){0, 30000000}, NULL);
         CHECK(f->nr_submits == before + (run ? 4 : 0), "run %u: %u sent before the commit", run, f->nr_submits - before);
      }
      ok = ok && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait_scheduled(cb);
      if (run == 2) {
         CHECK(eager_sent(f, before + 6), "the six before the event's wait, no more (%u)", f->nr_submits - before);
         CHECK(mmd_shared_event_set_value(ev, 1), "the CPU sets the event");
      }
      CHECK(ok && mmd_command_buffer_wait(cb, 2000) == 0 && mmd_command_buffer_status(cb) == 4 &&
               f->nr_submits == before + 40,
            "run %u: every pass once (%u of 40): %s", run, f->nr_submits - before, mmd_last_error());
      bool order = true;
      for (unsigned i = 0; i < 40; i++)
         order &= f->submits[(before + i) % MM_FAKE_MAX_SUBMITS].frag_jc == mm_objects_pass_frag(cb, i);
      CHECK(order, "run %u: in the order they were encoded", run);
      mmd_command_buffer_release(cb);
   }
   /* b committed before a, whose passes went: said, and no pass of this queue goes ahead again */
   NmbCommandBuffer *a = mmd_command_buffer_new(q), *b = mmd_command_buffer_new(q);
   unsigned before = f->nr_submits;
   bool ok = a && b;
   for (unsigned i = 0; ok && i < 4; i++)
      ok = clear_pass(a, t);
   ok = ok && eager_sent(f, before + 4) && clear_pass(b, t) && mmd_command_buffer_commit(b);
   for (unsigned i = 0; ok && i < 8; i++)
      ok = clear_pass(a, t);
   ok = ok && mmd_command_buffer_wait(b, 2000) == 0;
   nanosleep(&(struct timespec){0, 30000000}, NULL);
   CHECK(ok && f->nr_submits == before + 5, "overtaken: %u sent before a's commit", f->nr_submits - before);
   CHECK(ok && mmd_command_buffer_commit(a) && mmd_command_buffer_wait(a, 2000) == 0 && f->nr_submits == before + 13,
         "overtaken: a's other passes at its commit (%u)", f->nr_submits - before);
   mmd_command_buffer_release(a);
   mmd_command_buffer_release(b);
   mm_sw.eager = was;
   mmd_event_release(ev);
   mmd_texture_release(t);
   mmd_queue_release(q);
   mmd_device_release(dev);
}

void
mm_test_n8(void)
{
   test_eager();
   test_tiled();
   test_scheduled_after_submit();
   test_signals_after();
   test_instanced();
   test_texture_3d();
   test_texture_layers();
   test_depth_textures();
   test_clip_distances();
   test_indirect();
   test_held_xr();
   test_private_formats();
   test_pipeline_formats();
}
