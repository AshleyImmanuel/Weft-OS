#ifndef ZEFITE_VIDEO_COMPOSITOR_SERVICE_H
#define ZEFITE_VIDEO_COMPOSITOR_SERVICE_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/ipc.h"
#include "zefite/video/compositor.h"
#include "zefite/video/winproto.h"

#define COMPOSITOR_SERVICE_MAX_CLIENTS 16

/* Client Session Descriptor */
typedef struct compositor_client_session {
    uint32_t client_id;
    channel_endpoint_t *ep;
    uint32_t window_ids[COMPOSITOR_MAX_WINDOWS];
    size_t   window_count;
    bool     active;
} compositor_client_session_t;

/* Compositor Service Dispatcher */
typedef struct compositor_service {
    compositor_t *comp;
    compositor_client_session_t clients[COMPOSITOR_SERVICE_MAX_CLIENTS];
    size_t   client_count;
    uint32_t next_client_id;
    spinlock_t lock;
} compositor_service_t;

/* Service Lifecycle */
int  compositor_service_init(compositor_service_t *svc, compositor_t *comp);
void compositor_service_destroy(compositor_service_t *svc);

/* Client Connection Management */
int  compositor_service_register_client(compositor_service_t *svc, channel_endpoint_t *server_ep, uint32_t *out_client_id);
int  compositor_service_unregister_client(compositor_service_t *svc, uint32_t client_id);

/* Message Processing & Polling */
int  compositor_service_process_messages(compositor_service_t *svc);

/* Event Dispatch to Clients */
int  compositor_service_dispatch_ui_event(compositor_service_t *svc, const ui_event_t *ev);
int  compositor_service_notify_configure(compositor_service_t *svc, uint32_t win_id);
int  compositor_service_notify_close_request(compositor_service_t *svc, uint32_t win_id);

#endif /* ZEFITE_VIDEO_COMPOSITOR_SERVICE_H */
