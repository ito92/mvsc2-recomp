/* Translate the toolkit's decoded NV2A instructions to GLSL. The interpreter remains the reference for
 * register addressing, paired MAC/ILU writes, masks, and arithmetic. The generated shader receives the
 * original vertex attributes and the runtime constants, then lets GL rasterize and clip the triangles. */
#include "mvc2_vsh_glsl.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct { char *next; size_t left; int ok; const uint8_t *slot; } ShaderText;

static void emit(ShaderText *text, const char *fmt, ...)
{
    va_list args;
    int len;
    if (!text->ok) return;
    va_start(args, fmt);
    len = vsnprintf(text->next, text->left, fmt, args);
    va_end(args);
    if (len < 0 || (size_t)len >= text->left) { text->ok = 0; return; }
    text->next += len;
    text->left -= (size_t)len;
}

static void source(ShaderText *text, const Nv2aVshInstruction *d, int k, char name)
{
    const Nv2aVshSource *s = &d->src[k];
    const char *components = "xyzw";
    emit(text, "vec4 nv%c = ", name);
    if (!(d->need & (1u << k))) { emit(text, "vec4(0.0);\n"); return; }
    if (s->neg) emit(text, "-");
    if (s->mux == 1) emit(text, "R%u", s->reg <= 12 ? s->reg : 0);
    else if (s->mux == 2) emit(text, "V%u", d->input);
    else if (d->rel) emit(text, "nv_const(%u + nvAddress)", d->cidx);
    else emit(text, "nv_k(%u)", text->slot ? text->slot[d->cidx < NV2A_VSH_CONSTANTS ? d->cidx : 0]
                                          : (d->cidx < NV2A_VSH_CONSTANTS ? d->cidx : 0));
    emit(text, ".%c%c%c%c;\n", components[s->sw[0]], components[s->sw[1]], components[s->sw[2]], components[s->sw[3]]);
}

static void masked_write(ShaderText *text, char file, unsigned reg, unsigned mask, char src)
{
    char sw[5];
    unsigned n = 0;
    for (unsigned i = 0; i < 4; ++i)
        if (mask & (8u >> i)) sw[n++] = "xyzw"[i];
    if (!n) return;
    sw[n] = 0;
    emit(text, "%c%u.%s = nv%c.%s;\n", file, reg, sw, src, sw);
}

static int instruction(ShaderText *text, const Nv2aVshInstruction *d)
{
    static const char *const mac[] = {
        "vec4(0.0)", "nvA", "nvA*nvB", "nvA+nvC", "nvA*nvB+nvC",
        "vec4(nvA.x*nvB.x + nvA.y*nvB.y + nvA.z*nvB.z)",
        "vec4(nvA.x*nvB.x + nvA.y*nvB.y + nvA.z*nvB.z + nvB.w)",
        "vec4(nvA.x*nvB.x + nvA.y*nvB.y + nvA.z*nvB.z + nvA.w*nvB.w)",
        "vec4(1.0, nvA.y*nvB.y, nvA.z, nvB.w)",
        "mix(nvB,nvA,lessThan(nvA,nvB))", "mix(nvB,nvA,greaterThanEqual(nvA,nvB))",
        "vec4(lessThan(nvA,nvB))", "vec4(greaterThanEqual(nvA,nvB))", "nvA"
    };
    static const char *const ilu[] = {
        "vec4(0.0)", "nvC", "vec4(nv_rcp(nvC.x))", "vec4(nv_rcc(nvC.x))",
        "vec4(nvC.x == 0.0 ? nv_inf() : inversesqrt(abs(nvC.x)))",
        "vec4(exp2(floor(nvC.x)), fract(nvC.x), exp2(nvC.x), 1.0)",
        "nv_log(nvC.x)", "nv_lit(nvC)"
    };
    unsigned ilu_reg = d->mac ? 1u : d->tdst;
    if (d->mac >= sizeof mac / sizeof mac[0] || d->ilu >= sizeof ilu / sizeof ilu[0]) return 0;
    emit(text, "{\n");
    source(text, d, 0, 'A');
    source(text, d, 1, 'B');
    source(text, d, 2, 'C');
    /* Both units read their operands before either writes a register. */
    emit(text, "vec4 nvM = %s;\nvec4 nvI = %s;\n", mac[d->mac], ilu[d->ilu]);
    if (d->mac == 13) emit(text, "nvAddress = int(floor(nvA.x + 0.001));\n");
    if (d->mac && d->mac != 13 && d->tdst <= 12) masked_write(text, 'R', d->tdst, d->mac_mask, 'M');
    if (d->ilu && ilu_reg <= 12) masked_write(text, 'R', ilu_reg, d->ilu_mask, 'I');
    if (d->out_reg && d->oaddr < 13)
        masked_write(text, d->oaddr == 0 ? 'R' : 'O', d->oaddr == 0 ? 12 : d->oaddr,
                     d->omask, d->out_ilu ? 'I' : 'M');
    emit(text, "}\n");
    return text->ok;
}

