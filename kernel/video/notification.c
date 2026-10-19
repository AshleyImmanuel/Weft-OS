#include "zefite/video/notification.h"
#include "zefite/video/font.h"
#include "zefite/lib/kstring.h"

/* Visual Styling Color Constants */
#define NOTIF_COLOR_CARD_BG        COLOR_ARGB(245, 22, 30, 46)
#define NOTIF_COLOR_CARD_BORDER    COLOR_ARGB(255, 51, 65, 85)
#define NOTIF_COLOR_TEXT_TITLE     COLOR_ARGB(255, 241, 245, 249)
#define NOTIF_COLOR_TEXT_SENDER    COLOR_ARGB(255, 148, 163, 184)
#define NOTIF_COLOR_TEXT_BODY      COLOR_ARGB(255, 203, 213, 225)
#define NOTIF_COLOR_BTN_BG         COLOR_ARGB(255, 30, 41, 59)
#define NOTIF_COLOR_BTN_BORDER     COLOR_ARGB(255, 71, 85, 105)

#define NOTIF_COLOR_INFO           COLOR_ARGB(255, 37, 99, 235)
#define NOTIF_COLOR_WARNING        COLOR_ARGB(255, 234, 138, 20)
#define NOTIF_COLOR_CRITICAL       COLOR_ARGB(255, 220, 38, 38)

#define NOTIF_DRAWER_BG            COLOR_ARGB(250, 15, 23, 42)
#define NOTIF_DRAWER_BORDER        COLOR_ARGB(255, 51, 65, 85)
#define NOTIF_DRAWER_HEADER_BG     COLOR_ARGB(255, 30, 41, 59)

static color_t get_level_color(notif_level_t level) {
    switch (level) {
        case NOTIF_LEVEL_CRITICAL: return NOTIF_COLOR_CRITICAL;
        case NOTIF_LEVEL_WARNING:  return NOTIF_COLOR_WARNING;
        case NOTIF_LEVEL_INFO:
        default:                   return NOTIF_COLOR_INFO;
    }
}

int notification_daemon_init(notification_daemon_t *daemon, compositor_t *comp, desktop_shell_t *shell) {
    if (!daemon) {
        return -EINVAL;
    }

    kmemset(daemon, 0, sizeof(*daemon));
    spinlock_init(&daemon->lock);
    daemon->comp = comp;
    daemon->shell = shell;
    daemon->drawer_open = false;
    daemon->unread_count = 0;
    daemon->count = 0;
    daemon->next_id = 0;

    return 0;
}

void notification_daemon_destroy(notification_daemon_t *daemon) {
    if (!daemon) {
        return;
    }
    spinlock_acquire(&daemon->lock);
    kmemset(daemon->queue, 0, sizeof(daemon->queue));
    daemon->count = 0;
    daemon->unread_count = 0;
    daemon->drawer_open = false;
    spinlock_release(&daemon->lock);
}

int notification_post(notification_daemon_t *daemon, const char *sender, const char *title,
                      const char *message, notif_level_t level, uint32_t timeout_ms, uint32_t *out_id) {
    return notification_post_with_action(daemon, sender, title, message, level, timeout_ms,
                                         NULL, NULL, NULL, out_id);
}

