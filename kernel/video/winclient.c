#include "zefite/video/winclient.h"
#include "zefite/kstring.h"
#include "zefite/timer.h"
#include "zefite/sched.h"

int winclient_init(winclient_t *wc, channel_endpoint_t *ep) {
    if (!wc || !ep) {
        return -EINVAL;
    }

    spinlock_init(&wc->lock);
    wc->ep = ep;
    wc->next_seq = 1;
    wc->event_head = 0;
    wc->event_tail = 0;
    wc->event_count = 0;

    return 0;
}

void winclient_destroy(winclient_t *wc) {
    if (!wc) {
        return;
    }
    spinlock_acquire(&wc->lock);
    wc->ep = NULL;
    wc->event_count = 0;
    spinlock_release(&wc->lock);
}

static void queue_incoming_event(winclient_t *wc, const zefite_msg_t *msg) {
    if (!wc || !msg) return;

    if (wc->event_count >= WINCLIENT_EVENT_QUEUE_CAPACITY) {
        /* Drop oldest event on saturation */
        wc->event_head = (wc->event_head + 1) % WINCLIENT_EVENT_QUEUE_CAPACITY;
        wc->event_count--;
    }

    winclient_event_t *ev = &wc->event_queue[wc->event_tail];
    kmemset(ev, 0, sizeof(winclient_event_t));

    if (msg->opcode == WINPROTO_EVENT_UI) {
        const winproto_event_ui_t *p_ui = (const winproto_event_ui_t *)msg->payload;
        ev->type = WINCLIENT_EVENT_UI;
        ev->window_id = p_ui->hdr.window_id;
        ev->ui = p_ui->event;
    } else if (msg->opcode == WINPROTO_EVENT_CONFIGURE) {
        const winproto_event_configure_t *p_cfg = (const winproto_event_configure_t *)msg->payload;
        ev->type = WINCLIENT_EVENT_CONFIGURE;
        ev->window_id = p_cfg->hdr.window_id;
        ev->configure.bounds = p_cfg->bounds;
        ev->configure.client_bounds = p_cfg->client_bounds;
        ev->configure.flags = p_cfg->flags;
    } else if (msg->opcode == WINPROTO_EVENT_CLOSE_REQ) {
        const winproto_event_close_t *p_cls = (const winproto_event_close_t *)msg->payload;
        ev->type = WINCLIENT_EVENT_CLOSE_REQ;
        ev->window_id = p_cls->hdr.window_id;
    }

    wc->event_tail = (wc->event_tail + 1) % WINCLIENT_EVENT_QUEUE_CAPACITY;
    wc->event_count++;
}

static int wait_expected_response(winclient_t *wc, uint16_t expected_opcode, uint16_t seq, zefite_msg_t *out_resp, uint64_t timeout_ms) {
    uint64_t deadline = timer_get_uptime_ms() + timeout_ms;
    if (deadline < timeout_ms) deadline = UINT64_MAX;

    while (1) {
        zefite_msg_t incoming;
        int rc = channel_recv(wc->ep, &incoming, 0, NULL);
        if (rc == 0) {
            if (incoming.opcode == expected_opcode) {
                const winproto_hdr_t *hdr = (const winproto_hdr_t *)incoming.payload;
                if (hdr->seq == seq) {
                    *out_resp = incoming;
                    return 0;
                }
            } else if (incoming.opcode >= 0x9000 && incoming.opcode <= 0x9FFF) {
                /* An event arrived while waiting for response: queue it */
                queue_incoming_event(wc, &incoming);
            }
        } else if (rc == -EPIPE) {
            return -EPIPE;
        }

        if (timeout_ms == 0) {
            return -EAGAIN;
        }

        if (timer_get_uptime_ms() >= deadline) {
            return -ETIMEDOUT;
        }

        sched_yield();
    }
}

int winclient_send_create_window(winclient_t *wc, const char *title, int32_t x, int32_t y, int32_t width, int32_t height, uint32_t flags, uint16_t *out_seq) {
    if (!wc || !wc->ep || !out_seq) {
        return -EINVAL;
    }

    spinlock_acquire(&wc->lock);
    uint16_t seq = wc->next_seq++;

    zefite_msg_t req_msg;
    kmemset(&req_msg, 0, sizeof(req_msg));
    req_msg.opcode = WINPROTO_REQ_CREATE_WINDOW;
    req_msg.payload_size = sizeof(winproto_req_create_t);

    winproto_req_create_t *req = (winproto_req_create_t *)req_msg.payload;
    req->hdr.opcode = WINPROTO_REQ_CREATE_WINDOW;
    req->hdr.seq = seq;
    req->hdr.window_id = 0;
    req->x = x;
    req->y = y;
    req->width = width;
    req->height = height;
    req->flags = flags;
    if (title) {
        kstrncpy(req->title, title, WINDOW_TITLE_MAX_LEN - 1);
    }

    int rc = channel_send(wc->ep, &req_msg, 0, NULL);
    spinlock_release(&wc->lock);

    if (rc == 0) {
        *out_seq = seq;
    }
    return rc;
}

