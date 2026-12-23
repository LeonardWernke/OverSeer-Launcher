#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RLP_FML_PATH_MAX 200U
#define RLP_FML_NAME_MAX 95U

bool rlp_fml_path_ok(const char *path);
bool rlp_fml_name_ok(const char *name);
bool rlp_fml_is_bin(const char *name);
bool rlp_fml_is_inside(const char *parent, const char *child);
bool rlp_fml_join(const char *dir, const char *name, char *out, size_t cap);
bool rlp_fml_parent(const char *path, char *out, size_t cap);
const char *rlp_fml_basename(const char *path);
bool rlp_fml_safe_fw_name(const char *in, char *out, size_t cap);
int  rlp_fml_cmp_entries(bool a_dir, const char *a_name, bool b_dir, const char *b_name);

#ifdef __cplusplus
}
#endif
