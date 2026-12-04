// B2L Diag (dev.b2l.diag): one app to try every part of the port from the phone itself, sideloaded with b2l-usb.py.
// Every result is shown in its row and logged as "B2LDIAG <section>: <result>" (seen over USB, b2l-usb.py log).
// b2ldiag://all runs every test without a touch (GPU tour, GLES, Liquid Glass, UI perf at the end); b2ldiag://gpu/NAME opens a
// GPU scene; b2ldiag://gl the GLES one; b2ldiag://uiperf the UI perf phases (b2l-usb.py uiperf adds real finger swipes).
#import <UIKit/UIKit.h>
#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreHaptics/CoreHaptics.h>
#import <CoreMotion/CoreMotion.h>
#import <CoreBluetooth/CoreBluetooth.h>
#import <Metal/Metal.h>
#import <MetalKit/MetalKit.h>
#import <GLKit/GLKit.h>
#import <OpenGLES/ES3/gl.h>
#import <simd/simd.h>
#import <sys/utsname.h>
#import <sys/sysctl.h>
#import <dlfcn.h>
#import <mach/mach.h>
#import <mach/mach_time.h>

#pragma mark - results

@interface Row : NSObject
@property (copy) NSString *section, *title, *detail;
@property (copy) void (^action)(Row *row);
@end
@implementation Row
@end

static UITableView *g_table;

static void say(Row *row, NSString *format, ...) NS_FORMAT_FUNCTION(2, 3);
static void say(Row *row, NSString *format, ...)
{
    va_list ap;
    va_start(ap, format);
    NSString *text = [[NSString alloc] initWithFormat:format arguments:ap];
    va_end(ap);
    NSLog(@"B2LDIAG %@ | %@: %@", row.section, row.title, text);
    dispatch_async(dispatch_get_main_queue(), ^{
        row.detail = text;
        [g_table reloadData];
    });
}

static void after(double seconds, dispatch_block_t block)
{
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(seconds * NSEC_PER_SEC)), dispatch_get_main_queue(), block);
}

#pragma mark - GPU scenes

typedef struct {
    simd_float4x4 mvp, model;
    float time, aspect;
    simd_float2 pad;
} Uniforms;

typedef struct { simd_float2 pos; simd_float4 color; } ColorVertex;
typedef struct { simd_float3 pos, normal; simd_float4 color; } CubeVertex;

static NSArray<NSString *> *scene_names(void)
{
    return @[ @"triangle", @"texture", @"cube", @"plasma", @"particles", @"blend", @"offscreen", @"msaa", @"mandelbrot" ];
}

static NSString *scene_title(NSString *name)
{
    NSDictionary *t = @{ @"triangle": @"Triangle 2D (couleurs interpolées)", @"texture": @"Quad texturé (sampler)",
                         @"cube": @"Cube 3D (profondeur, lumière)", @"plasma": @"Shader plein écran (plasma)",
                         @"particles": @"Particules (20 000 instances)", @"blend": @"Transparence (blending)",
                         @"offscreen": @"Rendu vers texture + flou", @"msaa": @"Anticrénelage MSAA 4x",
                         @"mandelbrot": @"Calcul vers texture (Mandelbrot)" };
    return t[name] ?: name;
}

static id<MTLDevice> g_device;
static id<MTLLibrary> g_library;
static NSString *g_library_error;

static id<MTLLibrary> library(void)
{
    if (g_library || g_library_error) {
        return g_library;
    }
    g_device = g_device ?: MTLCreateSystemDefaultDevice();
    NSString *path = [[NSBundle mainBundle] pathForResource:@"Shaders" ofType:@"metal"];
    NSString *source = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil];
    NSError *error = nil;
    CFTimeInterval t0 = CACurrentMediaTime();
    g_library = source && g_device ? [g_device newLibraryWithSource:source options:nil error:&error] : nil;
    if (!g_library) {
        g_library_error = error.localizedDescription ?: (g_device ? @"Shaders.metal absent" : @"pas de GPU Metal");
        NSLog(@"B2LDIAG GPU | shaders: compilation failed: %@", g_library_error);
    } else {
        NSLog(@"B2LDIAG GPU | shaders: %lu functions compiled in %.0f ms", (unsigned long)g_library.functionNames.count,
              (CACurrentMediaTime() - t0) * 1000);
    }
    return g_library;
}

static simd_float4x4 perspective(float fovy, float aspect, float near, float far)
{
    float y = 1 / tanf(fovy * 0.5f), x = y / aspect, z = far / (near - far);
    return (simd_float4x4){ { { x, 0, 0, 0 }, { 0, y, 0, 0 }, { 0, 0, z, -1 }, { 0, 0, z * near, 0 } } };
}

static simd_float4x4 rotation(float angle, simd_float3 axis)
{
    axis = simd_normalize(axis);
    float c = cosf(angle), s = sinf(angle), t = 1 - c, x = axis.x, y = axis.y, z = axis.z;
    return (simd_float4x4){ { { t * x * x + c, t * x * y + z * s, t * x * z - y * s, 0 },
                              { t * x * y - z * s, t * y * y + c, t * y * z + x * s, 0 },
                              { t * x * z + y * s, t * y * z - x * s, t * z * z + c, 0 },
                              { 0, 0, 0, 1 } } };
}

static simd_float4x4 translation(float x, float y, float z)
{
    simd_float4x4 m = matrix_identity_float4x4;
    m.columns[3] = (simd_float4){ x, y, z, 1 };
    return m;
}

@interface SceneController : UIViewController <MTKViewDelegate>
@property (copy) NSArray<NSString *> *names;      // one scene, or the tour
@property (copy) void (^done)(NSString *summary);
@end

@implementation SceneController {
    MTKView *_view;
    UILabel *_label;
    id<MTLCommandQueue> _queue;
    NSMutableDictionary<NSString *, id> *_pipes;
    id<MTLDepthStencilState> _depth;
    id<MTLBuffer> _tri, _cube;
    id<MTLTexture> _checker, _offscreen, _msaa, _mandel, _depthTex;
    id<MTLSamplerState> _sampler;
    NSUInteger _index, _frames, _gpuErrors;
    CFTimeInterval _start, _sceneStart, _fpsStart;
    double _fps;
    NSMutableArray<NSString *> *_results;
    NSString *_error;
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    g_device = g_device ?: MTLCreateSystemDefaultDevice();
    _results = [NSMutableArray new];
    _pipes = [NSMutableDictionary new];
    _view = [[MTKView alloc] initWithFrame:self.view.bounds device:g_device];
    _view.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    _view.colorPixelFormat = MTLPixelFormatBGRA8Unorm;
    _view.depthStencilPixelFormat = MTLPixelFormatDepth32Float;
    _view.clearColor = MTLClearColorMake(0.05, 0.05, 0.1, 1);
    _view.preferredFramesPerSecond = 60;
    _view.delegate = self;
    [self.view addSubview:_view];
    _label = [[UILabel alloc] initWithFrame:CGRectMake(16, 60, self.view.bounds.size.width - 32, 90)];
    _label.numberOfLines = 0;
    _label.textColor = UIColor.whiteColor;
    _label.font = [UIFont monospacedSystemFontOfSize:15 weight:UIFontWeightSemibold];
    _label.shadowColor = UIColor.blackColor;
    _label.shadowOffset = CGSizeMake(1, 1);
    [self.view addSubview:_label];
    UIButton *close = [UIButton buttonWithType:UIButtonTypeSystem];
    [close setTitle:@"Fermer" forState:UIControlStateNormal];
    close.titleLabel.font = [UIFont boldSystemFontOfSize:20];
    close.frame = CGRectMake(self.view.bounds.size.width - 120, self.view.bounds.size.height - 110, 100, 50);
    close.autoresizingMask = UIViewAutoresizingFlexibleLeftMargin | UIViewAutoresizingFlexibleTopMargin;
    [close addTarget:self action:@selector(finish) forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:close];
    _queue = [g_device newCommandQueue];
    if (!g_device) {
        _error = @"pas de GPU Metal (MTLCreateSystemDefaultDevice = nil)";
    } else if (!library()) {
        _error = [@"compilation des shaders : " stringByAppendingString:g_library_error];
    } else {
        [self makeResources];
    }
    _start = _sceneStart = _fpsStart = CACurrentMediaTime();
    if (_error) {
        _label.text = _error;
        NSLog(@"B2LDIAG GPU | %@", _error);
    }
}

- (id<MTLRenderPipelineState>)pipe:(NSString *)key vertex:(NSString *)v fragment:(NSString *)f blend:(BOOL)blend
                            depth:(BOOL)depth samples:(NSUInteger)samples
{
    if (_pipes[key]) {
        return _pipes[key] == NSNull.null ? nil : _pipes[key];
    }
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [g_library newFunctionWithName:v];
    d.fragmentFunction = [g_library newFunctionWithName:f];
    d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    d.depthAttachmentPixelFormat = depth ? MTLPixelFormatDepth32Float : MTLPixelFormatInvalid;
    d.rasterSampleCount = samples;
    if (blend) {
        d.colorAttachments[0].blendingEnabled = YES;
        d.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
        d.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        d.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
        d.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    }
    NSError *error = nil;
    id<MTLRenderPipelineState> p = d.vertexFunction && d.fragmentFunction ? [g_device newRenderPipelineStateWithDescriptor:d error:&error] : nil;
    if (!p) {
        _error = [NSString stringWithFormat:@"pipeline %@ : %@", key, error.localizedDescription ?: @"fonction absente"];
        NSLog(@"B2LDIAG GPU | %@", _error);
    }
    _pipes[key] = p ?: (id)NSNull.null;
    return p;
}

- (void)makeResources
{
    ColorVertex tri[3] = { { { 0, 0.6f }, { 1, 0.2f, 0.2f, 1 } }, { { -0.55f, -0.4f }, { 0.2f, 1, 0.2f, 1 } },
                           { { 0.55f, -0.4f }, { 0.2f, 0.4f, 1, 1 } } };
    _tri = [g_device newBufferWithBytes:tri length:sizeof(tri) options:MTLResourceStorageModeShared];

    CubeVertex cube[36];
    simd_float3 n[6] = { { 0, 0, 1 }, { 0, 0, -1 }, { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 } };
    simd_float4 col[6] = { { 1, 0.3f, 0.3f, 1 }, { 0.3f, 1, 0.3f, 1 }, { 0.3f, 0.3f, 1, 1 },
                           { 1, 1, 0.3f, 1 }, { 1, 0.3f, 1, 1 }, { 0.3f, 1, 1, 1 } };
    int k = 0;
    for (int f = 0; f < 6; f++) {
        simd_float3 a = n[f], u = fabsf(a.y) > 0.5f ? (simd_float3){ 1, 0, 0 } : (simd_float3){ 0, 1, 0 };
        simd_float3 v = simd_cross(a, u);
        simd_float3 c[4] = { a - u - v, a + u - v, a + u + v, a - u + v };
        int idx[6] = { 0, 1, 2, 0, 2, 3 };
        for (int i = 0; i < 6; i++) {
            cube[k++] = (CubeVertex){ c[idx[i]] * 0.5f, a, col[f] };
        }
    }
    _cube = [g_device newBufferWithBytes:cube length:sizeof(cube) options:MTLResourceStorageModeShared];

    MTLDepthStencilDescriptor *dd = [MTLDepthStencilDescriptor new];
    dd.depthCompareFunction = MTLCompareFunctionLess;
    dd.depthWriteEnabled = YES;
    _depth = [g_device newDepthStencilStateWithDescriptor:dd];

    const int size = 256;
    uint32_t *pixels = malloc(size * size * 4);
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            BOOL on = ((x / 32) + (y / 32)) & 1;
            pixels[y * size + x] = on ? 0xff3fa0ff : (0xff000000 | (uint32_t)(x << 16) | (uint32_t)(y << 8) | 0x40);
        }
    }
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                  width:size height:size mipmapped:NO];
    _checker = [g_device newTextureWithDescriptor:td];
    [_checker replaceRegion:MTLRegionMake2D(0, 0, size, size) mipmapLevel:0 withBytes:pixels bytesPerRow:size * 4];
    free(pixels);

    MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
    sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterLinear;
    sd.sAddressMode = sd.tAddressMode = MTLSamplerAddressModeRepeat;
    _sampler = [g_device newSamplerStateWithDescriptor:sd];

    MTLTextureDescriptor *md = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                  width:360 height:760 mipmapped:NO];
    md.usage = MTLTextureUsageShaderWrite | MTLTextureUsageShaderRead;
    _mandel = [g_device newTextureWithDescriptor:md];
}