int winclient_recv_create_window_resp(winclient_t *wc, uint16_t seq, uint32_t *out_win_id, rect_t *out_client_bounds, uint64_t timeout_ms) {
    if (!wc || !wc->ep || !out_win_id) {
        return -EINVAL;
    }

    spinlock_acquire(&wc->lock);
    zefite_msg_t resp_msg;
    int rc = wait_expected_response(wc, WINPROTO_RESP_CREATE_WINDOW, seq, &resp_msg, timeout_ms);
    if (rc != 0) {
        spinlock_release(&wc->lock);
        return rc;
    }

    const winproto_resp_create_t *resp = (const winproto_resp_create_t *)resp_msg.payload;
    if (resp->hdr.status != 0) {
        spinlock_release(&wc->lock);
        return resp->hdr.status;
    }

    *out_win_id = resp->hdr.window_id;
    if (out_client_bounds) {
        *out_client_bounds = resp->client_bounds;
    }

    spinlock_release(&wc->lock);
    return 0;
}

int winclient_send_destroy_window(winclient_t *wc, uint32_t win_id, uint16_t *out_seq) {
    if (!wc || !wc->ep || win_id == 0 || !out_seq) {
        return -EINVAL;
    }

    spinlock_acquire(&wc->lock);
    uint16_t seq = wc->next_seq++;

    zefite_msg_t req_msg;
    kmemset(&req_msg, 0, sizeof(req_msg));
    req_msg.opcode = WINPROTO_REQ_DESTROY_WINDOW;
    req_msg.payload_size = sizeof(winproto_req_destroy_t);

    winproto_req_destroy_t *req = (winproto_req_destroy_t *)req_msg.payload;
    req->hdr.opcode = WINPROTO_REQ_DESTROY_WINDOW;
    req->hdr.seq = seq;
    req->hdr.window_id = win_id;

    int rc = channel_send(wc->ep, &req_msg, 0, NULL);
    spinlock_release(&wc->lock);

    if (rc == 0) {
        *out_seq = seq;
    }
    return rc;
}

int winclient_recv_status_resp(winclient_t *wc, uint16_t seq, uint64_t timeout_ms) {
    if (!wc || !wc->ep) {
        return -EINVAL;
    }

    spinlock_acquire(&wc->lock);
    zefite_msg_t resp_msg;
    int rc = wait_expected_response(wc, WINPROTO_RESP_STATUS, seq, &resp_msg, timeout_ms);
    if (rc != 0) {
        spinlock_release(&wc->lock);
        return rc;
    }

    const winproto_resp_status_t *resp = (const winproto_resp_status_t *)resp_msg.payload;
    int status = resp->hdr.status;

    spinlock_release(&wc->lock);
    return status;
}

int winclient_send_resize_window(winclient_t *wc, uint32_t win_id, int32_t new_width, int32_t new_height, uint16_t *out_seq) {
    if (!wc || !wc->ep || win_id == 0 || new_width <= 0 || new_height <= 0 || !out_seq) {
        return -EINVAL;
    }

    spinlock_acquire(&wc->lock);
    uint16_t seq = wc->next_seq++;

    zefite_msg_t msg;
    kmemset(&msg, 0, sizeof(msg));
    msg.opcode = WINPROTO_REQ_RESIZE_WINDOW;
    msg.payload_size = sizeof(winproto_req_resize_t);

    winproto_req_resize_t *req = (winproto_req_resize_t *)msg.payload;
    req->hdr.opcode = WINPROTO_REQ_RESIZE_WINDOW;
    req->hdr.seq = seq;
    req->hdr.window_id = win_id;
    req->new_width = new_width;
    req->new_height = new_height;

    int rc = channel_send(wc->ep, &msg, 0, NULL);
    spinlock_release(&wc->lock);

    if (rc == 0) {
        *out_seq = seq;
    }
    return rc;
}

int winclient_recv_resize_resp(winclient_t *wc, uint16_t seq, rect_t *out_client_bounds, uint64_t timeout_ms) {
    if (!wc || !wc->ep) {
        return -EINVAL;
    }

    spinlock_acquire(&wc->lock);
    zefite_msg_t resp_msg;
    int rc = wait_expected_response(wc, WINPROTO_RESP_RESIZE, seq, &resp_msg, timeout_ms);
    if (rc != 0) {
        spinlock_release(&wc->lock);
        return rc;
    }

    const winproto_resp_resize_t *resp = (const winproto_resp_resize_t *)resp_msg.payload;
    if (resp->hdr.status != 0) {
        spinlock_release(&wc->lock);
        return resp->hdr.status;
    }

    if (out_client_bounds) {
        *out_client_bounds = resp->client_bounds;
    }

    spinlock_release(&wc->lock);
    return 0;
}

