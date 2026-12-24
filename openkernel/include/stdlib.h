/* There is no libc for this target: FreeRTOS only wants size_t and NULL from
 * <stdlib.h>, and its own allocator from portable/MemMang. */
#ifndef OPENKERNEL_STDLIB_H
#define OPENKERNEL_STDLIB_H
#include <stddef.h>
void abort(void) __attribute__((noreturn));
#endif
