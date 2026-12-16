#include "server.h"
#include "database.h"
#include "crypto_util.h"
#include "third_party/qrcodegen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long long resolve_pay_order_id(const char *id_or_code) {
    if (!id_or_code || !*id_or_code) return 0;
    sqlite3_stmt *stmt = NULL;
    long long oid = 0;

    int is_num = 1;
    for (const char *p = id_or_code; *p; p++) {
        if (*p < '0' || *p > '9') { is_num = 0; break; }
    }
    if (is_num) {
        oid = strtoll(id_or_code, NULL, 10);
        if (sqlite3_prepare_v2(g_db, "SELECT id FROM orders WHERE id = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, oid);
            oid = (sqlite3_step(stmt) == SQLITE_ROW) ? sqlite3_column_int64(stmt, 0) : 0;
            sqlite3_finalize(stmt);
        }
        return oid;
    }
    if (sqlite3_prepare_v2(g_db, "SELECT id FROM orders WHERE order_code = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, id_or_code, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) oid = sqlite3_column_int64(stmt, 0);
        sqlite3_finalize(stmt);
    }
    return oid;
}

static const char *get_gateway_secret_for_provider(const char *provider) {
    if (provider && strcmp(provider, "RAZORPAY") == 0 && g_config.razorpay_key_secret[0]) {
        return g_config.razorpay_key_secret;
    }
    return g_config.gateway_secret;
}

void handle_payment_create(struct mg_connection *c, struct mg_http_message *hm) {
    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    cJSON *j_oid = cJSON_GetObjectItemCaseSensitive(body, "order_id");
    const char *method = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "payment_method"));

    long long oid = 0;
    if (cJSON_IsNumber(j_oid)) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%lld", (long long)j_oid->valuedouble);
        oid = resolve_pay_order_id(buf);
    } else if (cJSON_IsString(j_oid)) {
        oid = resolve_pay_order_id(j_oid->valuestring);
    }

    if (oid <= 0) { cJSON_Delete(body); send_error(c, 404, "Order not found"); return; }
    if (!method || (strcmp(method, "UPI") != 0 && strcmp(method, "Offline") != 0)) {
        cJSON_Delete(body); send_error(c, 400, "payment_method must be UPI or Offline"); return;
    }

    double amount = 0.0;
    char order_code[64] = {0}, pay_status[32] = {0};
    {
        sqlite3_stmt *stmt = NULL;
        if (sqlite3_prepare_v2(g_db, "SELECT order_code, total_amount, payment_status FROM orders WHERE id = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, oid);
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                safe_strcpy(order_code, (const char *)sqlite3_column_text(stmt, 0), sizeof(order_code));
                amount = sqlite3_column_double(stmt, 1);
                safe_strcpy(pay_status, (const char *)sqlite3_column_text(stmt, 2), sizeof(pay_status));
            }
            sqlite3_finalize(stmt);
        }
    }

    if (!order_code[0]) { cJSON_Delete(body); send_error(c, 404, "Order not found"); return; }
    if (strcmp(pay_status, "Paid") == 0) {
        cJSON_Delete(body); send_error(c, 400, "Order is already paid"); return;
    }

    cJSON_Delete(body);

    char rand_hex[17];
    generate_random_token(rand_hex, 12);
    char tx_ref[64];
    snprintf(tx_ref, sizeof(tx_ref), "TXN-%s-%s", order_code, rand_hex);

    if (strcmp(method, "Offline") == 0) {
        sqlite3_stmt *stmt = NULL;
        const char *sql =
            "INSERT INTO payment_transactions (order_id, transaction_ref, gateway_provider, payment_method, amount, status) "
            "VALUES (?, ?, 'OFFLINE_COUNTER', 'Offline', ?, 'Pending');";
        if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
            send_error(c, 500, "Failed to create offline payment"); return;
        }
        sqlite3_bind_int64(stmt, 1, oid);
        sqlite3_bind_text(stmt, 2, tx_ref, -1, SQLITE_STATIC);
        sqlite3_bind_double(stmt, 3, amount);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);

        sqlite3_stmt *ustmt = NULL;
        if (sqlite3_prepare_v2(g_db, "UPDATE orders SET payment_method = 'Offline', payment_status = 'Pending', updated_at = CURRENT_TIMESTAMP WHERE id = ?;", -1, &ustmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(ustmt, 1, oid);
            sqlite3_step(ustmt);
            sqlite3_finalize(ustmt);
        }

        cJSON *res = cJSON_CreateObject();
        cJSON_AddNumberToObject(res, "order_id", (double)oid);
        cJSON_AddStringToObject(res, "order_code", order_code);
        cJSON_AddStringToObject(res, "transaction_ref", tx_ref);
        cJSON_AddStringToObject(res, "payment_method", "Offline");
        cJSON_AddStringToObject(res, "gateway_provider", "OFFLINE_COUNTER");
        cJSON_AddStringToObject(res, "status", "Pending");
        cJSON_AddNumberToObject(res, "amount", amount);
        cJSON_AddStringToObject(res, "instructions", "Please pay cash/card at the restaurant counter. Admin will confirm your payment.");
        ws_broadcast_event("payment_updated", res);
        send_json_ok(c, res);
        return;
    }

    /* UPI Payment Flow */
    char upi_id[128] = "spicezest@okaxis", rest_name[128] = "Spice & Zest Bistro";
    {
        sqlite3_stmt *rstmt = NULL;
        if (sqlite3_prepare_v2(g_db, "SELECT COALESCE(upi_id, 'spicezest@okaxis'), name FROM restaurants WHERE id = 1 LIMIT 1;", -1, &rstmt, NULL) == SQLITE_OK) {
            if (sqlite3_step(rstmt) == SQLITE_ROW) {
                safe_strcpy(upi_id, (const char *)sqlite3_column_text(rstmt, 0), sizeof(upi_id));
                safe_strcpy(rest_name, (const char *)sqlite3_column_text(rstmt, 1), sizeof(rest_name));
            }
            sqlite3_finalize(rstmt);
        }
    }

    char enc_pa[192], enc_pn[192], enc_tr[128];
    url_encode(upi_id, enc_pa, sizeof(enc_pa));
    url_encode(rest_name, enc_pn, sizeof(enc_pn));
    url_encode(tx_ref, enc_tr, sizeof(enc_tr));

    char upi_uri[700];
    snprintf(upi_uri, sizeof(upi_uri),
             "upi://pay?pa=%s&pn=%s&tr=%s&tn=Order%%20%s&am=%.2f&cu=INR",
             enc_pa, enc_pn, enc_tr, order_code, amount);

    char gw_order_id[64];
    char gw_rand[17];
    generate_random_token(gw_rand, 14);
    snprintf(gw_order_id, sizeof(gw_order_id), "order_%s", gw_rand);

    int live_rzp = (g_config.razorpay_key_id[0] != '\0' && g_config.razorpay_key_secret[0] != '\0');
    const char *provider = live_rzp ? "RAZORPAY" : "UPI_SANDBOX_GATEWAY";

    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "INSERT INTO payment_transactions (order_id, transaction_ref, gateway_provider, gateway_order_id, payment_method, amount, upi_uri, status) "
        "VALUES (?, ?, ?, ?, 'UPI', ?, ?, 'Pending');";
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Failed to initiate UPI payment"); return;
    }
    sqlite3_bind_int64(stmt, 1, oid);
    sqlite3_bind_text(stmt, 2, tx_ref, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, provider, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 4, gw_order_id, -1, SQLITE_STATIC);
    sqlite3_bind_double(stmt, 5, amount);
    sqlite3_bind_text(stmt, 6, upi_uri, -1, SQLITE_STATIC);
    sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    sqlite3_stmt *ustmt = NULL;
    if (sqlite3_prepare_v2(g_db, "UPDATE orders SET payment_method = 'UPI', payment_status = 'Pending', updated_at = CURRENT_TIMESTAMP WHERE id = ?;", -1, &ustmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(ustmt, 1, oid);
        sqlite3_step(ustmt);
        sqlite3_finalize(ustmt);
    }

    char qr_url[128];
    snprintf(qr_url, sizeof(qr_url), "/api/payments/qr/%s", tx_ref);

    cJSON *res = cJSON_CreateObject();
    cJSON_AddNumberToObject(res, "order_id", (double)oid);
    cJSON_AddStringToObject(res, "order_code", order_code);
    cJSON_AddStringToObject(res, "transaction_ref", tx_ref);
    cJSON_AddStringToObject(res, "payment_method", "UPI");
    cJSON_AddStringToObject(res, "gateway_provider", provider);
    cJSON_AddStringToObject(res, "gateway_order_id", gw_order_id);
    cJSON_AddStringToObject(res, "status", "Pending");
    cJSON_AddNumberToObject(res, "amount", amount);
    cJSON_AddStringToObject(res, "upi_id", upi_id);
    cJSON_AddStringToObject(res, "upi_uri", upi_uri);
    cJSON_AddStringToObject(res, "qr_svg_url", qr_url);
    cJSON_AddBoolToObject(res, "sandbox_mode", !live_rzp);
    if (live_rzp) {
        cJSON_AddStringToObject(res, "razorpay_key_id", g_config.razorpay_key_id);
    }
    send_json_ok(c, res);
}

