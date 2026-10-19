#include "zefite/video/lockscreen.h"
#include "zefite/video/font.h"
#include "zefite/identity.h"
#include "zefite/lib/kstring.h"

/* Color Palette Constants */
#define LOCK_COLOR_BG              COLOR_ARGB(255, 11, 15, 25)
#define LOCK_COLOR_SAVER_BG        COLOR_ARGB(255, 5, 7, 12)
#define LOCK_COLOR_CARD_BG         COLOR_ARGB(255, 22, 30, 46)
#define LOCK_COLOR_CARD_BORDER     COLOR_ARGB(255, 51, 65, 85)
#define LOCK_COLOR_INPUT_BG        COLOR_ARGB(255, 15, 23, 42)
#define LOCK_COLOR_INPUT_BORDER    COLOR_ARGB(255, 71, 85, 105)
#define LOCK_COLOR_INPUT_ACTIVE    COLOR_ARGB(255, 37, 99, 235)
#define LOCK_COLOR_PRIMARY_BTN     COLOR_ARGB(255, 37, 99, 235)
#define LOCK_COLOR_SECONDARY_BTN   COLOR_ARGB(255, 30, 41, 59)
#define LOCK_COLOR_BTN_BORDER      COLOR_ARGB(255, 51, 65, 85)
#define LOCK_COLOR_TEXT_PRIMARY    COLOR_ARGB(255, 241, 245, 249)
#define LOCK_COLOR_TEXT_MUTED      COLOR_ARGB(255, 148, 163, 184)
#define LOCK_COLOR_TEXT_ALERT      COLOR_ARGB(255, 239, 68, 68)
#define LOCK_COLOR_TEXT_SUCCESS    COLOR_ARGB(255, 34, 197, 94)

int lockscreen_init(lockscreen_t *ls, compositor_t *comp) {
    if (!ls) {
        return -EINVAL;
    }

    kmemset(ls, 0, sizeof(*ls));
    spinlock_init(&ls->lock);
    ls->comp = comp;
    ls->state = LOCKSCREEN_STATE_UNLOCKED;
    ls->screensaver_timeout_ms = LOCKSCREEN_DEFAULT_SCREENSAVER_MS;
    ls->autolock_timeout_ms = LOCKSCREEN_DEFAULT_AUTOLOCK_MS;

    /* Add default system users from kernel identity */
    lockscreen_add_user(ls, "user", UID_USER);
    lockscreen_add_user(ls, "root", UID_ROOT);

    ls->active_user_idx = 0;
    return 0;
}

void lockscreen_destroy(lockscreen_t *ls) {
    if (!ls) {
        return;
    }
    spinlock_acquire(&ls->lock);
    /* Securely wipe credential buffer */
    kmemset(ls->password, 0, sizeof(ls->password));
    ls->pass_len = 0;
    kmemset(ls, 0, sizeof(*ls));
}

int lockscreen_add_user(lockscreen_t *ls, const char *username, uid_t uid) {
    if (!ls || !username || username[0] == '\0') {
        return -EINVAL;
    }

    spinlock_acquire(&ls->lock);
    if (ls->user_count >= LOCKSCREEN_MAX_USERS) {
        spinlock_release(&ls->lock);
        return -ENOSPC;
    }

    lockscreen_user_t *u = &ls->users[ls->user_count++];
    kstrlcpy(u->username, username, sizeof(u->username));
    u->uid = uid;

    spinlock_release(&ls->lock);
    return 0;
}

int lockscreen_select_user(lockscreen_t *ls, uint32_t user_idx) {
    if (!ls) {
        return -EINVAL;
    }

    spinlock_acquire(&ls->lock);
    if (user_idx >= ls->user_count) {
        spinlock_release(&ls->lock);
        return -EINVAL;
    }

    ls->active_user_idx = user_idx;
    kmemset(ls->password, 0, sizeof(ls->password));
    ls->pass_len = 0;
    ls->status_msg[0] = '\0';

    spinlock_release(&ls->lock);
    return 0;
}

