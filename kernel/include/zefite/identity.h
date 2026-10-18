#ifndef ZEFITE_IDENTITY_H
#define ZEFITE_IDENTITY_H

#include "zefite/types.h"
#include "zefite/sync.h"
#include "zefite/errno.h"
#include "zefite/lib/sha256.h"

#define UID_ROOT            0
#define UID_DAEMON          1
#define UID_USER            1000

#define GID_ROOT            0
#define GID_DAEMON          1
#define GID_USER            1000

#define IDENTITY_MAX_USERS   16
#define IDENTITY_MAX_GROUPS  16
#define IDENTITY_NAME_MAX    32
#define IDENTITY_SALT_LEN    16
#define IDENTITY_HASH_LEN    SHA256_DIGEST_SIZE

/* Security rights bitmask */
#define IDENTITY_RIGHT_ADMIN     (1U << 0)
#define IDENTITY_RIGHT_NET_ADMIN (1U << 1)
#define IDENTITY_RIGHT_READ      (1U << 2)
#define IDENTITY_RIGHT_WRITE     (1U << 3)
#define IDENTITY_RIGHT_EXEC      (1U << 4)

typedef struct user_account {
    uid_t uid;
    gid_t gid;
    char username[IDENTITY_NAME_MAX];
    char gecos[64];
    char home[64];
    char shell[32];
    uint8_t salt[IDENTITY_SALT_LEN];
    uint8_t password_hash[IDENTITY_HASH_LEN];
    uint32_t rights;
    bool in_use;
} user_account_t;

typedef struct group_entry {
    gid_t gid;
    char groupname[IDENTITY_NAME_MAX];
    bool in_use;
} group_entry_t;

/* Lifecycle and configuration */
int identity_init(void);
int identity_register_user(uid_t uid, gid_t gid, const char *username, const char *password, uint32_t rights);
int identity_register_group(gid_t gid, const char *groupname);

/* Authentication and authorization */
int identity_authenticate(const char *username, const char *password, uid_t *out_uid);
int identity_lookup_uid(uid_t uid, user_account_t *out_user);
int identity_lookup_username(const char *username, user_account_t *out_user);
bool identity_has_rights(uid_t uid, uint32_t required_rights);

/* Cryptographic operations */
int identity_hash_password(const char *password, const uint8_t *salt, size_t salt_len, uint8_t *out_hash);
int identity_change_password(uid_t caller_uid, uid_t target_uid, const char *new_password);

/* Query */
size_t identity_get_user_count(void);
size_t identity_get_group_count(void);

#endif /* ZEFITE_IDENTITY_H */
