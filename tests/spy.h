#pragma once
#include "dj.h"
enum { SP_ADJ, SP_DECK, SP_SEQ, SP_SYN, SP_SMP, SP_MIX, SP_FX, SP_END, SP_N };
typedef struct { u32 now[SP_N] /* ns in this block */, bad, blocks, bad_block; int bad_where; i16 *mas; /* where the plain master of the next block goes */ } spy_t;
extern spy_t spy;