int lockscreen_next_user(lockscreen_t *ls) {
    if (!ls) {
        return -EINVAL;
    }

    spinlock_acquire(&ls->lock);
    if (ls->user_count > 1) {
        ls->active_user_idx = (ls->active_user_idx + 1) % ls->user_count;
        kmemset(ls->password, 0, sizeof(ls->password));
        ls->pass_len = 0;
        ls->status_msg[0] = '\0';
    }
    spinlock_release(&ls->lock);
    return 0;
}

const char* lockscreen_get_active_username(const lockscreen_t *ls) {
    if (!ls || ls->user_count == 0) {
        return "unknown";
    }
    return ls->users[ls->active_user_idx].username;
}

int lockscreen_lock(lockscreen_t *ls) {
    if (!ls) {
        return -EINVAL;
    }

    spinlock_acquire(&ls->lock);
    ls->state = LOCKSCREEN_STATE_LOCKED;
    kmemset(ls->password, 0, sizeof(ls->password));
    ls->pass_len = 0;
    ls->idle_ms = 0;
    ls->status_msg[0] = '\0';

    spinlock_release(&ls->lock);

    if (ls->comp && ls->comp->target_surface) {
        rect_t dmg = rect_make(0, 0, ls->comp->target_surface->width, ls->comp->target_surface->height);
        compositor_damage_screen(ls->comp, &dmg);
    }

    return 0;
}

int lockscreen_unlock_manual(lockscreen_t *ls) {
    if (!ls) {
        return -EINVAL;
    }

    spinlock_acquire(&ls->lock);
    ls->state = LOCKSCREEN_STATE_UNLOCKED;
    kmemset(ls->password, 0, sizeof(ls->password));
    ls->pass_len = 0;
    ls->failed_attempts = 0;
    ls->lockout_remaining_ms = 0;
    ls->idle_ms = 0;

    uid_t uid = (ls->user_count > 0) ? ls->users[ls->active_user_idx].uid : UID_USER;
    lockscreen_unlock_cb_t cb = ls->unlock_cb;
    void *ud = ls->unlock_user_data;

    spinlock_release(&ls->lock);

    if (ls->comp && ls->comp->target_surface) {
        rect_t dmg = rect_make(0, 0, ls->comp->target_surface->width, ls->comp->target_surface->height);
        compositor_damage_screen(ls->comp, &dmg);
    }

    if (cb) {
        cb(uid, ud);
    }

    return 0;
}

bool lockscreen_is_locked(const lockscreen_t *ls) {
    return ls && (ls->state != LOCKSCREEN_STATE_UNLOCKED);
}

int lockscreen_activate_screensaver(lockscreen_t *ls) {
    if (!ls) {
        return -EINVAL;
    }

    spinlock_acquire(&ls->lock);
    ls->state = LOCKSCREEN_STATE_SCREENSAVER;
    spinlock_release(&ls->lock);

    if (ls->comp && ls->comp->target_surface) {
        rect_t dmg = rect_make(0, 0, ls->comp->target_surface->width, ls->comp->target_surface->height);
        compositor_damage_screen(ls->comp, &dmg);
    }

    return 0;
}

int lockscreen_wake_screensaver(lockscreen_t *ls) {
    if (!ls) {
        return -EINVAL;
    }

    spinlock_acquire(&ls->lock);
    if (ls->state == LOCKSCREEN_STATE_SCREENSAVER) {
        ls->state = LOCKSCREEN_STATE_LOCKED;
        ls->idle_ms = 0;
    }
    spinlock_release(&ls->lock);

    if (ls->comp && ls->comp->target_surface) {
        rect_t dmg = rect_make(0, 0, ls->comp->target_surface->width, ls->comp->target_surface->height);
        compositor_damage_screen(ls->comp, &dmg);
    }

    return 0;
}

void lockscreen_reset_idle(lockscreen_t *ls) {
    if (!ls) {
        return;
    }
    spinlock_acquire(&ls->lock);
    ls->idle_ms = 0;
    if (ls->state == LOCKSCREEN_STATE_SCREENSAVER) {
        ls->state = LOCKSCREEN_STATE_LOCKED;
    }
    spinlock_release(&ls->lock);
}

