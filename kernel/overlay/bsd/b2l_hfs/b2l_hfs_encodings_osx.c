/* B2L: HFS text-encoding converters, needed only by the macOS kernel (iOS HFS+ leaves them out). */
#if XNU_TARGET_OS_OSX
/* Upstream built this as its own kext with its own counter; keep it apart from hfs_vfsutils.c. */
#define hfs_allocated b2l_hfs_encodings_allocated
#include "upstream/hfs_encodings/hfs_encodings.c"
#undef hfs_allocated
#include "upstream/hfs_encodings/hfs_encodinghint.c"
#endif
