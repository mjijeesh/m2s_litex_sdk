#ifndef __SF2_MDDR_INIT_H
#define __SF2_MDDR_INIT_H

#include <stdint.h>

/* Returns 0 on success (DDR_READY / INIT_DONE asserted), -1 on timeout. */
int sf2_mddr_init(void);

#endif /* __SF2_MDDR_INIT_H */