void lockscreen_tick(lockscreen_t *ls, uint32_t elapsed_ms) {
    if (!ls || elapsed_ms == 0) {
        return;
    }

    spinlock_acquire(&ls->lock);

    /* Lockout countdown */
    if (ls->state == LOCKSCREEN_STATE_LOCKOUT) {
        if (ls->lockout_remaining_ms <= elapsed_ms) {
            ls->lockout_remaining_ms = 0;
            ls->state = LOCKSCREEN_STATE_LOCKED;
            ls->status_msg[0] = '\0';
        } else {
            ls->lockout_remaining_ms -= elapsed_ms;
        }
    }

    /* Inactivity tracking */
    if (ls->state == LOCKSCREEN_STATE_UNLOCKED || ls->state == LOCKSCREEN_STATE_SCREENSAVER) {
        ls->idle_ms += elapsed_ms;

        if (ls->autolock_timeout_ms > 0 && ls->idle_ms >= ls->autolock_timeout_ms) {
            ls->state = LOCKSCREEN_STATE_LOCKED;
            kmemset(ls->password, 0, sizeof(ls->password));
            ls->pass_len = 0;
        } else if (ls->state == LOCKSCREEN_STATE_UNLOCKED &&
                   ls->screensaver_timeout_ms > 0 && ls->idle_ms >= ls->screensaver_timeout_ms) {
            ls->state = LOCKSCREEN_STATE_SCREENSAVER;
        }
    }

    spinlock_release(&ls->lock);
}

int lockscreen_submit_password(lockscreen_t *ls) {
    if (!ls) {
        return -EINVAL;
    }

    spinlock_acquire(&ls->lock);

    if (ls->state == LOCKSCREEN_STATE_LOCKOUT) {
        spinlock_release(&ls->lock);
        return -EPERM;
    }

    if (ls->user_count == 0) {
        spinlock_release(&ls->lock);
        return -EINVAL;
    }

    char uname[LOCKSCREEN_NAME_MAX];
    char pass[LOCKSCREEN_PASS_MAX];
    kstrlcpy(uname, ls->users[ls->active_user_idx].username, sizeof(uname));
    kstrlcpy(pass, ls->password, sizeof(pass));
    uid_t expected_uid = ls->users[ls->active_user_idx].uid;

    spinlock_release(&ls->lock);

    /* Authenticate against kernel identity accounts */
    uid_t auth_uid = 0;
    int rc = identity_authenticate(uname, pass, &auth_uid);

    /* Securely scrub temporary password buffer */
    kmemset(pass, 0, sizeof(pass));

    spinlock_acquire(&ls->lock);

    if (rc == 0) {
        /* Authentication Successful */
        ls->state = LOCKSCREEN_STATE_UNLOCKED;
        kmemset(ls->password, 0, sizeof(ls->password));
        ls->pass_len = 0;
        ls->failed_attempts = 0;
        ls->lockout_remaining_ms = 0;
        ls->idle_ms = 0;
        kstrlcpy(ls->status_msg, "Authenticated", sizeof(ls->status_msg));
        ls->status_color = LOCK_COLOR_TEXT_SUCCESS;

        lockscreen_unlock_cb_t cb = ls->unlock_cb;
        void *ud = ls->unlock_user_data;

        spinlock_release(&ls->lock);

        if (ls->comp && ls->comp->target_surface) {
            rect_t dmg = rect_make(0, 0, ls->comp->target_surface->width, ls->comp->target_surface->height);
            compositor_damage_screen(ls->comp, &dmg);
        }

        if (cb) {
            cb(expected_uid, ud);
        }
        return 0;
    } else {
        /* Authentication Failed */
        kmemset(ls->password, 0, sizeof(ls->password));
        ls->pass_len = 0;
        ls->failed_attempts++;

        if (ls->failed_attempts >= LOCKSCREEN_MAX_FAILED_ATTEMPTS) {
            ls->state = LOCKSCREEN_STATE_LOCKOUT;
            ls->lockout_remaining_ms = LOCKSCREEN_DEFAULT_LOCKOUT_MS;
            kstrlcpy(ls->status_msg, "Too many attempts. Locked out.", sizeof(ls->status_msg));
            ls->status_color = LOCK_COLOR_TEXT_ALERT;
        } else {
            kstrlcpy(ls->status_msg, "Invalid password. Try again.", sizeof(ls->status_msg));
            ls->status_color = LOCK_COLOR_TEXT_ALERT;
        }

        spinlock_release(&ls->lock);
        return -EACCES;
    }
}