- (NSString *)scene
{
    return _index < _names.count ? _names[_index] : nil;
}

- (void)mtkView:(MTKView *)view drawableSizeWillChange:(CGSize)size
{
    _offscreen = _msaa = nil;
}

- (void)drawInMTKView:(MTKView *)view
{
    NSString *scene = self.scene;
    CFTimeInterval now = CACurrentMediaTime();
    if (_error || !scene || !view.currentDrawable) {
        return;
    }
    _frames++;
    if (now - _fpsStart >= 1) {
        _fps = _frames / (now - _fpsStart);
        _frames = 0;
        _fpsStart = now;
    }
    double sceneSeconds = now - _sceneStart;
    _label.text = [NSString stringWithFormat:@"%@\n%.1f i/s   %.1f ms   erreurs GPU %lu\n%@", scene_title(scene), _fps,
                   _fps > 0 ? 1000 / _fps : 0, (unsigned long)_gpuErrors, g_device.name];
    if (_names.count > 1 && sceneSeconds > 4) {
        [self logScene];
        _index++;
        _sceneStart = _fpsStart = now;
        _frames = 0;
        _fps = 0;
        if (!self.scene) {
            [self finish];
        }
        return;
    }

    CGSize ds = view.drawableSize;
    Uniforms u = { .time = (float)(now - _start), .aspect = (float)(ds.width / ds.height) };
    simd_float4x4 model = simd_mul(rotation(u.time * 0.9f, (simd_float3){ 1, 1, 0 }), rotation(u.time * 0.5f, (simd_float3){ 0, 1, 0 }));
    u.model = model;
    u.mvp = simd_mul(perspective(1.0f, u.aspect, 0.1f, 100), simd_mul(translation(0, 0, -2.6f), model));

    id<MTLCommandBuffer> cb = [_queue commandBuffer];
    __weak SceneController *weakSelf = self;
    [cb addCompletedHandler:^(id<MTLCommandBuffer> b) {
        if (b.status == MTLCommandBufferStatusError) {
            SceneController *s = weakSelf;
            if (s && s->_gpuErrors++ < 3) {
                NSLog(@"B2LDIAG GPU | %@: command buffer error: %@", scene, b.error.localizedDescription);
            }
        }
    }];
    MTLRenderPassDescriptor *pass = view.currentRenderPassDescriptor;

    if ([scene isEqualToString:@"mandelbrot"]) {
        id<MTLComputePipelineState> cp = _pipes[@"mandel"];
        if (!cp) {
            NSError *e = nil;
            cp = [g_device newComputePipelineStateWithFunction:[g_library newFunctionWithName:@"mandel"] error:&e];
            if (!cp) {
                _error = [NSString stringWithFormat:@"compute mandel : %@", e.localizedDescription];
                NSLog(@"B2LDIAG GPU | %@", _error);
                return;
            }
            _pipes[@"mandel"] = cp;
        }
        id<MTLComputeCommandEncoder> ce = [cb computeCommandEncoder];
        [ce setComputePipelineState:cp];
        [ce setTexture:_mandel atIndex:0];
        [ce setBytes:&u length:sizeof(u) atIndex:1];
        [ce dispatchThreadgroups:MTLSizeMake((360 + 15) / 16, (760 + 15) / 16, 1) threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
        [ce endEncoding];
    }

    if ([scene isEqualToString:@"offscreen"]) {
        if (!_offscreen) {
            MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                        width:(NSUInteger)ds.width / 2 height:(NSUInteger)ds.height / 2 mipmapped:NO];
            td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
            td.storageMode = MTLStorageModePrivate;
            _offscreen = [g_device newTextureWithDescriptor:td];
        }
        MTLRenderPassDescriptor *op = [MTLRenderPassDescriptor renderPassDescriptor];
        op.colorAttachments[0].texture = _offscreen;
        op.colorAttachments[0].loadAction = MTLLoadActionDontCare;
        op.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> oe = [cb renderCommandEncoderWithDescriptor:op];
        id<MTLRenderPipelineState> pp = [self pipe:@"plasma" vertex:@"full_vertex" fragment:@"plasma_fragment" blend:NO depth:NO samples:1];
        if (pp) {
            [oe setRenderPipelineState:pp];
            [oe setFragmentBytes:&u length:sizeof(u) atIndex:1];
            [oe drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        }
        [oe endEncoding];
    }

    BOOL msaa = [scene isEqualToString:@"msaa"];
    if (msaa) {
        if (![g_device supportsTextureSampleCount:4]) {
            _error = @"MSAA 4x non pris en charge par ce GPU";
            NSLog(@"B2LDIAG GPU | %@", _error);
            return;
        }
        if (!_msaa) {
            MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                        width:(NSUInteger)ds.width height:(NSUInteger)ds.height mipmapped:NO];
            td.textureType = MTLTextureType2DMultisample;
            td.sampleCount = 4;
            td.usage = MTLTextureUsageRenderTarget;
            td.storageMode = MTLStorageModePrivate;
            _msaa = [g_device newTextureWithDescriptor:td];
        }
        pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = _msaa;
        pass.colorAttachments[0].resolveTexture = view.currentDrawable.texture;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].clearColor = view.clearColor;
        pass.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
    }

    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass];
    id<MTLRenderPipelineState> p = nil;
    if ([scene isEqualToString:@"triangle"] || msaa) {
        p = msaa ? [self pipe:@"tri4" vertex:@"tri_vertex" fragment:@"color_fragment" blend:NO depth:NO samples:4]
                 : [self pipe:@"tri" vertex:@"tri_vertex" fragment:@"color_fragment" blend:NO depth:YES samples:1];
        if (p) {
            [e setRenderPipelineState:p];
            [e setVertexBuffer:_tri offset:0 atIndex:0];
            [e setVertexBytes:&u length:sizeof(u) atIndex:1];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        }
    } else if ([scene isEqualToString:@"texture"]) {
        p = [self pipe:@"quad" vertex:@"quad_vertex" fragment:@"quad_fragment" blend:NO depth:YES samples:1];
        if (p) {
            [e setRenderPipelineState:p];
            [e setVertexBytes:&u length:sizeof(u) atIndex:1];
            [e setFragmentTexture:_checker atIndex:0];
            [e setFragmentSamplerState:_sampler atIndex:0];
            [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
        }
    } else if ([scene isEqualToString:@"cube"]) {
        p = [self pipe:@"cube" vertex:@"cube_vertex" fragment:@"cube_fragment" blend:NO depth:YES samples:1];
        if (p) {
            [e setRenderPipelineState:p];
            [e setDepthStencilState:_depth];
            [e setCullMode:MTLCullModeBack];
            [e setFrontFacingWinding:MTLWindingCounterClockwise];
            [e setVertexBuffer:_cube offset:0 atIndex:0];
            [e setVertexBytes:&u length:sizeof(u) atIndex:1];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:36];
        }
    } else if ([scene isEqualToString:@"plasma"]) {
        p = [self pipe:@"plasmad" vertex:@"full_vertex" fragment:@"plasma_fragment" blend:NO depth:YES samples:1];
        if (p) {
            [e setRenderPipelineState:p];
            [e setFragmentBytes:&u length:sizeof(u) atIndex:1];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        }
    } else if ([scene isEqualToString:@"particles"]) {
        p = [self pipe:@"particles" vertex:@"particle_vertex" fragment:@"particle_fragment" blend:YES depth:YES samples:1];
        if (p) {
            [e setRenderPipelineState:p];
            [e setVertexBytes:&u length:sizeof(u) atIndex:1];
            [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:20000];
        }
    } else if ([scene isEqualToString:@"blend"]) {
        p = [self pipe:@"blend" vertex:@"disc_vertex" fragment:@"disc_fragment" blend:YES depth:YES samples:1];
        if (p) {
            [e setRenderPipelineState:p];
            [e setVertexBytes:&u length:sizeof(u) atIndex:1];
            [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:3];
        }
    } else if ([scene isEqualToString:@"offscreen"]) {
        p = [self pipe:@"post" vertex:@"full_vertex" fragment:@"post_fragment" blend:NO depth:YES samples:1];
        if (p) {
            [e setRenderPipelineState:p];
            [e setFragmentTexture:_offscreen atIndex:0];
            [e setFragmentSamplerState:_sampler atIndex:0];
            [e setFragmentBytes:&u length:sizeof(u) atIndex:1];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        }
    } else if ([scene isEqualToString:@"mandelbrot"]) {
        p = [self pipe:@"tex" vertex:@"full_vertex" fragment:@"tex_fragment" blend:NO depth:YES samples:1];
        if (p) {
            [e setRenderPipelineState:p];
            [e setFragmentTexture:_mandel atIndex:0];
            [e setFragmentSamplerState:_sampler atIndex:0];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        }
    }
    [e endEncoding];
    [cb presentDrawable:view.currentDrawable];
    [cb commit];
    if (_error) {
        _label.text = _error;
    }
}

- (void)logScene
{
    NSString *r = [NSString stringWithFormat:@"%@ : %@", self.scene,
                   _error ?: [NSString stringWithFormat:@"%.1f i/s, %lu erreurs GPU", _fps, (unsigned long)_gpuErrors]];
    NSLog(@"B2LDIAG GPU | scene %@", r);
    [_results addObject:r];
    _error = nil;
    _gpuErrors = 0;
}

- (void)finish
{
    if (self.scene && _results.count <= _index) {
        [self logScene];
    }
    _view.paused = YES;
    void (^done)(NSString *) = self.done;
    self.done = nil;
    NSString *summary = [_results componentsJoinedByString:@" ; "];
    [self dismissViewControllerAnimated:YES completion:^{
        if (done) {
            done(summary);
        }
    }];
}
@end

#pragma mark - OpenGL ES

@interface GLController : GLKViewController
@property (copy) void (^done)(NSString *summary);
@property double runFor;    // > 0: closes itself after this many seconds (the "all" run)
@end

@implementation GLController {
    EAGLContext *_context;
    GLuint _program, _vbo;
    GLint _angle;
    UILabel *_label;
    CFTimeInterval _start, _fpsStart;
    NSUInteger _frames;
    double _fps;
    NSString *_info, *_error;
}

