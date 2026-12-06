#ifndef ZEFITE_APPS_CAP_MANIFEST_INTERNAL_H
#define ZEFITE_APPS_CAP_MANIFEST_INTERNAL_H

#include "zefite/apps/cap_manifest.h"
#include "zefite/kstring.h"

int cap_manifest_fail_validation(cap_manifest_validation_result_t *res,
                                 int err,
                                 const char *field,
                                 const char *detail);

bool cap_manifest_is_alnum_char(char c);
bool cap_manifest_is_valid_id_char(char c);
bool cap_manifest_bounded_str_len(const char *s, size_t max_buf, size_t *out_len);
bool cap_manifest_is_valid_reverse_dns_id(const char *id, size_t max_buf);
bool cap_manifest_is_valid_nonempty_text(const char *s, size_t max_buf);
bool cap_manifest_is_valid_vfs_path(const char *path, size_t max_buf);
bool cap_manifest_is_valid_path_list(const char *list, size_t max_buf);
bool cap_manifest_is_zero_bytes(const uint8_t *buf, size_t len);

#endif /* ZEFITE_APPS_CAP_MANIFEST_INTERNAL_H */
