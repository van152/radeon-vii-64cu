#ifndef R7_MATRIX_HOST_H
#define R7_MATRIX_HOST_H
#include "matrix_layout.h"
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

/* The two input matrices contain multiples of 1/128 in [-127/128,127/128].
   Every exact partial sum is an integer times 2^-14 and fits binary32.
   For the other path, round the accumulated value to 11 significant bits
   after EACH fused step. Nonzero results are always normal binary16. */
static int matrix_half(int q) {
    unsigned n=(unsigned)abs(q);
    if (n<2048) return q;
    unsigned shift=31u-(unsigned)__builtin_clz(n)-10u;
    unsigned high=n>>shift, rem=n-(high<<shift), tie=1u<<(shift-1);
    if (rem>tie || (rem==tie && (high&1))) ++high;
    return q<0 ? -(int)(high<<shift) : (int)(high<<shift);
}

/* Encode a Q14 value that is already exactly representable in binary16. */
static uint32_t matrix_bits16(int q) {
    if (!q) return 0;
    unsigned n=(unsigned)abs(q), top=31u-(unsigned)__builtin_clz(n);
    unsigned sig=top>10 ? n>>(top-10) : n<<(10-top);
    return (q<0 ? 0x8000u : 0u) | ((top<<10)+sig);
}

static int matrix_inputs[MATRIX_INPUTS];
static uint32_t expected16[AREA], expected32[AREA];
static unsigned char differs[AREA];

static void matrix_prepare(uint32_t *input) {
    uint32_t state=0x714906u;
    for (unsigned i=0; i<MATRIX_INPUTS; ++i) {
        state=state*1664525u+1013904223u;
        matrix_inputs[i]=(int)((state>>16)%255u)-127;
        input[i]=matrix_bits16(matrix_inputs[i]*128);
    }
    unsigned distinct=0, max_delta=0;
    for (unsigned pos=0; pos<AREA; ++pos) {
        unsigned row=pos/SIDE, col=pos%SIDE;
        int exact=0, half=0;
        for (unsigned k=0; k<SIDE; ++k) {
            int product=matrix_inputs[row*SIDE+k]*matrix_inputs[AREA+k*SIDE+col];
            exact+=product;
            half=matrix_half(half+product);
        }
        float f=(float)exact/16384.0f;
        memcpy(&expected32[pos],&f,sizeof(f));
        expected16[pos]=matrix_bits16(half);
        differs[pos]=(half!=matrix_half(exact));
        distinct+=differs[pos];
        unsigned delta=(unsigned)abs(half-exact);
        if (delta>max_delta) max_delta=delta;
    }
    printf("matrix side=%u copies=%u inputs=fp16 distinct=%u max_delta_q14=%u\n",
           SIDE,COPIES,distinct,max_delta);
}

/* Called after ID bounds and integer checks. Compare each cell against
   both the CPU reference and replica zero. Count distinct CU IDs per cell. */
static int matrix_check(const uint32_t *out, unsigned trial) {
    unsigned e16=0, e32=0, repeat=0, seen[4]={0}, spread[COPIES+1]={0};
    for (unsigned pos=0; pos<AREA; ++pos) {
        uint64_t ids=0;
        const uint32_t *base=out+MATRIX_WORDS*pos;
        for (unsigned copy=0; copy<COPIES; ++copy) {
            const uint32_t *r=base+copy*MATRIX_WORDS*AREA;
            unsigned se=r[0]>>5, cu=r[0]&15;
            if (se>=4 || (r[0]&16) || !(expected[se] & (1u<<cu))) return 0;
            ids |= UINT64_C(1) << (16*se+cu);
            int bad16=r[2]!=expected16[pos], bad32=r[3]!=expected32[pos];
            if ((bad16 || bad32) && !e16 && !e32)
                fprintf(stderr,"matrix mismatch: row=%u col=%u copy=%u SE=%u CU=%u got=%04x/%08x expected=%04x/%08x\n",
                        pos/SIDE,pos%SIDE,copy,se,cu,r[2],r[3],expected16[pos],expected32[pos]);
            e16+=bad16; e32+=bad32;
            repeat+=(r[2]!=base[2] || r[3]!=base[3]);
            if (!bad16 && !bad32 && differs[pos]) seen[se]|=1u<<cu;
        }
        ++spread[__builtin_popcountll(ids)];
    }
    printf("gemm trial=%u cells=%u errors16=%u errors32=%u replica_errors=%u "
           "witness=%04x,%04x,%04x,%04x spread=%u,%u,%u,%u\n",
           trial,AREA*COPIES,e16,e32,repeat,seen[0],seen[1],seen[2],seen[3],
           spread[1],spread[2],spread[3],spread[4]);
    for (unsigned se=0; se<4; ++se) if (seen[se]!=expected[se]) return 0;
    return !(e16 || e32 || repeat);
}
#endif
