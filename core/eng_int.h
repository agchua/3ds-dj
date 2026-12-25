// Private to engine.c and autodj.c.
#pragma once
#include "dj.h"
void eng_do(int op, int a, int b, f32 f);        // audio thread: runs a command at once
void adj_init(void);
void adj_enable(bool on);                        // audio thread
void adj_block(const eng_view *v);               // audio thread, once per block, v->d fresh
bool adj_background(void);                       // loader thread: outro search, track choice