static GLuint gl_shader(GLenum type, const char *source, NSString **error)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &source, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = { 0 };
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        *error = [NSString stringWithFormat:@"shader GLSL : %s", log];
    }
    return s;
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    _context = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES3] ?: [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES2];
    GLKView *view = (GLKView *)self.view;
    view.context = _context;
    self.preferredFramesPerSecond = 60;
    _label = [[UILabel alloc] initWithFrame:CGRectMake(16, 60, self.view.bounds.size.width - 32, 110)];
    _label.numberOfLines = 0;
    _label.textColor = UIColor.whiteColor;
    _label.font = [UIFont monospacedSystemFontOfSize:14 weight:UIFontWeightSemibold];
    [self.view addSubview:_label];
    UIButton *close = [UIButton buttonWithType:UIButtonTypeSystem];
    [close setTitle:@"Fermer" forState:UIControlStateNormal];
    close.titleLabel.font = [UIFont boldSystemFontOfSize:20];
    close.frame = CGRectMake(self.view.bounds.size.width - 120, self.view.bounds.size.height - 110, 100, 50);
    [close addTarget:self action:@selector(finish) forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:close];
    _start = _fpsStart = CACurrentMediaTime();
    if (!_context || ![EAGLContext setCurrentContext:_context]) {
        _error = @"pas de contexte OpenGL ES";
        _label.text = _error;
        NSLog(@"B2LDIAG OpenGL ES | %@", _error);
        return;
    }
    _info = [NSString stringWithFormat:@"%s | %s | GLSL %s", glGetString(GL_RENDERER), glGetString(GL_VERSION),
             glGetString(GL_SHADING_LANGUAGE_VERSION)];
    NSLog(@"B2LDIAG OpenGL ES | context ES%lu: %@", (unsigned long)_context.API, _info);
    NSString *err = nil;
    const char *vs = "attribute vec2 pos; attribute vec3 col; uniform float angle; varying vec3 v;\n"
                     "void main() { float c = cos(angle), s = sin(angle);\n"
                     " gl_Position = vec4(c * pos.x - s * pos.y, s * pos.x + c * pos.y, 0.0, 1.0); v = col; }\n";
    const char *fs = "precision mediump float; varying vec3 v; void main() { gl_FragColor = vec4(v, 1.0); }\n";
    GLuint a = gl_shader(GL_VERTEX_SHADER, vs, &err), b = gl_shader(GL_FRAGMENT_SHADER, fs, &err);
    _program = glCreateProgram();
    glAttachShader(_program, a);
    glAttachShader(_program, b);
    glBindAttribLocation(_program, 0, "pos");
    glBindAttribLocation(_program, 1, "col");
    glLinkProgram(_program);
    GLint linked = 0;
    glGetProgramiv(_program, GL_LINK_STATUS, &linked);
    if (err || !linked) {
        _error = err ?: @"programme GLSL non lié";
        NSLog(@"B2LDIAG OpenGL ES | %@", _error);
        return;
    }
    _angle = glGetUniformLocation(_program, "angle");
    GLfloat data[] = { 0, 0.5f, 1, 0.3f, 0.3f, -0.45f, -0.35f, 0.3f, 1, 0.3f, 0.45f, -0.35f, 0.3f, 0.3f, 1 };
    glGenBuffers(1, &_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, _vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(data), data, GL_STATIC_DRAW);
}

- (void)glkView:(GLKView *)view drawInRect:(CGRect)rect
{
    CFTimeInterval now = CACurrentMediaTime();
    if (++_frames, now - _fpsStart >= 1) {
        _fps = _frames / (now - _fpsStart);
        _frames = 0;
        _fpsStart = now;
    }
    if (self.runFor > 0 && now - _start > self.runFor) {
        [self finish];
        return;
    }
    glClearColor(0.1f, 0.05f, 0.15f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (_error) {
        _label.text = _error;
        return;
    }
    glUseProgram(_program);
    glUniform1f(_angle, (float)(now - _start));
    glBindBuffer(GL_ARRAY_BUFFER, _vbo);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat), 0);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat), (void *)(2 * sizeof(GLfloat)));
    glDrawArrays(GL_TRIANGLES, 0, 3);
    GLenum ge = glGetError();
    _label.text = [NSString stringWithFormat:@"OpenGL ES : triangle animé\n%.1f i/s   glGetError 0x%x\n%@", _fps, ge, _info];
}

- (void)finish
{
    self.paused = YES;
    void (^done)(NSString *) = self.done;
    self.done = nil;
    NSString *summary = _error ?: [NSString stringWithFormat:@"%.1f i/s, %@", _fps, _info];
    [self dismissViewControllerAnimated:YES completion:^{
        if (done) {
            done(summary);
        }
    }];
}
@end


#pragma mark - Liquid Glass

// N glass panes (UIGlassEffect, iOS 26) moved every frame over moving colours, 4 s a level; then the same with a plain
// blur. The frame time is the main thread's display link: a render server that cannot keep up holds the commits back.
@interface GlassController : UIViewController
@property (copy) void (^done)(NSString *summary);
@end

@implementation GlassController {
    CADisplayLink *_link;
    NSMutableArray<UIView *> *_blobs, *_panes;
    UILabel *_label;
    NSArray<NSArray *> *_levels;    // @[ count, blur? ]
    NSUInteger _level, _frames;
    CFTimeInterval _start, _levelStart, _last, _worst;
    NSMutableArray<NSString *> *_results;
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    _results = [NSMutableArray new];
    _blobs = [NSMutableArray new];
    _panes = [NSMutableArray new];
    _levels = @[ @[ @1, @NO ], @[ @5, @NO ], @[ @15, @NO ], @[ @30, @NO ], @[ @15, @YES ] ];
    NSArray *colors = @[ UIColor.systemRedColor, UIColor.systemOrangeColor, UIColor.systemYellowColor,
                         UIColor.systemGreenColor, UIColor.systemBlueColor, UIColor.systemPurpleColor ];
    for (NSUInteger i = 0; i < colors.count; i++) {
        UIView *b = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 260, 260)];
        b.backgroundColor = colors[i];
        b.layer.cornerRadius = 130;
        [self.view addSubview:b];
        [_blobs addObject:b];
    }
    for (int i = 0; i < 8; i++) {
        UILabel *t = [[UILabel alloc] initWithFrame:CGRectMake(20, 120 + i * 80, 400, 60)];
        t.text = @"Liquid Glass ✦ B2L";
        t.font = [UIFont boldSystemFontOfSize:40];
        t.textColor = UIColor.whiteColor;
        [self.view addSubview:t];
    }
    _label = [[UILabel alloc] initWithFrame:CGRectMake(16, 50, self.view.bounds.size.width - 32, 60)];
    _label.numberOfLines = 0;
    _label.font = [UIFont monospacedSystemFontOfSize:15 weight:UIFontWeightBold];
    _label.textColor = UIColor.whiteColor;
    _label.backgroundColor = [UIColor colorWithWhite:0 alpha:0.5];
    [self.view addSubview:_label];
    _link = [CADisplayLink displayLinkWithTarget:self selector:@selector(frame:)];
    _link.preferredFrameRateRange = CAFrameRateRangeMake(60, 60, 60);
    [_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    _start = CACurrentMediaTime();
    [self setLevel:0];
}

- (void)setLevel:(NSUInteger)level
{
    for (UIView *v in _panes) {
        [v removeFromSuperview];
    }
    [_panes removeAllObjects];
    _level = level;
    if (level >= _levels.count) {
        return;
    }
    NSUInteger n = [_levels[level][0] unsignedIntegerValue];
    BOOL blur = [_levels[level][1] boolValue];
    for (NSUInteger i = 0; i < n; i++) {
        UIVisualEffect *effect = blur ? [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemMaterial] : [UIGlassEffect new];
        UIVisualEffectView *v = [[UIVisualEffectView alloc] initWithEffect:effect];
        v.frame = CGRectMake(0, 0, 150, 110);
        v.layer.cornerRadius = 40;
        v.clipsToBounds = YES;
        [self.view insertSubview:v belowSubview:_label];
        [_panes addObject:v];
    }
    _frames = 0;
    _worst = 0;
    _levelStart = _last = CACurrentMediaTime();
}

- (void)frame:(CADisplayLink *)link
{
    CFTimeInterval now = CACurrentMediaTime(), dt = now - _last;
    _last = now;
    if (_frames++ > 0) {
        _worst = MAX(_worst, dt);
    }
    CGSize size = self.view.bounds.size;
    float t = (float)(now - _start);
    [_blobs enumerateObjectsUsingBlock:^(UIView *b, NSUInteger i, BOOL *stop) {
        b.center = CGPointMake(size.width * (0.5f + 0.4f * sinf(t * (0.5f + i * 0.13f) + i)),
                               size.height * (0.5f + 0.4f * cosf(t * (0.4f + i * 0.11f) + i * 2)));
    }];
    [_panes enumerateObjectsUsingBlock:^(UIView *v, NSUInteger i, BOOL *stop) {
        v.center = CGPointMake(size.width * (0.5f + 0.38f * sinf(t * 0.9f + i * 0.7f)),
                               size.height * (0.5f + 0.4f * sinf(t * 0.6f + i * 1.3f)));
    }];
    double seconds = now - _levelStart;
    if (_level < _levels.count) {
        NSUInteger n = [_levels[_level][0] unsignedIntegerValue];
        NSString *kind = [_levels[_level][1] boolValue] ? @"flou classique" : @"Liquid Glass";
        _label.text = [NSString stringWithFormat:@"%@ : %lu éléments\n%.1f i/s, pire image %.0f ms", kind, (unsigned long)n,
                       _frames / MAX(seconds, 0.001), _worst * 1000];
        if (seconds > 4) {
            NSString *r = [NSString stringWithFormat:@"%@ x%lu : %.1f i/s, pire %.0f ms", kind, (unsigned long)n,
                           _frames / seconds, _worst * 1000];
            NSLog(@"B2LDIAG Liquid Glass | %@", r);
            [_results addObject:r];
            [self setLevel:_level + 1];
            if (_level >= _levels.count) {
                [self finish];
            }
        }
    }
}

- (void)finish
{
    [_link invalidate];
    void (^done)(NSString *) = self.done;
    self.done = nil;
    NSString *summary = [_results componentsJoinedByString:@" ; "];
    [self dismissViewControllerAnimated:YES completion:^{
        if (done) {
            done(summary);
        }
    }];
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event
{
    [self finish];
}
@end

#pragma mark - UI perf

// What the interface costs in everyday use. Phases like a user's: still, a list and a Settings-like list scrolled, real
// finger swipes (sent by
// b2l-usb.py uiperf when the "doigt" line shows), push/pop, sheets, springs, typing. Each phase logs its frame rate, the
// load of each core, the processes that used the CPU and the ones messaged most (the services called), from proc_pidinfo.
// An app reads only its own user's processes (proc_pidinfo's same-user rule): what root daemons, the kernel and the
// interrupts used shows as "reste" (the cores' busy time minus the processes read).
struct b2l_taskinfo {   // struct proc_taskinfo of xnu's bsd/sys/proc_info.h (not in the iOS SDK)
    uint64_t vsize, rsize, user, sys, threads_user, threads_sys;
    int32_t policy, faults, pageins, cow, sent, received, mach_calls, unix_calls, csw, threads, running, priority;
};
int proc_listallpids(void *buffer, int size);
int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int size);
int proc_name(int pid, void *buffer, uint32_t size);
#define B2L_PROC_PIDTASKINFO 4

@interface PerfSnap : NSObject
@property NSMutableDictionary<NSNumber *, NSData *> *tasks;
@property NSData *cpus;   // processor_cpu_load_info_data_t, one per core
@property int pids;
@end

@implementation PerfSnap
+ (PerfSnap *)now
{
    PerfSnap *s = [PerfSnap new];
    s.tasks = [NSMutableDictionary new];
    static int pids[4096];
    int n = proc_listallpids(pids, sizeof(pids));
    s.pids = MAX(n, 0);
    for (int i = 0; i < n; i++) {
        struct b2l_taskinfo t;
        if (proc_pidinfo(pids[i], B2L_PROC_PIDTASKINFO, 0, &t, sizeof(t)) == sizeof(t)) {
            s.tasks[@(pids[i])] = [NSData dataWithBytes:&t length:sizeof(t)];
        }
    }
    natural_t count = 0;
    processor_info_array_t info = NULL;
    mach_msg_type_number_t size = 0;
    if (host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &count, &info, &size) == KERN_SUCCESS) {
        s.cpus = [NSData dataWithBytes:info length:size * sizeof(integer_t)];
        vm_deallocate(mach_task_self(), (vm_address_t)info, size * sizeof(integer_t));
    }
    return s;
}
@end

// b2ldiag://uiperf?sc: the kernel counts backboardd's syscalls and messages during each phase and prints them at its end
// (kern.redwood.b2l_sc, B1L-0383; costs one user backtrace a call, so the frame rates are a little lower)
static BOOL g_census;
static void census(int on)
{
    if (g_census) {
        sysctlbyname("kern.redwood.b2l_sc", NULL, NULL, &on, sizeof(on));
    }
}