int notification_post_with_action(notification_daemon_t *daemon, const char *sender, const char *title,
                                  const char *message, notif_level_t level, uint32_t timeout_ms,
                                  const char *action_label, notif_action_cb_t action_cb, void *user_data,
                                  uint32_t *out_id) {
    if (!daemon || !sender || !title || !message) {
        return -EINVAL;
    }

    spinlock_acquire(&daemon->lock);

    uint32_t slot = 0;
    if (daemon->count < NOTIF_QUEUE_CAPACITY) {
        slot = daemon->count++;
    } else {
        /* Eviction Strategy: find oldest dismissed, read, or lowest priority entry */
        uint32_t evict_idx = 0;
        bool found = false;

        /* Strategy 1: Oldest dismissed */
        for (uint32_t i = 0; i < NOTIF_QUEUE_CAPACITY; i++) {
            if (daemon->queue[i].flags & NOTIF_FLAG_DISMISSED) {
                evict_idx = i;
                found = true;
                break;
            }
        }

        /* Strategy 2: Oldest read */
        if (!found) {
            for (uint32_t i = 0; i < NOTIF_QUEUE_CAPACITY; i++) {
                if (daemon->queue[i].flags & NOTIF_FLAG_READ) {
                    evict_idx = i;
                    found = true;
                    break;
                }
            }
        }

        /* Strategy 3: Oldest INFO */
        if (!found) {
            for (uint32_t i = 0; i < NOTIF_QUEUE_CAPACITY; i++) {
                if (daemon->queue[i].level == NOTIF_LEVEL_INFO) {
                    evict_idx = i;
                    found = true;
                    break;
                }
            }
        }

        /* If evicted item was unread, decrement unread count */
        if (!(daemon->queue[evict_idx].flags & NOTIF_FLAG_READ) && daemon->unread_count > 0) {
            daemon->unread_count--;
        }

        /* Shift subsequent elements back by 1 to maintain chronological order */
        for (uint32_t i = evict_idx; i + 1 < NOTIF_QUEUE_CAPACITY; i++) {
            daemon->queue[i] = daemon->queue[i + 1];
        }

        slot = NOTIF_QUEUE_CAPACITY - 1;
    }

    notification_t *n = &daemon->queue[slot];
    kmemset(n, 0, sizeof(*n));

    n->id = ++daemon->next_id;
    kstrlcpy(n->sender, sender, sizeof(n->sender));
    kstrlcpy(n->title, title, sizeof(n->title));
    kstrlcpy(n->message, message, sizeof(n->message));
    n->level = level;
    n->flags = NOTIF_FLAG_ACTIVE;
    n->timeout_ms = timeout_ms;
    n->remaining_ms = timeout_ms;

    if (timeout_ms == 0) {
        n->flags |= NOTIF_FLAG_STICKY;
    }

    if (action_label && action_cb) {
        n->flags |= NOTIF_FLAG_HAS_ACTION;
        kstrlcpy(n->action_label, action_label, sizeof(n->action_label));
        n->action_cb = action_cb;
        n->user_data = user_data;
    }

    daemon->unread_count++;

    if (out_id) {
        *out_id = n->id;
    }

    spinlock_release(&daemon->lock);

    /* Notify Compositor of visual damage if attached */
    if (daemon->comp && daemon->comp->target_surface) {
        rect_t dmg = rect_make((int32_t)daemon->comp->target_surface->width - NOTIF_TOAST_WIDTH - 24,
                               (int32_t)daemon->comp->target_surface->height - 240,
                               NOTIF_TOAST_WIDTH + 24, 240);
        compositor_damage_screen(daemon->comp, &dmg);
    }

    return 0;
}

int notification_dismiss(notification_daemon_t *daemon, uint32_t id) {
    if (!daemon || id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&daemon->lock);

    for (uint32_t i = 0; i < daemon->count; i++) {
        notification_t *n = &daemon->queue[i];
        if (n->id == id) {
            if (!(n->flags & NOTIF_FLAG_READ) && daemon->unread_count > 0) {
                daemon->unread_count--;
            }
            n->flags &= ~NOTIF_FLAG_ACTIVE;
            n->flags |= (NOTIF_FLAG_DISMISSED | NOTIF_FLAG_READ);

            rect_t dmg = n->toast_rect;
            spinlock_release(&daemon->lock);

            if (daemon->comp && !rect_is_empty(&dmg)) {
                compositor_damage_screen(daemon->comp, &dmg);
            }
            return 0;
        }
    }

    spinlock_release(&daemon->lock);
    return -ENOENT;
}

int notification_dismiss_all(notification_daemon_t *daemon) {
    if (!daemon) {
        return -EINVAL;
    }

    spinlock_acquire(&daemon->lock);
    for (uint32_t i = 0; i < daemon->count; i++) {
        daemon->queue[i].flags &= ~NOTIF_FLAG_ACTIVE;
        daemon->queue[i].flags |= (NOTIF_FLAG_DISMISSED | NOTIF_FLAG_READ);
    }
    daemon->unread_count = 0;
    spinlock_release(&daemon->lock);

    if (daemon->comp && daemon->comp->target_surface) {
        rect_t dmg = rect_make(0, 0, daemon->comp->target_surface->width, daemon->comp->target_surface->height);
        compositor_damage_screen(daemon->comp, &dmg);
    }

    return 0;
}

int notification_mark_all_read(notification_daemon_t *daemon) {
    if (!daemon) {
        return -EINVAL;
    }

    spinlock_acquire(&daemon->lock);
    for (uint32_t i = 0; i < daemon->count; i++) {
        daemon->queue[i].flags |= NOTIF_FLAG_READ;
    }
    daemon->unread_count = 0;
    spinlock_release(&daemon->lock);

    return 0;
}

