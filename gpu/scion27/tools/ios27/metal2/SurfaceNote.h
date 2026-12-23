// SPDX-License-Identifier: MIT
// What the pictures between processes hold (SWEET_MTL2_SURFNOTE=1 in mtl2-env; off by default), part of
// NativeBridgeMetalFrontend.mm: when a command buffer has completed, one line for each one-plane 4-byte IOSurface it drew into
// (`drew`; also a texture bound with shader write usage) or read (`read`), with the least, mean and most of each channel over a 32 x 32 grid. The lock screen's clock is
// drawn by SpringBoard into a BGR10A2 surface and read by backboardd: the same surface ID in both processes tells which of
// them loses it. Said again for a surface only when what it holds changed; 200 lines a process. Reading only.
// SWEET_MTL2_SURFNOTE=2: also the pixels of each BGR10A2 surface drawn, the 24 first a process, tight 4-byte rows, in
// /var/local/m2v-cache/surf-PID-NN-ID-WxH.raw (a bad digit can then be read bit by bit on the Mac).
static bool sweetSurfNoteOn() {
 static const bool on=[]{const char *e=getenv("SWEET_MTL2_SURFNOTE");return e && (*e=='1' || *e=='2');}();
 return on;
}
static void sweetSurfDump(const uint8_t *p,size_t w,size_t h,size_t row,uint32_t id) {
 static const bool on=[]{const char *e=getenv("SWEET_MTL2_SURFNOTE");return e && *e=='2';}();
 static std::atomic<unsigned> count{0};
 if(!on || w*h>1u<<20)return;
 const unsigned n=count++;
 if(n>=24)return;
 char path[128];snprintf(path,sizeof path,"/var/local/m2v-cache/surf-%d-%02u-%u-%zux%zu.raw",getpid(),n,id,w,h);
 FILE *f=fopen(path,"wb");
 if(!f)return;
 for(size_t y=0;y<h;y++)if(fwrite(p+y*row,4,w,f)!=w)break;
 fclose(f);
}
static void sweetSurfNote(IOSurfaceRef surface,uint64_t format,bool drew) {
 static std::mutex lock;static std::unordered_map<uint64_t,uint64_t> last;static unsigned lines=0;
 const bool ten=format==94 || format==90;
 if(!surface || (!ten && format!=80 && format!=81 && format!=70 && format!=71) || IOSurfaceGetPlaneCount(surface)>1 ||
    IOSurfaceGetBytesPerElement(surface)!=4)return;
 const size_t w=IOSurfaceGetWidth(surface),h=IOSurfaceGetHeight(surface),row=IOSurfaceGetBytesPerRow(surface);
 if(!w || !h || IOSurfaceLock(surface,kIOSurfaceLockReadOnly,nullptr))return;
 const uint8_t *p=(const uint8_t *)IOSurfaceGetBaseAddress(surface);
 unsigned least[4]={~0u,~0u,~0u,~0u},most[4]={};uint64_t sum[4]={},hash=1469598103934665603ull;
 if(p) {
  sys_dcache_flush((void *)p,row*h);
  for(unsigned y=0;y<32;y++)for(unsigned x=0;x<32;x++) {
   uint32_t v;memcpy(&v,p+h*(2*y+1)/64*row+w*(2*x+1)/64*4,4);hash=(hash^v)*1099511628211ull;
   for(unsigned c=0;c<4;c++) {
    const unsigned k=ten?(c<3?v>>(10*c)&1023:v>>30):v>>(8*c)&255;
    least[c]=k<least[c]?k:least[c];most[c]=k>most[c]?k:most[c];sum[c]+=k;
   }
  }
 }
 const uint32_t id=IOSurfaceGetID(surface);bool say=p!=nullptr;
 if(say) {
  std::lock_guard<std::mutex> hold(lock);uint64_t &was=last[(uint64_t)id<<1|drew];
  if(was==hash || lines>=200)say=false;
  else{was=hash;lines++;}
 }
 if(say && ten && drew)sweetSurfDump(p,w,h,row,id);
 IOSurfaceUnlock(surface,kIOSurfaceLockReadOnly,nullptr);
 if(!say)return;
 char t[256];
 snprintf(t,sizeof t,"native-metal: surface %u %s: %zux%zu f%llu, least/mean/most by channel from the low bits: %u/%llu/%u %u/%llu/%u %u/%llu/%u %u/%llu/%u",
          id,drew?"drew":"read",w,h,(unsigned long long)format,least[0],sum[0]/1024,most[0],least[1],sum[1]/1024,most[1],
          least[2],sum[2]/1024,most[2],least[3],sum[3]/1024,most[3]);
 sm2_logs(t);
}