// the frames the screen really showed (kernel B1L-0382); -1 on an older kernel
static long screen_frames(void)
{
    unsigned v = 0;
    size_t n = sizeof(v);
    return sysctlbyname("kern.redwood.b2l_fb_swaps", &v, &n, NULL, 0) == 0 ? (long)v : -1;
}

static double mach_ms(uint64_t t)
{
    static mach_timebase_info_data_t tb;
    if (tb.denom == 0) {
        mach_timebase_info(&tb);
    }
    return (double)t * tb.numer / tb.denom / 1e6;
}

// the lines of one phase: the cores, the processes that used the CPU, the ones messaged most
static NSArray<NSString *> *perf_report(PerfSnap *a, PerfSnap *b, double seconds)
{
    NSMutableArray<NSArray *> *rows = [NSMutableArray new];   // name, cpu ms, csw, received, sent, syscalls
    double readable = 0;
    for (NSNumber *pid in b.tasks) {
        NSData *d0 = a.tasks[pid];
        if (!d0) {
            continue;   // shortcut: a process started during the phase is left out; count it from 0 if that matters
        }
        const struct b2l_taskinfo *t0 = d0.bytes, *t1 = b.tasks[pid].bytes;
        double ms = mach_ms((t1->user + t1->sys) - (t0->user + t0->sys));
        readable += ms;
        char name[64] = "?";
        proc_name(pid.intValue, name, sizeof(name));
        [rows addObject:@[ [NSString stringWithFormat:@"%s[%d]", name, pid.intValue], @(ms), @(t1->csw - t0->csw),
                           @(t1->received - t0->received), @(t1->sent - t0->sent),
                           @((t1->mach_calls - t0->mach_calls) + (t1->unix_calls - t0->unix_calls)) ]];
    }
    NSMutableArray<NSString *> *cores = [NSMutableArray new];
    double busy = 0;
    const processor_cpu_load_info_data_t *c0 = a.cpus.bytes, *c1 = b.cpus.bytes;
    NSUInteger ncpu = MIN(a.cpus.length, b.cpus.length) / sizeof(processor_cpu_load_info_data_t);
    for (NSUInteger i = 0; i < ncpu; i++) {
        uint32_t work = (c1[i].cpu_ticks[CPU_STATE_USER] - c0[i].cpu_ticks[CPU_STATE_USER]) +
                        (c1[i].cpu_ticks[CPU_STATE_SYSTEM] - c0[i].cpu_ticks[CPU_STATE_SYSTEM]) +
                        (c1[i].cpu_ticks[CPU_STATE_NICE] - c0[i].cpu_ticks[CPU_STATE_NICE]);
        uint32_t all = work + (c1[i].cpu_ticks[CPU_STATE_IDLE] - c0[i].cpu_ticks[CPU_STATE_IDLE]);
        double share = all ? (double)work / all : 0;
        busy += share * seconds * 1000;
        [cores addObject:[NSString stringWithFormat:@"%.0f", share * 100]];
    }
    NSMutableArray<NSString *> *lines = [NSMutableArray new];
    [lines addObject:[NSString stringWithFormat:@"cœurs %% : %@ ; occupés %.0f ms-cœur en %.1f s, processus lus %.0f ms "
                      "(%lu sur %d lisibles), reste %.0f ms (root, noyau, interruptions)",
                      [cores componentsJoinedByString:@" "], busy, seconds, readable, (unsigned long)b.tasks.count, b.pids,
                      MAX(busy - readable, 0)]];
    NSArray *byCpu = [rows sortedArrayUsingComparator:^NSComparisonResult(NSArray *x, NSArray *y) { return [y[1] compare:x[1]]; }];
    NSMutableArray<NSString *> *top = [NSMutableArray new];
    for (NSArray *r in [byCpu subarrayWithRange:NSMakeRange(0, MIN(byCpu.count, 10))]) {
        if ([r[1] doubleValue] >= 1) {
            [top addObject:[NSString stringWithFormat:@"%@ %.0f ms (%.0f %% d'un cœur, %@ commut., %@ appels sys)", r[0],
                            [r[1] doubleValue], [r[1] doubleValue] / (seconds * 10), r[2], r[5]]];
        }
    }
    [lines addObject:[@"CPU : " stringByAppendingString:[top componentsJoinedByString:@", "]]];
    NSArray *byMsg = [rows sortedArrayUsingComparator:^NSComparisonResult(NSArray *x, NSArray *y) { return [y[3] compare:x[3]]; }];
    [top removeAllObjects];
    for (NSArray *r in [byMsg subarrayWithRange:NSMakeRange(0, MIN(byMsg.count, 8))]) {
        if ([r[3] intValue] > 0) {
            [top addObject:[NSString stringWithFormat:@"%@ %@ reçus/%@ envoyés", r[0], r[3], r[4]]];
        }
    }
    [lines addObject:[@"appelés (messages Mach) : " stringByAppendingString:[top componentsJoinedByString:@", "]]];
    return lines;
}

@interface PerfDetailController : UIViewController
@property NSInteger item;
@end

@implementation PerfDetailController
- (void)viewDidLoad
{
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    self.title = [NSString stringWithFormat:@"Élément %ld", (long)self.item];
    UIImageView *image = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"photo.on.rectangle.angled"]];
    image.contentMode = UIViewContentModeScaleAspectFit;
    UILabel *text = [UILabel new];
    text.numberOfLines = 0;
    text.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    text.text = @"Une page comme celles des apps : une image, du texte sur plusieurs lignes et un bouton. Elle arrive et "
                @"repart à chaque pas de la phase navigation, pour mesurer le coût d'une transition.";
    UIButton *button = [UIButton buttonWithConfiguration:[UIButtonConfiguration filledButtonConfiguration] primaryAction:nil];
    [button setTitle:@"Action" forState:UIControlStateNormal];
    UIStackView *stack = [[UIStackView alloc] initWithArrangedSubviews:@[ image, text, button ]];
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 16;
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:stack];
    UILayoutGuide *g = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [image.heightAnchor constraintEqualToConstant:160], [stack.topAnchor constraintEqualToAnchor:g.topAnchor constant:20],
        [stack.leadingAnchor constraintEqualToAnchor:g.leadingAnchor constant:20],
        [stack.trailingAnchor constraintEqualToAnchor:g.trailingAnchor constant:-20] ]];
}
@end

@interface PerfListController : UITableViewController
@end

@implementation PerfListController
- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section
{
    return 600;
}

- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)ip
{
    static NSArray *symbols, *colors;
    if (!symbols) {
        symbols = @[ @"envelope.fill", @"photo.fill", @"music.note", @"heart.fill", @"star.fill", @"bell.fill",
                     @"map.fill", @"camera.fill", @"message.fill", @"calendar", @"cloud.sun.fill", @"gamecontroller.fill" ];
        colors = @[ UIColor.systemBlueColor, UIColor.systemGreenColor, UIColor.systemPinkColor, UIColor.systemRedColor,
                    UIColor.systemOrangeColor, UIColor.systemPurpleColor ];
    }
    UITableViewCell *c = [tableView dequeueReusableCellWithIdentifier:@"p"] ?:
                         [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:@"p"];
    NSUInteger i = (NSUInteger)ip.row;
    c.imageView.image = [UIImage systemImageNamed:symbols[i % symbols.count]];
    c.imageView.tintColor = colors[i % colors.count];
    c.textLabel.text = [NSString stringWithFormat:@"Élément %lu", (unsigned long)i];
    c.detailTextLabel.text = @"Un sous-titre gris, comme dans Réglages ou Mail";
    c.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    return c;
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)ip
{
    [tableView deselectRowAtIndexPath:ip animated:YES];
    PerfDetailController *d = [PerfDetailController new];
    d.item = ip.row;
    [self.navigationController pushViewController:d animated:YES];
}
@end

// a list like Settings: grouped, a coloured icon on each row (drawn once per kind, like iOS caches them), switches
static UIImage *settings_icon(NSUInteger i)
{
    static NSMutableDictionary<NSNumber *, UIImage *> *cache;
    static NSArray *symbols, *colors;
    if (!cache) {
        cache = [NSMutableDictionary new];
        symbols = @[ @"airplane", @"wifi", @"antenna.radiowaves.left.and.right", @"bell.badge.fill", @"speaker.wave.3.fill",
                     @"moon.fill", @"hourglass", @"gear", @"switch.2", @"textformat.size", @"sun.max.fill", @"photo.fill",
                     @"magnifyingglass", @"faceid", @"hand.raised.fill", @"battery.100" ];
        colors = @[ UIColor.systemOrangeColor, UIColor.systemBlueColor, UIColor.systemGreenColor, UIColor.systemRedColor,
                    UIColor.systemPinkColor, UIColor.systemIndigoColor, UIColor.systemPurpleColor, UIColor.systemGrayColor,
                    UIColor.systemGray2Color, UIColor.systemBlueColor, UIColor.systemCyanColor, UIColor.systemTealColor,
                    UIColor.systemGrayColor, UIColor.systemGreenColor, UIColor.systemBlueColor, UIColor.systemGreenColor ];
    }
    NSUInteger k = i % symbols.count;
    UIImage *image = cache[@(k)];
    if (!image) {
        UIGraphicsImageRenderer *r = [[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(29, 29)];
        image = [r imageWithActions:^(UIGraphicsImageRendererContext *c) {
            [colors[k] setFill];
            [[UIBezierPath bezierPathWithRoundedRect:CGRectMake(0, 0, 29, 29) cornerRadius:7] fill];
            UIImage *s = [[UIImage systemImageNamed:symbols[k] withConfiguration:[UIImageSymbolConfiguration
                configurationWithPointSize:15 weight:UIImageSymbolWeightSemibold]] imageWithTintColor:UIColor.whiteColor
                renderingMode:UIImageRenderingModeAlwaysOriginal];
            [s drawInRect:CGRectMake((29 - s.size.width) / 2, (29 - s.size.height) / 2, s.size.width, s.size.height)];
        }];
        cache[@(k)] = image;
    }
    return image;
}

@interface PerfSettingsController : UITableViewController
@end

@implementation PerfSettingsController
- (NSInteger)numberOfSectionsInTableView:(UITableView *)tableView
{
    return 30;
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section
{
    return 8;
}

- (NSString *)tableView:(UITableView *)tableView titleForHeaderInSection:(NSInteger)section
{
    return [NSString stringWithFormat:@"Groupe %ld", (long)section + 1];
}

- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)ip
{
    static NSArray *names;
    if (!names) {
        names = @[ @"Mode Avion", @"Wi-Fi", @"Données cellulaires", @"Notifications", @"Sons et vibrations", @"Concentration",
                   @"Temps d'écran", @"Général", @"Centre de contrôle", @"Affichage et luminosité", @"Fond d'écran",
                   @"Photos", @"Recherche", @"Face ID et code", @"Confidentialité", @"Batterie" ];
    }
    UITableViewCell *c = [tableView dequeueReusableCellWithIdentifier:@"s"] ?:
                         [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:@"s"];
    NSUInteger i = (NSUInteger)(ip.section * 8 + ip.row);
    c.imageView.image = settings_icon(i);
    c.textLabel.text = names[i % names.count];
    c.detailTextLabel.text = ip.row % 3 == 0 ? @"Activé" : nil;
    if (ip.row % 4 == 1) {
        UISwitch *s = [c.accessoryView isKindOfClass:UISwitch.class] ? (UISwitch *)c.accessoryView : [UISwitch new];
        s.on = (i / 4) % 2 == 0;
        c.accessoryView = s;
        c.accessoryType = UITableViewCellAccessoryNone;
    } else {
        c.accessoryView = nil;
        c.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    }
    return c;
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)ip
{
    [tableView deselectRowAtIndexPath:ip animated:YES];
    PerfDetailController *d = [PerfDetailController new];
    d.item = ip.section * 8 + ip.row;
    [self.navigationController pushViewController:d animated:YES];
}
@end

// a page like Calculator: coloured shapes behind (what the glass bends), a glass display and 20 glass buttons
static UIView *glass_page(CGRect frame, NSMutableArray<UIButton *> *buttons, NSUInteger seed)
{
    UIView *page = [[UIView alloc] initWithFrame:frame];
    page.backgroundColor = UIColor.blackColor;
    page.clipsToBounds = YES;
    CGFloat w = frame.size.width, h = frame.size.height;
    for (NSUInteger i = 0; i < 5; i++) {
        UIView *b = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 240, 240)];
        b.center = CGPointMake(w * (0.15 + 0.7 * ((i * 37 + seed * 11) % 10) / 10.0), h * (0.1 + 0.8 * i / 5.0));
        b.backgroundColor = [UIColor colorWithHue:((i + seed) % 5) / 5.0 saturation:0.8 brightness:0.9 alpha:1];
        b.layer.cornerRadius = 120;
        [page addSubview:b];
    }
    UIVisualEffectView *top = [[UIVisualEffectView alloc] initWithEffect:[UIGlassEffect new]];
    top.frame = CGRectMake(16, 110, w - 32, 150);
    top.layer.cornerRadius = 36;
    top.clipsToBounds = YES;
    [page addSubview:top];
    UILabel *display = [[UILabel alloc] initWithFrame:CGRectInset(top.bounds, 24, 10)];
    display.textAlignment = NSTextAlignmentRight;
    display.font = [UIFont systemFontOfSize:64 weight:UIFontWeightLight];
    display.textColor = UIColor.whiteColor;
    display.text = @"0";
    [top.contentView addSubview:display];
    NSArray *keys = @[ @"AC", @"±", @"%", @"÷", @"7", @"8", @"9", @"×", @"4", @"5", @"6", @"−", @"1", @"2", @"3", @"+",
                       @"0", @",", @"⌫", @"=" ];
    CGFloat side = (w - 16 * 5) / 4, y0 = h - 5 * (side + 16) - 40;
    __weak UILabel *weakDisplay = display;
    for (NSUInteger i = 0; i < keys.count; i++) {
        UIButtonConfiguration *cfg = i % 4 == 3 ? [UIButtonConfiguration prominentGlassButtonConfiguration]
                                                : [UIButtonConfiguration glassButtonConfiguration];
        cfg.attributedTitle = [[NSAttributedString alloc] initWithString:keys[i] attributes:@{
            NSFontAttributeName : [UIFont systemFontOfSize:32 weight:UIFontWeightMedium] }];
        cfg.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
        NSString *key = keys[i];
        UIButton *b = [UIButton buttonWithConfiguration:cfg primaryAction:[UIAction actionWithHandler:^(UIAction *a) {
            NSString *t = [weakDisplay.text isEqualToString:@"0"] ? key : [weakDisplay.text stringByAppendingString:key];
            weakDisplay.text = t.length > 9 ? [t substringFromIndex:t.length - 9] : t;
        }]];
        b.frame = CGRectMake(16 + (i % 4) * (side + 16), y0 + (i / 4) * (side + 16), side, side);
        [page addSubview:b];
        [buttons addObject:b];
    }
    return page;
}

