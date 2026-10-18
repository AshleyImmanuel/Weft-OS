#include "zefite/identity.h"
#include "zefite/kstring.h"
#include "zefite/timer.h"

static user_account_t g_users[IDENTITY_MAX_USERS];
static group_entry_t g_groups[IDENTITY_MAX_GROUPS];
static spinlock_t g_identity_lock;
static bool g_identity_initialized = false;
static uint32_t g_salt_seed = 0xA5A55A5A;

static void generate_salt(uint8_t salt[IDENTITY_SALT_LEN]) {
    uint64_t t = timer_get_uptime_ms();
    for (size_t i = 0; i < IDENTITY_SALT_LEN; i++) {
        g_salt_seed = g_salt_seed * 1103515245U + 12345U;
        salt[i] = (uint8_t)((g_salt_seed ^ (t >> (i % 8))) & 0xFF);
    }
}

int identity_hash_password(const char *password, const uint8_t *salt, size_t salt_len, uint8_t *out_hash) {
    if (password == NULL || salt == NULL || out_hash == NULL || salt_len == 0) {
        return -EINVAL;
    }

    size_t pass_len = kstrlen(password);
    uint8_t buffer[IDENTITY_SALT_LEN + 128];
    if (salt_len + pass_len > sizeof(buffer)) {
        return -ENOMEM;
    }

    kmemcpy(buffer, salt, salt_len);
    kmemcpy(buffer + salt_len, password, pass_len);

    sha256_hash(buffer, salt_len + pass_len, out_hash);
    return 0;
}

int identity_init(void) {
    uint64_t flags = spinlock_irqsave(&g_identity_lock);

    kmemset(g_users, 0, sizeof(g_users));
    kmemset(g_groups, 0, sizeof(g_groups));

    g_identity_initialized = true;

    /* Register core groups */
    g_groups[0].gid = GID_ROOT;
    kstrlcpy(g_groups[0].groupname, "wheel", IDENTITY_NAME_MAX);
    g_groups[0].in_use = true;

    g_groups[1].gid = GID_DAEMON;
    kstrlcpy(g_groups[1].groupname, "daemon", IDENTITY_NAME_MAX);
    g_groups[1].in_use = true;

    g_groups[2].gid = GID_USER;
    kstrlcpy(g_groups[2].groupname, "users", IDENTITY_NAME_MAX);
    g_groups[2].in_use = true;

    /* Register core root user */
    user_account_t *root = &g_users[0];
    root->uid = UID_ROOT;
    root->gid = GID_ROOT;
    kstrlcpy(root->username, "root", IDENTITY_NAME_MAX);
    kstrlcpy(root->gecos, "System Administrator", sizeof(root->gecos));
    kstrlcpy(root->home, "/root", sizeof(root->home));
    kstrlcpy(root->shell, "/bin/sh", sizeof(root->shell));
    generate_salt(root->salt);
    identity_hash_password("root", root->salt, IDENTITY_SALT_LEN, root->password_hash);
    root->rights = IDENTITY_RIGHT_ADMIN | IDENTITY_RIGHT_NET_ADMIN |
                   IDENTITY_RIGHT_READ | IDENTITY_RIGHT_WRITE | IDENTITY_RIGHT_EXEC;
    root->in_use = true;

    /* Register netd service account */
    user_account_t *netd = &g_users[1];
    netd->uid = UID_DAEMON;
    netd->gid = GID_DAEMON;
    kstrlcpy(netd->username, "netd", IDENTITY_NAME_MAX);
    kstrlcpy(netd->gecos, "Network Service Daemon", sizeof(netd->gecos));
    kstrlcpy(netd->home, "/var/run/netd", sizeof(netd->home));
    kstrlcpy(netd->shell, "/sbin/nologin", sizeof(netd->shell));
    generate_salt(netd->salt);
    identity_hash_password("netd", netd->salt, IDENTITY_SALT_LEN, netd->password_hash);
    netd->rights = IDENTITY_RIGHT_NET_ADMIN | IDENTITY_RIGHT_READ |
                   IDENTITY_RIGHT_WRITE | IDENTITY_RIGHT_EXEC;
    netd->in_use = true;

    /* Register default user account */
    user_account_t *user = &g_users[2];
    user->uid = UID_USER;
    user->gid = GID_USER;
    kstrlcpy(user->username, "user", IDENTITY_NAME_MAX);
    kstrlcpy(user->gecos, "Default Standard User", sizeof(user->gecos));
    kstrlcpy(user->home, "/home/user", sizeof(user->home));
    kstrlcpy(user->shell, "/bin/sh", sizeof(user->shell));
    generate_salt(user->salt);
    identity_hash_password("user", user->salt, IDENTITY_SALT_LEN, user->password_hash);
    user->rights = IDENTITY_RIGHT_READ | IDENTITY_RIGHT_WRITE | IDENTITY_RIGHT_EXEC;
    user->in_use = true;

    spinlock_irqrestore(&g_identity_lock, flags);
    return 0;
}

