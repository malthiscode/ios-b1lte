/* SPDX-License-Identifier: MIT */
#ifndef B2L_UFS_AUX_H
#define B2L_UFS_AUX_H
#include "b2l_ufs_core.h"
#define B2L_SYSTEM_LOG_BYTES (16ULL * 1024 * 1024)
struct b2l_ufs_aux_layout { uint64_t partition_base,partition_size,hfs_size,log_base,log_size; unsigned index; };
int b2l_ufs_aux_layout(const struct b2l_gpt *,unsigned,uint32_t,uint64_t,struct b2l_ufs_aux_layout *);
int b2l_ufs_aux_hfs(const unsigned char *,const unsigned char *,uint64_t);
/* Root slice inside one partition, in GiB (macOS beside iOS on USERDATA, no GPT change).
 * Both 0 = whole partition; one alone, misalignment or overflow = EINVAL, never a fallback. */
int b2l_ufs_root_slice(uint64_t part_size,uint32_t block_size,uint64_t off_gib,uint64_t size_gib,uint64_t *off,uint64_t *len);
#endif
