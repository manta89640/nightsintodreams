/* PORT_HOT marks the functions that run for every vertex or polygon. A
 * platform can place them in fast memory (the DSi build puts them in the
 * ARM9's ITCM, out of reach of its 8 KB instruction cache's evictions). */
#ifndef PORT_COMMON_HOT_H
#define PORT_COMMON_HOT_H

#ifndef PORT_HOT
#define PORT_HOT
#endif

#endif