int lockscreen_clear_password(lockscreen_t *ls) {
    if (!ls) {
        return -EINVAL;
    }
    spinlock_acquire(&ls->lock);
    kmemset(ls->password, 0, sizeof(ls->password));
    ls->pass_len = 0;
    ls->status_msg[0] = '\0';
    spinlock_release(&ls->lock);
    return 0;
}

int lockscreen_handle_key(lockscreen_t *ls, uint8_t scancode, char ch) {
    if (!ls) {
        return 0;
    }

    lockscreen_reset_idle(ls);

    if (ls->state == LOCKSCREEN_STATE_SCREENSAVER) {
        lockscreen_wake_screensaver(ls);
        return 1;
    }

    if (ls->state != LOCKSCREEN_STATE_LOCKED && ls->state != LOCKSCREEN_STATE_LOCKOUT) {
        return 0;
    }

    if (ls->state == LOCKSCREEN_STATE_LOCKOUT) {
        return 1; /* Consume input during lockout */
    }

    /* Enter key submits password */
    if (ch == '\n' || ch == '\r' || scancode == 0x1C) {
        lockscreen_submit_password(ls);
        return 1;
    }

    /* Backspace removes character */
    if (ch == '\b' || scancode == 0x0E) {
        spinlock_acquire(&ls->lock);
        if (ls->pass_len > 0) {
            ls->password[--ls->pass_len] = '\0';
        }
        spinlock_release(&ls->lock);
        return 1;
    }

    /* Tab key cycles to next user */
    if (ch == '\t' || scancode == 0x0F) {
        lockscreen_next_user(ls);
        return 1;
    }

    /* Escape clears input */
    if (ch == 27 || scancode == 0x01) {
        lockscreen_clear_password(ls);
        return 1;
    }

    /* Printable ASCII character entry */
    if (ch >= 32 && ch <= 126) {
        spinlock_acquire(&ls->lock);
        if (ls->pass_len + 1 < LOCKSCREEN_PASS_MAX) {
            ls->password[ls->pass_len++] = ch;
            ls->password[ls->pass_len] = '\0';
        }
        spinlock_release(&ls->lock);
        return 1;
    }

    return 1;
}

int lockscreen_handle_pointer(lockscreen_t *ls, int32_t x, int32_t y, uint32_t buttons, bool is_click) {
    (void)buttons;
    if (!ls) {
        return 0;
    }

    lockscreen_reset_idle(ls);

    if (ls->state == LOCKSCREEN_STATE_SCREENSAVER) {
        if (is_click) {
            lockscreen_wake_screensaver(ls);
        }
        return 1;
    }

    if (ls->state != LOCKSCREEN_STATE_LOCKED && ls->state != LOCKSCREEN_STATE_LOCKOUT) {
        return 0;
    }

    if (!is_click) {
        return 1;
    }

    /* Check interactive button regions */
    if (rect_contains_point(&ls->unlock_btn_rect, x, y)) {
        lockscreen_submit_password(ls);
        return 1;
    }

    if (rect_contains_point(&ls->switch_btn_rect, x, y)) {
        lockscreen_next_user(ls);
        return 1;
    }

    if (rect_contains_point(&ls->reboot_btn_rect, x, y)) {
        if (ls->power_cb) {
            ls->power_cb(LOCKSCREEN_ACTION_REBOOT, ls->power_user_data);
        }
        return 1;
    }

    if (rect_contains_point(&ls->shutdown_btn_rect, x, y)) {
        if (ls->power_cb) {
            ls->power_cb(LOCKSCREEN_ACTION_SHUTDOWN, ls->power_user_data);
        }
        return 1;
    }

    return 1;
}

