#include "zefite/video/compositor_service.h"
#include "zefite/kstring.h"

int compositor_service_init(compositor_service_t *svc, compositor_t *comp) {
    if (!svc || !comp) {
        return -EINVAL;
    }

    spinlock_init(&svc->lock);
    svc->comp = comp;
    svc->client_count = 0;
    svc->next_client_id = 1;

    for (size_t i = 0; i < COMPOSITOR_SERVICE_MAX_CLIENTS; i++) {
        svc->clients[i].active = false;
        svc->clients[i].client_id = 0;
        svc->clients[i].ep = NULL;
        svc->clients[i].window_count = 0;
    }

    return 0;
}

void compositor_service_destroy(compositor_service_t *svc) {
    if (!svc) {
        return;
    }

    spinlock_acquire(&svc->lock);
    for (size_t i = 0; i < COMPOSITOR_SERVICE_MAX_CLIENTS; i++) {
        if (svc->clients[i].active) {
            /* Destroy windows owned by this client */
            for (size_t w = 0; w < svc->clients[i].window_count; w++) {
                uint32_t wid = svc->clients[i].window_ids[w];
                compositor_destroy_window(svc->comp, wid);
            }
            svc->clients[i].window_count = 0;
            if (svc->clients[i].ep) {
                channel_endpoint_close(svc->clients[i].ep);
                svc->clients[i].ep = NULL;
            }
            svc->clients[i].active = false;
        }
    }
    svc->client_count = 0;
    spinlock_release(&svc->lock);
}

int compositor_service_register_client(compositor_service_t *svc, channel_endpoint_t *server_ep, uint32_t *out_client_id) {
    if (!svc || !server_ep || !out_client_id) {
        return -EINVAL;
    }

    spinlock_acquire(&svc->lock);

    if (svc->client_count >= COMPOSITOR_SERVICE_MAX_CLIENTS) {
        spinlock_release(&svc->lock);
        return -ENOMEM;
    }

    compositor_client_session_t *sess = NULL;
    for (size_t i = 0; i < COMPOSITOR_SERVICE_MAX_CLIENTS; i++) {
        if (!svc->clients[i].active) {
            sess = &svc->clients[i];
            break;
        }
    }

    if (!sess) {
        spinlock_release(&svc->lock);
        return -ENOMEM;
    }

    uint32_t cid = svc->next_client_id++;
    sess->client_id = cid;
    sess->ep = server_ep;
    sess->window_count = 0;
    sess->active = true;
    svc->client_count++;

    *out_client_id = cid;

    spinlock_release(&svc->lock);
    return 0;
}

int compositor_service_unregister_client(compositor_service_t *svc, uint32_t client_id) {
    if (!svc || client_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&svc->lock);

    compositor_client_session_t *sess = NULL;
    for (size_t i = 0; i < COMPOSITOR_SERVICE_MAX_CLIENTS; i++) {
        if (svc->clients[i].active && svc->clients[i].client_id == client_id) {
            sess = &svc->clients[i];
            break;
        }
    }

    if (!sess) {
        spinlock_release(&svc->lock);
        return -ENOENT;
    }

    /* Destroy all windows created by this client */
    for (size_t w = 0; w < sess->window_count; w++) {
        uint32_t wid = sess->window_ids[w];
        compositor_destroy_window(svc->comp, wid);
    }
    sess->window_count = 0;

    if (sess->ep) {
        channel_endpoint_close(sess->ep);
        sess->ep = NULL;
    }

    sess->active = false;
    sess->client_id = 0;
    svc->client_count--;

    spinlock_release(&svc->lock);
    return 0;
}

static bool client_owns_window(const compositor_client_session_t *sess, uint32_t win_id) {
    if (!sess || win_id == 0) return false;
    for (size_t i = 0; i < sess->window_count; i++) {
        if (sess->window_ids[i] == win_id) {
            return true;
        }
    }
    return false;
}

