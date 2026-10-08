/*
** This file has been pre-processed with DynASM.
** https://luajit.org/dynasm.html
** DynASM version 1.5.0, DynASM x64 version 1.5.0
** DO NOT EDIT! The original file is in "prog_kernel_x64.dasc".
*/

#line 1 "prog_kernel_x64.dasc"
/* SPDX-License-Identifier: MIT
 * Generate with the command in dynasm/README; commit the generated header.
 * The entry point takes packet scratch storage and uses no context pointers.
 */
//|.arch x64
#if DASM_VERSION != 10500
#error "Version mismatch between DynASM and included encoding engine"
#endif
#line 6 "prog_kernel_x64.dasc"
//|.section code
#define DASM_SECTION_CODE	0
#define DASM_MAXSECTION		1
#line 7 "prog_kernel_x64.dasc"
//|.actionlist kernel_actions
static const unsigned char kernel_actions[294] = {
  64,15,40,192,240,132,240,52,255,64,15,16,128,253,240,140,233,255,254,0,252,
  243,15,30,252,250,255,72,137,200,255,72,137,252,248,255,186,0,0,128,63,102,
  15,110,226,102,15,112,228,0,186,0,0,0,128,102,15,110,252,234,102,15,112,252,
  237,0,255,15,87,197,255,15,40,205,15,85,200,15,40,193,255,15,40,205,15,85,
  200,186,0,0,0,75,102,15,110,210,102,15,112,210,0,15,194,202,1,15,40,217,15,
  84,200,252,243,15,91,201,15,91,201,15,40,208,15,194,209,1,15,84,212,15,92,
  202,15,40,213,15,84,208,15,86,202,15,84,203,15,85,216,15,86,203,15,40,193,
  255,15,40,204,15,94,200,15,40,193,255,15,40,205,15,85,200,15,81,201,15,40,
  196,15,94,193,255,15,88,193,255,15,92,193,255,15,89,193,255,15,93,193,255,
  15,95,193,255,15,194,193,0,15,84,196,255,15,194,193,4,15,84,196,255,15,194,
  193,1,15,84,196,255,15,194,193,2,15,84,196,255,15,194,200,1,15,40,193,15,
  84,196,255,15,194,200,2,15,40,193,15,84,196,255,15,87,219,15,194,195,4,15,
  84,200,15,85,194,15,86,193,255,15,17,128,233,255,64,15,17,128,253,240,140,
  233,255,64,15,40,192,240,140,255,195,255
};

#line 8 "prog_kernel_x64.dasc"

static void
kernel_x64_load(struct kernel_assembler *Dst, GLuint value, GLint target)
{
    GLint reg = Dst->registers[value];
    if (reg >= 0) {
        //| movaps xmm(target), xmm(reg)
        dasm_put(Dst, 0, (target), (reg));
#line 15 "prog_kernel_x64.dasc"
    } else {
        //| movups xmm(target), [rax + value * 16]
        dasm_put(Dst, 9, (target), value * 16);
#line 17 "prog_kernel_x64.dasc"
    }
}