int winclient_create_window(winclient_t *wc, const char *title, int32_t x, int32_t y, int32_t width, int32_t height, uint32_t flags, uint32_t *out_win_id, rect_t *out_client_bounds) {
    uint16_t seq = 0;
    int rc = winclient_send_create_window(wc, title, x, y, width, height, flags, &seq);
    if (rc != 0) {
        return rc;
    }
    return winclient_recv_create_window_resp(wc, seq, out_win_id, out_client_bounds, 1000);
}

int winclient_destroy_window(winclient_t *wc, uint32_t win_id) {
    uint16_t seq = 0;
    int rc = winclient_send_destroy_window(wc, win_id, &seq);
    if (rc != 0) {
        return rc;
    }
    return winclient_recv_status_resp(wc, seq, 1000);
}

int winclient_resize_window(winclient_t *wc, uint32_t win_id, int32_t new_width, int32_t new_height, rect_t *out_client_bounds) {
    uint16_t seq = 0;
    int rc = winclient_send_resize_window(wc, win_id, new_width, new_height, &seq);
    if (rc != 0) {
        return rc;
    }
    return winclient_recv_resize_resp(wc, seq, out_client_bounds, 1000);
}

int winclient_set_title(winclient_t *wc, uint32_t win_id, const char *title) {
    if (!wc || !wc->ep || win_id == 0 || !title) {
        return -EINVAL;
    }

    spinlock_acquire(&wc->lock);
    zefite_msg_t msg;
    kmemset(&msg, 0, sizeof(msg));
    msg.opcode = WINPROTO_REQ_SET_TITLE;
    msg.payload_size = sizeof(winproto_req_title_t);

    winproto_req_title_t *req = (winproto_req_title_t *)msg.payload;
    req->hdr.opcode = WINPROTO_REQ_SET_TITLE;
    req->hdr.window_id = win_id;
    kstrncpy(req->title, title, WINDOW_TITLE_MAX_LEN - 1);

    int rc = channel_send(wc->ep, &msg, 0, NULL);
    spinlock_release(&wc->lock);
    return rc;
}

int winclient_move_window(winclient_t *wc, uint32_t win_id, int32_t new_x, int32_t new_y) {
    if (!wc || !wc->ep || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&wc->lock);
    zefite_msg_t msg;
    kmemset(&msg, 0, sizeof(msg));
    msg.opcode = WINPROTO_REQ_MOVE_WINDOW;
    msg.payload_size = sizeof(winproto_req_move_t);

    winproto_req_move_t *req = (winproto_req_move_t *)msg.payload;
    req->hdr.opcode = WINPROTO_REQ_MOVE_WINDOW;
    req->hdr.window_id = win_id;
    req->new_x = new_x;
    req->new_y = new_y;

    int rc = channel_send(wc->ep, &msg, 0, NULL);
    spinlock_release(&wc->lock);
    return rc;
}

int winclient_commit_damage(winclient_t *wc, uint32_t win_id, const rect_t *damage) {
    if (!wc || !wc->ep || win_id == 0 || !damage) {
        return -EINVAL;
    }

    spinlock_acquire(&wc->lock);
    zefite_msg_t msg;
    kmemset(&msg, 0, sizeof(msg));
    msg.opcode = WINPROTO_REQ_COMMIT_DAMAGE;
    msg.payload_size = sizeof(winproto_req_damage_t);

    winproto_req_damage_t *req = (winproto_req_damage_t *)msg.payload;
    req->hdr.opcode = WINPROTO_REQ_COMMIT_DAMAGE;
    req->hdr.window_id = win_id;
    req->damage = *damage;

    int rc = channel_send(wc->ep, &msg, 0, NULL);
    spinlock_release(&wc->lock);
    return rc;
}

int winclient_set_visibility(winclient_t *wc, uint32_t win_id, bool visible) {
    if (!wc || !wc->ep || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&wc->lock);
    zefite_msg_t msg;
    kmemset(&msg, 0, sizeof(msg));
    msg.opcode = WINPROTO_REQ_SET_VISIBILITY;
    msg.payload_size = sizeof(winproto_req_visibility_t);

    winproto_req_visibility_t *req = (winproto_req_visibility_t *)msg.payload;
    req->hdr.opcode = WINPROTO_REQ_SET_VISIBILITY;
    req->hdr.window_id = win_id;
    req->visible = visible;

    int rc = channel_send(wc->ep, &msg, 0, NULL);
    spinlock_release(&wc->lock);
    return rc;
}