int identity_register_group(gid_t gid, const char *groupname) {
    if (groupname == NULL || groupname[0] == '\0') {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&g_identity_lock);

    int free_slot = -1;
    for (size_t i = 0; i < IDENTITY_MAX_GROUPS; i++) {
        if (g_groups[i].in_use) {
            if (g_groups[i].gid == gid || kstrcmp(g_groups[i].groupname, groupname) == 0) {
                spinlock_irqrestore(&g_identity_lock, flags);
                return -EEXIST;
            }
        } else if (free_slot < 0) {
            free_slot = (int)i;
        }
    }

    if (free_slot < 0) {
        spinlock_irqrestore(&g_identity_lock, flags);
        return -ENOMEM;
    }

    g_groups[free_slot].gid = gid;
    kstrlcpy(g_groups[free_slot].groupname, groupname, IDENTITY_NAME_MAX);
    g_groups[free_slot].in_use = true;

    spinlock_irqrestore(&g_identity_lock, flags);
    return 0;
}

int identity_register_user(uid_t uid, gid_t gid, const char *username, const char *password, uint32_t rights) {
    if (username == NULL || username[0] == '\0' || password == NULL) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&g_identity_lock);

    int free_slot = -1;
    for (size_t i = 0; i < IDENTITY_MAX_USERS; i++) {
        if (g_users[i].in_use) {
            if (g_users[i].uid == uid || kstrcmp(g_users[i].username, username) == 0) {
                spinlock_irqrestore(&g_identity_lock, flags);
                return -EEXIST;
            }
        } else if (free_slot < 0) {
            free_slot = (int)i;
        }
    }

    if (free_slot < 0) {
        spinlock_irqrestore(&g_identity_lock, flags);
        return -ENOMEM;
    }

    user_account_t *u = &g_users[free_slot];
    u->uid = uid;
    u->gid = gid;
    kstrlcpy(u->username, username, IDENTITY_NAME_MAX);
    kstrlcpy(u->gecos, username, sizeof(u->gecos));
    ksnprintf(u->home, sizeof(u->home), "/home/%s", username);
    kstrlcpy(u->shell, "/bin/sh", sizeof(u->shell));
    generate_salt(u->salt);
    identity_hash_password(password, u->salt, IDENTITY_SALT_LEN, u->password_hash);
    u->rights = rights;
    u->in_use = true;

    spinlock_irqrestore(&g_identity_lock, flags);
    return 0;
}

