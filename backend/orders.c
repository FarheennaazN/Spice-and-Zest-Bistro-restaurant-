#include "server.h"
#include "database.h"
#include "crypto_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

static double round2_ord(double v) {
    return floor(v * 100.0 + 0.5) / 100.0;
}

static long long resolve_order_id(const char *id_or_code) {
    if (!id_or_code || !*id_or_code) return 0;
    sqlite3_stmt *stmt = NULL;
    long long oid = 0;

    /* Check if numeric */
    int is_num = 1;
    for (const char *p = id_or_code; *p; p++) {
        if (*p < '0' || *p > '9') { is_num = 0; break; }
    }
    if (is_num) {
        oid = strtoll(id_or_code, NULL, 10);
        if (sqlite3_prepare_v2(g_db, "SELECT id FROM orders WHERE id = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, oid);
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                oid = sqlite3_column_int64(stmt, 0);
            } else {
                oid = 0;
            }
            sqlite3_finalize(stmt);
        }
        return oid;
    }

    if (sqlite3_prepare_v2(g_db, "SELECT id FROM orders WHERE order_code = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, id_or_code, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            oid = sqlite3_column_int64(stmt, 0);
        }
        sqlite3_finalize(stmt);
    }
    return oid;
}

static cJSON *fetch_order_json(long long order_id) {
    const char *sql =
        "SELECT id, order_code, customer_id, customer_name, customer_mobile, order_type, "
        "       table_or_address, notes, coupon_code, subtotal, tax_amount, delivery_charge, "
        "       discount_amount, total_amount, status, payment_method, payment_status, created_at, updated_at "
        "FROM orders WHERE id = ? LIMIT 1;";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) return NULL;
    sqlite3_bind_int64(stmt, 1, order_id);

    if (sqlite3_step(stmt) != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return NULL;
    }

    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "id", (double)sqlite3_column_int64(stmt, 0));
    cJSON_AddStringToObject(obj, "order_code", (const char *)sqlite3_column_text(stmt, 1));
    if (sqlite3_column_type(stmt, 2) != SQLITE_NULL) {
        cJSON_AddNumberToObject(obj, "customer_id", (double)sqlite3_column_int64(stmt, 2));
    } else {
        cJSON_AddNullToObject(obj, "customer_id");
    }
    cJSON_AddStringToObject(obj, "customer_name", (const char *)sqlite3_column_text(stmt, 3));
    cJSON_AddStringToObject(obj, "customer_mobile", (const char *)sqlite3_column_text(stmt, 4));
    cJSON_AddStringToObject(obj, "order_type", (const char *)sqlite3_column_text(stmt, 5));
    const char *toa = (const char *)sqlite3_column_text(stmt, 6);
    cJSON_AddStringToObject(obj, "table_or_address", toa ? toa : "");
    const char *notes = (const char *)sqlite3_column_text(stmt, 7);
    cJSON_AddStringToObject(obj, "notes", notes ? notes : "");
    const char *coupon = (const char *)sqlite3_column_text(stmt, 8);
    cJSON_AddStringToObject(obj, "coupon_code", coupon ? coupon : "");
    cJSON_AddNumberToObject(obj, "subtotal", sqlite3_column_double(stmt, 9));
    cJSON_AddNumberToObject(obj, "tax_amount", sqlite3_column_double(stmt, 10));
    cJSON_AddNumberToObject(obj, "delivery_charge", sqlite3_column_double(stmt, 11));
    cJSON_AddNumberToObject(obj, "discount_amount", sqlite3_column_double(stmt, 12));
    cJSON_AddNumberToObject(obj, "total_amount", sqlite3_column_double(stmt, 13));
    cJSON_AddStringToObject(obj, "status", (const char *)sqlite3_column_text(stmt, 14));
    cJSON_AddStringToObject(obj, "payment_method", (const char *)sqlite3_column_text(stmt, 15));
    cJSON_AddStringToObject(obj, "payment_status", (const char *)sqlite3_column_text(stmt, 16));
    cJSON_AddStringToObject(obj, "created_at", (const char *)sqlite3_column_text(stmt, 17));
    cJSON_AddStringToObject(obj, "updated_at", (const char *)sqlite3_column_text(stmt, 18));
    sqlite3_finalize(stmt);

    /* Attach items */
    cJSON *items = cJSON_CreateArray();
    sqlite3_stmt *istmt = NULL;
    const char *isql =
        "SELECT id, product_id, product_name, unit_price, quantity, line_total "
        "FROM order_items WHERE order_id = ? ORDER BY id ASC;";
    if (sqlite3_prepare_v2(g_db, isql, -1, &istmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(istmt, 1, order_id);
        while (sqlite3_step(istmt) == SQLITE_ROW) {
            cJSON *it = cJSON_CreateObject();
            cJSON_AddNumberToObject(it, "id", (double)sqlite3_column_int64(istmt, 0));
            if (sqlite3_column_type(istmt, 1) != SQLITE_NULL) {
                cJSON_AddNumberToObject(it, "product_id", (double)sqlite3_column_int64(istmt, 1));
            }
            cJSON_AddStringToObject(it, "product_name", (const char *)sqlite3_column_text(istmt, 2));
            cJSON_AddNumberToObject(it, "unit_price", sqlite3_column_double(istmt, 3));
            cJSON_AddNumberToObject(it, "quantity", sqlite3_column_int(istmt, 4));
            cJSON_AddNumberToObject(it, "line_total", sqlite3_column_double(istmt, 5));
            cJSON_AddItemToArray(items, it);
        }
        sqlite3_finalize(istmt);
    }
    cJSON_AddItemToObject(obj, "items", items);
    return obj;
}

