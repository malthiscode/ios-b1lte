// What Swift cannot call directly: sysctl by name, the kernel's counters, the process list, OpenGL ES.
#import <Foundation/Foundation.h>
NS_ASSUME_NONNULL_BEGIN

/// The text of a sysctl, or nil with the reason ("absent de ce noyau", "accès refusé"...).
NSString *_Nullable sys_text(const char *name, NSString *_Nullable *_Nullable why);
/// An integer sysctl of 4 or 8 bytes (signed), or nil.
NSNumber *_Nullable sys_number(const char *name);
/// The first 4 bytes of an opaque sysctl (kern.hakios.mali_failures: how many so far), or nil.
NSNumber *_Nullable sys_first_word(const char *name);

/// Ticks per processor since the start: [[user, system, idle, nice], ...]; empty when refused.
NSArray<NSArray<NSNumber *> *> *sys_cpu_ticks(void);
/// The clock of one processor in MHz, measured by counting (about 0.1 ms on it); 0 when this kernel cannot place a thread.
double sys_measure_mhz(int cpu);

/// Bytes: total, free, active, inactive, wired, compressed, swap_used, swap_total (a missing key was refused).
NSDictionary<NSString *, NSNumber *> *sys_memory(void);
/// This app: cpu (seconds used so far) and memory (bytes).
NSDictionary<NSString *, NSNumber *> *sys_own_cost(void);
/// pid, name, cpu (seconds used so far, absent when the system refuses it), of every process.
NSArray<NSDictionary<NSString *, id> *> *sys_processes(void);
/// The address of an interface (en0), or nil. For the screen only.
NSString *_Nullable sys_address(NSString *interface);

/// A gradient drawn with OpenGL ES 3 and read back (RGBA8, rows from the top), or nil with the reason.
NSData *_Nullable sys_gles_gradient(int size, NSString *_Nullable *_Nullable why);

/// One line for the computer: the system log and /dev/console (which the port sends over USB).
void sys_console(NSString *line);

NS_ASSUME_NONNULL_END
