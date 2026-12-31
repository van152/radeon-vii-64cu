/* One wave64 per workgroup. Record all four results for the same work item. */
typedef unsigned int u32;
typedef unsigned short u16;
__attribute__((amdgpu_kernel)) void fp_census(__attribute__((address_space(1))) u32 *dst) {
    u32 i = __builtin_amdgcn_workgroup_id_x()*64u + __builtin_amdgcn_workitem_id_x();
    u32 id = __builtin_amdgcn_s_getreg(4 | (4<<6) | (10<<11));
    u32 v = i ^ 0x9e3779b9u;
    for (u32 k = 0; k < 24; k++) v = (v ^ (v >> 13))*0x85ebca6bu + k;

    /* Normal binary inputs: |a|, b in [1,2), c = +/- 0.5. */
    u32 w = (i + 1u)*0x9e3779b1u;
    u32 a = 0x3f800000u | (v & 0x7fffffu) | ((i & 2u) << 30);
    u32 b = 0x3f800000u | (w & 0x7fffffu);
    u16 h = (u16)(0x3c00u | (v & 1023u) | ((i & 2u) << 14));
    u16 k = (u16)(0x3c00u | (w & 1023u));
    float c = (i & 1u) ? -0.5f : 0.5f;
    float f = __builtin_fmaf(__builtin_bit_cast(float,a), __builtin_bit_cast(float,b), c);
    _Float16 g = __builtin_fmaf16(__builtin_bit_cast(_Float16,h),
                                 __builtin_bit_cast(_Float16,k), (_Float16)c);
    dst[4*i] = id;
    dst[4*i+1] = v;
    dst[4*i+2] = __builtin_bit_cast(u32,f);
    dst[4*i+3] = __builtin_bit_cast(u16,g);
}