@interface UIPerfController : UIViewController
@property (copy) void (^done)(NSString *summary);
@end

@implementation UIPerfController {
    UINavigationController *_nav;
    PerfListController *_list;
    PerfSettingsController *_settings;
    UIScrollView *_auto;   // scrolled by the display link in this phase (a fling's speed)
    BOOL _autoHorizontal;
    UIView *_overlay;      // the calculator or the glass pages
    NSMutableArray<UIButton *> *_buttons;
    UILabel *_label;
    CADisplayLink *_link;
    NSTimer *_timer;
    NSArray<NSArray *> *_phases;   // @[ name, seconds ]
    NSUInteger _phase, _frames, _missed, _step;
    CFTimeInterval _phaseStart, _last, _worst;
    PerfSnap *_snap;
    NSMutableArray<UIView *> *_cards;
    UITextView *_text;
    CGFloat _offsetAtStart;
    long _shown;   // screen_frames() at the phase's start
    NSMutableArray<NSString *> *_results;
    BOOL _finished;
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    _results = [NSMutableArray new];
    _cards = [NSMutableArray new];
    _list = [[PerfListController alloc] initWithStyle:UITableViewStylePlain];
    _list.title = @"UI perf";
    _settings = [[PerfSettingsController alloc] initWithStyle:UITableViewStyleInsetGrouped];
    _settings.title = @"Réglages";
    _settings.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"Arrêter"
        style:UIBarButtonItemStylePlain target:self action:@selector(stop)];
    _buttons = [NSMutableArray new];
    _list.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"Arrêter" style:UIBarButtonItemStylePlain
                                                                              target:self action:@selector(stop)];
    _nav = [[UINavigationController alloc] initWithRootViewController:_list];
    _nav.navigationBar.prefersLargeTitles = YES;
    [self addChildViewController:_nav];
    _nav.view.frame = self.view.bounds;
    _nav.view.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [self.view addSubview:_nav.view];
    [_nav didMoveToParentViewController:self];
    CGSize size = self.view.bounds.size;
    _label = [[UILabel alloc] initWithFrame:CGRectMake(16, size.height - 160, size.width - 32, 64)];
    _label.autoresizingMask = UIViewAutoresizingFlexibleTopMargin | UIViewAutoresizingFlexibleWidth;
    _label.numberOfLines = 0;
    _label.font = [UIFont monospacedSystemFontOfSize:15 weight:UIFontWeightBold];
    _label.textColor = UIColor.whiteColor;
    _label.backgroundColor = [UIColor colorWithWhite:0 alpha:0.6];
    [self.view addSubview:_label];
    _phases = @[ @[ @"repos", @4 ], @[ @"liste", @8 ], @[ @"réglages", @10 ], @[ @"doigt", @10 ], @[ @"navigation", @8 ],
                 @[ @"feuille", @8 ], @[ @"ressorts", @8 ], @[ @"calculatrice", @10 ], @[ @"pages verre", @10 ],
                 @[ @"saisie", @8 ] ];
    _link = [CADisplayLink displayLinkWithTarget:self selector:@selector(frame:)];
    _link.preferredFrameRateRange = CAFrameRateRangeMake(60, 60, 60);
    [_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    NSLog(@"B2LDIAG UI perf | start : %lu phases", (unsigned long)_phases.count);
    [self begin:0];
}

- (void)begin:(NSUInteger)phase
{
    _phase = phase;
    if (phase >= _phases.count) {
        [self finish];
        return;
    }
    NSString *name = _phases[phase][0];
    __weak UIPerfController *w = self;
    _step = 0;
    _auto = nil;
    _autoHorizontal = NO;
    if ([name isEqualToString:@"liste"]) {
        _auto = _list.tableView;
    } else if ([name isEqualToString:@"réglages"]) {
        [_nav setViewControllers:@[ _settings ] animated:NO];   // and kept for the phases after: the heavier list
        _auto = _settings.tableView;
    } else if ([name isEqualToString:@"calculatrice"]) {
        _overlay = glass_page(self.view.bounds, _buttons, 0);
        [self.view insertSubview:_overlay belowSubview:_label];
        _timer = [NSTimer scheduledTimerWithTimeInterval:0.1 repeats:YES block:^(NSTimer *t) { [w press]; }];
    } else if ([name isEqualToString:@"pages verre"]) {
        CGRect r = self.view.bounds;
        UIScrollView *pages = [[UIScrollView alloc] initWithFrame:r];
        for (NSUInteger i = 0; i < 6; i++) {
            [pages addSubview:glass_page(CGRectOffset(r, i * r.size.width, 0), _buttons, i)];
        }
        pages.contentSize = CGSizeMake(r.size.width * 6, r.size.height);
        _overlay = pages;
        [self.view insertSubview:_overlay belowSubview:_label];
        _auto = pages;
        _autoHorizontal = YES;
    } else if ([name isEqualToString:@"doigt"]) {
        [[self rootTable] setContentOffset:CGPointMake(0, 3000) animated:NO];   // room to swipe both ways
        NSLog(@"B2LDIAG UI perf | doigt : glissés maintenant (b2l-usb.py uiperf les envoie)");
    } else if ([name isEqualToString:@"navigation"]) {
        _timer = [NSTimer scheduledTimerWithTimeInterval:0.7 repeats:YES block:^(NSTimer *t) { [w navigate]; }];
    } else if ([name isEqualToString:@"feuille"]) {
        _timer = [NSTimer scheduledTimerWithTimeInterval:0.9 repeats:YES block:^(NSTimer *t) { [w sheet]; }];
    } else if ([name isEqualToString:@"ressorts"]) {
        for (int i = 0; i < 16; i++) {
            UIView *c = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 150, 90)];
            c.center = CGPointMake(self.view.bounds.size.width / 2, self.view.bounds.size.height / 2);
            c.backgroundColor = [UIColor colorWithHue:i / 16.0 saturation:0.6 brightness:0.95 alpha:1];
            c.layer.cornerRadius = 18;
            c.layer.shadowOpacity = 0.3;
            c.layer.shadowRadius = 10;
            c.layer.shadowPath = [UIBezierPath bezierPathWithRoundedRect:c.bounds cornerRadius:18].CGPath;
            [self.view insertSubview:c belowSubview:_label];
            [_cards addObject:c];
        }
        [self springs];
        _timer = [NSTimer scheduledTimerWithTimeInterval:0.6 repeats:YES block:^(NSTimer *t) { [w springs]; }];
    } else if ([name isEqualToString:@"saisie"]) {
        _text = [[UITextView alloc] initWithFrame:CGRectMake(16, 140, self.view.bounds.size.width - 32, 300)];
        _text.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
        _text.layer.borderWidth = 1;
        _text.layer.borderColor = UIColor.systemGrayColor.CGColor;
        [self.view insertSubview:_text belowSubview:_label];
        [_text becomeFirstResponder];
        _timer = [NSTimer scheduledTimerWithTimeInterval:0.08 repeats:YES block:^(NSTimer *t) { [w type]; }];
    }
    _offsetAtStart = [self rootTable].contentOffset.y;
    _snap = [PerfSnap now];
    census(1);
    _shown = screen_frames();
    _frames = _missed = 0;
    _worst = 0;
    _phaseStart = _last = CACurrentMediaTime();
}

- (UITableView *)rootTable
{
    return ((UITableViewController *)_nav.viewControllers.firstObject).tableView;
}

- (void)press
{
    UIButton *b = _buttons[arc4random_uniform((uint32_t)_buttons.count)];
    b.highlighted = YES;
    [b sendActionsForControlEvents:UIControlEventPrimaryActionTriggered];
    after(0.08, ^{ b.highlighted = NO; });
}

- (void)navigate
{
    if (_nav.viewControllers.count > 1) {
        [_nav popViewControllerAnimated:YES];
    } else {
        PerfDetailController *d = [PerfDetailController new];
        d.item = (NSInteger)_step++;
        [_nav pushViewController:d animated:YES];
    }
}

- (void)sheet
{
    if (_nav.presentedViewController) {
        [_nav dismissViewControllerAnimated:YES completion:nil];
    } else {
        UINavigationController *s = [[UINavigationController alloc] initWithRootViewController:[PerfDetailController new]];
        s.modalPresentationStyle = UIModalPresentationPageSheet;
        [_nav presentViewController:s animated:YES completion:nil];
    }
}

- (void)springs
{
    CGSize size = self.view.bounds.size;
    for (UIView *c in _cards) {
        CGPoint to = CGPointMake(80 + arc4random_uniform((uint32_t)MAX(size.width - 160, 1)),
                                 160 + arc4random_uniform((uint32_t)MAX(size.height - 360, 1)));
        CGFloat angle = ((CGFloat)arc4random_uniform(60) - 30) * M_PI / 180;
        [UIView animateWithDuration:0.8 delay:0 usingSpringWithDamping:0.55 initialSpringVelocity:0.5 options:0 animations:^{
            c.center = to;
            c.transform = CGAffineTransformMakeRotation(angle);
        } completion:nil];
    }
}