void handle_create_order(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t user;
    auth_authenticate_request(hm, &user);
    char cart_key[96];
    get_cart_key(hm, &user, cart_key, sizeof(cart_key));

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    const char *cust_name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "customer_name"));
    const char *cust_mobile = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "customer_mobile"));
    const char *order_type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "order_type"));
    const char *table_or_addr = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "table_or_address"));
    const char *notes = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "notes"));
    const char *coupon_code = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "coupon_code"));

    if (!cust_name || strlen(cust_name) < 2) {
        cJSON_Delete(body); send_error(c, 400, "Customer name is required"); return;
    }
    if (!cust_mobile || strlen(cust_mobile) < 8) {
        cJSON_Delete(body); send_error(c, 400, "Valid customer mobile number is required"); return;
    }
    if (!order_type || (strcmp(order_type, "Dine-In") != 0 &&
                        strcmp(order_type, "Takeaway") != 0 &&
                        strcmp(order_type, "Delivery") != 0)) {
        cJSON_Delete(body); send_error(c, 400, "order_type must be Dine-In, Takeaway, or Delivery"); return;
    }
    if (strcmp(order_type, "Delivery") == 0 && (!table_or_addr || strlen(table_or_addr) < 5)) {
        cJSON_Delete(body); send_error(c, 400, "Delivery address is required for Delivery orders"); return;
    }

    /* Check restaurant open status & pricing */
    int is_open = 1;
    double tax_rate = 5.0, delivery_fee = 40.0, free_above = 499.0, offer_pct = 0.0;
    char rest_name[128] = "Spice & Zest Bistro", rest_contact[256] = "", offer_code[64] = "";
    {
        sqlite3_stmt *rstmt = NULL;
        const char *rsql =
            "SELECT is_open, tax_rate, delivery_fee, free_delivery_above, special_offer_code, "
            "       special_offer_discount_pct, name, phone, address "
            "FROM restaurants WHERE id = 1 LIMIT 1;";
        if (sqlite3_prepare_v2(g_db, rsql, -1, &rstmt, NULL) == SQLITE_OK) {
            if (sqlite3_step(rstmt) == SQLITE_ROW) {
                is_open = sqlite3_column_int(rstmt, 0);
                tax_rate = sqlite3_column_double(rstmt, 1);
                delivery_fee = sqlite3_column_double(rstmt, 2);
                free_above = sqlite3_column_double(rstmt, 3);
                const char *oc = (const char *)sqlite3_column_text(rstmt, 4);
                if (oc) safe_strcpy(offer_code, oc, sizeof(offer_code));
                offer_pct = sqlite3_column_double(rstmt, 5);
                const char *rn = (const char *)sqlite3_column_text(rstmt, 6);
                const char *rp = (const char *)sqlite3_column_text(rstmt, 7);
                const char *ra = (const char *)sqlite3_column_text(rstmt, 8);
                if (rn) safe_strcpy(rest_name, rn, sizeof(rest_name));
                snprintf(rest_contact, sizeof(rest_contact), "%s | %s", rp ? rp : "", ra ? ra : "");
            }
            sqlite3_finalize(rstmt);
        }
    }

    if (!is_open) {
        cJSON_Delete(body);
        send_error(c, 400, "Restaurant is currently closed and not accepting new orders");
        return;
    }

    if (db_begin_tx() != 0) {
        cJSON_Delete(body); send_error(c, 500, "Failed to start order transaction"); return;
    }

    /* Load cart items with authoritative DB prices & stock */
    typedef struct {
        long long pid;
        char name[128];
        double price;
        int qty;
        int avail;
        int stock;
    } cart_row_t;

    cart_row_t rows[64];
    int row_count = 0;

    sqlite3_stmt *cstmt = NULL;
    const char *csql =
        "SELECT sc.product_id, p.name, p.price, sc.quantity, p.is_available, COALESCE(i.stock_qty, 0) "
        "FROM shopping_carts sc "
        "JOIN products p ON p.id = sc.product_id "
        "LEFT JOIN inventory i ON i.product_id = p.id "
        "WHERE sc.cart_key = ?;";
    if (sqlite3_prepare_v2(g_db, csql, -1, &cstmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(cstmt, 1, cart_key, -1, SQLITE_STATIC);
        while (sqlite3_step(cstmt) == SQLITE_ROW && row_count < 64) {
            rows[row_count].pid = sqlite3_column_int64(cstmt, 0);
            safe_strcpy(rows[row_count].name, (const char *)sqlite3_column_text(cstmt, 1), sizeof(rows[row_count].name));
            rows[row_count].price = sqlite3_column_double(cstmt, 2);
            rows[row_count].qty = sqlite3_column_int(cstmt, 3);
            rows[row_count].avail = sqlite3_column_int(cstmt, 4);
            rows[row_count].stock = sqlite3_column_int(cstmt, 5);
            row_count++;
        }
        sqlite3_finalize(cstmt);
    }

    if (row_count == 0) {
        db_rollback_tx();
        cJSON_Delete(body);
        send_error(c, 400, "Your shopping cart is empty");
        return;
    }

    double subtotal = 0.0;
    for (int i = 0; i < row_count; i++) {
        if (!rows[i].avail || rows[i].stock < rows[i].qty) {
            char msg[256];
            snprintf(msg, sizeof(msg), "Insufficient stock for %s (available: %d)", rows[i].name, rows[i].stock);
            db_rollback_tx();
            cJSON_Delete(body);
            send_error(c, 409, msg);
            return;
        }
        subtotal = round2_ord(subtotal + round2_ord(rows[i].price * rows[i].qty));
    }

    double discount = 0.0;
    if (coupon_code && *coupon_code && offer_code[0] &&
        mg_casecmp(coupon_code, offer_code) == 0 && subtotal >= 299.0) {
        discount = round2_ord(subtotal * (offer_pct / 100.0));
    }
    double taxable = subtotal - discount;
    if (taxable < 0.0) taxable = 0.0;
    double tax_amount = round2_ord(taxable * (tax_rate / 100.0));
    double deliv = (strcmp(order_type, "Delivery") == 0 && subtotal < free_above) ? round2_ord(delivery_fee) : 0.0;
    double total = round2_ord(taxable + tax_amount + deliv);

    /* Generate unique order code */
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char rand_hex[9];
    generate_random_token(rand_hex, 6);
    char order_code[48];
    snprintf(order_code, sizeof(order_code), "ORD-%04d%02d%02d-%s",
             tm_info->tm_year + 1900, tm_info->tm_mon + 1, tm_info->tm_mday, rand_hex);

    sqlite3_stmt *ostmt = NULL;
    const char *osql =
        "INSERT INTO orders (order_code, customer_id, customer_name, customer_mobile, order_type, "
        "table_or_address, notes, coupon_code, subtotal, tax_amount, delivery_charge, discount_amount, "
        "total_amount, status, payment_method, payment_status) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 'Pending', 'Pending', 'Pending');";
    if (sqlite3_prepare_v2(g_db, osql, -1, &ostmt, NULL) != SQLITE_OK) {
        db_rollback_tx(); cJSON_Delete(body); send_error(c, 500, "Failed to insert order"); return;
    }

    sqlite3_bind_text(ostmt, 1, order_code, -1, SQLITE_STATIC);
    if (user.authenticated && strcmp(user.role, "customer") == 0) {
        sqlite3_bind_int64(ostmt, 2, user.user_id);
    } else {
        sqlite3_bind_null(ostmt, 2);
    }
    sqlite3_bind_text(ostmt, 3, cust_name, -1, SQLITE_STATIC);
    sqlite3_bind_text(ostmt, 4, cust_mobile, -1, SQLITE_STATIC);
    sqlite3_bind_text(ostmt, 5, order_type, -1, SQLITE_STATIC);
    sqlite3_bind_text(ostmt, 6, table_or_addr ? table_or_addr : "", -1, SQLITE_STATIC);
    sqlite3_bind_text(ostmt, 7, notes ? notes : "", -1, SQLITE_STATIC);
    sqlite3_bind_text(ostmt, 8, coupon_code ? coupon_code : "", -1, SQLITE_STATIC);
    sqlite3_bind_double(ostmt, 9, subtotal);
    sqlite3_bind_double(ostmt, 10, tax_amount);
    sqlite3_bind_double(ostmt, 11, deliv);
    sqlite3_bind_double(ostmt, 12, discount);
    sqlite3_bind_double(ostmt, 13, total);

    int rc = sqlite3_step(ostmt);
    sqlite3_finalize(ostmt);
    if (rc != SQLITE_DONE) {
        db_rollback_tx(); cJSON_Delete(body); send_error(c, 500, "Order creation failed"); return;
    }

    long long order_id = sqlite3_last_insert_rowid(g_db);

    /* Insert order items & atomically deduct stock (prevent overselling) */
    for (int i = 0; i < row_count; i++) {
        double line_tot = round2_ord(rows[i].price * rows[i].qty);

        sqlite3_stmt *istmt = NULL;
        const char *isql =
            "INSERT INTO order_items (order_id, product_id, product_name, unit_price, quantity, line_total) "
            "VALUES (?, ?, ?, ?, ?, ?);";
        if (sqlite3_prepare_v2(g_db, isql, -1, &istmt, NULL) != SQLITE_OK) {
            db_rollback_tx(); cJSON_Delete(body); send_error(c, 500, "Order item insert failed"); return;
        }
        sqlite3_bind_int64(istmt, 1, order_id);
        sqlite3_bind_int64(istmt, 2, rows[i].pid);
        sqlite3_bind_text(istmt, 3, rows[i].name, -1, SQLITE_STATIC);
        sqlite3_bind_double(istmt, 4, rows[i].price);
        sqlite3_bind_int(istmt, 5, rows[i].qty);
        sqlite3_bind_double(istmt, 6, line_tot);
        rc = sqlite3_step(istmt);
        sqlite3_finalize(istmt);
        if (rc != SQLITE_DONE) {
            db_rollback_tx(); cJSON_Delete(body); send_error(c, 500, "Order item failed"); return;
        }

        sqlite3_stmt *ustmt = NULL;
        const char *usql =
            "UPDATE inventory SET stock_qty = stock_qty - ?, updated_at = CURRENT_TIMESTAMP "
            "WHERE product_id = ? AND stock_qty >= ?;";
        if (sqlite3_prepare_v2(g_db, usql, -1, &ustmt, NULL) != SQLITE_OK) {
            db_rollback_tx(); cJSON_Delete(body); send_error(c, 500, "Stock update failed"); return;
        }
        sqlite3_bind_int(ustmt, 1, rows[i].qty);
        sqlite3_bind_int64(ustmt, 2, rows[i].pid);
        sqlite3_bind_int(ustmt, 3, rows[i].qty);
        sqlite3_step(ustmt);
        int chg = sqlite3_changes(g_db);
        sqlite3_finalize(ustmt);
        if (chg == 0) {
            db_rollback_tx(); cJSON_Delete(body); send_error(c, 409, "Concurrent stock conflict, please retry"); return;
        }
    }

    /* Create bill record */
    char bill_num[48];
    snprintf(bill_num, sizeof(bill_num), "INV-%04d%02d%02d-%04lld",
             tm_info->tm_year + 1900, tm_info->tm_mon + 1, tm_info->tm_mday, order_id);
    sqlite3_stmt *bstmt = NULL;
    const char *bsql =
        "INSERT INTO bills (bill_number, order_id, restaurant_name, restaurant_contact, "
        "customer_name, customer_mobile, subtotal, tax_amount, delivery_charge, discount_amount, final_amount) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(g_db, bsql, -1, &bstmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(bstmt, 1, bill_num, -1, SQLITE_STATIC);
        sqlite3_bind_int64(bstmt, 2, order_id);
        sqlite3_bind_text(bstmt, 3, rest_name, -1, SQLITE_STATIC);
        sqlite3_bind_text(bstmt, 4, rest_contact, -1, SQLITE_STATIC);
        sqlite3_bind_text(bstmt, 5, cust_name, -1, SQLITE_STATIC);
        sqlite3_bind_text(bstmt, 6, cust_mobile, -1, SQLITE_STATIC);
        sqlite3_bind_double(bstmt, 7, subtotal);
        sqlite3_bind_double(bstmt, 8, tax_amount);
        sqlite3_bind_double(bstmt, 9, deliv);
        sqlite3_bind_double(bstmt, 10, discount);
        sqlite3_bind_double(bstmt, 11, total);
        sqlite3_step(bstmt);
        sqlite3_finalize(bstmt);
    }

    /* Clear cart */
    sqlite3_stmt *dstmt = NULL;
    if (sqlite3_prepare_v2(g_db, "DELETE FROM shopping_carts WHERE cart_key = ?;", -1, &dstmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(dstmt, 1, cart_key, -1, SQLITE_STATIC);
        sqlite3_step(dstmt);
        sqlite3_finalize(dstmt);
    }

    db_commit_tx();
    cJSON_Delete(body);

    cJSON *order_json = fetch_order_json(order_id);
    if (order_json) {
        ws_broadcast_event("new_order", order_json);
        ws_broadcast_event("catalog_updated", order_json);
        send_json_ok(c, order_json);
    } else {
        send_error(c, 500, "Order created but retrieval failed");
    }
}

