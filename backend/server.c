#include "server.h"
#include "database.h"
#include "crypto_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <signal.h>

struct mg_mgr g_mgr;
static volatile int s_signo = 0;

static void signal_handler(int signo) {
    s_signo = signo;
}

#define COMMON_HEADERS \
    "Access-Control-Allow-Origin: *\r\n" \
    "Access-Control-Allow-Headers: Content-Type, Authorization, X-Cart-Key\r\n" \
    "Access-Control-Allow-Methods: GET, POST, PUT, DELETE, OPTIONS\r\n" \
    "X-Content-Type-Options: nosniff\r\n" \
    "X-Frame-Options: SAMEORIGIN\r\n"

void send_json(struct mg_connection *c, int status, cJSON *json_obj) {
    char *str = cJSON_PrintUnformatted(json_obj);
    if (!str) {
        mg_http_reply(c, 500, "Content-Type: application/json\r\n" COMMON_HEADERS,
                      "{\"error\":\"JSON serialization failed\"}");
        return;
    }
    mg_http_reply(c, status,
                  "Content-Type: application/json; charset=utf-8\r\n"
                  "Cache-Control: no-store\r\n"
                  COMMON_HEADERS,
                  "%s", str);
    free(str);
}

void send_json_ok(struct mg_connection *c, cJSON *data) {
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", 1);
    if (data) {
        cJSON_AddItemToObject(root, "data", data);
    }
    send_json(c, 200, root);
    cJSON_Delete(root);
}

void send_error(struct mg_connection *c, int status, const char *message) {
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", 0);
    cJSON_AddStringToObject(root, "error", message ? message : "Request failed");
    send_json(c, status, root);
    cJSON_Delete(root);
}

cJSON *parse_json_body(struct mg_http_message *hm) {
    if (!hm || hm->body.len == 0 || hm->body.len > 1048576) return NULL;
    char *buf = (char *)malloc(hm->body.len + 1);
    if (!buf) return NULL;
    memcpy(buf, hm->body.buf, hm->body.len);
    buf[hm->body.len] = '\0';
    cJSON *json = cJSON_Parse(buf);
    free(buf);
    return json;
}

int get_query_param(struct mg_http_message *hm, const char *name, char *out, size_t out_size) {
    if (!out || out_size == 0) return -1;
    out[0] = '\0';
    if (!hm || hm->query.len == 0) return -1;
    int rc = mg_http_get_var(&hm->query, name, out, out_size);
    return rc > 0 ? 0 : -1;
}

int parse_positive_ll(const char *s, size_t len, long long *out) {
    if (!s || len == 0 || len > 18) return -1;
    char buf[32];
    memcpy(buf, s, len);
    buf[len] = '\0';
    for (size_t i = 0; i < len; i++) {
        if (!isdigit((unsigned char)buf[i])) return -1;
    }
    long long v = strtoll(buf, NULL, 10);
    if (v <= 0) return -1;
    *out = v;
    return 0;
}

void get_cart_key(struct mg_http_message *hm, const auth_user_t *user, char *out, size_t out_size) {
    if (user && user->authenticated && strcmp(user->role, "customer") == 0) {
        snprintf(out, out_size, "cust_%lld", user->user_id);
        return;
    }
    struct mg_str *hdr = mg_http_get_header(hm, "X-Cart-Key");
    if (hdr && hdr->len > 0 && hdr->len < 64) {
        char raw[65];
        memcpy(raw, hdr->buf, hdr->len);
        raw[hdr->len] = '\0';
        /* sanitize */
        char clean[65];
        size_t j = 0;
        for (size_t i = 0; raw[i] && j < 60; i++) {
            unsigned char ch = (unsigned char)raw[i];
            if (isalnum(ch) || ch == '_' || ch == '-') {
                clean[j++] = (char)ch;
            }
        }
        clean[j] = '\0';
        if (j > 0) {
            snprintf(out, out_size, "sess_%s", clean);
            return;
        }
    }
    safe_strcpy(out, "sess_guest_default", out_size);
}

int require_auth(struct mg_connection *c, struct mg_http_message *hm, auth_user_t *user_out) {
    if (!auth_authenticate_request(hm, user_out)) {
        send_error(c, 401, "Authentication required. Please log in.");
        return 0;
    }
    return 1;
}