- (void)type
{
    static NSString *sentence = @"Bonjour, ceci est un test de saisie au clavier pour mesurer le coût du texte. ";
    [_text insertText:[sentence substringWithRange:NSMakeRange(_step++ % sentence.length, 1)]];
}

- (void)frame:(CADisplayLink *)link
{
    CFTimeInterval now = CACurrentMediaTime(), dt = now - _last;
    _last = now;
    if (_frames++ > 0) {
        _worst = MAX(_worst, dt);
        long late = lround(dt * 60) - 1;   // the 60 Hz frames this one stood for
        if (late > 0) {
            _missed += (NSUInteger)late;
        }
    }
    if (_phase >= _phases.count) {
        return;
    }
    NSString *name = _phases[_phase][0];
    double seconds = now - _phaseStart;
    if (_auto) {   // a fling's speed in points per second, whatever the frame rate
        CGFloat step = 2400 * MIN(dt, 0.1);
        if (_autoHorizontal) {
            CGFloat x = _auto.contentOffset.x + step * 0.6;
            _auto.contentOffset = CGPointMake(x > _auto.contentSize.width - _auto.bounds.size.width ? 0 : x, 0);
        } else {
            CGFloat y = _auto.contentOffset.y + step;
            _auto.contentOffset = CGPointMake(0, y > _auto.contentSize.height - _auto.bounds.size.height ? 0 : y);
        }
    }
    if (_frames % 15 == 0) {   // the label costs a layout: four times a second, not every frame
        _label.text = [NSString stringWithFormat:@"UI perf : %@ (%lu/%lu)\n%.1f i/s, %lu manquées, pire %.0f ms", name,
                       (unsigned long)_phase + 1, (unsigned long)_phases.count, _frames / MAX(seconds, 0.001),
                       (unsigned long)_missed, _worst * 1000];
    }
    if (seconds > [_phases[_phase][1] doubleValue]) {
        [self endPhase];
        [self begin:_phase + 1];
    }
}

- (void)endPhase
{
    double seconds = CACurrentMediaTime() - _phaseStart;
    long shown = screen_frames();
    census(0);   // the kernel prints its table now, just before this phase's lines
    PerfSnap *now = [PerfSnap now];
    NSString *name = _phases[_phase][0];
    [_timer invalidate];
    _timer = nil;
    NSString *screen = shown >= 0 && _shown >= 0 ? [NSString stringWithFormat:@"écran %.1f i/s, ", (shown - _shown) / seconds]
                                                 : @"écran ? (noyau sans kern.redwood.b2l_fb_swaps), ";
    NSString *head = [NSString stringWithFormat:@"%@ : %@app %.1f i/s, %lu images manquées, pire %.0f ms", name, screen,
                      _frames / seconds, (unsigned long)_missed, _worst * 1000];
    if ([name isEqualToString:@"doigt"] && fabs([self rootTable].contentOffset.y - _offsetAtStart) < 1) {
        head = [head stringByAppendingString:@" (aucun glissé reçu)"];
    }
    NSLog(@"B2LDIAG UI perf | %@", head);
    for (NSString *l in perf_report(_snap, now, seconds)) {
        NSLog(@"B2LDIAG UI perf | %@ %@", name, l);
    }
    [_results addObject:head];
    for (UIView *c in _cards) {
        [c removeFromSuperview];
    }
    [_cards removeAllObjects];
    [_overlay removeFromSuperview];
    _overlay = nil;
    _auto = nil;
    [_buttons removeAllObjects];
    [_text resignFirstResponder];
    [_text removeFromSuperview];
    _text = nil;
    if (_nav.presentedViewController) {
        [_nav dismissViewControllerAnimated:NO completion:nil];
    }
    [_nav popToRootViewControllerAnimated:NO];
}

- (void)stop
{
    NSLog(@"B2LDIAG UI perf | arrêté à la phase %lu", (unsigned long)_phase + 1);
    [self finish];
}

- (void)finish
{
    if (_finished) {
        return;
    }
    _finished = YES;
    [_link invalidate];
    [_timer invalidate];
    void (^done)(NSString *) = self.done;
    self.done = nil;
    NSString *summary = [_results componentsJoinedByString:@" ; "];
    NSLog(@"B2LDIAG UI perf | end");
    [self.presentingViewController dismissViewControllerAnimated:YES completion:^{
        if (done) {
            done(summary);
        }
    }];
}
@end

#pragma mark - the list

static NSString *const kUIPerfTitle = @"Usage simulé : listes, Réglages, doigt, navigation, feuilles, ressorts, calculatrice et pages en verre, saisie (90 s)";

@interface DiagController : UITableViewController <CBCentralManagerDelegate>
- (void)runAll;
- (void)openScene:(NSString *)name;
- (void)openGL;
- (void)openUIPerf;
@end

@implementation DiagController {
    NSMutableArray<NSString *> *_sections;
    NSMutableDictionary<NSString *, NSMutableArray<Row *> *> *_rows;
    CMMotionManager *_motion;
    CMAltimeter *_altimeter;
    AVAudioEngine *_engine;
    CHHapticEngine *_haptics;
    CBCentralManager *_bt;
    Row *_btRow;
    NSMutableArray<Row *> *_queue;
    BOOL _running;
}