void handle_get_orders(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t user;
    int authed = auth_authenticate_request(hm, &user);

    char status_f[32] = {0}, code_f[64] = {0};
    get_query_param(hm, "status", status_f, sizeof(status_f));
    get_query_param(hm, "order_code", code_f, sizeof(code_f));

    if (!authed && !code_f[0]) {
        send_error(c, 401, "Login or provide order_code to view orders");
        return;
    }

    const char *sql = NULL;
    sqlite3_stmt *stmt = NULL;

    if (authed && strcmp(user.role, "admin") == 0) {
        sql =
            "SELECT id FROM orders "
            "WHERE (?1 = '' OR status = ?1) AND (?2 = '' OR order_code = ?2) "
            "ORDER BY id DESC LIMIT 200;";
        if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
            send_error(c, 500, "DB error"); return;
        }
        sqlite3_bind_text(stmt, 1, status_f, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, code_f, -1, SQLITE_STATIC);
    } else if (authed && strcmp(user.role, "customer") == 0) {
        sql =
            "SELECT id FROM orders "
            "WHERE customer_id = ?1 AND (?2 = '' OR status = ?2) "
            "ORDER BY id DESC LIMIT 100;";
        if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
            send_error(c, 500, "DB error"); return;
        }
        sqlite3_bind_int64(stmt, 1, user.user_id);
        sqlite3_bind_text(stmt, 2, status_f, -1, SQLITE_STATIC);
    } else {
        sql = "SELECT id FROM orders WHERE order_code = ?1 LIMIT 1;";
        if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
            send_error(c, 500, "DB error"); return;
        }
        sqlite3_bind_text(stmt, 1, code_f, -1, SQLITE_STATIC);
    }

    long long ids[200];
    int count = 0;
    while (sqlite3_step(stmt) == SQLITE_ROW && count < 200) {
        ids[count++] = sqlite3_column_int64(stmt, 0);
    }
    sqlite3_finalize(stmt);

    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < count; i++) {
        cJSON *o = fetch_order_json(ids[i]);
        if (o) cJSON_AddItemToArray(arr, o);
    }
    send_json_ok(c, arr);
}

