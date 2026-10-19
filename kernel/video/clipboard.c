#include "zefite/video/clipboard.h"
#include "zefite/video/font.h"
#include "zefite/lib/kstring.h"

/* Visual Badge Colors */
#define DND_COLOR_BADGE_BG       COLOR_ARGB(230, 30, 41, 59)
#define DND_COLOR_BADGE_BORDER   COLOR_ARGB(255, 96, 165, 250)
#define DND_COLOR_ACCEPT         COLOR_ARGB(255, 34, 197, 94)
#define DND_COLOR_REJECT         COLOR_ARGB(255, 239, 68, 68)

int clipboard_init(clipboard_t *cb, compositor_t *comp) {
    if (!cb) {
        return -EINVAL;
    }

    kmemset(cb, 0, sizeof(*cb));
    spinlock_init(&cb->lock);
    cb->comp = comp;
    cb->dnd.state = DND_STATE_IDLE;

    return 0;
}

void clipboard_destroy(clipboard_t *cb) {
    if (!cb) {
        return;
    }
    spinlock_acquire(&cb->lock);
    kmemset(cb->entries, 0, sizeof(cb->entries));
    kmemset(&cb->dnd, 0, sizeof(cb->dnd));
    spinlock_release(&cb->lock);
}

int clipboard_set(clipboard_t *cb, clipboard_type_t type, const char *mime_type,
                   const void *data, size_t len, uint32_t owner_win_id) {
    if (!cb || !data || len == 0 || (uint32_t)type >= CLIPBOARD_TYPE_COUNT) {
        return -EINVAL;
    }

    if (len > CLIPBOARD_BUFFER_MAX) {
        return -ENOSPC;
    }

    spinlock_acquire(&cb->lock);

    clipboard_entry_t *e = &cb->entries[type];
    kmemcpy(e->buffer, data, len);
    e->data_len = len;

    const char *mime = (mime_type && mime_type[0] != '\0') ? mime_type : "text/plain";
    kstrlcpy(e->mime_type, mime, sizeof(e->mime_type));

    e->owner_win_id = owner_win_id;
    e->sequence++;
    e->has_data = true;

    spinlock_release(&cb->lock);
    return 0;
}

int clipboard_set_text(clipboard_t *cb, clipboard_type_t type, const char *text, uint32_t owner_win_id) {
    if (!cb || !text) {
        return -EINVAL;
    }

    size_t len = kstrlen(text);
    if (len + 1 > CLIPBOARD_BUFFER_MAX) {
        return -ENOSPC;
    }

    return clipboard_set(cb, type, "text/plain", text, len + 1, owner_win_id);
}

int clipboard_get(clipboard_t *cb, clipboard_type_t type, const char *requested_mime,
                   void *out_buf, size_t max_out, size_t *out_len, char *out_mime) {
    if (!cb || !out_buf || max_out == 0 || (uint32_t)type >= CLIPBOARD_TYPE_COUNT) {
        return -EINVAL;
    }

    spinlock_acquire(&cb->lock);

    clipboard_entry_t *e = &cb->entries[type];
    if (!e->has_data || e->data_len == 0) {
        spinlock_release(&cb->lock);
        return -ENOENT;
    }

    /* MIME type filter matching */
    if (requested_mime && requested_mime[0] != '\0' && kstrcmp(requested_mime, "*/*") != 0) {
        if (kstrcmp(e->mime_type, requested_mime) != 0) {
            spinlock_release(&cb->lock);
            return -EINVAL;
        }
    }

    size_t copy_bytes = (e->data_len < max_out) ? e->data_len : max_out;
    kmemcpy(out_buf, e->buffer, copy_bytes);

    if (out_len) {
        *out_len = copy_bytes;
    }
    if (out_mime) {
        kstrlcpy(out_mime, e->mime_type, CLIPBOARD_MIME_MAX);
    }

    spinlock_release(&cb->lock);
    return 0;
}

int clipboard_get_text(clipboard_t *cb, clipboard_type_t type, char *out_text, size_t max_len) {
    if (!cb || !out_text || max_len == 0) {
        return -EINVAL;
    }

    size_t actual_len = 0;
    int rc = clipboard_get(cb, type, "text/plain", out_text, max_len - 1, &actual_len, NULL);
    if (rc != 0) {
        return rc;
    }

    out_text[actual_len] = '\0';
    return 0;
}