- (Row *)add:(NSString *)section title:(NSString *)title action:(void (^)(Row *row))action
{
    if (!_rows[section]) {
        [_sections addObject:section];
        _rows[section] = [NSMutableArray new];
    }
    Row *r = [Row new];
    r.section = section;
    r.title = title;
    r.action = action;
    [_rows[section] addObject:r];
    return r;
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    self.title = @"B2L Diag";
    g_table = self.tableView;
    _sections = [NSMutableArray new];
    _rows = [NSMutableDictionary new];
    _motion = [CMMotionManager new];
    __weak DiagController *w = self;

    [self add:@"Tout" title:@"Tout tester (sans toucher l'écran)" action:^(Row *r) { [w runAll]; }];

    [self add:@"Système" title:@"Appareil et iOS" action:^(Row *r) {
        struct utsname u;
        uname(&u);
        NSProcessInfo *pi = NSProcessInfo.processInfo;
        say(r, @"%s, %@, %lu cœurs, %.1f Go, allumé depuis %.0f min", u.machine, pi.operatingSystemVersionString,
            (unsigned long)pi.processorCount, pi.physicalMemory / 1073741824.0, pi.systemUptime / 60);
    }];
    [self add:@"Système" title:@"Température (état thermique)" action:^(Row *r) {
        NSArray *names = @[ @"normal", @"élevé", @"sérieux", @"critique" ];
        NSProcessInfoThermalState t = NSProcessInfo.processInfo.thermalState;
        say(r, @"%@, économie d'énergie %@", t < names.count ? names[t] : @"?",
            NSProcessInfo.processInfo.lowPowerModeEnabled ? @"oui" : @"non");
    }];
    [self add:@"Système" title:@"Écran" action:^(Row *r) {
        UIScreen *s = UIScreen.mainScreen;
        say(r, @"%.0fx%.0f points, échelle %.1f, natif %.0fx%.0f, %ld i/s max", s.bounds.size.width, s.bounds.size.height,
            s.scale, s.nativeBounds.size.width, s.nativeBounds.size.height, (long)s.maximumFramesPerSecond);
    }];

    [self add:@"Batterie" title:@"Niveau et état" action:^(Row *r) {
        UIDevice *d = UIDevice.currentDevice;
        d.batteryMonitoringEnabled = YES;
        NSArray *st = @[ @"inconnu", @"sur batterie", @"en charge", @"pleine" ];
        say(r, @"%.0f %%, %@", d.batteryLevel * 100, d.batteryState < st.count ? st[d.batteryState] : @"?");
    }];

    for (NSNumber *level in @[ @10, @50, @100 ]) {
        [self add:@"Luminosité" title:[NSString stringWithFormat:@"Régler à %@ %%", level] action:^(Row *r) {
            UIScreen.mainScreen.brightness = level.doubleValue / 100;
            after(0.5, ^{ say(r, @"demandé %@ %%, relu %.0f %%", level, UIScreen.mainScreen.brightness * 100); });
        }];
    }

    NSArray *impacts = @[ @[ @"léger", @(UIImpactFeedbackStyleLight) ], @[ @"moyen", @(UIImpactFeedbackStyleMedium) ],
                          @[ @"fort", @(UIImpactFeedbackStyleHeavy) ] ];
    for (NSArray *i in impacts) {
        [self add:@"Haptique" title:[NSString stringWithFormat:@"Impact %@", i[0]] action:^(Row *r) {
            UIImpactFeedbackGenerator *g = [[UIImpactFeedbackGenerator alloc] initWithStyle:[i[1] integerValue]];
            [g prepare];
            [g impactOccurred];
            say(r, @"envoyé (senti ?)");
        }];
    }
    [self add:@"Haptique" title:@"Notification « succès »" action:^(Row *r) {
        [[UINotificationFeedbackGenerator new] notificationOccurred:UINotificationFeedbackTypeSuccess];
        say(r, @"envoyé (senti ?)");
    }];
    [self add:@"Haptique" title:@"Vibration classique (0,4 s)" action:^(Row *r) {
        AudioServicesPlaySystemSound(kSystemSoundID_Vibrate);
        say(r, @"envoyé (senti ?)");
    }];
    [self add:@"Haptique" title:@"CoreHaptics (moteur + motif)" action:^(Row *r) {
        DiagController *s = w;
        BOOL hw = CHHapticEngine.capabilitiesForHardware.supportsHaptics;
        NSError *e = nil;
        s->_haptics = [[CHHapticEngine alloc] initAndReturnError:&e];
        if (!s->_haptics || ![s->_haptics startAndReturnError:&e]) {
            say(r, @"supportsHaptics %@, moteur KO : %@", hw ? @"oui" : @"non", e.localizedDescription);
            return;
        }
        CHHapticEvent *ev = [[CHHapticEvent alloc] initWithEventType:CHHapticEventTypeHapticContinuous parameters:@[
            [[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticIntensity value:1.0] ]
                                                       relativeTime:0 duration:0.5];
        CHHapticPattern *pattern = [[CHHapticPattern alloc] initWithEvents:@[ ev ] parameters:@[] error:&e];
        id<CHHapticPatternPlayer> player = pattern ? [s->_haptics createPlayerWithPattern:pattern error:&e] : nil;
        BOOL ok = player && [player startAtTime:0 error:&e];
        say(r, @"supportsHaptics %@, motif 0,5 s %@", hw ? @"oui" : @"non", ok ? @"joué (senti ?)" : e.localizedDescription);
    }];

    [self add:@"Audio" title:@"Son 440 Hz (1 s)" action:^(Row *r) { [w tone:r]; }];
    [self add:@"Audio" title:@"Son système (clic)" action:^(Row *r) {
        AudioServicesPlaySystemSound(1104);
        say(r, @"envoyé (entendu ?)");
    }];
    [self add:@"Audio" title:@"Sorties et entrées" action:^(Row *r) {
        AVAudioSession *as = AVAudioSession.sharedInstance;
        NSMutableArray *outs = [NSMutableArray new], *ins = [NSMutableArray new];
        for (AVAudioSessionPortDescription *p in as.currentRoute.outputs) {
            [outs addObject:p.portName];
        }
        for (AVAudioSessionPortDescription *p in as.availableInputs) {
            [ins addObject:p.portName];
        }
        say(r, @"sorties %@ ; entrées %@ ; %.0f Hz", [outs componentsJoinedByString:@", "] ?: @"-",
            ins.count ? [ins componentsJoinedByString:@", "] : @"aucune", as.sampleRate);
    }];
    [self add:@"Audio" title:@"Micro (niveau pendant 2 s)" action:^(Row *r) { [w microphone:r]; }];

    for (NSNumber *level in @[ @1.0, @0.3 ]) {
        [self add:@"Lampe" title:[NSString stringWithFormat:@"Allumer 2 s à %.0f %%", level.doubleValue * 100] action:^(Row *r) {
            AVCaptureDevice *d = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
            NSError *e = nil;
            if (!d || !d.hasTorch) {
                say(r, @"pas de lampe vue par iOS (caméra %@)", d ? @"présente, sans torche" : @"absente");
                return;
            }
            if (![d lockForConfiguration:&e] || ![d setTorchModeOnWithLevel:level.floatValue error:&e]) {
                say(r, @"refusé : %@", e.localizedDescription);
                return;
            }
            [d unlockForConfiguration];
            say(r, @"allumée (vue ?)");
            after(2, ^{
                if ([d lockForConfiguration:nil]) {
                    d.torchMode = AVCaptureTorchModeOff;
                    [d unlockForConfiguration];
                }
            });
        }];
    }

    [self add:@"Capteurs" title:@"Accéléromètre" action:^(Row *r) { [w motion:r kind:0]; }];
    [self add:@"Capteurs" title:@"Gyroscope" action:^(Row *r) { [w motion:r kind:1]; }];
    [self add:@"Capteurs" title:@"Magnétomètre" action:^(Row *r) { [w motion:r kind:2]; }];
    [self add:@"Capteurs" title:@"Mouvement fusionné (attitude)" action:^(Row *r) { [w motion:r kind:3]; }];
    [self add:@"Capteurs" title:@"Proximité (5 s, passer la main)" action:^(Row *r) {
        UIDevice *d = UIDevice.currentDevice;
        d.proximityMonitoringEnabled = YES;
        if (!d.proximityMonitoringEnabled) {
            say(r, @"pas de capteur de proximité vu par iOS");
            return;
        }
        __block int changes = 0;
        id obs = [NSNotificationCenter.defaultCenter addObserverForName:UIDeviceProximityStateDidChangeNotification object:nil
                                                                  queue:nil usingBlock:^(NSNotification *n) { changes++; }];
        say(r, @"actif, passer la main…");
        after(5, ^{
            [NSNotificationCenter.defaultCenter removeObserver:obs];
            d.proximityMonitoringEnabled = NO;
            say(r, @"%d changements en 5 s", changes);
        });
    }];
    [self add:@"Capteurs" title:@"Baromètre" action:^(Row *r) {
        DiagController *s = w;
        if (!CMAltimeter.isRelativeAltitudeAvailable) {
            say(r, @"non disponible");
            return;
        }
        s->_altimeter = [CMAltimeter new];
        __block BOOL got = NO;
        [s->_altimeter startRelativeAltitudeUpdatesToQueue:NSOperationQueue.mainQueue withHandler:^(CMAltitudeData *a, NSError *e) {
            if (!got) {
                got = YES;
                say(r, @"%@", a ? [NSString stringWithFormat:@"%.2f kPa", a.pressure.doubleValue] : e.localizedDescription);
            }
        }];
        after(3, ^{
            [s->_altimeter stopRelativeAltitudeUpdates];
            if (!got) {
                say(r, @"disponible, mais aucune donnée en 3 s");
            }
        });
    }];
    [self add:@"Capteurs" title:@"Podomètre" action:^(Row *r) {
        say(r, @"comptage de pas %@, distance %@", CMPedometer.isStepCountingAvailable ? @"oui" : @"non",
            CMPedometer.isDistanceAvailable ? @"oui" : @"non");
    }];
    [self add:@"Capteurs" title:@"Lumière ambiante" action:^(Row *r) {
        say(r, @"pas d'API publique : se voit à la luminosité automatique");
    }];

    [self add:@"Réseau" title:@"Wi-Fi : requête HTTPS" action:^(Row *r) {
        CFTimeInterval t0 = CACurrentMediaTime();
        NSURL *u = [NSURL URLWithString:@"https://www.apple.com/library/test/success.html"];
        [[NSURLSession.sharedSession dataTaskWithURL:u completionHandler:^(NSData *d, NSURLResponse *resp, NSError *e) {
            say(r, @"%@", e ? [NSString stringWithFormat:@"échec : %@", e.localizedDescription]
                     : [NSString stringWithFormat:@"HTTP %ld, %lu octets en %.0f ms", (long)((NSHTTPURLResponse *)resp).statusCode,
                        (unsigned long)d.length, (CACurrentMediaTime() - t0) * 1000]);
        }] resume];
        say(r, @"en cours…");
    }];
    _btRow = [self add:@"Réseau" title:@"Bluetooth : état" action:^(Row *r) {
        DiagController *s = w;
        s->_bt = [[CBCentralManager alloc] initWithDelegate:s queue:nil];
        say(r, @"en attente de l'état…");
    }];

    [self add:@"Caméra" title:@"Caméras vues par iOS" action:^(Row *r) {
        AVCaptureDeviceDiscoverySession *ds = [AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:@[
            AVCaptureDeviceTypeBuiltInWideAngleCamera, AVCaptureDeviceTypeBuiltInUltraWideCamera,
            AVCaptureDeviceTypeBuiltInTelephotoCamera ] mediaType:AVMediaTypeVideo position:AVCaptureDevicePositionUnspecified];
        NSMutableArray *names = [NSMutableArray new];
        for (AVCaptureDevice *d in ds.devices) {
            [names addObject:d.localizedName];
        }
        say(r, @"%lu : %@", (unsigned long)names.count, names.count ? [names componentsJoinedByString:@", "] : @"aucune (pas encore portée)");
    }];

    [self add:@"GPU Metal" title:@"Infos du GPU" action:^(Row *r) { [w gpuInfo:r]; }];
    [self add:@"GPU Metal" title:@"Compilation de shader à l'exécution" action:^(Row *r) {
        CFTimeInterval t0 = CACurrentMediaTime();
        g_library = nil;
        g_library_error = nil;
        id<MTLLibrary> l = library();
        say(r, @"%@", l ? [NSString stringWithFormat:@"%lu fonctions en %.0f ms", (unsigned long)l.functionNames.count,
                    (CACurrentMediaTime() - t0) * 1000] : [@"échec : " stringByAppendingString:g_library_error]);
    }];
    [self add:@"GPU Metal" title:@"Calcul : 1 M multiplications vérifiées" action:^(Row *r) { [w compute:r]; }];
    for (NSString *name in scene_names()) {
        [self add:@"GPU Metal" title:scene_title(name) action:^(Row *r) {
            [w present:@[ name ] row:r];
        }];
    }
    [self add:@"GPU Metal" title:@"Tour : toutes les scènes, 4 s chacune" action:^(Row *r) { [w present:scene_names() row:r]; }];

    [self add:@"Liquid Glass" title:@"Perf : 1, 5, 15, 30 éléments + flou (20 s)" action:^(Row *r) {
        GlassController *g = [GlassController new];
        g.modalPresentationStyle = UIModalPresentationFullScreen;
        g.done = ^(NSString *summary) { say(r, @"%@", summary); };
        [w presentViewController:g animated:YES completion:nil];
    }];

    [self add:@"UI perf" title:kUIPerfTitle action:^(Row *r) {
        UIPerfController *u = [UIPerfController new];
        u.modalPresentationStyle = UIModalPresentationFullScreen;
        u.done = ^(NSString *summary) { say(r, @"%@", summary); };
        [w presentViewController:u animated:YES completion:nil];
    }];

    [self add:@"OpenGL ES" title:@"Triangle animé (GLSL)" action:^(Row *r) { [w gl:r runFor:0]; }];
    [self add:@"OpenCL" title:@"Présence" action:^(Row *r) {
        const char *paths[] = { "/System/Library/Frameworks/OpenCL.framework/OpenCL",
                                "/System/Library/PrivateFrameworks/OpenCL.framework/OpenCL" };
        for (size_t i = 0; i < 2; i++) {
            if (dlopen(paths[i], RTLD_LAZY)) {
                say(r, @"trouvé : %s", paths[i]);
                return;
            }
        }
        say(r, @"absent d'iOS 26 (Apple l'a retiré) : le calcul GPU passe par Metal, voir « Calcul »");
    }];
}

- (void)centralManagerDidUpdateState:(CBCentralManager *)central
{
    NSArray *names = @[ @"inconnu", @"réinitialisation", @"non pris en charge", @"non autorisé", @"éteint", @"allumé" ];
    say(_btRow, @"%@", central.state < names.count ? names[central.state] : @"?");
}

- (void)tone:(Row *)r
{
    NSError *e = nil;
    AVAudioSession *as = AVAudioSession.sharedInstance;
    [as setCategory:AVAudioSessionCategoryPlayback error:&e];
    [as setActive:YES error:&e];
    _engine = [AVAudioEngine new];
    double rate = [_engine.outputNode outputFormatForBus:0].sampleRate ?: 48000;
    __block double phase = 0;
    AVAudioFormat *fmt = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:rate channels:1];
    AVAudioSourceNode *src = [[AVAudioSourceNode alloc] initWithFormat:fmt renderBlock:^OSStatus(BOOL *silence,
        const AudioTimeStamp *ts, AVAudioFrameCount n, AudioBufferList *out) {
        float *buf = out->mBuffers[0].mData;
        for (AVAudioFrameCount i = 0; i < n; i++) {
            buf[i] = 0.3f * sinf((float)phase);
            phase += 2 * M_PI * 440 / rate;
        }
        return noErr;
    }];
    [_engine attachNode:src];
    [_engine connect:src to:_engine.mainMixerNode format:fmt];
    if (![_engine startAndReturnError:&e]) {
        say(r, @"moteur audio KO : %@", e.localizedDescription);
        return;
    }
    say(r, @"joue à %.0f Hz vers %@ (entendu ?)", rate, as.currentRoute.outputs.firstObject.portName ?: @"?");
    AVAudioEngine *engine = _engine;
    after(1, ^{ [engine stop]; });
}

- (void)microphone:(Row *)r
{
    [AVAudioApplication requestRecordPermissionWithCompletionHandler:^(BOOL granted) {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!granted) {
                say(r, @"accès au micro refusé");
                return;
            }
            NSError *e = nil;
            AVAudioSession *as = AVAudioSession.sharedInstance;
            [as setCategory:AVAudioSessionCategoryPlayAndRecord error:&e];
            [as setActive:YES error:&e];
            AVAudioEngine *engine = [AVAudioEngine new];
            self->_engine = engine;
            AVAudioFormat *fmt = [engine.inputNode inputFormatForBus:0];
            if (fmt.channelCount == 0) {
                say(r, @"aucune entrée audio vue par iOS");
                return;
            }
            __block float peak = 0;
            __block NSUInteger frames = 0;
            [engine.inputNode installTapOnBus:0 bufferSize:1024 format:fmt block:^(AVAudioPCMBuffer *b, AVAudioTime *t) {
                for (AVAudioFrameCount i = 0; i < b.frameLength; i++) {
                    peak = MAX(peak, fabsf(b.floatChannelData[0][i]));
                }
                frames += b.frameLength;
            }];
            if (![engine startAndReturnError:&e]) {
                say(r, @"entrée KO : %@", e.localizedDescription);
                return;
            }
            say(r, @"écoute 2 s… (parler)");
            after(2, ^{
                [engine.inputNode removeTapOnBus:0];
                [engine stop];
                say(r, @"%lu échantillons, crête %.1f dBFS%@", (unsigned long)frames, 20 * log10f(MAX(peak, 1e-6f)),
                    frames == 0 ? @" : rien reçu" : peak < 1e-5f ? @" : silence total" : @"");
            });
        });
    }];
}

