#ifndef MVC2_VSH_GLSL_H
#define MVC2_VSH_GLSL_H

#include <stddef.h>
#include <stdint.h>
#include "kernel/nv2a_vsh_interp.h"

/* Emit the body of a GL vertex shader for the current NV2A vertex program.
 * The backend supplies the GLSL version/precision header. */
/* slot: each constant register's slot in a set (NULL: the register itself, set_size 192); sets: per draw. */
int mvc2_vsh_glsl(const Nv2aVshProgram *program, int swap_rb, int verify, const uint8_t *slot, unsigned set_size,
                  unsigned sets, char *out, size_t capacity);

#endif