void notification_daemon_tick(notification_daemon_t *daemon, uint32_t elapsed_ms) {
    if (!daemon || elapsed_ms == 0) {
        return;
    }

    spinlock_acquire(&daemon->lock);

    for (uint32_t i = 0; i < daemon->count; i++) {
        notification_t *n = &daemon->queue[i];
        if ((n->flags & NOTIF_FLAG_ACTIVE) && !(n->flags & NOTIF_FLAG_STICKY)) {
            if (n->remaining_ms <= elapsed_ms) {
                n->remaining_ms = 0;
                n->flags &= ~NOTIF_FLAG_ACTIVE;
                n->flags |= NOTIF_FLAG_DISMISSED;
            } else {
                n->remaining_ms -= elapsed_ms;
            }
        }
    }

    spinlock_release(&daemon->lock);
}

bool notification_handle_click(notification_daemon_t *daemon, int32_t x, int32_t y) {
    if (!daemon) {
        return false;
    }

    spinlock_acquire(&daemon->lock);

    /* 1. If Drawer is open, test drawer interactions first */
    if (daemon->drawer_open) {
        if (rect_contains_point(&daemon->clear_all_btn_rect, x, y)) {
            for (uint32_t i = 0; i < daemon->count; i++) {
                daemon->queue[i].flags &= ~NOTIF_FLAG_ACTIVE;
                daemon->queue[i].flags |= (NOTIF_FLAG_DISMISSED | NOTIF_FLAG_READ);
            }
            daemon->unread_count = 0;
            spinlock_release(&daemon->lock);
            return true;
        }

        if (rect_contains_point(&daemon->drawer_rect, x, y)) {
            /* Click inside drawer - mark all read */
            for (uint32_t i = 0; i < daemon->count; i++) {
                daemon->queue[i].flags |= NOTIF_FLAG_READ;
            }
            daemon->unread_count = 0;
            spinlock_release(&daemon->lock);
            return true;
        }

        /* Click outside drawer closes it */
        daemon->drawer_open = false;
        spinlock_release(&daemon->lock);
        return true;
    }

    /* 2. Test active toast card buttons */
    for (uint32_t i = 0; i < daemon->count; i++) {
        notification_t *n = &daemon->queue[i];
        if (n->flags & NOTIF_FLAG_ACTIVE) {
            /* Close [X] button */
            if (rect_contains_point(&n->close_btn_rect, x, y)) {
                if (!(n->flags & NOTIF_FLAG_READ) && daemon->unread_count > 0) {
                    daemon->unread_count--;
                }
                n->flags &= ~NOTIF_FLAG_ACTIVE;
                n->flags |= (NOTIF_FLAG_DISMISSED | NOTIF_FLAG_READ);
                spinlock_release(&daemon->lock);
                return true;
            }

            /* Action button */
            if ((n->flags & NOTIF_FLAG_HAS_ACTION) && rect_contains_point(&n->action_btn_rect, x, y)) {
                notif_action_cb_t cb = n->action_cb;
                void *ud = n->user_data;
                uint32_t nid = n->id;

                if (!(n->flags & NOTIF_FLAG_READ) && daemon->unread_count > 0) {
                    daemon->unread_count--;
                }
                n->flags &= ~NOTIF_FLAG_ACTIVE;
                n->flags |= (NOTIF_FLAG_DISMISSED | NOTIF_FLAG_READ);

                spinlock_release(&daemon->lock);
                if (cb) {
                    cb(nid, ud);
                }
                return true;
            }

            /* Click body to mark read */
            if (rect_contains_point(&n->toast_rect, x, y)) {
                if (!(n->flags & NOTIF_FLAG_READ) && daemon->unread_count > 0) {
                    daemon->unread_count--;
                }
                n->flags |= NOTIF_FLAG_READ;
                spinlock_release(&daemon->lock);
                return true;
            }
        }
    }

    spinlock_release(&daemon->lock);
    return false;
}

int notification_toggle_drawer(notification_daemon_t *daemon) {
    if (!daemon) {
        return -EINVAL;
    }
    spinlock_acquire(&daemon->lock);
    daemon->drawer_open = !daemon->drawer_open;
    if (daemon->drawer_open) {
        for (uint32_t i = 0; i < daemon->count; i++) {
            daemon->queue[i].flags |= NOTIF_FLAG_READ;
        }
        daemon->unread_count = 0;
    }
    spinlock_release(&daemon->lock);
    return 0;
}

