#import "Sys.h"
#import <TargetConditionals.h>
#import <arpa/inet.h>
#import <fcntl.h>
#import <ifaddrs.h>
#import <mach/mach.h>
#import <mach/mach_time.h>
#import <net/if.h>
#import <sys/sysctl.h>
#import <unistd.h>
#if !TARGET_OS_MACCATALYST
#import <OpenGLES/EAGL.h>
#import <OpenGLES/ES3/gl.h>
#endif

NSString *sys_text(const char *name, NSString **why)
{
    char text[4096] = { 0 };
    size_t n = sizeof(text) - 1;
    if (sysctlbyname(name, text, &n, NULL, 0) == 0)
        return @(text);
    if (why)
        *why = errno == ENOENT ? @"absent de ce noyau" : errno == EPERM || errno == EACCES ? @"accès refusé" : @(strerror(errno));
    return nil;
}

NSNumber *sys_number(const char *name)
{
    int64_t v = 0;
    size_t n = sizeof(v);
    if (sysctlbyname(name, &v, &n, NULL, 0) != 0 || (n != 4 && n != 8))
        return nil;
    return n == 4 ? @((int32_t)v) : @(v);
}

NSNumber *sys_first_word(const char *name)
{
    uint8_t bytes[4096];
    size_t n = sizeof(bytes);
    uint32_t v;
    if (sysctlbyname(name, bytes, &n, NULL, 0) != 0 || n < sizeof(v))
        return nil;
    memcpy(&v, bytes, sizeof(v));
    return @(v);
}

NSArray<NSArray<NSNumber *> *> *sys_cpu_ticks(void)
{
    static mach_port_t host;   // one right, not one more each second
    if (!host)
        host = mach_host_self();
    natural_t count = 0;
    processor_info_array_t info;
    mach_msg_type_number_t size = 0;
    if (host_processor_info(host, PROCESSOR_CPU_LOAD_INFO, &count, &info, &size) != KERN_SUCCESS)
        return @[];
    NSMutableArray *all = [NSMutableArray new];
    for (natural_t i = 0; i < count; i++) {
        const uint32_t *t = (const uint32_t *)info + i * CPU_STATE_MAX;
        [all addObject:@[ @(t[CPU_STATE_USER]), @(t[CPU_STATE_SYSTEM]), @(t[CPU_STATE_IDLE]), @(t[CPU_STATE_NICE]) ]];
    }
    vm_deallocate(mach_task_self(), (vm_address_t)info, size * sizeof(integer_t));
    return all;
}

double sys_measure_mhz(int cpu)
{
#if !__arm64__
    return cpu * 0;
#else
    static mach_timebase_info_data_t base;
    if (!base.denom)
        mach_timebase_info(&base);
    // the driver's own knob for its threads: it moves the calling thread, nothing else
    if (sysctlbyname("kern.hakios.bind_cpu", NULL, NULL, &cpu, sizeof(cpu)) != 0)
        return 0;
    double best = 0;
    for (int k = 0; k < 3; k++) {   // the best of three: an interrupt in one makes it slower
        uint64_t turns = 1000, x = 0, t0 = mach_absolute_time();
        __asm__ volatile("1: .rept 32\n add %1, %1, #1\n .endr\n subs %0, %0, #1\n b.ne 1b\n" : "+r"(turns), "+r"(x) : : "cc");
        double ns = (double)(mach_absolute_time() - t0) * base.numer / base.denom;
        best = MAX(best, 32000 * 1000.0 / ns);
    }
    int any = -1;
    sysctlbyname("kern.hakios.bind_cpu", NULL, NULL, &any, sizeof(any));
    return best;
#endif
}

NSDictionary<NSString *, NSNumber *> *sys_memory(void)
{
    static mach_port_t host;
    if (!host)
        host = mach_host_self();
    NSMutableDictionary *d = [NSMutableDictionary new];
    d[@"total"] = @(NSProcessInfo.processInfo.physicalMemory);
    vm_statistics64_data_t v;
    mach_msg_type_number_t n = HOST_VM_INFO64_COUNT;
    if (host_statistics64(host, HOST_VM_INFO64, (host_info64_t)&v, &n) == KERN_SUCCESS) {
        uint64_t page = vm_kernel_page_size;
        d[@"free"] = @(v.free_count * page);
        d[@"active"] = @(v.active_count * page);
        d[@"inactive"] = @(v.inactive_count * page);
        d[@"wired"] = @(v.wire_count * page);
        d[@"compressed"] = @(v.compressor_page_count * page);
    }
    struct xsw_usage swap;
    size_t size = sizeof(swap);
    if (sysctlbyname("vm.swapusage", &swap, &size, NULL, 0) == 0) {
        d[@"swap_used"] = @(swap.xsu_used);
        d[@"swap_total"] = @(swap.xsu_total);
    }
    return d;
}

NSDictionary<NSString *, NSNumber *> *sys_own_cost(void)
{
    NSMutableDictionary *d = [NSMutableDictionary new];
    struct timespec t;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t) == 0)
        d[@"cpu"] = @(t.tv_sec + t.tv_nsec / 1e9);
    task_vm_info_data_t v;
    mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&v, &n) == KERN_SUCCESS)
        d[@"memory"] = @(v.phys_footprint);
    return d;
}