void lockscreen_set_unlock_callback(lockscreen_t *ls, lockscreen_unlock_cb_t cb, void *user_data) {
    if (!ls) {
        return;
    }
    spinlock_acquire(&ls->lock);
    ls->unlock_cb = cb;
    ls->unlock_user_data = user_data;
    spinlock_release(&ls->lock);
}

void lockscreen_set_power_callback(lockscreen_t *ls, lockscreen_power_cb_t cb, void *user_data) {
    if (!ls) {
        return;
    }
    spinlock_acquire(&ls->lock);
    ls->power_cb = cb;
    ls->power_user_data = user_data;
    spinlock_release(&ls->lock);
}

int lockscreen_render(lockscreen_t *ls, surface_t *target_surface) {
    if (!ls || !target_surface) {
        return -EINVAL;
    }

    spinlock_acquire(&ls->lock);

    if (ls->state == LOCKSCREEN_STATE_UNLOCKED) {
        spinlock_release(&ls->lock);
        return 0;
    }

    /* 1. Screen Saver Rendering */
    if (ls->state == LOCKSCREEN_STATE_SCREENSAVER) {
        surface_clear(target_surface, LOCK_COLOR_SAVER_BG);

        int32_t cx = (int32_t)target_surface->width / 2;
        int32_t cy = (int32_t)target_surface->height / 2;

        surface_draw_string(target_surface, cx - 36, cy - 24, "Zefite OS", font_get_default(),
                            LOCK_COLOR_TEXT_PRIMARY, 0, true, NULL);
        surface_draw_string(target_surface, cx - 80, cy + 12, "Press any key to unlock", font_get_default(),
                            LOCK_COLOR_TEXT_MUTED, 0, true, NULL);

        spinlock_release(&ls->lock);
        return 0;
    }

    /* 2. Lock Screen Full Overlay Rendering */
    surface_clear(target_surface, LOCK_COLOR_BG);

    int32_t sw = (int32_t)target_surface->width;
    int32_t sh = (int32_t)target_surface->height;

    int32_t card_w = 360;
    int32_t card_h = 300;
    int32_t card_x = (sw - card_w) / 2;
    int32_t card_y = (sh - card_h) / 2;

    ls->card_rect = rect_make(card_x, card_y, card_w, card_h);

    /* Draw Modal Card */
    surface_fill_rect(target_surface, &ls->card_rect, LOCK_COLOR_CARD_BG);
    surface_draw_rect(target_surface, &ls->card_rect, LOCK_COLOR_CARD_BORDER, 1);

    /* Accent top bar */
    rect_t bar = rect_make(card_x, card_y, card_w, 3);
    surface_fill_rect(target_surface, &bar, LOCK_COLOR_PRIMARY_BTN);

    /* System branding */
    surface_draw_string(target_surface, card_x + (card_w / 2) - 34, card_y + 16,
                        "Zefite OS", font_get_default(), LOCK_COLOR_TEXT_PRIMARY, 0, true, NULL);

    /* User Avatar icon card */
    rect_t avatar_rect = rect_make(card_x + (card_w / 2) - 22, card_y + 44, 44, 44);
    surface_fill_rect(target_surface, &avatar_rect, LOCK_COLOR_INPUT_BG);
    surface_draw_rect(target_surface, &avatar_rect, LOCK_COLOR_CARD_BORDER, 1);

    char initial_str[2] = {'U', '\0'};
    if (ls->user_count > 0 && ls->users[ls->active_user_idx].username[0] != '\0') {
        char ch = ls->users[ls->active_user_idx].username[0];
        if (ch >= 'a' && ch <= 'z') ch -= ('a' - 'A');
        initial_str[0] = ch;
    }
    surface_draw_string(target_surface, avatar_rect.x + 18, avatar_rect.y + 16,
                        initial_str, font_get_default(), LOCK_COLOR_TEXT_PRIMARY, 0, true, NULL);

    /* Username display */
    const char *active_uname = (ls->user_count > 0) ? ls->users[ls->active_user_idx].username : "User";
    surface_draw_string(target_surface, card_x + 40, card_y + 98,
                        active_uname, font_get_default(), LOCK_COLOR_TEXT_PRIMARY, 0, true, NULL);

    /* Password Input Box */
    ls->pass_input_rect = rect_make(card_x + 40, card_y + 120, card_w - 80, 32);
    surface_fill_rect(target_surface, &ls->pass_input_rect, LOCK_COLOR_INPUT_BG);

    color_t border_col = (ls->state == LOCKSCREEN_STATE_LOCKOUT) ? LOCK_COLOR_TEXT_ALERT : LOCK_COLOR_INPUT_ACTIVE;
    surface_draw_rect(target_surface, &ls->pass_input_rect, border_col, 1);

    if (ls->pass_len > 0) {
        char mask[LOCKSCREEN_PASS_MAX + 1];
        uint32_t len = (ls->pass_len < LOCKSCREEN_PASS_MAX) ? ls->pass_len : LOCKSCREEN_PASS_MAX - 1;
        for (uint32_t i = 0; i < len; i++) {
            mask[i] = '*';
        }
        mask[len] = '\0';
        surface_draw_string(target_surface, ls->pass_input_rect.x + 10, ls->pass_input_rect.y + 10,
                            mask, font_get_default(), LOCK_COLOR_TEXT_PRIMARY, 0, true, NULL);
    } else {
        surface_draw_string(target_surface, ls->pass_input_rect.x + 10, ls->pass_input_rect.y + 10,
                            "Enter password...", font_get_default(), LOCK_COLOR_TEXT_MUTED, 0, true, NULL);
    }

    /* Status / Error feedback message */
    if (ls->status_msg[0] != '\0') {
        surface_draw_string(target_surface, card_x + 40, card_y + 160,
                            ls->status_msg, font_get_default(), ls->status_color, 0, true, NULL);
    }

    /* Buttons row: Unlock & Switch User */
    ls->unlock_btn_rect = rect_make(card_x + 40, card_y + 184, 130, 32);
    surface_fill_rect(target_surface, &ls->unlock_btn_rect, LOCK_COLOR_PRIMARY_BTN);
    surface_draw_string(target_surface, ls->unlock_btn_rect.x + 40, ls->unlock_btn_rect.y + 10,
                        "Unlock", font_get_default(), COLOR_WHITE, 0, true, NULL);

    ls->switch_btn_rect = rect_make(card_x + 190, card_y + 184, 130, 32);
    surface_fill_rect(target_surface, &ls->switch_btn_rect, LOCK_COLOR_SECONDARY_BTN);
    surface_draw_rect(target_surface, &ls->switch_btn_rect, LOCK_COLOR_BTN_BORDER, 1);
    surface_draw_string(target_surface, ls->switch_btn_rect.x + 24, ls->switch_btn_rect.y + 10,
                        "Switch User", font_get_default(), LOCK_COLOR_TEXT_PRIMARY, 0, true, NULL);

    /* Bottom row: Reboot and Power Off */
    ls->reboot_btn_rect = rect_make(card_x + 60, card_y + 246, 100, 24);
    surface_fill_rect(target_surface, &ls->reboot_btn_rect, LOCK_COLOR_SECONDARY_BTN);
    surface_draw_rect(target_surface, &ls->reboot_btn_rect, LOCK_COLOR_BTN_BORDER, 1);
    surface_draw_string(target_surface, ls->reboot_btn_rect.x + 24, ls->reboot_btn_rect.y + 6,
                        "Reboot", font_get_default(), LOCK_COLOR_TEXT_MUTED, 0, true, NULL);

    ls->shutdown_btn_rect = rect_make(card_x + 180, card_y + 246, 100, 24);
    surface_fill_rect(target_surface, &ls->shutdown_btn_rect, LOCK_COLOR_SECONDARY_BTN);
    surface_draw_rect(target_surface, &ls->shutdown_btn_rect, LOCK_COLOR_BTN_BORDER, 1);
    surface_draw_string(target_surface, ls->shutdown_btn_rect.x + 18, ls->shutdown_btn_rect.y + 6,
                        "Power Off", font_get_default(), LOCK_COLOR_TEXT_MUTED, 0, true, NULL);

    spinlock_release(&ls->lock);
    return 0;
}
