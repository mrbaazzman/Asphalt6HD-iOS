#ifndef ASPHALT6_VFS_H
#define ASPHALT6_VFS_H

#include <stdint.h>
#include <stdio.h>

void vfs_init(const char *root_dir, uint8_t *mem, uint32_t stderr_ptr_va);
const char *vfs_app_dir(void);
const char *vfs_userdata_dir(void);
int vfs_resolve_path(const char *guest_path, char *out_host, size_t out_cap, int for_write);

uint32_t vfs_fopen(uint8_t *mem, const char *path, const char *mode);
int vfs_fclose(uint32_t file_va);
uint32_t vfs_fread(uint8_t *mem, uint32_t dst_va, uint32_t size, uint32_t count, uint32_t file_va);
uint32_t vfs_fwrite(const uint8_t *mem, uint32_t src_va, uint32_t size, uint32_t count, uint32_t file_va);
int vfs_fseek(uint32_t file_va, int32_t offset, int whence);
int32_t vfs_ftell(uint32_t file_va);
int vfs_fflush(uint32_t file_va);
int vfs_fileno(uint32_t file_va);
FILE *vfs_host_fp(uint32_t file_va);
FILE *vfs_host_fp_by_fd(int fd);

uint32_t vfs_opendir(uint8_t *mem, const char *path);
uint32_t vfs_readdir(uint8_t *mem, uint32_t dir_va);
int vfs_closedir(uint32_t dir_va);
int vfs_stat(const char *path, uint8_t *guest_stat_buf);

#endif /* ASPHALT6_VFS_H */