int notification_set_drawer_open(notification_daemon_t *daemon, bool open) {
    if (!daemon) {
        return -EINVAL;
    }
    spinlock_acquire(&daemon->lock);
    daemon->drawer_open = open;
    if (open) {
        for (uint32_t i = 0; i < daemon->count; i++) {
            daemon->queue[i].flags |= NOTIF_FLAG_READ;
        }
        daemon->unread_count = 0;
    }
    spinlock_release(&daemon->lock);
    return 0;
}

int notification_render_toasts(notification_daemon_t *daemon, surface_t *target_surface) {
    if (!daemon || !target_surface) {
        return -EINVAL;
    }

    spinlock_acquire(&daemon->lock);

    int32_t bottom_panel = (daemon->shell && daemon->shell->active) ? SHELL_PANEL_HEIGHT : 0;
    int32_t width = NOTIF_TOAST_WIDTH;
    int32_t height = NOTIF_TOAST_HEIGHT;
    int32_t margin = NOTIF_TOAST_MARGIN;

    uint32_t visible_count = 0;

    /* Render active toasts from newest to oldest up to NOTIF_MAX_VISIBLE_TOASTS */
    for (int32_t i = (int32_t)daemon->count - 1; i >= 0 && visible_count < NOTIF_MAX_VISIBLE_TOASTS; i--) {
        notification_t *n = &daemon->queue[i];
        if (n->flags & NOTIF_FLAG_ACTIVE) {
            int32_t tx = (int32_t)target_surface->width - width - margin;
            int32_t ty = (int32_t)target_surface->height - bottom_panel - margin -
                         ((int32_t)(visible_count + 1) * (height + 8));

            n->toast_rect = rect_make(tx, ty, width, height);
            n->close_btn_rect = rect_make(tx + width - 20, ty + 4, 16, 16);

            /* Fill toast background */
            surface_fill_rect(target_surface, &n->toast_rect, NOTIF_COLOR_CARD_BG);
            surface_draw_rect(target_surface, &n->toast_rect, NOTIF_COLOR_CARD_BORDER, 1);

            /* Left priority accent indicator */
            rect_t bar = rect_make(tx, ty, 4, height);
            color_t bar_col = get_level_color(n->level);
            surface_fill_rect(target_surface, &bar, bar_col);

            /* Title string */
            surface_draw_string(target_surface, tx + 10, ty + 6, n->title, font_get_default(),
                                NOTIF_COLOR_TEXT_TITLE, 0, true, NULL);

            /* Sender label */
            surface_draw_string(target_surface, tx + 10, ty + 22, n->sender, font_get_default(),
                                NOTIF_COLOR_TEXT_SENDER, 0, true, NULL);

            /* Message string */
            surface_draw_string(target_surface, tx + 10, ty + 40, n->message, font_get_default(),
                                NOTIF_COLOR_TEXT_BODY, 0, true, NULL);

            /* Close [x] button */
            surface_fill_rect(target_surface, &n->close_btn_rect, NOTIF_COLOR_BTN_BG);
            surface_draw_rect(target_surface, &n->close_btn_rect, NOTIF_COLOR_BTN_BORDER, 1);
            surface_draw_string(target_surface, n->close_btn_rect.x + 4, n->close_btn_rect.y + 1,
                                "x", font_get_default(), NOTIF_COLOR_TEXT_BODY, 0, true, NULL);

            /* Action button if configured */
            if (n->flags & NOTIF_FLAG_HAS_ACTION) {
                n->action_btn_rect = rect_make(tx + width - 68, ty + height - 22, 60, 18);
                surface_fill_rect(target_surface, &n->action_btn_rect, bar_col);
                surface_draw_rect(target_surface, &n->action_btn_rect, COLOR_WHITE, 1);
                surface_draw_string(target_surface, n->action_btn_rect.x + 6, n->action_btn_rect.y + 2,
                                    n->action_label, font_get_default(), COLOR_WHITE, 0, true, NULL);
            }

            visible_count++;
        }
    }

    spinlock_release(&daemon->lock);
    return 0;
}

