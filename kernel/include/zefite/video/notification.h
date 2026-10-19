#ifndef ZEFITE_VIDEO_NOTIFICATION_H
#define ZEFITE_VIDEO_NOTIFICATION_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/video/surface.h"
#include "zefite/video/compositor.h"
#include "zefite/video/shell.h"

#define NOTIF_QUEUE_CAPACITY          16
#define NOTIF_MAX_VISIBLE_TOASTS       3
#define NOTIF_TOAST_WIDTH            280
#define NOTIF_TOAST_HEIGHT            68
#define NOTIF_TOAST_MARGIN            12
#define NOTIF_DRAWER_WIDTH           300
#define NOTIF_DRAWER_HEIGHT          360
#define NOTIF_SENDER_MAX              32
#define NOTIF_TITLE_MAX               48
#define NOTIF_MESSAGE_MAX            128
#define NOTIF_ACTION_LABEL_MAX        24
#define NOTIF_DEFAULT_TIMEOUT_MS    5000

/* Severity / Priority Levels */
typedef enum notif_level {
    NOTIF_LEVEL_INFO = 0,
    NOTIF_LEVEL_WARNING,
    NOTIF_LEVEL_CRITICAL
} notif_level_t;

/* Status Flags */
typedef enum notif_flags {
    NOTIF_FLAG_ACTIVE     = 0x01,
    NOTIF_FLAG_READ       = 0x02,
    NOTIF_FLAG_STICKY     = 0x04,
    NOTIF_FLAG_DISMISSED  = 0x08,
    NOTIF_FLAG_HAS_ACTION = 0x10
} notif_flags_t;

/* Action Callback */
typedef void (*notif_action_cb_t)(uint32_t id, void *user_data);

/* Notification Record Descriptor */
typedef struct notification {
    uint32_t          id;
    char              sender[NOTIF_SENDER_MAX];
    char              title[NOTIF_TITLE_MAX];
    char              message[NOTIF_MESSAGE_MAX];
    notif_level_t     level;
    uint32_t          flags;
    uint32_t          timeout_ms;
    uint32_t          remaining_ms;
    uint64_t          posted_tick;
    char              action_label[NOTIF_ACTION_LABEL_MAX];
    notif_action_cb_t action_cb;
    void              *user_data;

    /* Cached Layout & Hit-Test Rectangles */
    rect_t            toast_rect;
    rect_t            close_btn_rect;
    rect_t            action_btn_rect;
} notification_t;

/* System Notification Daemon */
typedef struct notification_daemon {
    notification_t    queue[NOTIF_QUEUE_CAPACITY];
    uint32_t          count;
    uint32_t          next_id;
    uint32_t          unread_count;

    /* Notification Center Drawer State */
    bool              drawer_open;
    rect_t            drawer_rect;
    rect_t            clear_all_btn_rect;

    /* Subsystem Dependencies */
    compositor_t      *comp;
    desktop_shell_t   *shell;
    spinlock_t        lock;
} notification_daemon_t;

/* Daemon Lifecycle */
int  notification_daemon_init(notification_daemon_t *daemon, compositor_t *comp, desktop_shell_t *shell);
void notification_daemon_destroy(notification_daemon_t *daemon);

/* Notification Posting & Management */
int  notification_post(notification_daemon_t *daemon, const char *sender, const char *title,
                       const char *message, notif_level_t level, uint32_t timeout_ms, uint32_t *out_id);

int  notification_post_with_action(notification_daemon_t *daemon, const char *sender, const char *title,
                                  const char *message, notif_level_t level, uint32_t timeout_ms,
                                  const char *action_label, notif_action_cb_t action_cb, void *user_data,
                                  uint32_t *out_id);

int  notification_dismiss(notification_daemon_t *daemon, uint32_t id);
int  notification_dismiss_all(notification_daemon_t *daemon);
int  notification_mark_all_read(notification_daemon_t *daemon);

/* Time Advancement & Timer Expiration */
void notification_daemon_tick(notification_daemon_t *daemon, uint32_t elapsed_ms);

/* Interactive Event Handling */
bool notification_handle_click(notification_daemon_t *daemon, int32_t x, int32_t y);

/* Notification Center Drawer */
int  notification_toggle_drawer(notification_daemon_t *daemon);
int  notification_set_drawer_open(notification_daemon_t *daemon, bool open);

/* Surface Rasterization */
int  notification_render_toasts(notification_daemon_t *daemon, surface_t *target_surface);
int  notification_render_drawer(notification_daemon_t *daemon, surface_t *target_surface);
int  notification_render_all(notification_daemon_t *daemon, surface_t *target_surface);

/* State Queries */
uint32_t              notification_get_unread_count(const notification_daemon_t *daemon);
const notification_t* notification_get_by_id(const notification_daemon_t *daemon, uint32_t id);
size_t                notification_get_active_toasts(const notification_daemon_t *daemon,
                                                     const notification_t **out_toasts, size_t max_out);

#endif /* ZEFITE_VIDEO_NOTIFICATION_H */