int clipboard_clear(clipboard_t *cb, clipboard_type_t type) {
    if (!cb || (uint32_t)type >= CLIPBOARD_TYPE_COUNT) {
        return -EINVAL;
    }

    spinlock_acquire(&cb->lock);

    clipboard_entry_t *e = &cb->entries[type];
    kmemset(e->buffer, 0, sizeof(e->buffer));
    e->data_len = 0;
    e->has_data = false;
    e->mime_type[0] = '\0';
    e->owner_win_id = 0;
    e->sequence++;

    spinlock_release(&cb->lock);
    return 0;
}

uint32_t clipboard_get_sequence(const clipboard_t *cb, clipboard_type_t type) {
    if (!cb || (uint32_t)type >= CLIPBOARD_TYPE_COUNT) {
        return 0;
    }
    return cb->entries[type].sequence;
}

uint32_t clipboard_get_owner(const clipboard_t *cb, clipboard_type_t type) {
    if (!cb || (uint32_t)type >= CLIPBOARD_TYPE_COUNT) {
        return 0;
    }
    return cb->entries[type].owner_win_id;
}

bool clipboard_has_data(const clipboard_t *cb, clipboard_type_t type) {
    if (!cb || (uint32_t)type >= CLIPBOARD_TYPE_COUNT) {
        return false;
    }
    return cb->entries[type].has_data;
}

const char* clipboard_get_mime_type(const clipboard_t *cb, clipboard_type_t type) {
    if (!cb || (uint32_t)type >= CLIPBOARD_TYPE_COUNT || !cb->entries[type].has_data) {
        return "";
    }
    return cb->entries[type].mime_type;
}

int dnd_start_session(clipboard_t *cb, uint32_t source_win_id, int32_t x, int32_t y,
                       const char *mime_type, const void *data, size_t len, dnd_action_t action) {
    if (!cb || !data || len == 0 || len > DND_PAYLOAD_MAX) {
        return -EINVAL;
    }

    spinlock_acquire(&cb->lock);

    dnd_session_t *d = &cb->dnd;
    d->state = DND_STATE_DRAGGING;
    d->source_win_id = source_win_id;
    d->current_x = x;
    d->current_y = y;

    const char *mime = (mime_type && mime_type[0] != '\0') ? mime_type : "text/plain";
    kstrlcpy(d->mime_type, mime, sizeof(d->mime_type));

    kmemcpy(d->payload, data, len);
    d->payload_len = len;
    d->action = action;
    d->target_win_id = 0;
    d->target_accepted = false;
    d->badge_rect = rect_make(x + 12, y + 12, 90, 24);

    spinlock_release(&cb->lock);

    if (cb->comp && cb->comp->target_surface) {
        compositor_damage_screen(cb->comp, &d->badge_rect);
    }

    return 0;
}

int dnd_update_position(clipboard_t *cb, int32_t x, int32_t y) {
    if (!cb) {
        return -EINVAL;
    }

    spinlock_acquire(&cb->lock);

    if (cb->dnd.state != DND_STATE_DRAGGING) {
        spinlock_release(&cb->lock);
        return -EINVAL;
    }

    rect_t old_badge = cb->dnd.badge_rect;
    cb->dnd.current_x = x;
    cb->dnd.current_y = y;
    cb->dnd.badge_rect = rect_make(x + 12, y + 12, 90, 24);

    /* Hit-test target window beneath cursor */
    if (cb->comp) {
        uint32_t hit_win_id = 0;
        int hit_type = 0;
        int hit_rc = compositor_hit_test(cb->comp, x, y, &hit_win_id, &hit_type);
        if (hit_rc == 0 && hit_win_id != 0 && hit_win_id != cb->dnd.source_win_id) {
            cb->dnd.target_win_id = hit_win_id;
            cb->dnd.target_accepted = true;
        } else {
            cb->dnd.target_win_id = 0;
            cb->dnd.target_accepted = false;
        }
    }

    rect_t new_badge = cb->dnd.badge_rect;
    spinlock_release(&cb->lock);

    if (cb->comp && cb->comp->target_surface) {
        compositor_damage_screen(cb->comp, &old_badge);
        compositor_damage_screen(cb->comp, &new_badge);
    }

    return 0;
}