int identity_authenticate(const char *username, const char *password, uid_t *out_uid) {
    if (username == NULL || password == NULL) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&g_identity_lock);

    for (size_t i = 0; i < IDENTITY_MAX_USERS; i++) {
        if (g_users[i].in_use && kstrcmp(g_users[i].username, username) == 0) {
            uint8_t test_hash[IDENTITY_HASH_LEN];
            identity_hash_password(password, g_users[i].salt, IDENTITY_SALT_LEN, test_hash);

            if (kmemcmp(test_hash, g_users[i].password_hash, IDENTITY_HASH_LEN) == 0) {
                if (out_uid != NULL) {
                    *out_uid = g_users[i].uid;
                }
                spinlock_irqrestore(&g_identity_lock, flags);
                return 0;
            } else {
                spinlock_irqrestore(&g_identity_lock, flags);
                return -EPERM;
            }
        }
    }

    spinlock_irqrestore(&g_identity_lock, flags);
    return -ENOENT;
}

int identity_lookup_uid(uid_t uid, user_account_t *out_user) {
    if (out_user == NULL) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&g_identity_lock);

    for (size_t i = 0; i < IDENTITY_MAX_USERS; i++) {
        if (g_users[i].in_use && g_users[i].uid == uid) {
            *out_user = g_users[i];
            spinlock_irqrestore(&g_identity_lock, flags);
            return 0;
        }
    }

    spinlock_irqrestore(&g_identity_lock, flags);
    return -ENOENT;
}

int identity_lookup_username(const char *username, user_account_t *out_user) {
    if (username == NULL || out_user == NULL) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&g_identity_lock);

    for (size_t i = 0; i < IDENTITY_MAX_USERS; i++) {
        if (g_users[i].in_use && kstrcmp(g_users[i].username, username) == 0) {
            *out_user = g_users[i];
            spinlock_irqrestore(&g_identity_lock, flags);
            return 0;
        }
    }

    spinlock_irqrestore(&g_identity_lock, flags);
    return -ENOENT;
}

bool identity_has_rights(uid_t uid, uint32_t required_rights) {
    if (uid == UID_ROOT) {
        return true;
    }

    uint64_t flags = spinlock_irqsave(&g_identity_lock);

    for (size_t i = 0; i < IDENTITY_MAX_USERS; i++) {
        if (g_users[i].in_use && g_users[i].uid == uid) {
            bool ok = ((g_users[i].rights & required_rights) == required_rights);
            spinlock_irqrestore(&g_identity_lock, flags);
            return ok;
        }
    }

    spinlock_irqrestore(&g_identity_lock, flags);
    return false;
}

int identity_change_password(uid_t caller_uid, uid_t target_uid, const char *new_password) {
    if (new_password == NULL || new_password[0] == '\0') {
        return -EINVAL;
    }

    if (caller_uid != UID_ROOT && caller_uid != target_uid) {
        return -EPERM;
    }

    uint64_t flags = spinlock_irqsave(&g_identity_lock);

    for (size_t i = 0; i < IDENTITY_MAX_USERS; i++) {
        if (g_users[i].in_use && g_users[i].uid == target_uid) {
            generate_salt(g_users[i].salt);
            identity_hash_password(new_password, g_users[i].salt, IDENTITY_SALT_LEN, g_users[i].password_hash);
            spinlock_irqrestore(&g_identity_lock, flags);
            return 0;
        }
    }

    spinlock_irqrestore(&g_identity_lock, flags);
    return -ENOENT;
}

size_t identity_get_user_count(void) {
    uint64_t flags = spinlock_irqsave(&g_identity_lock);
    size_t count = 0;
    for (size_t i = 0; i < IDENTITY_MAX_USERS; i++) {
        if (g_users[i].in_use) {
            count++;
        }
    }
    spinlock_irqrestore(&g_identity_lock, flags);
    return count;
}

size_t identity_get_group_count(void) {
    uint64_t flags = spinlock_irqsave(&g_identity_lock);
    size_t count = 0;
    for (size_t i = 0; i < IDENTITY_MAX_GROUPS; i++) {
        if (g_groups[i].in_use) {
            count++;
        }
    }
    spinlock_irqrestore(&g_identity_lock, flags);
    return count;
}
