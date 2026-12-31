/* Radeon VII: query DRM topology, optionally cached ATOM metadata. No GPU queues. */
#include <drm/amdgpu_drm.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

/* Read only the relevant headers in the kernel-cached ATOM image. */
static unsigned atom_le16(const uint8_t *p)
{
    return p[0] | ((unsigned)p[1] << 8);
}

static int bios_query(int fd, unsigned type, unsigned off, void *dst, unsigned len)
{
    struct drm_amdgpu_info q = {
        .return_pointer = (uintptr_t)dst, .return_size = len,
        .query = AMDGPU_INFO_VBIOS, .vbios_info = {.type = type, .offset = off},
    };
    return ioctl(fd, DRM_IOCTL_AMDGPU_INFO, &q);
}

static int atom_prefix(int fd, unsigned size, unsigned off, uint8_t *dst, unsigned len)
{
    if (!off || off > size || len < 4 || len > size - off ||
        bios_query(fd, AMDGPU_INFO_VBIOS_IMAGE, off, dst, len))
        return 0;
    return atom_le16(dst) >= len && atom_le16(dst) <= size - off;
}

/* ROM 2.2, master tables 2.1, gfx_info 2.4 only. Never run ATOM commands. */
static int read_atom(int fd)
{
    uint32_t size = 0;
    uint8_t sig[2], ptr[2], rom[34], data[34], cmd[6], init[4], gfx[48];
    if (bios_query(fd, AMDGPU_INFO_VBIOS_SIZE, 0, &size, sizeof(size)) ||
        size < 0x4a || size > 4 * 1024 * 1024 ||
        bios_query(fd, AMDGPU_INFO_VBIOS_IMAGE, 0, sig, sizeof(sig)) || atom_le16(sig) != 0xaa55 ||
        bios_query(fd, AMDGPU_INFO_VBIOS_IMAGE, 0x48, ptr, sizeof(ptr)) ||
        !atom_prefix(fd, size, atom_le16(ptr), rom, sizeof(rom)) || memcmp(rom + 4, "ATOM", 4))
        return 6;
    printf("atom cache_bytes=%u rom=%u.%u\n", size, rom[2], rom[3]);
    if (rom[2] != 2 || rom[3] != 2 ||
        !atom_prefix(fd, size, atom_le16(rom + 30), cmd, sizeof(cmd)) ||
        !atom_prefix(fd, size, atom_le16(rom + 32), data, sizeof(data)))
        return 7;
    printf("masters cmd=%u.%u data=%u.%u\n", cmd[2], cmd[3], data[2], data[3]);
    if (cmd[2] != 2 || cmd[3] != 1 || data[2] != 2 || data[3] != 1 ||
        !atom_prefix(fd, size, atom_le16(cmd + 4), init, sizeof(init)) ||
        /* Master data slot 14 is gfx_info; only its first 48 bytes are needed. */
        !atom_prefix(fd, size, atom_le16(data + 4 + 2 * 14), gfx, sizeof(gfx)))
        return 8;
    printf("asic_init rev=%u.%u bytes=%u\n", init[2], init[3], atom_le16(init));
    printf("gfx_info rev=%u.%u bytes=%u\n", gfx[2], gfx[3], atom_le16(gfx));
    if (gfx[2] != 2 || gfx[3] != 4 || atom_le16(gfx) < 72)
        return 9;
    /* gfx_info 2.4: active_cu_per_sh is byte 44, distinct from max_cu_per_sh. */
    printf("atom se=%u sa_per_se=%u max_cu_per_sa=%u active_cu_per_sa=%u "
           "active_rb_per_se=%u golden_offset_nonzero=%u\n",
           gfx[6], gfx[9], gfx[8], gfx[44], gfx[45], atom_le16(gfx + 46) != 0);
    return 0;
}

int main(int argc, char **argv)
{
    int atom = argc == 2 && !strcmp(argv[1], "--atom");
    if (argc != 1 && !atom)
        return 1;
    struct stat expected, actual, node;
    if (!getuid() || !geteuid() ||
        stat("/sys/bus/pci/devices/0000:2f:00.0", &expected) ||
        stat("/sys/class/drm/renderD129/device", &actual) ||
        expected.st_dev != actual.st_dev || expected.st_ino != actual.st_ino)
        return 2;
    int fd = open("/dev/dri/renderD129", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0 || fstat(fd, &node) || !S_ISCHR(node.st_mode) ||
        major(node.st_rdev) != 226 || minor(node.st_rdev) != 129)
        return 3;
    struct drm_amdgpu_info_device info = {0};
    struct drm_amdgpu_info request = {
        .return_pointer = (uintptr_t)&info,
        .return_size = sizeof(info),
        .query = AMDGPU_INFO_DEV_INFO,
    };
    if (ioctl(fd, DRM_IOCTL_AMDGPU_INFO, &request)) {
        perror("AMDGPU_INFO_DEV_INFO");
        return 4;
    }
    if (info.device_id != 0x66af || info.num_shader_engines != 4 ||
        info.num_shader_arrays_per_engine != 1 || info.num_cu_per_sh != 16)
        return 5;
    printf("drm device=%04x se=%u sa_per_se=%u cu_per_sa=%u active=%u bitmap=",
           info.device_id, info.num_shader_engines, info.num_shader_arrays_per_engine,
           info.num_cu_per_sh, info.cu_active_number);
    for (int i = 0; i < 4; ++i)
        printf("%s%04x", i ? "," : "", info.cu_bitmap[i][0]);
    printf(" ao=");
    for (int i = 0; i < 4; ++i)
        printf("%s%04x", i ? "," : "", info.cu_ao_bitmap[i][0]);
    putchar(10);
    int ret = atom ? read_atom(fd) : 0;
    return close(fd) ? 10 : ret;
}