int require_admin(struct mg_connection *c, struct mg_http_message *hm, auth_user_t *user_out) {
    if (!auth_authenticate_request(hm, user_out)) {
        send_error(c, 401, "Admin authentication required.");
        return 0;
    }
    if (strcmp(user_out->role, "admin") != 0) {
        send_error(c, 403, "Forbidden: Restaurant admin access required.");
        return 0;
    }
    return 1;
}

void ws_broadcast_event(const char *event_type, cJSON *data) {
    cJSON *msg = cJSON_CreateObject();
    cJSON_AddStringToObject(msg, "event", event_type);
    if (data) {
        cJSON_AddItemReferenceToObject(msg, "data", data);
    }
    char *text = cJSON_PrintUnformatted(msg);
    cJSON_Delete(msg);
    if (!text) return;

    size_t len = strlen(text);
    for (struct mg_connection *wc = g_mgr.conns; wc != NULL; wc = wc->next) {
        if (wc->is_websocket) {
            mg_ws_send(wc, text, len, WEBSOCKET_OP_TEXT);
        }
    }
    free(text);
}

static void extract_cap_str(struct mg_str cap, char *out, size_t out_size) {
    size_t n = cap.len;
    if (n >= out_size) n = out_size - 1;
    memcpy(out, cap.buf, n);
    out[n] = '\0';
}

static int is_method(struct mg_http_message *hm, const char *m) {
    return mg_strcmp(hm->method, mg_str(m)) == 0;
}

static int has_unsafe_path(struct mg_str uri) {
    for (size_t i = 0; i + 1 < uri.len; i++) {
        if (uri.buf[i] == '.' && uri.buf[i + 1] == '.') return 1;
    }
    return 0;
}

