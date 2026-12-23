// SPDX-License-Identifier: MIT-0
// What the lock screen's glass clock reads (SWEET_MTL2_FBPROBE=4 with SWEET_MTL2_DRAWNOTE=1 in mtl2-env; the window server only; off by
// default), included by DrawNote.h. SpringBoard's distance surface (BGR10A2) is right and the clock is still crossed by lines, so
// this keeps, bit by bit, what QuartzCore's two passes over it read: the draw that decodes it (`..._Idfr`, kind i) and the glass
// background draws in the second after it (kind g). At most 12 of each a process. In /var/local/m2v-cache:
//   clk-NN-K-tS.L-WxH-fF.half4   level L of the texture at fragment slot S as the GPU reads it, rows of four halves
//   clk-NN-K-fbS.bin, -vbS.bin   the first 4 KiB at the bound offset of each fragment and vertex buffer
//   clk-math.bin                 once: 1/x, rsqrt(x), sqrt(x), log2(x) of each of the 65536 halves, four halves an entry
// The copies are a compute pass of the same command buffer, right after the render pass: the pictures are not reused yet.
#pragma once
#ifdef SWEET_FETCH_PROBE
static bool sweetClockProbeOn() {
 static const bool on=[]{const char *e=getenv("SWEET_MTL2_FBPROBE");return e && *e=='4' && !strcmp(getprogname(),"backboardd");}();
 return on;
}
static char gClockBoundKey,gClockWantKey;
static NSMutableDictionary *sweetClockBound(id encoder) {
 NSMutableDictionary *d=objc_getAssociatedObject(encoder,&gClockBoundKey);
 if(!d){d=[NSMutableDictionary dictionary];objc_setAssociatedObject(encoder,&gClockBoundKey,d,OBJC_ASSOCIATION_RETAIN_NONATOMIC);}
 return d;
}
static void sweetClockFile(NSString *name,const void *bytes,size_t length) {
 char path[256];snprintf(path,sizeof path,"/var/local/m2v-cache/%s",name.UTF8String);
 FILE *f=fopen(path,"wb");const bool ok=f && fwrite(bytes,1,length,f)==length;const int why=errno;
 if(f)fclose(f);
 if(!ok){char said[400];snprintf(said,sizeof said,"native-metal: clock probe: %s not written: %s",path,strerror(why));sm2_logs(said);}
}
static id<MTLComputePipelineState> sweetClockKernel(NSString *name) {
 id<MTLDevice> device=(id<MTLDevice>)gDeviceObject;
 dispatch_data_t data=dispatch_data_create(sweet_fetch_probe_metallib,sizeof sweet_fetch_probe_metallib,nullptr,DISPATCH_DATA_DESTRUCTOR_DEFAULT);
 id<MTLFunction> f=[[device newLibraryWithData:data error:nil] newFunctionWithName:name];
 NSError *e=nil;id<MTLComputePipelineState> s=f?[device newComputePipelineStateWithFunction:f error:&e]:nil;
 if(!s){char said[300];snprintf(said,sizeof said,"native-metal: clock probe: no %s: %s",name.UTF8String,e?e.localizedDescription.UTF8String:"no function");sm2_logs(said);}
 return s;
}
// At a draw: whether it is one to keep; its buffers are written now, its textures at the pass's end.
static void sweetClockDraw(id encoder,const char *how,NSUInteger count) {
 if(!sweetClockProbeOn())return;
 NSString *pl=sweetDrawNotes(encoder)[@"p"];
 if(!pl)return;
 const bool decode=[pl rangeOfString:@"_Idfr vert"].location!=NSNotFound,glass=[pl rangeOfString:@"frag glass_background"].location!=NSNotFound;
 if(!decode && !glass)return;
 static std::mutex lock;static uint64_t decoded,last[2];static unsigned kept[2],number;unsigned n;
 {
  std::lock_guard<std::mutex> hold(lock);
  const uint64_t now=clock_gettime_nsec_np(CLOCK_UPTIME_RAW)/1000;
  if(decode)decoded=now;
  else if(!decoded || now-decoded>1000000)return;
  // a frame a second (the glass draws of one frame come within 20 ms of each other), the last four kept for after the first minute
  static const uint64_t first=now;
  if((now-last[glass]<1000000 && now-last[glass]>20000) || kept[glass]>=(now-first<60000000?8u:12u))return;
  if(now-last[glass]>=1000000)last[glass]=now;
  kept[glass]++;n=number++;
 }
 NSString *stem=[NSString stringWithFormat:@"clk-%02u-%s",n,glass?"g":"i"];
 NSMutableString *s=[NSMutableString stringWithFormat:@"native-metal: clock probe %@: %s %lu | %@ |",stem,how,(unsigned long)count,pl];
 NSMutableDictionary *textures=[NSMutableDictionary dictionary];
 NSDictionary *d=sweetClockBound(encoder);
 for(NSString *key in [d.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
  id v=d[key];
  if([key hasPrefix:@"t"]) {
   id<MTLTexture> t=v;textures[key]=t;
   [s appendFormat:@" %@ f%lu %lux%lu m%lu |",key,(unsigned long)t.pixelFormat,(unsigned long)t.width,(unsigned long)t.height,(unsigned long)t.mipmapLevelCount];
  } else if([v isKindOfClass:[NSData class]])sweetClockFile([NSString stringWithFormat:@"%@-%@.bin",stem,key],((NSData *)v).bytes,((NSData *)v).length);
  else {
   id<MTLBuffer> b=((NSArray *)v)[0];const NSUInteger off=[((NSArray *)v)[1] unsignedIntegerValue];const uint8_t *c=(const uint8_t *)b.contents;
   if(c && off<b.length)sweetClockFile([NSString stringWithFormat:@"%@-%@.bin",stem,key],c+off,MIN((NSUInteger)4096,b.length-off));
  }
 }
 const char *line=s.UTF8String;
 for(size_t at=0,m=strlen(line);at<m;at+=900){char piece[940];snprintf(piece,sizeof piece,"%s%.900s",at?"native-metal: clock probe ... ":"",line+at);sm2_logs(piece);}
 NSMutableArray *want=objc_getAssociatedObject(encoder,&gClockWantKey);
 if(!want){want=[NSMutableArray array];objc_setAssociatedObject(encoder,&gClockWantKey,want,OBJC_ASSOCIATION_RETAIN_NONATOMIC);}
 [want addObject:@[stem,textures]];
}
// After the pass that drew: the copies.
static void sweetClockCopy(id<MTLCommandBuffer> commands,NSArray *want) {
 static id<MTLComputePipelineState> copy,math;static dispatch_once_t once;
 dispatch_once(&once,^{copy=sweetClockKernel(@"sweet_clock_copy");math=sweetClockKernel(@"sweet_clock_math");});
 if(!commands || !copy)return;
 id<MTLDevice> device=(id<MTLDevice>)gDeviceObject;
 id<MTLComputeCommandEncoder> e=[commands computeCommandEncoder];
 if(!e)return;
 NSMutableArray *files=[NSMutableArray array];
 static std::atomic<bool> counted{false};
 if(math && !counted.exchange(true)) {
  id<MTLBuffer> out=[device newBufferWithLength:65536*8 options:MTLResourceStorageModeShared];
  if(out){[e setComputePipelineState:math];[e setBuffer:out offset:0 atIndex:0];
   [e dispatchThreadgroups:MTLSizeMake(1024,1,1) threadsPerThreadgroup:MTLSizeMake(64,1,1)];[files addObject:@[@"clk-math.bin",out]];}
 }
 [e setComputePipelineState:copy];
 for(NSArray *one in want)for(NSString *slot in (NSDictionary *)one[1]) {
  id<MTLTexture> t=((NSDictionary *)one[1])[slot];
  if(t.textureType!=MTLTextureType2D)continue;
  for(uint32_t level=0;level<t.mipmapLevelCount;level++) {
   const uint32_t w=(uint32_t)MAX((NSUInteger)1,t.width>>level),h=(uint32_t)MAX((NSUInteger)1,t.height>>level),at[4]={w,h,level,0};
   if((uint64_t)w*h>500000)continue;   // shortcut: a backdrop's largest levels are left out (12 MB a file), keep them if the lines prove to come from there
   id<MTLBuffer> out=[device newBufferWithLength:(NSUInteger)w*h*8 options:MTLResourceStorageModeShared];
   if(!out)continue;
   [e setTexture:t atIndex:0];[e setBuffer:out offset:0 atIndex:0];[e setBytes:at length:sizeof at atIndex:1];
   [e dispatchThreadgroups:MTLSizeMake((w+7)/8,(h+7)/8,1) threadsPerThreadgroup:MTLSizeMake(8,8,1)];
   [files addObject:@[[NSString stringWithFormat:@"%@-%@.%u-%ux%u-f%lu.half4",one[0],slot,level,w,h,(unsigned long)t.pixelFormat],out]];
  }
 }
 [e endEncoding];
 [commands addCompletedHandler:^(id<MTLCommandBuffer> done) {
  if(done.status!=MTLCommandBufferStatusCompleted){sm2_logs("native-metal: clock probe: the copies' command buffer failed");return;}
  static dispatch_queue_t lane=dispatch_queue_create("scion.clock-probe",DISPATCH_QUEUE_SERIAL);
  dispatch_async(lane,^{for(NSArray *f in files)sweetClockFile(f[0],((id<MTLBuffer>)f[1]).contents,((id<MTLBuffer>)f[1]).length);});
 }];
}
// Wrapped at load, as DrawNote.h does: nothing more than the old call unless the probe is on.
__attribute__((constructor)) static void sweetClockProbeInstall() {
 Class base=NSClassFromString(@"NBEncoder"),render=NSClassFromString(@"NBRenderEncoder");
 if(Method m=base?class_getInstanceMethod(base,@selector(texture:index:stage:)):nullptr) {
  typedef void (*F)(id,SEL,id,NSUInteger,uint32_t);const F old=(F)method_getImplementation(m);
  method_setImplementation(m,imp_implementationWithBlock(^(id self,id t,NSUInteger i,uint32_t st){old(self,@selector(texture:index:stage:),t,i,st);
   if(st==2 && sweetClockProbeOn())sweetClockBound(self)[[NSString stringWithFormat:@"t%lu",(unsigned long)i]]=t;}));
 }
 if(Method m=base?class_getInstanceMethod(base,@selector(buffer:offset:index:stage:)):nullptr) {
  typedef void (*F)(id,SEL,id,NSUInteger,NSUInteger,uint32_t);const F old=(F)method_getImplementation(m);
  method_setImplementation(m,imp_implementationWithBlock(^(id self,id b,NSUInteger o,NSUInteger i,uint32_t st){old(self,@selector(buffer:offset:index:stage:),b,o,i,st);
   if(sweetClockProbeOn())sweetClockBound(self)[[NSString stringWithFormat:@"%sb%lu",st==2?"f":"v",(unsigned long)i]]=b?@[b,@(o)]:nil;}));
 }
 if(Method m=base?class_getInstanceMethod(base,@selector(offset:index:stage:)):nullptr) {
  typedef void (*F)(id,SEL,NSUInteger,NSUInteger,uint32_t);const F old=(F)method_getImplementation(m);
  method_setImplementation(m,imp_implementationWithBlock(^(id self,NSUInteger o,NSUInteger i,uint32_t st){old(self,@selector(offset:index:stage:),o,i,st);
   if(!sweetClockProbeOn())return;
   NSString *key=[NSString stringWithFormat:@"%sb%lu",st==2?"f":"v",(unsigned long)i];NSArray *was=sweetClockBound(self)[key];
   if([was isKindOfClass:[NSArray class]])sweetClockBound(self)[key]=@[was[0],@(o)];}));
 }
 if(Method m=base?class_getInstanceMethod(base,@selector(bytes:length:index:stage:)):nullptr) {
  typedef void (*F)(id,SEL,const void *,NSUInteger,NSUInteger,uint32_t);const F old=(F)method_getImplementation(m);
  method_setImplementation(m,imp_implementationWithBlock(^(id self,const void *p,NSUInteger n,NSUInteger i,uint32_t st){old(self,@selector(bytes:length:index:stage:),p,n,i,st);
   if(p && sweetClockProbeOn())sweetClockBound(self)[[NSString stringWithFormat:@"%sb%lu",st==2?"f":"v",(unsigned long)i]]=[NSData dataWithBytes:p length:n];}));
 }
 if(Method m=render?class_getInstanceMethod(render,@selector(endEncoding)):nullptr) {
  typedef void (*F)(id,SEL);const F old=(F)method_getImplementation(m);
  IMP mine=imp_implementationWithBlock(^(id self){old(self,@selector(endEncoding));
   NSArray *want=objc_getAssociatedObject(self,&gClockWantKey);
   if(!want)return;
   objc_setAssociatedObject(self,&gClockWantKey,nil,OBJC_ASSOCIATION_RETAIN_NONATOMIC);
   sweetClockCopy(((id (*)(id,SEL))objc_msgSend)(self,@selector(commandBuffer)),want);});
  if(!class_addMethod(render,@selector(endEncoding),mine,method_getTypeEncoding(m)))method_setImplementation(m,mine);
 }
}
#else
static void sweetClockDraw(id,const char *,NSUInteger) {}
#endif