int winclient_minimize(winclient_t *wc, uint32_t win_id) {
    if (!wc || !wc->ep || win_id == 0) return -EINVAL;
    spinlock_acquire(&wc->lock);
    zefite_msg_t msg;
    kmemset(&msg, 0, sizeof(msg));
    msg.opcode = WINPROTO_REQ_MINIMIZE;
    msg.payload_size = sizeof(winproto_hdr_t);
    winproto_hdr_t *hdr = (winproto_hdr_t *)msg.payload;
    hdr->opcode = WINPROTO_REQ_MINIMIZE;
    hdr->window_id = win_id;
    int rc = channel_send(wc->ep, &msg, 0, NULL);
    spinlock_release(&wc->lock);
    return rc;
}

int winclient_maximize(winclient_t *wc, uint32_t win_id) {
    if (!wc || !wc->ep || win_id == 0) return -EINVAL;
    spinlock_acquire(&wc->lock);
    zefite_msg_t msg;
    kmemset(&msg, 0, sizeof(msg));
    msg.opcode = WINPROTO_REQ_MAXIMIZE;
    msg.payload_size = sizeof(winproto_hdr_t);
    winproto_hdr_t *hdr = (winproto_hdr_t *)msg.payload;
    hdr->opcode = WINPROTO_REQ_MAXIMIZE;
    hdr->window_id = win_id;
    int rc = channel_send(wc->ep, &msg, 0, NULL);
    spinlock_release(&wc->lock);
    return rc;
}

int winclient_restore(winclient_t *wc, uint32_t win_id) {
    if (!wc || !wc->ep || win_id == 0) return -EINVAL;
    spinlock_acquire(&wc->lock);
    zefite_msg_t msg;
    kmemset(&msg, 0, sizeof(msg));
    msg.opcode = WINPROTO_REQ_RESTORE;
    msg.payload_size = sizeof(winproto_hdr_t);
    winproto_hdr_t *hdr = (winproto_hdr_t *)msg.payload;
    hdr->opcode = WINPROTO_REQ_RESTORE;
    hdr->window_id = win_id;
    int rc = channel_send(wc->ep, &msg, 0, NULL);
    spinlock_release(&wc->lock);
    return rc;
}

int winclient_poll_event(winclient_t *wc, winclient_event_t *out_ev) {
    return winclient_wait_event(wc, out_ev, 0);
}

int winclient_wait_event(winclient_t *wc, winclient_event_t *out_ev, uint64_t timeout_ms) {
    if (!wc || !wc->ep || !out_ev) {
        return -EINVAL;
    }

    spinlock_acquire(&wc->lock);

    /* Check local queue first */
    if (wc->event_count > 0) {
        *out_ev = wc->event_queue[wc->event_head];
        wc->event_head = (wc->event_head + 1) % WINCLIENT_EVENT_QUEUE_CAPACITY;
        wc->event_count--;
        spinlock_release(&wc->lock);
        return 0;
    }

    /* Receive from channel */
    zefite_msg_t msg;
    int rc = channel_recv(wc->ep, &msg, timeout_ms, NULL);
    if (rc != 0) {
        spinlock_release(&wc->lock);
        return rc;
    }

    if (msg.opcode == WINPROTO_EVENT_UI) {
        if (msg.payload_size < sizeof(winproto_event_ui_t)) {
            spinlock_release(&wc->lock);
            return -EPROTO;
        }
        winproto_event_ui_t ui_msg;
        kmemcpy(&ui_msg, msg.payload, sizeof(ui_msg));
        out_ev->type = WINCLIENT_EVENT_UI;
        out_ev->window_id = ui_msg.hdr.window_id;
        out_ev->ui = ui_msg.event;
        spinlock_release(&wc->lock);
        return 0;
    } else if (msg.opcode == WINPROTO_EVENT_CONFIGURE) {
        const winproto_event_configure_t *p_cfg = (const winproto_event_configure_t *)msg.payload;
        out_ev->type = WINCLIENT_EVENT_CONFIGURE;
        out_ev->window_id = p_cfg->hdr.window_id;
        out_ev->configure.bounds = p_cfg->bounds;
        out_ev->configure.client_bounds = p_cfg->client_bounds;
        out_ev->configure.flags = p_cfg->flags;
        spinlock_release(&wc->lock);
        return 0;
    } else if (msg.opcode == WINPROTO_EVENT_CLOSE_REQ) {
        const winproto_event_close_t *p_cls = (const winproto_event_close_t *)msg.payload;
        out_ev->type = WINCLIENT_EVENT_CLOSE_REQ;
        out_ev->window_id = p_cls->hdr.window_id;
        spinlock_release(&wc->lock);
        return 0;
    }

    spinlock_release(&wc->lock);
    return -EPROTO;
}
