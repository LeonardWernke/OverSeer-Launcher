#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RLP_FML_PATH_MAX 200U
#define RLP_FML_NAME_MAX 95U

/* Text file next to an app on the card: <file>.src, one "key=value" per line. */
#define RLP_FML_SRC_NAME_MAX 63U
#define RLP_FML_SRC_FID_MAX  39U
#define RLP_FML_SRC_VER_MAX  23U
#define RLP_FML_SRC_DATE_MAX 10U
#define RLP_FML_SRC_APP_LEN  16U
#define RLP_FML_SRC_FILE_MAX 512U

typedef struct {
    char name[RLP_FML_SRC_NAME_MAX + 1U];
    char fid[RLP_FML_SRC_FID_MAX + 1U];
    char version[RLP_FML_SRC_VER_MAX + 1U];
    char date[RLP_FML_SRC_DATE_MAX + 1U];
    char app[RLP_FML_SRC_APP_LEN + 1U];
} rlp_fml_src_t;

bool rlp_fml_path_ok(const char *path);
bool rlp_fml_name_ok(const char *name);
bool rlp_fml_is_bin(const char *name);
bool rlp_fml_is_inside(const char *parent, const char *child);
bool rlp_fml_join(const char *dir, const char *name, char *out, size_t cap);
bool rlp_fml_parent(const char *path, char *out, size_t cap);
const char *rlp_fml_basename(const char *path);
bool rlp_fml_safe_fw_name(const char *in, char *out, size_t cap);
int  rlp_fml_cmp_entries(bool a_dir, const char *a_name, bool b_dir, const char *b_name);
/* Tells two builds of an app apart: the ELF hash, or the image hash when the app has none. */
bool rlp_fml_src_app_hex(const uint8_t elf_sha[32], const uint8_t img_sha[32], char out[17]);
size_t rlp_fml_src_format(const rlp_fml_src_t *src, char *out, size_t cap);
bool rlp_fml_src_parse(const char *text, size_t len, rlp_fml_src_t *out);

#ifdef __cplusplus
}
#endif
