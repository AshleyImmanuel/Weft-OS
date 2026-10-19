#ifndef ZEFITE_VIDEO_CLIPBOARD_H
#define ZEFITE_VIDEO_CLIPBOARD_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/video/surface.h"
#include "zefite/video/compositor.h"

#define CLIPBOARD_BUFFER_MAX          4096
#define CLIPBOARD_MIME_MAX              64
#define DND_PAYLOAD_MAX               2048
#define CLIPBOARD_TYPE_COUNT             2

/* Clipboard Selection Classification */
typedef enum clipboard_type {
    CLIPBOARD_TYPE_REGULAR = 0, /* Standard Cut/Copy/Paste (Ctrl+C / Ctrl+V) */
    CLIPBOARD_TYPE_PRIMARY = 1  /* X11-Style Highlight / Middle-Click Paste */
} clipboard_type_t;

/* Drag and Drop Lifecycle States */
typedef enum dnd_state {
    DND_STATE_IDLE = 0,
    DND_STATE_DRAGGING,
    DND_STATE_DROPPED,
    DND_STATE_CANCELLED
} dnd_state_t;

/* Drag and Drop Action Types */
typedef enum dnd_action {
    DND_ACTION_COPY = 0,
    DND_ACTION_MOVE,
    DND_ACTION_LINK
} dnd_action_t;

/* Single Clipboard Selection Entry */
typedef struct clipboard_entry {
    uint8_t  buffer[CLIPBOARD_BUFFER_MAX];
    size_t   data_len;
    char     mime_type[CLIPBOARD_MIME_MAX];
    uint32_t owner_win_id;
    uint32_t sequence;
    uint64_t timestamp_ticks;
    bool     has_data;
} clipboard_entry_t;

/* Active Drag-and-Drop Session State */
typedef struct dnd_session {
    dnd_state_t  state;
    uint32_t     source_win_id;
    uint32_t     target_win_id;
    int32_t      current_x;
    int32_t      current_y;
    char         mime_type[CLIPBOARD_MIME_MAX];
    uint8_t      payload[DND_PAYLOAD_MAX];
    size_t       payload_len;
    dnd_action_t action;
    bool         target_accepted;
    rect_t       badge_rect;
} dnd_session_t;

/* System Clipboard Subsystem Descriptor */
typedef struct clipboard {
    clipboard_entry_t entries[CLIPBOARD_TYPE_COUNT];
    dnd_session_t     dnd;
    compositor_t      *comp;
    spinlock_t        lock;
} clipboard_t;

/* Subsystem Lifecycle */
int  clipboard_init(clipboard_t *cb, compositor_t *comp);
void clipboard_destroy(clipboard_t *cb);

/* Selection Setters & Getters */
int  clipboard_set(clipboard_t *cb, clipboard_type_t type, const char *mime_type,
                   const void *data, size_t len, uint32_t owner_win_id);
int  clipboard_set_text(clipboard_t *cb, clipboard_type_t type, const char *text, uint32_t owner_win_id);
int  clipboard_get(clipboard_t *cb, clipboard_type_t type, const char *requested_mime,
                   void *out_buf, size_t max_out, size_t *out_len, char *out_mime);
int  clipboard_get_text(clipboard_t *cb, clipboard_type_t type, char *out_text, size_t max_len);
int  clipboard_clear(clipboard_t *cb, clipboard_type_t type);

/* Metadata & Freshness Queries */
uint32_t    clipboard_get_sequence(const clipboard_t *cb, clipboard_type_t type);
uint32_t    clipboard_get_owner(const clipboard_t *cb, clipboard_type_t type);
bool        clipboard_has_data(const clipboard_t *cb, clipboard_type_t type);
const char* clipboard_get_mime_type(const clipboard_t *cb, clipboard_type_t type);

/* Drag-and-Drop Session Protocol */
int  dnd_start_session(clipboard_t *cb, uint32_t source_win_id, int32_t x, int32_t y,
                       const char *mime_type, const void *data, size_t len, dnd_action_t action);
int  dnd_update_position(clipboard_t *cb, int32_t x, int32_t y);
int  dnd_set_target_accepted(clipboard_t *cb, uint32_t target_win_id, bool accepted);
int  dnd_perform_drop(clipboard_t *cb, int32_t x, int32_t y, void *out_buf,
                      size_t max_out, size_t *out_len, uint32_t *out_target_win);
int  dnd_cancel_session(clipboard_t *cb);
bool dnd_is_active(const clipboard_t *cb);

/* Visual Drag Badge Rasterization */
int  dnd_render_drag_badge(clipboard_t *cb, surface_t *target_surface);

#endif /* ZEFITE_VIDEO_CLIPBOARD_H */