/* Sandbox Gateway Provider Callback Simulator:
 * Produces an authentic HMAC-SHA256 gateway signature using the backend secret
 * (never exposed to frontend JS) so /api/payments/verify performs real cryptographic verification. */
void handle_payment_sandbox_approve(struct mg_connection *c, struct mg_http_message *hm) {
    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    const char *tx_ref = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "transaction_ref"));
    const char *action = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "action"));
    if (!tx_ref || !*tx_ref) {
        cJSON_Delete(body); send_error(c, 400, "transaction_ref is required"); return;
    }
    if (!action) action = "approve";

    long long order_id = 0;
    char gw_order_id[64] = {0}, provider[64] = {0};
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "SELECT order_id, gateway_order_id, gateway_provider FROM payment_transactions WHERE transaction_ref = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, tx_ref, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            order_id = sqlite3_column_int64(stmt, 0);
            const char *go = (const char *)sqlite3_column_text(stmt, 1);
            const char *pr = (const char *)sqlite3_column_text(stmt, 2);
            if (go) safe_strcpy(gw_order_id, go, sizeof(gw_order_id));
            if (pr) safe_strcpy(provider, pr, sizeof(provider));
        }
        sqlite3_finalize(stmt);
    }

    if (order_id <= 0) {
        cJSON_Delete(body); send_error(c, 404, "Payment transaction not found"); return;
    }

    if (strcmp(action, "fail") == 0) {
        sqlite3_stmt *ustmt = NULL;
        if (sqlite3_prepare_v2(g_db, "UPDATE payment_transactions SET status = 'Failed', updated_at = CURRENT_TIMESTAMP WHERE transaction_ref = ?;", -1, &ustmt, NULL) == SQLITE_OK) {
            sqlite3_bind_text(ustmt, 1, tx_ref, -1, SQLITE_STATIC);
            sqlite3_step(ustmt);
            sqlite3_finalize(ustmt);
        }
        if (sqlite3_prepare_v2(g_db, "UPDATE orders SET payment_status = 'Failed', updated_at = CURRENT_TIMESTAMP WHERE id = ?;", -1, &ustmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(ustmt, 1, order_id);
            sqlite3_step(ustmt);
            sqlite3_finalize(ustmt);
        }
        cJSON_Delete(body);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddStringToObject(res, "transaction_ref", tx_ref);
        cJSON_AddStringToObject(res, "status", "Failed");
        ws_broadcast_event("payment_updated", res);
        send_json_ok(c, res);
        return;
    }

    cJSON_Delete(body);

    char pay_rand[17];
    generate_random_token(pay_rand, 14);
    char gw_payment_id[64];
    snprintf(gw_payment_id, sizeof(gw_payment_id), "pay_%s", pay_rand);

    char payload[256];
    snprintf(payload, sizeof(payload), "%s|%s", gw_order_id, gw_payment_id);
    const char *secret = get_gateway_secret_for_provider(provider);

    uint8_t mac[32];
    hmac_sha256((const uint8_t *)secret, strlen(secret),
                (const uint8_t *)payload, strlen(payload), mac);
    char sig_hex[65];
    bytes_to_hex(mac, 32, sig_hex);

    cJSON *res = cJSON_CreateObject();
    cJSON_AddStringToObject(res, "transaction_ref", tx_ref);
    cJSON_AddStringToObject(res, "gateway_order_id", gw_order_id);
    cJSON_AddStringToObject(res, "gateway_payment_id", gw_payment_id);
    cJSON_AddStringToObject(res, "gateway_signature", sig_hex);
    send_json_ok(c, res);
}

