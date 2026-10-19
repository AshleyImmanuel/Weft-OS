#ifndef ZEFITE_VIDEO_LOCKSCREEN_H
#define ZEFITE_VIDEO_LOCKSCREEN_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/identity.h"
#include "zefite/video/surface.h"
#include "zefite/video/compositor.h"

#define LOCKSCREEN_PASS_MAX              32
#define LOCKSCREEN_NAME_MAX              32
#define LOCKSCREEN_MAX_USERS              8
#define LOCKSCREEN_MAX_FAILED_ATTEMPTS    3
#define LOCKSCREEN_DEFAULT_LOCKOUT_MS 30000
#define LOCKSCREEN_DEFAULT_SCREENSAVER_MS 300000
#define LOCKSCREEN_DEFAULT_AUTOLOCK_MS    600000

/* Lock Screen State Machine */
typedef enum lockscreen_state {
    LOCKSCREEN_STATE_UNLOCKED = 0,
    LOCKSCREEN_STATE_LOCKED,
    LOCKSCREEN_STATE_SCREENSAVER,
    LOCKSCREEN_STATE_LOCKOUT
} lockscreen_state_t;

/* System Power & Session Actions */
typedef enum lockscreen_action {
    LOCKSCREEN_ACTION_NONE = 0,
    LOCKSCREEN_ACTION_UNLOCK,
    LOCKSCREEN_ACTION_SWITCH_USER,
    LOCKSCREEN_ACTION_REBOOT,
    LOCKSCREEN_ACTION_SHUTDOWN
} lockscreen_action_t;

/* Callback function pointers */
typedef void (*lockscreen_unlock_cb_t)(uid_t uid, void *user_data);
typedef void (*lockscreen_power_cb_t)(lockscreen_action_t action, void *user_data);

/* User Roster Entry */
typedef struct lockscreen_user {
    char  username[LOCKSCREEN_NAME_MAX];
    uid_t uid;
} lockscreen_user_t;

/* System Lock Screen Subsystem Descriptor */
typedef struct lockscreen {
    lockscreen_state_t  state;
    lockscreen_user_t   users[LOCKSCREEN_MAX_USERS];
    uint32_t            user_count;
    uint32_t            active_user_idx;

    /* Password Input Buffer & Masking */
    char                password[LOCKSCREEN_PASS_MAX];
    uint32_t            pass_len;

    /* Security & Brute-Force Rate Limiting */
    uint32_t            failed_attempts;
    uint32_t            lockout_remaining_ms;

    /* Inactivity & Screen Saver Timers */
    uint32_t            idle_ms;
    uint32_t            screensaver_timeout_ms;
    uint32_t            autolock_timeout_ms;

    /* Feedback & Status Banner */
    char                status_msg[64];
    color_t             status_color;

    /* Interactive Geometry Rectangles */
    rect_t              card_rect;
    rect_t              pass_input_rect;
    rect_t              unlock_btn_rect;
    rect_t              switch_btn_rect;
    rect_t              reboot_btn_rect;
    rect_t              shutdown_btn_rect;

    /* Subsystem Callbacks */
    lockscreen_unlock_cb_t unlock_cb;
    void                  *unlock_user_data;
    lockscreen_power_cb_t  power_cb;
    void                  *power_user_data;

    compositor_t        *comp;
    spinlock_t          lock;
} lockscreen_t;

/* Subsystem Lifecycle */
int  lockscreen_init(lockscreen_t *ls, compositor_t *comp);
void lockscreen_destroy(lockscreen_t *ls);

/* User Roster Management */
int  lockscreen_add_user(lockscreen_t *ls, const char *username, uid_t uid);
int  lockscreen_select_user(lockscreen_t *ls, uint32_t user_idx);
int  lockscreen_next_user(lockscreen_t *ls);
const char* lockscreen_get_active_username(const lockscreen_t *ls);

/* Session Locking & State Transitions */
int  lockscreen_lock(lockscreen_t *ls);
int  lockscreen_unlock_manual(lockscreen_t *ls);
bool lockscreen_is_locked(const lockscreen_t *ls);
int  lockscreen_activate_screensaver(lockscreen_t *ls);
int  lockscreen_wake_screensaver(lockscreen_t *ls);

/* Idle Tracking & Timer Advancements */
void lockscreen_reset_idle(lockscreen_t *ls);
void lockscreen_tick(lockscreen_t *ls, uint32_t elapsed_ms);

/* Input Interception & Dispatch */
int  lockscreen_handle_key(lockscreen_t *ls, uint8_t scancode, char ch);
int  lockscreen_handle_pointer(lockscreen_t *ls, int32_t x, int32_t y, uint32_t buttons, bool is_click);

/* Password Operations */
int  lockscreen_submit_password(lockscreen_t *ls);
int  lockscreen_clear_password(lockscreen_t *ls);

/* Subsystem Integration Callbacks */
void lockscreen_set_unlock_callback(lockscreen_t *ls, lockscreen_unlock_cb_t cb, void *user_data);
void lockscreen_set_power_callback(lockscreen_t *ls, lockscreen_power_cb_t cb, void *user_data);

/* Surface Rasterization */
int  lockscreen_render(lockscreen_t *ls, surface_t *target_surface);

#endif /* ZEFITE_VIDEO_LOCKSCREEN_H */