static void client_remove_window(compositor_client_session_t *sess, uint32_t win_id) {
    if (!sess || win_id == 0) return;
    for (size_t i = 0; i < sess->window_count; i++) {
        if (sess->window_ids[i] == win_id) {
            for (size_t j = i; j + 1 < sess->window_count; j++) {
                sess->window_ids[j] = sess->window_ids[j + 1];
            }
            sess->window_ids[sess->window_count - 1] = 0;
            sess->window_count--;
            break;
        }
    }
}

int compositor_service_process_messages(compositor_service_t *svc) {
    if (!svc) {
        return -EINVAL;
    }

    spinlock_acquire(&svc->lock);

    for (size_t i = 0; i < COMPOSITOR_SERVICE_MAX_CLIENTS; i++) {
        compositor_client_session_t *sess = &svc->clients[i];
        if (!sess->active || !sess->ep) {
            continue;
        }

        zefite_msg_t msg;
        while (1) {
            int rc = channel_recv(sess->ep, &msg, 0, NULL);
            if (rc == -EAGAIN) {
                break; /* No more messages pending for this client */
            }
            if (rc == -EPIPE) {
                /* Client closed channel / disconnected */
                for (size_t w = 0; w < sess->window_count; w++) {
                    compositor_destroy_window(svc->comp, sess->window_ids[w]);
                }
                sess->window_count = 0;
                channel_endpoint_close(sess->ep);
                sess->ep = NULL;
                sess->active = false;
                sess->client_id = 0;
                svc->client_count--;
                break;
            }
            if (rc != 0) {
                break;
            }

            /* Dispatch Request */
            switch (msg.opcode) {
                case WINPROTO_REQ_CREATE_WINDOW: {
                    if (msg.payload_size < sizeof(winproto_req_create_t)) {
                        break;
                    }
                    const winproto_req_create_t *req = (const winproto_req_create_t *)msg.payload;
                    uint32_t new_win_id = 0;
                    int cres = compositor_create_window(svc->comp, req->title, req->x, req->y,
                                                        req->width, req->height, req->flags, &new_win_id);

                    zefite_msg_t resp;
                    kmemset(&resp, 0, sizeof(resp));
                    resp.opcode = WINPROTO_RESP_CREATE_WINDOW;
                    resp.payload_size = sizeof(winproto_resp_create_t);

                    winproto_resp_create_t *p_resp = (winproto_resp_create_t *)resp.payload;
                    p_resp->hdr.opcode = WINPROTO_RESP_CREATE_WINDOW;
                    p_resp->hdr.seq = req->hdr.seq;
                    p_resp->hdr.window_id = new_win_id;
                    p_resp->hdr.status = cres;

                    if (cres == 0) {
                        window_t *win = NULL;
                        compositor_get_window(svc->comp, new_win_id, &win);
                        if (win) {
                            p_resp->bounds = win->bounds;
                            p_resp->client_bounds = win->client_bounds;
                            p_resp->format = win->client_surface.format;
                            p_resp->client_pitch = win->client_surface.pitch;
                        }
                        if (sess->window_count < COMPOSITOR_MAX_WINDOWS) {
                            sess->window_ids[sess->window_count++] = new_win_id;
                        }
                    }

                    channel_send(sess->ep, &resp, 0, NULL);
                    break;
                }

                case WINPROTO_REQ_DESTROY_WINDOW: {
                    if (msg.payload_size < sizeof(winproto_req_destroy_t)) {
                        break;
                    }
                    const winproto_req_destroy_t *req = (const winproto_req_destroy_t *)msg.payload;
                    int status = -EACCES;
                    if (client_owns_window(sess, req->hdr.window_id)) {
                        status = compositor_destroy_window(svc->comp, req->hdr.window_id);
                        client_remove_window(sess, req->hdr.window_id);
                    }

                    zefite_msg_t resp;
                    kmemset(&resp, 0, sizeof(resp));
                    resp.opcode = WINPROTO_RESP_STATUS;
                    resp.payload_size = sizeof(winproto_resp_status_t);
                    winproto_resp_status_t *p_resp = (winproto_resp_status_t *)resp.payload;
                    p_resp->hdr.opcode = WINPROTO_RESP_STATUS;
                    p_resp->hdr.seq = req->hdr.seq;
                    p_resp->hdr.window_id = req->hdr.window_id;
                    p_resp->hdr.status = status;
                    channel_send(sess->ep, &resp, 0, NULL);
                    break;
                }

                case WINPROTO_REQ_SET_TITLE: {
                    if (msg.payload_size < sizeof(winproto_req_title_t)) break;
                    const winproto_req_title_t *req = (const winproto_req_title_t *)msg.payload;
                    if (client_owns_window(sess, req->hdr.window_id)) {
                        compositor_set_window_title(svc->comp, req->hdr.window_id, req->title);
                    }
                    break;
                }

                case WINPROTO_REQ_MOVE_WINDOW: {
                    if (msg.payload_size < sizeof(winproto_req_move_t)) break;
                    const winproto_req_move_t *req = (const winproto_req_move_t *)msg.payload;
                    if (client_owns_window(sess, req->hdr.window_id)) {
                        compositor_move_window(svc->comp, req->hdr.window_id, req->new_x, req->new_y);
                    }
                    break;
                }

                case WINPROTO_REQ_RESIZE_WINDOW: {
                    if (msg.payload_size < sizeof(winproto_req_resize_t)) break;
                    const winproto_req_resize_t *req = (const winproto_req_resize_t *)msg.payload;
                    int rres = -EACCES;
                    rect_t bounds = rect_make(0, 0, 0, 0);
                    rect_t client_b = rect_make(0, 0, 0, 0);

                    if (client_owns_window(sess, req->hdr.window_id)) {
                        rres = compositor_resize_window(svc->comp, req->hdr.window_id, req->new_width, req->new_height);
                        if (rres == 0) {
                            window_t *w = NULL;
                            compositor_get_window(svc->comp, req->hdr.window_id, &w);
                            if (w) {
                                bounds = w->bounds;
                                client_b = w->client_bounds;
                            }
                        }
                    }

                    zefite_msg_t resp;
                    kmemset(&resp, 0, sizeof(resp));
                    resp.opcode = WINPROTO_RESP_RESIZE;
                    resp.payload_size = sizeof(winproto_resp_resize_t);
                    winproto_resp_resize_t *p_resp = (winproto_resp_resize_t *)resp.payload;
                    p_resp->hdr.opcode = WINPROTO_RESP_RESIZE;
                    p_resp->hdr.seq = req->hdr.seq;
                    p_resp->hdr.window_id = req->hdr.window_id;
                    p_resp->hdr.status = rres;
                    p_resp->bounds = bounds;
                    p_resp->client_bounds = client_b;
                    channel_send(sess->ep, &resp, 0, NULL);
                    break;
                }

                case WINPROTO_REQ_COMMIT_DAMAGE: {
                    if (msg.payload_size < sizeof(winproto_req_damage_t)) break;
                    const winproto_req_damage_t *req = (const winproto_req_damage_t *)msg.payload;
                    if (client_owns_window(sess, req->hdr.window_id)) {
                        compositor_damage_window(svc->comp, req->hdr.window_id, &req->damage);
                    }
                    break;
                }

                case WINPROTO_REQ_SET_VISIBILITY: {
                    if (msg.payload_size < sizeof(winproto_req_visibility_t)) break;
                    const winproto_req_visibility_t *req = (const winproto_req_visibility_t *)msg.payload;
                    if (client_owns_window(sess, req->hdr.window_id)) {
                        compositor_set_window_visibility(svc->comp, req->hdr.window_id, req->visible);
                    }
                    break;
                }

                case WINPROTO_REQ_MINIMIZE: {
                    if (client_owns_window(sess, msg.opcode)) {
                        compositor_minimize_window(svc->comp, msg.opcode);
                    }
                    break;
                }

                case WINPROTO_REQ_MAXIMIZE: {
                    if (client_owns_window(sess, msg.opcode)) {
                        compositor_maximize_window(svc->comp, msg.opcode);
                    }
                    break;
                }

                case WINPROTO_REQ_RESTORE: {
                    if (client_owns_window(sess, msg.opcode)) {
                        compositor_restore_window(svc->comp, msg.opcode);
                    }
                    break;
                }

                default:
                    break;
            }
        }
    }

    spinlock_release(&svc->lock);
    return 0;
}