void handle_payment_verify(struct mg_connection *c, struct mg_http_message *hm) {
    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    const char *tx_ref = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "transaction_ref"));
    const char *gw_order_id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "gateway_order_id"));
    const char *gw_payment_id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "gateway_payment_id"));
    const char *gw_sig = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "gateway_signature"));

    if (!tx_ref || !gw_order_id || !gw_payment_id || !gw_sig || strlen(gw_sig) != 64) {
        cJSON_Delete(body);
        send_error(c, 400, "Missing gateway verification parameters or malformed signature");
        return;
    }

    long long oid = 0;
    char db_gw_oid[64] = {0}, provider[64] = {0};
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "SELECT order_id, gateway_order_id, gateway_provider FROM payment_transactions WHERE transaction_ref = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, tx_ref, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            oid = sqlite3_column_int64(stmt, 0);
            const char *go = (const char *)sqlite3_column_text(stmt, 1);
            const char *pr = (const char *)sqlite3_column_text(stmt, 2);
            if (go) safe_strcpy(db_gw_oid, go, sizeof(db_gw_oid));
            if (pr) safe_strcpy(provider, pr, sizeof(provider));
        }
        sqlite3_finalize(stmt);
    }

    if (oid <= 0 || strcmp(db_gw_oid, gw_order_id) != 0) {
        cJSON_Delete(body);
        send_error(c, 404, "Payment transaction or gateway order ID mismatch");
        return;
    }

    char payload[256];
    snprintf(payload, sizeof(payload), "%s|%s", gw_order_id, gw_payment_id);
    const char *secret = get_gateway_secret_for_provider(provider);

    uint8_t mac[32];
    hmac_sha256((const uint8_t *)secret, strlen(secret),
                (const uint8_t *)payload, strlen(payload), mac);
    char expected_sig[65];
    bytes_to_hex(mac, 32, expected_sig);

    if (!constant_time_eq(expected_sig, gw_sig, 64)) {
        cJSON_Delete(body);
        send_error(c, 400, "Payment signature verification failed! Payment NOT accepted.");
        return;
    }

    if (db_begin_tx() == 0) {
        sqlite3_stmt *ustmt = NULL;
        if (sqlite3_prepare_v2(g_db,
                "UPDATE payment_transactions SET status = 'Paid', gateway_payment_id = ?, "
                "gateway_signature = ?, verified_by = 'HMAC_GATEWAY_VERIFY', updated_at = CURRENT_TIMESTAMP "
                "WHERE transaction_ref = ?;", -1, &ustmt, NULL) == SQLITE_OK) {
            sqlite3_bind_text(ustmt, 1, gw_payment_id, -1, SQLITE_STATIC);
            sqlite3_bind_text(ustmt, 2, gw_sig, -1, SQLITE_STATIC);
            sqlite3_bind_text(ustmt, 3, tx_ref, -1, SQLITE_STATIC);
            sqlite3_step(ustmt);
            sqlite3_finalize(ustmt);
        }
        if (sqlite3_prepare_v2(g_db,
                "UPDATE orders SET payment_method = 'UPI', payment_status = 'Paid', updated_at = CURRENT_TIMESTAMP "
                "WHERE id = ?;", -1, &ustmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(ustmt, 1, oid);
            sqlite3_step(ustmt);
            sqlite3_finalize(ustmt);
        }
        db_commit_tx();
    }

    cJSON *res = cJSON_CreateObject();
    cJSON_AddNumberToObject(res, "order_id", (double)oid);
    cJSON_AddStringToObject(res, "transaction_ref", tx_ref);
    cJSON_AddStringToObject(res, "gateway_payment_id", gw_payment_id);
    cJSON_AddStringToObject(res, "status", "Paid");
    cJSON_AddBoolToObject(res, "verified", 1);

    cJSON_Delete(body);
    ws_broadcast_event("payment_updated", res);
    send_json_ok(c, res);
}