int notification_render_drawer(notification_daemon_t *daemon, surface_t *target_surface) {
    if (!daemon || !target_surface) {
        return -EINVAL;
    }

    spinlock_acquire(&daemon->lock);

    if (!daemon->drawer_open) {
        spinlock_release(&daemon->lock);
        return 0;
    }

    int32_t bottom_panel = (daemon->shell && daemon->shell->active) ? SHELL_PANEL_HEIGHT : 0;
    int32_t dw = NOTIF_DRAWER_WIDTH;
    int32_t dh = NOTIF_DRAWER_HEIGHT;
    int32_t dx = (int32_t)target_surface->width - dw - 8;
    int32_t dy = (int32_t)target_surface->height - bottom_panel - dh - 8;

    daemon->drawer_rect = rect_make(dx, dy, dw, dh);

    /* Draw drawer body and boundary */
    surface_fill_rect(target_surface, &daemon->drawer_rect, NOTIF_DRAWER_BG);
    surface_draw_rect(target_surface, &daemon->drawer_rect, NOTIF_DRAWER_BORDER, 1);

    /* Header Bar */
    rect_t header_rect = rect_make(dx, dy, dw, 36);
    surface_fill_rect(target_surface, &header_rect, NOTIF_DRAWER_HEADER_BG);
    surface_draw_line(target_surface, dx, dy + 36, dx + dw - 1, dy + 36, NOTIF_DRAWER_BORDER);

    surface_draw_string(target_surface, dx + 12, dy + 10, "Notifications", font_get_default(),
                        NOTIF_COLOR_TEXT_TITLE, 0, true, NULL);

    /* Clear All Button */
    daemon->clear_all_btn_rect = rect_make(dx + dw - 76, dy + 6, 68, 24);
    surface_fill_rect(target_surface, &daemon->clear_all_btn_rect, NOTIF_COLOR_BTN_BG);
    surface_draw_rect(target_surface, &daemon->clear_all_btn_rect, NOTIF_COLOR_BTN_BORDER, 1);
    surface_draw_string(target_surface, daemon->clear_all_btn_rect.x + 8, daemon->clear_all_btn_rect.y + 4,
                        "Clear All", font_get_default(), NOTIF_COLOR_TEXT_BODY, 0, true, NULL);

    /* Notification Items list */
    int32_t item_y = dy + 44;
    uint32_t rendered_items = 0;

    for (int32_t i = (int32_t)daemon->count - 1; i >= 0 && rendered_items < 5; i--) {
        notification_t *n = &daemon->queue[i];

        rect_t item_rect = rect_make(dx + 8, item_y, dw - 16, 56);
        surface_fill_rect(target_surface, &item_rect, NOTIF_COLOR_CARD_BG);
        surface_draw_rect(target_surface, &item_rect, NOTIF_COLOR_CARD_BORDER, 1);

        /* Priority strip */
        rect_t bar = rect_make(dx + 8, item_y, 4, 56);
        surface_fill_rect(target_surface, &bar, get_level_color(n->level));

        /* Title & Sender */
        surface_draw_string(target_surface, dx + 18, item_y + 4, n->title, font_get_default(),
                            NOTIF_COLOR_TEXT_TITLE, 0, true, NULL);
        surface_draw_string(target_surface, dx + 18, item_y + 18, n->sender, font_get_default(),
                            NOTIF_COLOR_TEXT_SENDER, 0, true, NULL);

        /* Message snippet */
        surface_draw_string(target_surface, dx + 18, item_y + 34, n->message, font_get_default(),
                            NOTIF_COLOR_TEXT_BODY, 0, true, NULL);

        item_y += 62;
        rendered_items++;
    }

    if (rendered_items == 0) {
        surface_draw_string(target_surface, dx + 40, dy + 150, "No new notifications", font_get_default(),
                            NOTIF_COLOR_TEXT_SENDER, 0, true, NULL);
    }

    spinlock_release(&daemon->lock);
    return 0;
}

int notification_render_all(notification_daemon_t *daemon, surface_t *target_surface) {
    if (!daemon || !target_surface) {
        return -EINVAL;
    }
    notification_render_toasts(daemon, target_surface);
    notification_render_drawer(daemon, target_surface);
    return 0;
}

uint32_t notification_get_unread_count(const notification_daemon_t *daemon) {
    if (!daemon) {
        return 0;
    }
    return daemon->unread_count;
}

const notification_t* notification_get_by_id(const notification_daemon_t *daemon, uint32_t id) {
    if (!daemon || id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < daemon->count; i++) {
        if (daemon->queue[i].id == id) {
            return &daemon->queue[i];
        }
    }
    return NULL;
}

size_t notification_get_active_toasts(const notification_daemon_t *daemon,
                                      const notification_t **out_toasts, size_t max_out) {
    if (!daemon || !out_toasts || max_out == 0) {
        return 0;
    }

    size_t count = 0;
    for (int32_t i = (int32_t)daemon->count - 1; i >= 0 && count < max_out; i--) {
        if (daemon->queue[i].flags & NOTIF_FLAG_ACTIVE) {
            out_toasts[count++] = &daemon->queue[i];
        }
    }
    return count;
}