int mvc2_vsh_glsl(const Nv2aVshProgram *program, int swap_rb, int verify, const uint8_t *slot, unsigned set_size,
                  unsigned sets, char *out, size_t capacity)
{
    ShaderText text = {out, capacity, capacity != 0, slot};
    unsigned location = 0;
    if (!program->count || program->count > NV2A_VSH_SLOTS || !program->instructions[program->count - 1].end)
        return 0;
    for (unsigned i = 0; i < NV2A_VSH_INPUTS; ++i)
        if (program->input_mask & (1u << i)) emit(&text, "layout(location=%u) in vec4 V%u;\n", location++, i);
    /* The constants: `sets` sets of `set_size` in a uniform block, the vertex's set given with it, so draws whose
     * constants differ still go to GL as one (gpu_backend_gl.c). With `slot`, each constant register is at its slot
     * of a set (only those the program reads); without, a set is the 192 registers (relative addressing). */
    emit(&text, "layout(location=%u) in float nvSetIn;\n", location);
    emit(&text,
        "layout(std140) uniform NvConstants { vec4 nv_c[%u]; };\nint nvSet;\n"
        "vec4 nv_k(int i) { return nv_c[nvSet*%u + i]; }\n", set_size * sets, set_size);
    emit(&text,
        "uniform vec2 u_surf, u_aa, u_uvscale; uniform float u_pixofs;\n"
        "out vec4 v_col; out vec2 v_uv;\n"
        "vec4 nv_const(int i) { return nv_k((i >= 0 && i < 192) ? i : 0); }\n"
        "float nv_inf() { return uintBitsToFloat(0x7f800000u); }\n"
        "float nv_rcp(float x) { return x == 0.0 ? nv_inf() : 1.0/x; }\n"
        "float nv_rcc(float x) { float f=1.0/x; float v=clamp(abs(f),5.42101e-20,1.884467e19); return f<0.0 ? -v : v; }\n"
        "vec4 nv_log(float v) { float x=abs(v); if (x==0.0) return vec4(-nv_inf(),1.0,-nv_inf(),1.0);"
        " float e=floor(log2(x)); return vec4(e,x/exp2(e),log2(x),1.0); }\n"
        "vec4 nv_lit(vec4 v) { return vec4(1.0,max(v.x,0.0),v.x>0.0 ? pow(max(v.y,0.0),clamp(v.w,-127.9961,127.9961)) : 0.0,1.0); }\n");
    if (verify) emit(&text, "out vec4 nv_check_pos, nv_check_color, nv_check_tex;\n");
    emit(&text, "void main() {\nint nvAddress=0;\nnvSet=int(nvSetIn+0.5);\n");
    for (unsigned i = 0; i <= 12; ++i) emit(&text, "vec4 R%u=vec4(0.0);\n", i);
    for (unsigned i = 1; i <= 12; ++i)
        emit(&text, "vec4 O%u=vec4(0.0,0.0,0.0,%s);\n", i, (i == 3 || i == 4 || i >= 9) ? "1.0" : "0.0");
    for (unsigned i = 0; i < program->count; ++i)
        if (!instruction(&text, &program->instructions[i])) return 0;

    emit(&text,
        "vec4 color=mix(vec4(0.0),clamp(O3,0.0,1.0),greaterThanEqual(O3,vec4(0.0)));\n");
    if (verify) emit(&text, "nv_check_pos=R12; nv_check_color=color; nv_check_tex=O9;\n");
    /* The D3D epilogue has already converted oPos to screen coordinates. Undo the divide for GL's
     * homogeneous clipper and perspective-correct rasterization, preserving the original pixel center. */
    emit(&text,
        "float w=floatBitsToUint(R12.w)==0u ? 1.0 : R12.w;\n"
        "vec2 p=R12.xy*u_aa+vec2(u_pixofs);\n"
        "vec2 ndc=p/u_surf*2.0-1.0;\n"
        "float z=min(R12.z/16777215.0,1.0)*2.0-1.0;\n"
        "gl_Position=vec4(ndc*w,z*w,w);\n"
        "color=floor(color*255.0+0.5)/255.0;\n"
        "v_col=color%s; v_uv=O9.xy*u_uvscale;\n}\n", swap_rb ? ".bgra" : "");
    return text.ok;
}