int dnd_set_target_accepted(clipboard_t *cb, uint32_t target_win_id, bool accepted) {
    if (!cb) {
        return -EINVAL;
    }

    spinlock_acquire(&cb->lock);

    if (cb->dnd.state != DND_STATE_DRAGGING) {
        spinlock_release(&cb->lock);
        return -EINVAL;
    }

    cb->dnd.target_win_id = target_win_id;
    cb->dnd.target_accepted = accepted;

    spinlock_release(&cb->lock);
    return 0;
}

int dnd_perform_drop(clipboard_t *cb, int32_t x, int32_t y, void *out_buf,
                      size_t max_out, size_t *out_len, uint32_t *out_target_win) {
    (void)x;
    (void)y;
    if (!cb || !out_buf || max_out == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&cb->lock);

    if (cb->dnd.state != DND_STATE_DRAGGING) {
        spinlock_release(&cb->lock);
        return -EINVAL;
    }

    if (!cb->dnd.target_accepted) {
        cb->dnd.state = DND_STATE_CANCELLED;
        spinlock_release(&cb->lock);
        return -EACCES;
    }

    size_t copy_bytes = (cb->dnd.payload_len < max_out) ? cb->dnd.payload_len : max_out;
    kmemcpy(out_buf, cb->dnd.payload, copy_bytes);

    if (out_len) {
        *out_len = copy_bytes;
    }
    if (out_target_win) {
        *out_target_win = cb->dnd.target_win_id;
    }

    cb->dnd.state = DND_STATE_DROPPED;
    rect_t old_badge = cb->dnd.badge_rect;

    spinlock_release(&cb->lock);

    if (cb->comp && cb->comp->target_surface) {
        compositor_damage_screen(cb->comp, &old_badge);
    }

    return 0;
}

int dnd_cancel_session(clipboard_t *cb) {
    if (!cb) {
        return -EINVAL;
    }

    spinlock_acquire(&cb->lock);

    if (cb->dnd.state == DND_STATE_DRAGGING) {
        cb->dnd.state = DND_STATE_CANCELLED;
        rect_t old_badge = cb->dnd.badge_rect;
        spinlock_release(&cb->lock);

        if (cb->comp && cb->comp->target_surface) {
            compositor_damage_screen(cb->comp, &old_badge);
        }
        return 0;
    }

    spinlock_release(&cb->lock);
    return 0;
}

bool dnd_is_active(const clipboard_t *cb) {
    return cb && (cb->dnd.state == DND_STATE_DRAGGING);
}

int dnd_render_drag_badge(clipboard_t *cb, surface_t *target_surface) {
    if (!cb || !target_surface) {
        return -EINVAL;
    }

    spinlock_acquire(&cb->lock);

    if (cb->dnd.state != DND_STATE_DRAGGING) {
        spinlock_release(&cb->lock);
        return 0;
    }

    rect_t r = cb->dnd.badge_rect;
    surface_fill_rect(target_surface, &r, DND_COLOR_BADGE_BG);

    color_t border_col = cb->dnd.target_accepted ? DND_COLOR_ACCEPT : DND_COLOR_REJECT;
    surface_draw_rect(target_surface, &r, border_col, 1);

    const char *act_str = (cb->dnd.action == DND_ACTION_COPY) ? "COPY" :
                          (cb->dnd.action == DND_ACTION_MOVE) ? "MOVE" : "LINK";

    surface_draw_string(target_surface, r.x + 8, r.y + 6, act_str, font_get_default(),
                        COLOR_WHITE, 0, true, NULL);

    const char *stat_str = cb->dnd.target_accepted ? "[+]" : "[x]";
    surface_draw_string(target_surface, r.x + 54, r.y + 6, stat_str, font_get_default(),
                        border_col, 0, true, NULL);

    spinlock_release(&cb->lock);
    return 0;
}
