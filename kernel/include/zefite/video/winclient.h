#ifndef ZEFITE_VIDEO_WINCLIENT_H
#define ZEFITE_VIDEO_WINCLIENT_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/ipc.h"
#include "zefite/video/surface.h"
#include "zefite/video/input_pipeline.h"
#include "zefite/video/winproto.h"

#define WINCLIENT_EVENT_QUEUE_CAPACITY 16

/* Client Event Types */
typedef enum winclient_event_type {
    WINCLIENT_EVENT_NONE      = 0,
    WINCLIENT_EVENT_UI        = 1, /* Normalized input event (keyboard, mouse, focus) */
    WINCLIENT_EVENT_CONFIGURE = 2, /* Window resized or moved */
    WINCLIENT_EVENT_CLOSE_REQ = 3  /* User requested close */
} winclient_event_type_t;

/* Unified Client Event Structure */
typedef struct winclient_event {
    winclient_event_type_t type;
    uint32_t window_id;
    union {
        ui_event_t ui;
        struct {
            rect_t bounds;
            rect_t client_bounds;
            uint32_t flags;
        } configure;
    };
} winclient_event_t;

/* Window Client Handle */
typedef struct winclient {
    channel_endpoint_t *ep;
    uint16_t next_seq;
    winclient_event_t event_queue[WINCLIENT_EVENT_QUEUE_CAPACITY];
    size_t event_head;
    size_t event_tail;
    size_t event_count;
    spinlock_t lock;
} winclient_t;

/* Client Lifecycle */
int  winclient_init(winclient_t *wc, channel_endpoint_t *ep);
void winclient_destroy(winclient_t *wc);

/* Asynchronous Message Send Primitives */
int  winclient_send_create_window(winclient_t *wc, const char *title, int32_t x, int32_t y, int32_t width, int32_t height, uint32_t flags, uint16_t *out_seq);
int  winclient_recv_create_window_resp(winclient_t *wc, uint16_t seq, uint32_t *out_win_id, rect_t *out_client_bounds, uint64_t timeout_ms);

int  winclient_send_destroy_window(winclient_t *wc, uint32_t win_id, uint16_t *out_seq);
int  winclient_recv_status_resp(winclient_t *wc, uint16_t seq, uint64_t timeout_ms);

int  winclient_send_resize_window(winclient_t *wc, uint32_t win_id, int32_t new_width, int32_t new_height, uint16_t *out_seq);
int  winclient_recv_resize_resp(winclient_t *wc, uint16_t seq, rect_t *out_client_bounds, uint64_t timeout_ms);

/* Synchronous Convenience Operations */
int  winclient_create_window(winclient_t *wc, const char *title, int32_t x, int32_t y, int32_t width, int32_t height, uint32_t flags, uint32_t *out_win_id, rect_t *out_client_bounds);
int  winclient_destroy_window(winclient_t *wc, uint32_t win_id);
int  winclient_resize_window(winclient_t *wc, uint32_t win_id, int32_t new_width, int32_t new_height, rect_t *out_client_bounds);

/* Window Property Mutation Operations */
int  winclient_set_title(winclient_t *wc, uint32_t win_id, const char *title);
int  winclient_move_window(winclient_t *wc, uint32_t win_id, int32_t new_x, int32_t new_y);
int  winclient_commit_damage(winclient_t *wc, uint32_t win_id, const rect_t *damage);
int  winclient_set_visibility(winclient_t *wc, uint32_t win_id, bool visible);
int  winclient_minimize(winclient_t *wc, uint32_t win_id);
int  winclient_maximize(winclient_t *wc, uint32_t win_id);
int  winclient_restore(winclient_t *wc, uint32_t win_id);

/* Event Dispatching */
int  winclient_poll_event(winclient_t *wc, winclient_event_t *out_ev);
int  winclient_wait_event(winclient_t *wc, winclient_event_t *out_ev, uint64_t timeout_ms);

#endif /* ZEFITE_VIDEO_WINCLIENT_H */