- (void)motion:(Row *)r kind:(int)kind
{
    CMMotionManager *m = _motion;
    BOOL available[4] = { m.accelerometerAvailable, m.gyroAvailable, m.magnetometerAvailable, m.deviceMotionAvailable };
    if (!available[kind]) {
        say(r, @"non disponible");
        return;
    }
    switch (kind) {
    case 0: [m startAccelerometerUpdates]; break;
    case 1: [m startGyroUpdates]; break;
    case 2: [m startMagnetometerUpdates]; break;
    default: [m startDeviceMotionUpdates]; break;
    }
    after(1.5, ^{
        NSString *v = nil;
        if (kind == 0 && m.accelerometerData) {
            CMAcceleration a = m.accelerometerData.acceleration;
            v = [NSString stringWithFormat:@"x %.2f y %.2f z %.2f g", a.x, a.y, a.z];
        } else if (kind == 1 && m.gyroData) {
            CMRotationRate g = m.gyroData.rotationRate;
            v = [NSString stringWithFormat:@"x %.2f y %.2f z %.2f rad/s", g.x, g.y, g.z];
        } else if (kind == 2 && m.magnetometerData) {
            CMMagneticField f = m.magnetometerData.magneticField;
            v = [NSString stringWithFormat:@"x %.0f y %.0f z %.0f µT", f.x, f.y, f.z];
        } else if (kind == 3 && m.deviceMotion) {
            CMAttitude *at = m.deviceMotion.attitude;
            v = [NSString stringWithFormat:@"tangage %.0f° roulis %.0f° lacet %.0f°", at.pitch * 57.3, at.roll * 57.3, at.yaw * 57.3];
        }
        [m stopAccelerometerUpdates];
        [m stopGyroUpdates];
        [m stopMagnetometerUpdates];
        [m stopDeviceMotionUpdates];
        say(r, @"%@", v ?: @"disponible, mais aucune donnée en 1,5 s");
    });
}

- (void)gpuInfo:(Row *)r
{
    id<MTLDevice> d = g_device = g_device ?: MTLCreateSystemDefaultDevice();
    if (!d) {
        say(r, @"pas de GPU Metal");
        return;
    }
    NSMutableArray *fam = [NSMutableArray new];
    struct { MTLGPUFamily f; const char *n; } fs[] = {
        { MTLGPUFamilyApple1, "Apple1" }, { MTLGPUFamilyApple2, "Apple2" }, { MTLGPUFamilyApple3, "Apple3" },
        { MTLGPUFamilyApple4, "Apple4" }, { MTLGPUFamilyApple5, "Apple5" }, { MTLGPUFamilyApple6, "Apple6" },
        { MTLGPUFamilyApple7, "Apple7" }, { MTLGPUFamilyApple8, "Apple8" }, { MTLGPUFamilyApple9, "Apple9" },
        { MTLGPUFamilyCommon1, "Common1" }, { MTLGPUFamilyCommon2, "Common2" }, { MTLGPUFamilyCommon3, "Common3" },
        { MTLGPUFamilyMetal3, "Metal3" } };
    for (size_t i = 0; i < sizeof(fs) / sizeof(fs[0]); i++) {
        if ([d supportsFamily:fs[i].f]) {
            [fam addObject:@(fs[i].n)];
        }
    }
    MTLSize t = d.maxThreadsPerThreadgroup;
    say(r, @"%@ ; familles %@ ; %lux%lux%lu fils/groupe ; mémoire conseillée %.0f Mo ; MSAA4 %@ ; ray tracing %@",
        d.name, [fam componentsJoinedByString:@" "], (unsigned long)t.width, (unsigned long)t.height, (unsigned long)t.depth,
        d.recommendedMaxWorkingSetSize / 1048576.0, [d supportsTextureSampleCount:4] ? @"oui" : @"non",
        d.supportsRaytracing ? @"oui" : @"non");
}

- (void)compute:(Row *)r
{
    if (!library()) {
        say(r, @"shaders KO : %@", g_library_error);
        return;
    }
    const NSUInteger n = 1 << 20;
    id<MTLBuffer> a = [g_device newBufferWithLength:n * 4 options:MTLResourceStorageModeShared];
    id<MTLBuffer> b = [g_device newBufferWithLength:n * 4 options:MTLResourceStorageModeShared];
    id<MTLBuffer> c = [g_device newBufferWithLength:n * 4 options:MTLResourceStorageModeShared];
    float *pa = a.contents, *pb = b.contents, *pc = c.contents;
    for (NSUInteger i = 0; i < n; i++) {
        pa[i] = (float)(i % 1000) * 0.001f;
        pb[i] = (float)(i % 777) * 0.01f;
        pc[i] = -1;
    }
    NSError *e = nil;
    id<MTLComputePipelineState> p = [g_device newComputePipelineStateWithFunction:[g_library newFunctionWithName:@"madd"] error:&e];
    if (!p) {
        say(r, @"pipeline KO : %@", e.localizedDescription);
        return;
    }
    id<MTLCommandQueue> q = [g_device newCommandQueue];
    id<MTLCommandBuffer> cb = [q commandBuffer];
    id<MTLComputeCommandEncoder> ce = [cb computeCommandEncoder];
    [ce setComputePipelineState:p];
    [ce setBuffer:a offset:0 atIndex:0];
    [ce setBuffer:b offset:0 atIndex:1];
    [ce setBuffer:c offset:0 atIndex:2];
    NSUInteger w = MIN(p.maxTotalThreadsPerThreadgroup, 256);
    [ce dispatchThreadgroups:MTLSizeMake(n / w, 1, 1) threadsPerThreadgroup:MTLSizeMake(w, 1, 1)];
    [ce endEncoding];
    CFTimeInterval t0 = CACurrentMediaTime();
    [cb commit];
    [cb waitUntilCompleted];
    double ms = (CACurrentMediaTime() - t0) * 1000;
    NSUInteger bad = 0;
    for (NSUInteger i = 0; i < n; i++) {
        if (fabsf(pc[i] - (pa[i] * pb[i] + pa[i])) > 1e-3f) {
            bad++;
        }
    }
    say(r, @"%@ : %lu faux sur %lu, %.1f ms GPU%@", bad == 0 && cb.status == MTLCommandBufferStatusCompleted ? @"OK" : @"ÉCHEC",
        (unsigned long)bad, (unsigned long)n, ms, cb.error ? [@", " stringByAppendingString:cb.error.localizedDescription] : @"");
}

- (void)present:(NSArray<NSString *> *)names row:(Row *)r
{
    SceneController *sc = [SceneController new];
    sc.names = names;
    sc.modalPresentationStyle = UIModalPresentationFullScreen;
    sc.done = ^(NSString *summary) { say(r, @"%@", summary); };
    [self presentViewController:sc animated:YES completion:nil];
}

- (void)gl:(Row *)r runFor:(double)seconds
{
    GLController *g = [GLController new];
    g.runFor = seconds;
    g.modalPresentationStyle = UIModalPresentationFullScreen;
    g.done = ^(NSString *summary) { say(r, @"%@", summary); };
    [self presentViewController:g animated:YES completion:nil];
}

- (Row *)row:(NSString *)section title:(NSString *)title
{
    for (Row *r in _rows[section]) {
        if ([r.title isEqualToString:title]) {
            return r;
        }
    }
    return nil;
}

- (void)openScene:(NSString *)name
{
    Row *r = [self row:@"GPU Metal" title:scene_title(name)];
    if (r) {
        [self present:@[ name ] row:r];
    }
}

- (void)openUIPerf
{
    if (self.presentedViewController) {
        return;   // one at a time: two would share the CPU and the frames
    }
    Row *r = [self row:@"UI perf" title:kUIPerfTitle];
    r.action(r);
}

- (void)openGL
{
    [self gl:[self row:@"OpenGL ES" title:@"Triangle animé (GLSL)"] runFor:0];
}

// every row but the interactive ones, one after the other; then the GPU tour and the GLES triangle, closed by themselves
- (void)runAll
{
    if (_running) {
        return;
    }
    _running = YES;
    NSLog(@"B2LDIAG all | start");
    NSMutableArray<Row *> *queue = [NSMutableArray new];
    for (NSString *s in _sections) {
        for (Row *r in _rows[s]) {
            BOOL skip = [s isEqualToString:@"Tout"] || [s isEqualToString:@"OpenGL ES"] || [s isEqualToString:@"Liquid Glass"] ||
                        [s isEqualToString:@"UI perf"] ||
                        ([s isEqualToString:@"GPU Metal"] && ![r.title hasPrefix:@"Infos"] && ![r.title hasPrefix:@"Compilation"] &&
                         ![r.title hasPrefix:@"Calcul"]);
            if (!skip) {
                [queue addObject:r];
            }
        }
    }
    _queue = queue;
    [self next];
}

- (void)next
{
    if (_queue.count == 0) {
        __weak DiagController *w = self;
        [self present:scene_names() row:[self row:@"GPU Metal" title:@"Tour : toutes les scènes, 4 s chacune"]];
        after(4.5 * scene_names().count + 3, ^{
            DiagController *s = w;
            [s gl:[s row:@"OpenGL ES" title:@"Triangle animé (GLSL)"] runFor:5];
            after(9, ^{
                Row *g = [s row:@"Liquid Glass" title:@"Perf : 1, 5, 15, 30 éléments + flou (20 s)"];
                g.action(g);
                after(25, ^{
                    [s openUIPerf];
                    after(95, ^{
                        NSLog(@"B2LDIAG all | end");
                        s->_running = NO;
                    });
                });
            });
        });
        return;
    }
    Row *r = _queue.firstObject;
    [_queue removeObjectAtIndex:0];
    r.action(r);
    BOOL slow = [r.section isEqualToString:@"Capteurs"] || [r.section isEqualToString:@"Audio"] ||
                [r.section isEqualToString:@"Lampe"] || [r.section isEqualToString:@"Réseau"];
    __weak DiagController *w = self;
    after(slow ? ([r.title hasPrefix:@"Proximité"] ? 6 : 3) : 1, ^{ [w next]; });
}

- (NSInteger)numberOfSectionsInTableView:(UITableView *)tableView
{
    return (NSInteger)_sections.count;
}

- (NSString *)tableView:(UITableView *)tableView titleForHeaderInSection:(NSInteger)section
{
    return _sections[(NSUInteger)section];
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section
{
    return (NSInteger)_rows[_sections[(NSUInteger)section]].count;
}

- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)ip
{
    UITableViewCell *c = [tableView dequeueReusableCellWithIdentifier:@"c"] ?:
                         [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:@"c"];
    Row *r = _rows[_sections[(NSUInteger)ip.section]][(NSUInteger)ip.row];
    c.textLabel.text = r.title;
    c.detailTextLabel.text = r.detail ?: @"toucher pour tester";
    c.detailTextLabel.numberOfLines = 0;
    c.detailTextLabel.textColor = r.detail ? UIColor.labelColor : UIColor.secondaryLabelColor;
    return c;
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)ip
{
    [tableView deselectRowAtIndexPath:ip animated:YES];
    Row *r = _rows[_sections[(NSUInteger)ip.section]][(NSUInteger)ip.row];
    r.action(r);
}
@end

#pragma mark - the app

@interface DiagApp : UIResponder <UIApplicationDelegate>
@property (strong, nonatomic) UIWindow *window;
@property (strong) DiagController *diag;
@end

@implementation DiagApp
- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)options
{
    NSLog(@"B2LDIAG app | launched");
    self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
    self.diag = [[DiagController alloc] initWithStyle:UITableViewStyleInsetGrouped];
    self.window.rootViewController = [[UINavigationController alloc] initWithRootViewController:self.diag];
    [self.window makeKeyAndVisible];
    // a URL that launches the app comes again through application:openURL:options: (handled twice before)
    return YES;
}

- (BOOL)application:(UIApplication *)app openURL:(NSURL *)url options:(NSDictionary *)options
{
    [self handle:url];
    return YES;
}

- (void)handle:(NSURL *)url
{
    NSLog(@"B2LDIAG app | url %@", url);
    [self.diag loadViewIfNeeded];   // a URL that launched the app comes before the list was built: its rows were nil
    if ([url.host isEqualToString:@"all"]) {
        [self.diag runAll];
    } else if ([url.host isEqualToString:@"gpu"] && url.path.length > 1) {
        [self.diag openScene:[url.path substringFromIndex:1]];
    } else if ([url.host isEqualToString:@"uiperf"]) {
        g_census = [url.query containsString:@"sc"];
        [self.diag openUIPerf];
    } else if ([url.host isEqualToString:@"gl"]) {
        [self.diag openGL];
    }
}
@end

int main(int argc, char *argv[])
{
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass([DiagApp class]));
    }
}