void handle_get_order(struct mg_connection *c, struct mg_http_message *hm, const char *id_or_code) {
    (void)hm;
    long long oid = resolve_order_id(id_or_code);
    if (oid <= 0) {
        send_error(c, 404, "Order not found");
        return;
    }
    cJSON *obj = fetch_order_json(oid);
    if (!obj) {
        send_error(c, 404, "Order not found");
        return;
    }
    send_json_ok(c, obj);
}

void handle_update_order_status(struct mg_connection *c, struct mg_http_message *hm, const char *id_or_code) {
    auth_user_t user;
    if (!require_auth(c, hm, &user)) return;

    long long oid = resolve_order_id(id_or_code);
    if (oid <= 0) { send_error(c, 404, "Order not found"); return; }

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    const char *new_status = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "status"));
    if (!new_status || (strcmp(new_status, "Pending") != 0 &&
                        strcmp(new_status, "Accepted") != 0 &&
                        strcmp(new_status, "Preparing") != 0 &&
                        strcmp(new_status, "Ready") != 0 &&
                        strcmp(new_status, "Completed") != 0 &&
                        strcmp(new_status, "Cancelled") != 0)) {
        cJSON_Delete(body); send_error(c, 400, "Invalid order status"); return;
    }

    char cur_status[32] = {0};
    long long owner_cust_id = 0;
    {
        sqlite3_stmt *qstmt = NULL;
        if (sqlite3_prepare_v2(g_db, "SELECT status, COALESCE(customer_id, 0) FROM orders WHERE id = ? LIMIT 1;", -1, &qstmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(qstmt, 1, oid);
            if (sqlite3_step(qstmt) == SQLITE_ROW) {
                safe_strcpy(cur_status, (const char *)sqlite3_column_text(qstmt, 0), sizeof(cur_status));
                owner_cust_id = sqlite3_column_int64(qstmt, 1);
            }
            sqlite3_finalize(qstmt);
        }
    }

    if (strcmp(user.role, "admin") != 0) {
        if (owner_cust_id != user.user_id || strcmp(new_status, "Cancelled") != 0 || strcmp(cur_status, "Pending") != 0) {
            cJSON_Delete(body);
            send_error(c, 403, "Only restaurant admin can update order preparation statuses");
            return;
        }
    }

    if (db_begin_tx() != 0) {
        cJSON_Delete(body); send_error(c, 500, "Transaction failed"); return;
    }

    /* Restore inventory if cancelling an active order */
    if (strcmp(new_status, "Cancelled") == 0 && strcmp(cur_status, "Cancelled") != 0) {
        sqlite3_stmt *istmt = NULL;
        if (sqlite3_prepare_v2(g_db, "SELECT product_id, quantity FROM order_items WHERE order_id = ? AND product_id IS NOT NULL;", -1, &istmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(istmt, 1, oid);
            while (sqlite3_step(istmt) == SQLITE_ROW) {
                long long pid = sqlite3_column_int64(istmt, 0);
                int qty = sqlite3_column_int(istmt, 1);
                sqlite3_stmt *ustmt = NULL;
                if (sqlite3_prepare_v2(g_db, "UPDATE inventory SET stock_qty = stock_qty + ?, updated_at = CURRENT_TIMESTAMP WHERE product_id = ?;", -1, &ustmt, NULL) == SQLITE_OK) {
                    sqlite3_bind_int(ustmt, 1, qty);
                    sqlite3_bind_int64(ustmt, 2, pid);
                    sqlite3_step(ustmt);
                    sqlite3_finalize(ustmt);
                }
            }
            sqlite3_finalize(istmt);
        }
    }

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "UPDATE orders SET status = ?, updated_at = CURRENT_TIMESTAMP WHERE id = ?;", -1, &stmt, NULL) != SQLITE_OK) {
        db_rollback_tx(); cJSON_Delete(body); send_error(c, 500, "DB error"); return;
    }
    sqlite3_bind_text(stmt, 1, new_status, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 2, oid);
    sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    db_commit_tx();
    cJSON_Delete(body);

    cJSON *updated = fetch_order_json(oid);
    if (updated) {
        ws_broadcast_event("order_updated", updated);
        send_json_ok(c, updated);
    } else {
        send_error(c, 500, "Order update failed");
    }
}