static void ev_handler(struct mg_connection *c, int ev, void *ev_data) {
    if (ev == MG_EV_WS_MSG) {
        struct mg_ws_message *wm = (struct mg_ws_message *)ev_data;
        if (wm->data.len == 4 && memcmp(wm->data.buf, "ping", 4) == 0) {
            mg_ws_send(c, "pong", 4, WEBSOCKET_OP_TEXT);
        }
    } else if (ev == MG_EV_HTTP_MSG) {
        struct mg_http_message *hm = (struct mg_http_message *)ev_data;

        if (is_method(hm, "OPTIONS")) {
            mg_http_reply(c, 204, COMMON_HEADERS, "");
            return;
        }

        if (has_unsafe_path(hm->uri)) {
            send_error(c, 400, "Invalid path");
            return;
        }

        /* WebSocket upgrade */
        if (mg_match(hm->uri, mg_str("/ws"), NULL)) {
            mg_ws_upgrade(c, hm, NULL);
            return;
        }

        /* Health check */
        if (mg_match(hm->uri, mg_str("/api/health"), NULL) && is_method(hm, "GET")) {
            cJSON *d = cJSON_CreateObject();
            cJSON_AddStringToObject(d, "status", "healthy");
            cJSON_AddStringToObject(d, "backend", "C / Mongoose / SQLite");
            send_json_ok(c, d);
            return;
        }

        /* Authentication */
        if (mg_match(hm->uri, mg_str("/api/register"), NULL) && is_method(hm, "POST")) {
            handle_register(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/login"), NULL) && is_method(hm, "POST")) {
            handle_login(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/logout"), NULL) && is_method(hm, "POST")) {
            handle_logout(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/me"), NULL) && is_method(hm, "GET")) {
            handle_me(c, hm); return;
        }

        /* Restaurant & Admin Dashboard */
        if (mg_match(hm->uri, mg_str("/api/restaurant"), NULL) && is_method(hm, "GET")) {
            handle_get_restaurant(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/admin/restaurant"), NULL) && is_method(hm, "PUT")) {
            handle_update_restaurant(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/admin/stats"), NULL) && is_method(hm, "GET")) {
            handle_admin_stats(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/admin/reports"), NULL) && is_method(hm, "GET")) {
            handle_admin_sales_report(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/admin/network"), NULL) && is_method(hm, "GET")) {
            handle_admin_network(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/qr"), NULL) && is_method(hm, "GET")) {
            handle_qr_svg_text(c, hm); return;
        }

        /* NGOs & Leftover Food Donations */
        if (mg_match(hm->uri, mg_str("/api/admin/ngos"), NULL)) {
            if (is_method(hm, "GET")) { handle_admin_get_ngos(c, hm); return; }
            if (is_method(hm, "POST")) { handle_admin_create_ngo(c, hm); return; }
        }
        {
            struct mg_str ngo_caps[2];
            if (mg_match(hm->uri, mg_str("/api/admin/ngos/*"), ngo_caps)) {
                long long nid = 0;
                if (parse_positive_ll(ngo_caps[0].buf, ngo_caps[0].len, &nid) != 0) {
                    send_error(c, 400, "Invalid NGO ID"); return;
                }
                if (is_method(hm, "PUT")) { handle_admin_update_ngo(c, hm, nid); return; }
                if (is_method(hm, "DELETE")) { handle_admin_delete_ngo(c, hm, nid); return; }
            }
        }
        if (mg_match(hm->uri, mg_str("/api/admin/donations"), NULL)) {
            if (is_method(hm, "GET")) { handle_admin_get_donations(c, hm); return; }
            if (is_method(hm, "POST")) { handle_admin_create_donation(c, hm); return; }
        }
        {
            struct mg_str don_caps[2];
            if (mg_match(hm->uri, mg_str("/api/admin/donations/*/status"), don_caps) && is_method(hm, "PUT")) {
                long long did = 0;
                if (parse_positive_ll(don_caps[0].buf, don_caps[0].len, &did) != 0) {
                    send_error(c, 400, "Invalid donation ID"); return;
                }
                handle_admin_update_donation_status(c, hm, did); return;
            }
        }
        if (mg_match(hm->uri, mg_str("/api/donations/claim"), NULL)) {
            if (is_method(hm, "GET")) { handle_donation_claim_get(c, hm); return; }
            if (is_method(hm, "POST")) { handle_donation_claim_post(c, hm); return; }
        }

        /* Categories */
        if (mg_match(hm->uri, mg_str("/api/categories"), NULL)) {
            if (is_method(hm, "GET")) { handle_get_categories(c, hm); return; }
            if (is_method(hm, "POST")) { handle_create_category(c, hm); return; }
        }

        /* Upload */
        if (mg_match(hm->uri, mg_str("/api/upload"), NULL) && is_method(hm, "POST")) {
            handle_upload_image(c, hm); return;
        }

        /* Products */
        struct mg_str caps[2];
        if (mg_match(hm->uri, mg_str("/api/products"), NULL)) {
            if (is_method(hm, "GET")) { handle_get_products(c, hm); return; }
            if (is_method(hm, "POST")) { handle_create_product(c, hm); return; }
        }
        if (mg_match(hm->uri, mg_str("/api/products/*"), caps)) {
            long long pid = 0;
            if (parse_positive_ll(caps[0].buf, caps[0].len, &pid) != 0) {
                send_error(c, 400, "Invalid product ID"); return;
            }
            if (is_method(hm, "GET")) { handle_get_product(c, hm, pid); return; }
            if (is_method(hm, "PUT")) { handle_update_product(c, hm, pid); return; }
            if (is_method(hm, "DELETE")) { handle_delete_product(c, hm, pid); return; }
        }

        /* Inventory */
        if (mg_match(hm->uri, mg_str("/api/inventory"), NULL) && is_method(hm, "GET")) {
            handle_get_inventory(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/inventory/*"), caps) && is_method(hm, "PUT")) {
            long long pid = 0;
            if (parse_positive_ll(caps[0].buf, caps[0].len, &pid) != 0) {
                send_error(c, 400, "Invalid product ID"); return;
            }
            handle_update_inventory(c, hm, pid); return;
        }

        /* Cart */
        if (mg_match(hm->uri, mg_str("/api/cart"), NULL)) {
            if (is_method(hm, "GET")) { handle_get_cart(c, hm); return; }
            if (is_method(hm, "DELETE")) { handle_clear_cart(c, hm); return; }
        }
        if (mg_match(hm->uri, mg_str("/api/cart/add"), NULL) && is_method(hm, "POST")) {
            handle_add_cart(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/cart/update"), NULL) && is_method(hm, "PUT")) {
            handle_update_cart(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/cart/remove"), NULL) && is_method(hm, "DELETE")) {
            handle_remove_cart(c, hm); return;
        }

        /* Orders */
        if (mg_match(hm->uri, mg_str("/api/orders"), NULL)) {
            if (is_method(hm, "POST")) { handle_create_order(c, hm); return; }
            if (is_method(hm, "GET")) { handle_get_orders(c, hm); return; }
        }
        if (mg_match(hm->uri, mg_str("/api/orders/*/status"), caps) && is_method(hm, "PUT")) {
            char oid[64];
            extract_cap_str(caps[0], oid, sizeof(oid));
            handle_update_order_status(c, hm, oid); return;
        }
        if (mg_match(hm->uri, mg_str("/api/orders/*"), caps) && is_method(hm, "GET")) {
            char oid[64];
            extract_cap_str(caps[0], oid, sizeof(oid));
            handle_get_order(c, hm, oid); return;
        }

        /* Bills */
        if (mg_match(hm->uri, mg_str("/api/bills/*/pdf"), caps) && is_method(hm, "GET")) {
            char oid[64];
            extract_cap_str(caps[0], oid, sizeof(oid));
            handle_get_bill_pdf(c, hm, oid); return;
        }
        if (mg_match(hm->uri, mg_str("/api/bills/*"), caps) && is_method(hm, "GET")) {
            char oid[64];
            extract_cap_str(caps[0], oid, sizeof(oid));
            handle_get_bill(c, hm, oid); return;
        }

        /* Payments */
        if (mg_match(hm->uri, mg_str("/api/payments/create"), NULL) && is_method(hm, "POST")) {
            handle_payment_create(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/payments/verify"), NULL) && is_method(hm, "POST")) {
            handle_payment_verify(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/payments/sandbox-gateway-approve"), NULL) && is_method(hm, "POST")) {
            handle_payment_sandbox_approve(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/payments/confirm-offline"), NULL) && is_method(hm, "POST")) {
            handle_payment_confirm_offline(c, hm); return;
        }
        if (mg_match(hm->uri, mg_str("/api/payments/qr/*"), caps) && is_method(hm, "GET")) {
            char txref[64];
            extract_cap_str(caps[0], txref, sizeof(txref));
            handle_payment_qr_svg(c, hm, txref); return;
        }
        if (mg_match(hm->uri, mg_str("/api/payments/*"), caps) && is_method(hm, "GET")) {
            char oid[64];
            extract_cap_str(caps[0], oid, sizeof(oid));
            handle_payment_get(c, hm, oid); return;
        }

        /* Unknown API route */
        if (mg_match(hm->uri, mg_str("/api/#"), NULL)) {
            send_error(c, 404, "API endpoint not found");
            return;
        }

        /* Serve uploaded food images under /uploads/... */
        if (mg_match(hm->uri, mg_str("/uploads/#"), NULL)) {
            char rel[512];
            size_t len = hm->uri.len - 8; /* strip "/uploads" */
            if (len >= sizeof(rel)) { send_error(c, 400, "Path too long"); return; }
            memcpy(rel, hm->uri.buf + 8, len);
            rel[len] = '\0';
            char fpath[1024];
            snprintf(fpath, sizeof(fpath), "%s%s", g_config.uploads_dir, rel);
            struct mg_http_serve_opts opts = {0};
            opts.extra_headers = "Cache-Control: public, max-age=3600\r\n";
            mg_http_serve_file(c, hm, fpath, &opts);
            return;
        }

        /* Serve static frontend files */
        struct mg_http_serve_opts opts = {0};
        opts.root_dir = g_config.frontend_dir;
        opts.mime_types = "svg=image/svg+xml,webp=image/webp,png=image/png,jpg=image/jpeg,jpeg=image/jpeg,css=text/css,js=application/javascript";
        mg_http_serve_dir(c, hm, &opts);
    }
}

int server_start(void) {
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    mg_mgr_init(&g_mgr);
    mg_log_set(MG_LL_ERROR);

    char listen_url[64];
    snprintf(listen_url, sizeof(listen_url), "http://0.0.0.0:%s", g_config.port);

    if (mg_http_listen(&g_mgr, listen_url, ev_handler, NULL) == NULL) {
        fprintf(stderr, "Failed to bind HTTP server on %s\n", listen_url);
        mg_mgr_free(&g_mgr);
        return -1;
    }

#if MG_ENABLE_IPV6
    char listen_url6[64];
    snprintf(listen_url6, sizeof(listen_url6), "http://[::]:%s", g_config.port);
    mg_http_listen(&g_mgr, listen_url6, ev_handler, NULL);
#endif

    printf("=============================================================\n");
    printf("  Spice & Zest Bistro - C Full-Stack Restaurant Server\n");
    printf("  Listening on: http://localhost:%s\n", g_config.port);
    printf("  Admin Panel:  http://localhost:%s/admin.html\n", g_config.port);
    printf("  Database:     %s\n", g_config.db_path);
    printf("=============================================================\n");
    fflush(stdout);

    while (s_signo == 0) {
        mg_mgr_poll(&g_mgr, 50);
    }

    mg_mgr_free(&g_mgr);
    return 0;
}
