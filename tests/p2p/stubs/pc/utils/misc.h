#ifndef P2P_TEST_MISC_H
#define P2P_TEST_MISC_H
/* Замена src/pc/utils/misc.h: только clock_elapsed и MIN/MAX,
 * нужные packet_reliable.c / packet_ordered.c / sync_object.c.
 * Реализация clock_elapsed — фейковые часы в harness_common.c. */
#include <PR/ultratypes.h>

f32 clock_elapsed(void);

#ifndef MIN
#define MIN(a, b) (((a) < (b)) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) (((a) > (b)) ? (a) : (b))
#endif

#endif
