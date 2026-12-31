#include "matrix_layout.h"
typedef unsigned int u32;
typedef unsigned short u16;
typedef __attribute__((address_space(1))) u32 global_word;

__attribute__((amdgpu_kernel)) void matrix_census(global_word *dst) {
    u32 i = __builtin_amdgcn_workgroup_id_x()*64u + __builtin_amdgcn_workitem_id_x();
    u32 id = __builtin_amdgcn_s_getreg(4 | (4<<6) | (10<<11));
    u32 v = i ^ 0x9e3779b9u;
    for (u32 j=0; j<24; ++j) v=(v^(v>>13))*0x85ebca6bu+j;

    /* Each replica independently computes C=A*B in row-major order. */
    const global_word *a = dst + INPUT_BASE, *b = a + AREA;
    u32 row=(i%AREA)/SIDE, col=i%SIDE;
    _Float16 half_sum = 0;
    float full_sum = 0;
#pragma clang loop unroll(disable)
    for (u32 k=0; k<SIDE; ++k) {
        _Float16 x=__builtin_bit_cast(_Float16, (u16)a[row*SIDE+k]);
        _Float16 y=__builtin_bit_cast(_Float16, (u16)b[k*SIDE+col]);
        half_sum=__builtin_fmaf16(x,y,half_sum);
        full_sum=__builtin_fmaf((float)x,(float)y,full_sum);
    }
    dst[MATRIX_WORDS*i]=id;
    dst[MATRIX_WORDS*i+1]=v;
    dst[MATRIX_WORDS*i+2]=__builtin_bit_cast(u16,half_sum);
    dst[MATRIX_WORDS*i+3]=__builtin_bit_cast(u32,full_sum);
}
