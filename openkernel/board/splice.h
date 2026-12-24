/* What the splice's hand-off needs on both sides of C and assembly.
 *
 * CPU1 and CPU2 are released by the camera's c_start long before it hands
 * this kernel the machine, so they wait for this word rather than being
 * started.  It is a magic value and not a flag because they reach that wait
 * before CPU0 has cleared .bss, and the block 00 padding .bss is linked into
 * is not zero. */
#ifndef SPLICE_H
#define SPLICE_H

#define SPLICE_GO 0x5A17C0DE

#endif