int compositor_service_dispatch_ui_event(compositor_service_t *svc, const ui_event_t *ev) {
    if (!svc || !ev) {
        return -EINVAL;
    }

    uint32_t wid = ev->target_surface_id;
    if (wid == 0) {
        return 0;
    }

    spinlock_acquire(&svc->lock);

    for (size_t i = 0; i < COMPOSITOR_SERVICE_MAX_CLIENTS; i++) {
        if (svc->clients[i].active && client_owns_window(&svc->clients[i], wid)) {
            zefite_msg_t msg;
            kmemset(&msg, 0, sizeof(msg));
            msg.opcode = WINPROTO_EVENT_UI;
            msg.payload_size = sizeof(winproto_event_ui_t);

            winproto_event_ui_t p_ev;
            kmemset(&p_ev, 0, sizeof(p_ev));
            p_ev.hdr.opcode = WINPROTO_EVENT_UI;
            p_ev.hdr.window_id = wid;
            p_ev.hdr.status = 0;
            p_ev.event = *ev;
            kmemcpy(msg.payload, &p_ev, sizeof(p_ev));

            channel_send(svc->clients[i].ep, &msg, 0, NULL);
            break;
        }
    }

    spinlock_release(&svc->lock);
    return 0;
}

int compositor_service_notify_configure(compositor_service_t *svc, uint32_t win_id) {
    if (!svc || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&svc->lock);

    window_t *w = NULL;
    compositor_get_window(svc->comp, win_id, &w);
    if (!w) {
        spinlock_release(&svc->lock);
        return -ENOENT;
    }

    for (size_t i = 0; i < COMPOSITOR_SERVICE_MAX_CLIENTS; i++) {
        if (svc->clients[i].active && client_owns_window(&svc->clients[i], win_id)) {
            zefite_msg_t msg;
            kmemset(&msg, 0, sizeof(msg));
            msg.opcode = WINPROTO_EVENT_CONFIGURE;
            msg.payload_size = sizeof(winproto_event_configure_t);

            winproto_event_configure_t *cfg = (winproto_event_configure_t *)msg.payload;
            cfg->hdr.opcode = WINPROTO_EVENT_CONFIGURE;
            cfg->hdr.window_id = win_id;
            cfg->hdr.status = 0;
            cfg->bounds = w->bounds;
            cfg->client_bounds = w->client_bounds;
            cfg->flags = w->flags;

            channel_send(svc->clients[i].ep, &msg, 0, NULL);
            break;
        }
    }

    spinlock_release(&svc->lock);
    return 0;
}

int compositor_service_notify_close_request(compositor_service_t *svc, uint32_t win_id) {
    if (!svc || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&svc->lock);

    for (size_t i = 0; i < COMPOSITOR_SERVICE_MAX_CLIENTS; i++) {
        if (svc->clients[i].active && client_owns_window(&svc->clients[i], win_id)) {
            zefite_msg_t msg;
            kmemset(&msg, 0, sizeof(msg));
            msg.opcode = WINPROTO_EVENT_CLOSE_REQ;
            msg.payload_size = sizeof(winproto_event_close_t);

            winproto_event_close_t *cls = (winproto_event_close_t *)msg.payload;
            cls->hdr.opcode = WINPROTO_EVENT_CLOSE_REQ;
            cls->hdr.window_id = win_id;
            cls->hdr.status = 0;

            channel_send(svc->clients[i].ep, &msg, 0, NULL);
            break;
        }
    }

    spinlock_release(&svc->lock);
    return 0;
}