void handle_payment_confirm_offline(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    cJSON *j_oid = cJSON_GetObjectItemCaseSensitive(body, "order_id");
    const char *status = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "status"));
    if (!status || !*status) status = "Paid";

    if (strcmp(status, "Paid") != 0 && strcmp(status, "Failed") != 0 &&
        strcmp(status, "Refunded") != 0 && strcmp(status, "Pending") != 0) {
        cJSON_Delete(body); send_error(c, 400, "Invalid payment status"); return;
    }

    long long oid = 0;
    if (cJSON_IsNumber(j_oid)) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%lld", (long long)j_oid->valuedouble);
        oid = resolve_pay_order_id(buf);
    } else if (cJSON_IsString(j_oid)) {
        oid = resolve_pay_order_id(j_oid->valuestring);
    }

    if (oid <= 0) { cJSON_Delete(body); send_error(c, 404, "Order not found"); return; }

    double amount = 0.0;
    char order_code[64] = {0};
    {
        sqlite3_stmt *qstmt = NULL;
        if (sqlite3_prepare_v2(g_db, "SELECT order_code, total_amount FROM orders WHERE id = ?;", -1, &qstmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(qstmt, 1, oid);
            if (sqlite3_step(qstmt) == SQLITE_ROW) {
                safe_strcpy(order_code, (const char *)sqlite3_column_text(qstmt, 0), sizeof(order_code));
                amount = sqlite3_column_double(qstmt, 1);
            }
            sqlite3_finalize(qstmt);
        }
    }

    if (db_begin_tx() == 0) {
        /* Update existing offline tx or insert one if admin marks cash paid directly */
        sqlite3_stmt *ustmt = NULL;
        if (sqlite3_prepare_v2(g_db,
                "UPDATE payment_transactions SET status = ?, verified_by = ?, updated_at = CURRENT_TIMESTAMP "
                "WHERE order_id = ? AND payment_method = 'Offline';", -1, &ustmt, NULL) == SQLITE_OK) {
            sqlite3_bind_text(ustmt, 1, status, -1, SQLITE_STATIC);
            sqlite3_bind_text(ustmt, 2, admin.email, -1, SQLITE_STATIC);
            sqlite3_bind_int64(ustmt, 3, oid);
            sqlite3_step(ustmt);
            int chg = sqlite3_changes(g_db);
            sqlite3_finalize(ustmt);

            if (chg == 0) {
                char rand_hex[13], tx_ref[64];
                generate_random_token(rand_hex, 8);
                snprintf(tx_ref, sizeof(tx_ref), "CASH-%s-%s", order_code, rand_hex);
                sqlite3_stmt *istmt = NULL;
                if (sqlite3_prepare_v2(g_db,
                        "INSERT INTO payment_transactions (order_id, transaction_ref, gateway_provider, payment_method, amount, status, verified_by) "
                        "VALUES (?, ?, 'OFFLINE_COUNTER', 'Offline', ?, ?, ?);", -1, &istmt, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(istmt, 1, oid);
                    sqlite3_bind_text(istmt, 2, tx_ref, -1, SQLITE_STATIC);
                    sqlite3_bind_double(istmt, 3, amount);
                    sqlite3_bind_text(istmt, 4, status, -1, SQLITE_STATIC);
                    sqlite3_bind_text(istmt, 5, admin.email, -1, SQLITE_STATIC);
                    sqlite3_step(istmt);
                    sqlite3_finalize(istmt);
                }
            }
        }

        sqlite3_stmt *ostmt = NULL;
        if (sqlite3_prepare_v2(g_db,
                "UPDATE orders SET payment_method = CASE WHEN payment_method='Pending' THEN 'Offline' ELSE payment_method END, "
                "payment_status = ?, updated_at = CURRENT_TIMESTAMP WHERE id = ?;", -1, &ostmt, NULL) == SQLITE_OK) {
            sqlite3_bind_text(ostmt, 1, status, -1, SQLITE_STATIC);
            sqlite3_bind_int64(ostmt, 2, oid);
            sqlite3_step(ostmt);
            sqlite3_finalize(ostmt);
        }
        db_commit_tx();
    }

    cJSON *res = cJSON_CreateObject();
    cJSON_AddNumberToObject(res, "order_id", (double)oid);
    cJSON_AddStringToObject(res, "order_code", order_code);
    cJSON_AddStringToObject(res, "payment_status", status);
    cJSON_AddStringToObject(res, "confirmed_by", admin.email);

    cJSON_Delete(body);
    ws_broadcast_event("payment_updated", res);
    send_json_ok(c, res);
}

void handle_payment_get(struct mg_connection *c, struct mg_http_message *hm, const char *order_id_or_code) {
    (void)hm;
    long long oid = resolve_pay_order_id(order_id_or_code);
    if (oid <= 0) { send_error(c, 404, "Order not found"); return; }

    cJSON *res = cJSON_CreateObject();
    sqlite3_stmt *ostmt = NULL;
    if (sqlite3_prepare_v2(g_db, "SELECT order_code, total_amount, payment_method, payment_status FROM orders WHERE id = ?;", -1, &ostmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(ostmt, 1, oid);
        if (sqlite3_step(ostmt) == SQLITE_ROW) {
            cJSON_AddNumberToObject(res, "order_id", (double)oid);
            cJSON_AddStringToObject(res, "order_code", (const char *)sqlite3_column_text(ostmt, 0));
            cJSON_AddNumberToObject(res, "amount", sqlite3_column_double(ostmt, 1));
            cJSON_AddStringToObject(res, "payment_method", (const char *)sqlite3_column_text(ostmt, 2));
            cJSON_AddStringToObject(res, "payment_status", (const char *)sqlite3_column_text(ostmt, 3));
        }
        sqlite3_finalize(ostmt);
    }

    cJSON *txs = cJSON_CreateArray();
    sqlite3_stmt *tstmt = NULL;
    const char *tsql =
        "SELECT transaction_ref, gateway_provider, COALESCE(gateway_order_id,''), "
        "       COALESCE(gateway_payment_id,''), payment_method, amount, COALESCE(upi_uri,''), status, created_at "
        "FROM payment_transactions WHERE order_id = ? ORDER BY id DESC;";
    if (sqlite3_prepare_v2(g_db, tsql, -1, &tstmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(tstmt, 1, oid);
        while (sqlite3_step(tstmt) == SQLITE_ROW) {
            cJSON *tx = cJSON_CreateObject();
            cJSON_AddStringToObject(tx, "transaction_ref", (const char *)sqlite3_column_text(tstmt, 0));
            cJSON_AddStringToObject(tx, "gateway_provider", (const char *)sqlite3_column_text(tstmt, 1));
            cJSON_AddStringToObject(tx, "gateway_order_id", (const char *)sqlite3_column_text(tstmt, 2));
            cJSON_AddStringToObject(tx, "gateway_payment_id", (const char *)sqlite3_column_text(tstmt, 3));
            cJSON_AddStringToObject(tx, "payment_method", (const char *)sqlite3_column_text(tstmt, 4));
            cJSON_AddNumberToObject(tx, "amount", sqlite3_column_double(tstmt, 5));
            cJSON_AddStringToObject(tx, "upi_uri", (const char *)sqlite3_column_text(tstmt, 6));
            cJSON_AddStringToObject(tx, "status", (const char *)sqlite3_column_text(tstmt, 7));
            cJSON_AddStringToObject(tx, "created_at", (const char *)sqlite3_column_text(tstmt, 8));
            cJSON_AddItemToArray(txs, tx);
        }
        sqlite3_finalize(tstmt);
    }
    cJSON_AddItemToObject(res, "transactions", txs);
    send_json_ok(c, res);
}

static void send_qr_svg(struct mg_connection *c, const char *payload) {
    uint8_t qrcode[qrcodegen_BUFFER_LEN_MAX];
    uint8_t tempBuffer[qrcodegen_BUFFER_LEN_MAX];
    bool ok = qrcodegen_encodeText(payload, tempBuffer, qrcode,
                                   qrcodegen_Ecc_MEDIUM,
                                   qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                                   qrcodegen_Mask_AUTO, true);
    if (!ok) {
        send_error(c, 500, "Failed to encode QR code");
        return;
    }

    int size = qrcodegen_getSize(qrcode);
    int border = 3;
    int view = size + border * 2;

    size_t cap = (size_t)size * (size_t)size * 34 + 1024;
    char *svg = (char *)malloc(cap);
    if (!svg) { send_error(c, 500, "OOM"); return; }

    size_t pos = (size_t)snprintf(svg, cap,
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 %d %d\" shape-rendering=\"crispEdges\">"
        "<rect width=\"100%%\" height=\"100%%\" fill=\"#ffffff\"/>"
        "<path d=\"", view, view);

    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            if (qrcodegen_getModule(qrcode, x, y) && pos + 32 < cap) {
                pos += (size_t)snprintf(svg + pos, cap - pos, "M%d,%dh1v1h-1z", x + border, y + border);
            }
        }
    }
    pos += (size_t)snprintf(svg + pos, cap - pos, "\" fill=\"#111827\"/></svg>");

    mg_printf(c,
              "HTTP/1.1 200 OK\r\n"
              "Content-Type: image/svg+xml\r\n"
              "Content-Length: %lu\r\n"
              "Cache-Control: no-store\r\n"
              "Access-Control-Allow-Origin: *\r\n\r\n",
              (unsigned long)pos);
    mg_send(c, svg, pos);
    free(svg);
}

void handle_qr_svg_text(struct mg_connection *c, struct mg_http_message *hm) {
    char text[512] = {0};
    if (get_query_param(hm, "text", text, sizeof(text)) != 0 || !text[0]) {
        send_error(c, 400, "Missing text parameter");
        return;
    }
    if (strncmp(text, "http://", 7) != 0 && strncmp(text, "https://", 8) != 0) {
        send_error(c, 400, "QR text must be an http:// or https:// URL");
        return;
    }
    send_qr_svg(c, text);
}

void handle_payment_qr_svg(struct mg_connection *c, struct mg_http_message *hm, const char *tx_ref) {
    (void)hm;
    char upi_uri[700] = {0};
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "SELECT upi_uri FROM payment_transactions WHERE transaction_ref = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, tx_ref, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *u = (const char *)sqlite3_column_text(stmt, 0);
            if (u) safe_strcpy(upi_uri, u, sizeof(upi_uri));
        }
        sqlite3_finalize(stmt);
    }

    if (!upi_uri[0]) {
        send_error(c, 404, "QR payload not found");
        return;
    }

    send_qr_svg(c, upi_uri);
}
