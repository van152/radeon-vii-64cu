/* One gfx906 HW_ID snapshot per wave. Keep SIMD, pipe, CU, SH and SE together. */
typedef unsigned int u32;
__attribute__((amdgpu_kernel)) void simd_census(__attribute__((address_space(1))) u32 *dst) {
    u32 i=__builtin_amdgcn_workgroup_id_x()*64u+__builtin_amdgcn_workitem_id_x();
    u32 slice=__builtin_amdgcn_s_getreg(4 | (4<<6) | (10<<11)); /* HW_ID[14:4] */
    u32 v=i^0x9e3779b9u;
    for (unsigned k=0;k<24;k++) v=(v^(v>>13))*0x85ebca6bu+k;
    dst[2*i]=slice; dst[2*i+1]=v;
}