static GLboolean
kernel_x64_emit(struct kernel_assembler *Dst, const struct mesa_kernel *k)
{
    GLuint step, i, c;
    const GLuint first = k->uniform_count + k->input_count;
    memset(Dst->registers, 0xff, k->count * sizeof(GLint));
    memset(Dst->resident, 0xff, sizeof(Dst->resident));
    for (i = 0; i < MESA_KERNEL_OUTPUTS; ++i)
        for (c = 0; c < 4; ++c)
            if (k->output[i][c] != MESA_KERNEL_NONE)
                Dst->outputs[k->output[i][c]] = 1;
    for (step = first; step < k->count; ++step) {
        const struct mesa_kernel_node *n = k->nodes + k->schedule[step];
        GLuint arity = n->op <= MESA_K_RSQ ? 1 :
            (n->op == MESA_K_SELECT ? 3 : 2);
        for (c = 0; c < arity; ++c) Dst->last_use[n->src[c]] = step;
    }
    dasm_init(Dst, 1);
    dasm_setupglobal(Dst, NULL, 0);
    dasm_setup(Dst, kernel_actions);
    //|.code
    dasm_put(Dst, 18);
#line 41 "prog_kernel_x64.dasc"
    /* ENDBR64 is a nop on CPUs without CET. It permits indirect entry
     * when the embedding application enables branch tracking. */
    //|.byte 0xf3, 0x0f, 0x1e, 0xfa
    dasm_put(Dst, 20);
#line 44 "prog_kernel_x64.dasc"
#ifdef _WIN32
    //| mov rax, rcx
    dasm_put(Dst, 27);
#line 46 "prog_kernel_x64.dasc"
#else
    //| mov rax, rdi
    dasm_put(Dst, 31);
#line 48 "prog_kernel_x64.dasc"
#endif
    //| mov edx, 0x3f800000
    //| movd xmm4, edx
    //| pshufd xmm4, xmm4, 0
    //| mov edx, 0x80000000
    //| movd xmm5, edx
    //| pshufd xmm5, xmm5, 0
    dasm_put(Dst, 36);
#line 55 "prog_kernel_x64.dasc"
    for (step = first; step < k->count; ++step) {
        GLuint id = k->schedule[step];
        const struct mesa_kernel_node *n = k->nodes + id;
#ifndef _WIN32
        GLuint slot = 10;
#endif
        kernel_x64_load(Dst, n->src[0], 0);
        if (n->op > MESA_K_RSQ) kernel_x64_load(Dst, n->src[1], 1);
        switch (n->op) {
        case MESA_K_NEG:
            //| xorps xmm0, xmm5
            dasm_put(Dst, 67);
#line 66 "prog_kernel_x64.dasc"
            break;
        case MESA_K_ABS:
            //| movaps xmm1, xmm5
            //| andnps xmm1, xmm0
            //| movaps xmm0, xmm1
            dasm_put(Dst, 71);
#line 71 "prog_kernel_x64.dasc"
            break;
        case MESA_K_FLOOR:
            /* Every finite float with magnitude >= 2^23 is integral.
             * Use integer conversion only for smaller values; preserve
             * large values, infinities, NaNs, and the sign of zero. */
            //| movaps xmm1, xmm5
            //| andnps xmm1, xmm0
            //| mov edx, 0x4b000000
            //| movd xmm2, edx
            //| pshufd xmm2, xmm2, 0
            //| cmpps xmm1, xmm2, 1
            //| movaps xmm3, xmm1
            //| andps xmm1, xmm0
            //| cvttps2dq xmm1, xmm1
            //| cvtdq2ps xmm1, xmm1
            //| movaps xmm2, xmm0
            //| cmpps xmm2, xmm1, 1
            //| andps xmm2, xmm4
            //| subps xmm1, xmm2
            //| movaps xmm2, xmm5
            //| andps xmm2, xmm0
            //| orps xmm1, xmm2
            //| andps xmm1, xmm3
            //| andnps xmm3, xmm0
            //| orps xmm1, xmm3
            //| movaps xmm0, xmm1
            dasm_put(Dst, 81);
#line 97 "prog_kernel_x64.dasc"
            break;
        case MESA_K_RCP:
            //| movaps xmm1, xmm4
            //| divps xmm1, xmm0
            //| movaps xmm0, xmm1
            dasm_put(Dst, 154);
#line 102 "prog_kernel_x64.dasc"
            break;
        case MESA_K_RSQ:
            //| movaps xmm1, xmm5
            //| andnps xmm1, xmm0
            //| sqrtps xmm1, xmm1
            //| movaps xmm0, xmm4
            //| divps xmm0, xmm1
            dasm_put(Dst, 164);
#line 109 "prog_kernel_x64.dasc"
            break;
        case MESA_K_ADD:
            //| addps xmm0, xmm1
            dasm_put(Dst, 180);
#line 112 "prog_kernel_x64.dasc"
            break;
        case MESA_K_SUB:
            //| subps xmm0, xmm1
            dasm_put(Dst, 184);
#line 115 "prog_kernel_x64.dasc"
            break;
        case MESA_K_MUL:
            //| mulps xmm0, xmm1
            dasm_put(Dst, 188);
#line 118 "prog_kernel_x64.dasc"
            break;
        case MESA_K_MIN:
            //| minps xmm0, xmm1
            dasm_put(Dst, 192);
#line 121 "prog_kernel_x64.dasc"
            break;
        case MESA_K_MAX:
            //| maxps xmm0, xmm1
            dasm_put(Dst, 196);
#line 124 "prog_kernel_x64.dasc"
            break;
        case MESA_K_EQ:
            //| cmpps xmm0, xmm1, 0
            //| andps xmm0, xmm4
            dasm_put(Dst, 200);
#line 128 "prog_kernel_x64.dasc"
            break;
        case MESA_K_NE:
            //| cmpps xmm0, xmm1, 4
            //| andps xmm0, xmm4
            dasm_put(Dst, 208);
#line 132 "prog_kernel_x64.dasc"
            break;
        case MESA_K_LT:
            //| cmpps xmm0, xmm1, 1
            //| andps xmm0, xmm4
            dasm_put(Dst, 216);
#line 136 "prog_kernel_x64.dasc"
            break;
        case MESA_K_LE:
            //| cmpps xmm0, xmm1, 2
            //| andps xmm0, xmm4
            dasm_put(Dst, 224);
#line 140 "prog_kernel_x64.dasc"
            break;
        case MESA_K_GT:
            //| cmpps xmm1, xmm0, 1
            //| movaps xmm0, xmm1
            //| andps xmm0, xmm4
            dasm_put(Dst, 232);
#line 145 "prog_kernel_x64.dasc"
            break;
        case MESA_K_GE:
            //| cmpps xmm1, xmm0, 2
            //| movaps xmm0, xmm1
            //| andps xmm0, xmm4
            dasm_put(Dst, 243);
#line 150 "prog_kernel_x64.dasc"
            break;
        case MESA_K_SELECT:
            kernel_x64_load(Dst, n->src[2], 2);
            //| xorps xmm3, xmm3
            //| cmpps xmm0, xmm3, 4
            //| andps xmm1, xmm0
            //| andnps xmm0, xmm2
            //| orps xmm0, xmm1
            dasm_put(Dst, 254);
#line 158 "prog_kernel_x64.dasc"
            break;
        default: return GL_FALSE;
        }
#ifdef _WIN32
        /* Windows XMM6..15 are nonvolatile. The first Windows backend
         * uses scratch slots so this stays a true leaf function: no
         * stack adjustment, saved registers, or unwind table is needed. */
        //| movups [rax + id * 16], xmm0
        dasm_put(Dst, 271, id * 16);
#line 166 "prog_kernel_x64.dasc"
#else
        /* Retain SSA values in XMM6..15. Expired values need no store;
         * evict the value whose last use is furthest away if necessary.
         * Scratch slots are only written for spills and shader outputs. */
        for (i = 0; i < 10; ++i) {
            GLuint old = Dst->resident[i];
            if (old != MESA_KERNEL_NONE && Dst->last_use[old] <= step) {
                Dst->registers[old] = -1;
                Dst->resident[i] = MESA_KERNEL_NONE;
            }
            if (Dst->resident[i] == MESA_KERNEL_NONE) slot = i;
        }
        if (slot == 10) {
            slot = 0;
            for (i = 1; i < 10; ++i)
                if (Dst->last_use[Dst->resident[i]] >
                    Dst->last_use[Dst->resident[slot]]) slot = i;
            i = Dst->resident[slot];
            //| movups [rax + i * 16], xmm(slot + 6)
            dasm_put(Dst, 276, (slot + 6), i * 16);
#line 185 "prog_kernel_x64.dasc"
            Dst->registers[i] = -1;
        }
        Dst->resident[slot] = id;
        Dst->registers[id] = slot + 6;
        //| movaps xmm(slot + 6), xmm0
        dasm_put(Dst, 285, (slot + 6));
#line 190 "prog_kernel_x64.dasc"
        if (Dst->outputs[id]) {
            //| movups [rax + id * 16], xmm0
            dasm_put(Dst, 271, id * 16);
#line 192 "prog_kernel_x64.dasc"
        }
#endif
    }
    //| ret
    dasm_put(Dst, 292);
#line 196 "prog_kernel_x64.dasc"
    return GL_TRUE;
}
