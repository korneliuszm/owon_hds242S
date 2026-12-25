// SLOW marks a function that runs rarely (a command setter, a menu action): ld/app.ld.in links it past the fast
// flash. Only GCC for ARM has it; the host builds ignore it.
#ifndef HOT_H
#define HOT_H

#if defined(__arm__) && defined(__GNUC__) && !defined(__clang__)
#define SLOW_STR_(x) #x
#define SLOW_STR(x) SLOW_STR_(x)
// A section of its own per line (--gc-sections drops it alone), not named .text*: the hot rule would take it
#define SLOW __attribute__((noinline, section(".slow.text." SLOW_STR(__LINE__))))
// FAST: the opposite, one busy function of a cold file (COLD_FILES)
#define FAST __attribute__((noinline, section(".fast.text." SLOW_STR(__LINE__))))
#else
#define SLOW
#define FAST
#endif

#endif