// <libproc.h> is not in the iOS SDK; the call is in libSystem
extern int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int size);
struct task_numbers {   // struct proc_taskinfo of <sys/proc_info.h>
    uint64_t virtual_size, resident_size, total_user, total_system, threads_user, threads_system;
    int32_t numbers[12];
};
_Static_assert(sizeof(struct task_numbers) == 96, "proc_taskinfo");

NSArray<NSDictionary<NSString *, id> *> *sys_processes(void)
{
    static mach_timebase_info_data_t base;
    if (!base.denom)
        mach_timebase_info(&base);
    int mib[] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL };
    size_t size = 0;
    if (sysctl(mib, 3, NULL, &size, NULL, 0) != 0 || size == 0)
        return @[];
    size += 32 * sizeof(struct kinfo_proc);
    struct kinfo_proc *list = malloc(size);
    if (!list || sysctl(mib, 3, list, &size, NULL, 0) != 0) {
        free(list);
        return @[];
    }
    NSMutableArray *all = [NSMutableArray new];
    for (size_t i = 0; i < size / sizeof(*list); i++) {
        NSMutableDictionary *p = [NSMutableDictionary new];
        p[@"pid"] = @(list[i].kp_proc.p_pid);
        p[@"name"] = @(list[i].kp_proc.p_comm) ?: @"?";
        struct task_numbers t;
        if (proc_pidinfo(list[i].kp_proc.p_pid, 4 /* PROC_PIDTASKINFO */, 0, &t, sizeof(t)) == sizeof(t))
            p[@"cpu"] = @((double)(t.total_user + t.total_system) * base.numer / base.denom / 1e9);
        [all addObject:p];
    }
    free(list);
    return all;
}

NSString *sys_address(NSString *interface)
{
    struct ifaddrs *all = NULL;
    NSString *found = nil;
    if (getifaddrs(&all) != 0)
        return nil;
    for (struct ifaddrs *a = all; a && !found; a = a->ifa_next) {
        char text[INET_ADDRSTRLEN];
        if (a->ifa_addr && a->ifa_addr->sa_family == AF_INET && [interface isEqualToString:@(a->ifa_name)] &&
            inet_ntop(AF_INET, &((struct sockaddr_in *)(void *)a->ifa_addr)->sin_addr, text, sizeof(text)))
            found = @(text);
    }
    freeifaddrs(all);
    return found;
}

#if TARGET_OS_MACCATALYST
NSData *sys_gles_gradient(__unused int size, NSString **why)
{
    if (why)
        *why = @"OpenGL ES n'existe pas dans la version Mac";
    return nil;
}
#else
static GLuint shader(GLenum type, const char *source, NSString **why)
{
    GLuint s = glCreateShader(type);
    GLint ok = 0;
    glShaderSource(s, 1, &source, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok && why) {
        char text[400] = { 0 };
        glGetShaderInfoLog(s, sizeof(text), NULL, text);
        *why = [NSString stringWithFormat:@"shader refusé : %s", text];
    }
    return ok ? s : 0;
}

NSData *sys_gles_gradient(int size, NSString **why)
{
    EAGLContext *context = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES3];
    if (!context || ![EAGLContext setCurrentContext:context]) {
        if (why)
            *why = @"pas de contexte OpenGL ES 3";
        return nil;
    }
    NSMutableData *rows = nil;
    GLuint fb = 0, rb = 0, program = 0;
    GLuint v = shader(GL_VERTEX_SHADER, "#version 300 es\nout vec2 uv; void main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0;"
        " uv = vec2(p.x, 1.0 - p.y); gl_Position = vec4(p * 2.0 - 1.0, 0, 1); }", why);
    GLuint f = v ? shader(GL_FRAGMENT_SHADER, "#version 300 es\nprecision highp float; in vec2 uv; out vec4 c;"
        " void main() { c = vec4(uv, 0.5, 1); }", why) : 0;
    if (f) {
        GLint ok = 0;
        program = glCreateProgram();
        glAttachShader(program, v);
        glAttachShader(program, f);
        glLinkProgram(program);
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        glGenFramebuffers(1, &fb);
        glGenRenderbuffers(1, &rb);
        glBindFramebuffer(GL_FRAMEBUFFER, fb);
        glBindRenderbuffer(GL_RENDERBUFFER, rb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, size, size);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
        if (ok && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
            NSMutableData *up = [NSMutableData dataWithLength:(NSUInteger)(size * size * 4)];
            glViewport(0, 0, size, size);
            glClearColor(1, 0, 1, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            glUseProgram(program);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, up.mutableBytes);
            GLenum error = glGetError();
            if (error == GL_NO_ERROR) {   // OpenGL's first row is the lowest one
                rows = [NSMutableData dataWithCapacity:up.length];
                for (int y = size - 1; y >= 0; y--)
                    [rows appendBytes:(const char *)up.bytes + y * size * 4 length:(NSUInteger)(size * 4)];
            } else if (why) {
                *why = [NSString stringWithFormat:@"erreur OpenGL 0x%x", error];
            }
        } else if (why) {
            *why = ok ? @"image de destination refusée" : @"programme refusé";
        }
        glDeleteFramebuffers(1, &fb);
        glDeleteRenderbuffers(1, &rb);
        glDeleteProgram(program);
    }
    [EAGLContext setCurrentContext:nil];
    return rows;
}
#endif

void sys_console(NSString *line)
{
    NSLog(@"%@", line);
    int fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK);
    if (fd >= 0) {
        dprintf(fd, "%s\n", line.UTF8String);
        close(fd);
    }
}
