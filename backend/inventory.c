#include "server.h"
#include "database.h"
#include <stdio.h>
#include <string.h>

void handle_get_inventory(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    const char *sql =
        "SELECT p.id, p.name, c.name, p.price, p.is_available, "
        "       COALESCE(i.stock_qty, 0), COALESCE(i.low_stock_threshold, 5), i.updated_at "
        "FROM products p "
        "JOIN categories c ON c.id = p.category_id "
        "LEFT JOIN inventory i ON i.product_id = p.id "
        "ORDER BY i.stock_qty ASC, p.name ASC;";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Failed to query inventory");
        return;
    }

    cJSON *arr = cJSON_CreateArray();
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        cJSON *obj = cJSON_CreateObject();
        int stock = sqlite3_column_int(stmt, 5);
        int thresh = sqlite3_column_int(stmt, 6);
        int enabled = sqlite3_column_int(stmt, 4);
        cJSON_AddNumberToObject(obj, "product_id", (double)sqlite3_column_int64(stmt, 0));
        cJSON_AddStringToObject(obj, "product_name", (const char *)sqlite3_column_text(stmt, 1));
        cJSON_AddStringToObject(obj, "category_name", (const char *)sqlite3_column_text(stmt, 2));
        cJSON_AddNumberToObject(obj, "price", sqlite3_column_double(stmt, 3));
        cJSON_AddBoolToObject(obj, "is_available", enabled != 0 && stock > 0);
        cJSON_AddBoolToObject(obj, "admin_enabled", enabled != 0);
        cJSON_AddNumberToObject(obj, "stock_qty", stock);
        cJSON_AddNumberToObject(obj, "low_stock_threshold", thresh);
        cJSON_AddBoolToObject(obj, "is_low_stock", stock <= thresh);
        const char *upd = (const char *)sqlite3_column_text(stmt, 7);
        cJSON_AddStringToObject(obj, "updated_at", upd ? upd : "");
        cJSON_AddItemToArray(arr, obj);
    }
    sqlite3_finalize(stmt);
    send_json_ok(c, arr);
}

void handle_update_inventory(struct mg_connection *c, struct mg_http_message *hm, long long product_id) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    cJSON *j_stock = cJSON_GetObjectItemCaseSensitive(body, "stock_qty");
    cJSON *j_thresh = cJSON_GetObjectItemCaseSensitive(body, "low_stock_threshold");
    cJSON *j_avail = cJSON_GetObjectItemCaseSensitive(body, "is_available");

    if (j_stock && cJSON_IsNumber(j_stock)) {
        int stock = j_stock->valueint;
        if (stock < 0) {
            cJSON_Delete(body); send_error(c, 400, "Stock quantity cannot be negative"); return;
        }
        sqlite3_stmt *stmt = NULL;
        const char *sql =
            "INSERT INTO inventory (product_id, stock_qty, updated_at) VALUES (?, ?, CURRENT_TIMESTAMP) "
            "ON CONFLICT(product_id) DO UPDATE SET stock_qty = excluded.stock_qty, updated_at = CURRENT_TIMESTAMP;";
        if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, product_id);
            sqlite3_bind_int(stmt, 2, stock);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
    }

    if (j_thresh && cJSON_IsNumber(j_thresh)) {
        int thresh = j_thresh->valueint < 0 ? 0 : j_thresh->valueint;
        sqlite3_stmt *stmt = NULL;
        if (sqlite3_prepare_v2(g_db, "UPDATE inventory SET low_stock_threshold = ? WHERE product_id = ?;", -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int(stmt, 1, thresh);
            sqlite3_bind_int64(stmt, 2, product_id);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
    }

    if (j_avail && cJSON_IsBool(j_avail)) {
        int avail = cJSON_IsTrue(j_avail) ? 1 : 0;
        sqlite3_stmt *stmt = NULL;
        if (sqlite3_prepare_v2(g_db, "UPDATE products SET is_available = ?, updated_at = CURRENT_TIMESTAMP WHERE id = ?;", -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int(stmt, 1, avail);
            sqlite3_bind_int64(stmt, 2, product_id);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
    }

    cJSON_Delete(body);

    cJSON *ev = cJSON_CreateObject();
    cJSON_AddNumberToObject(ev, "product_id", (double)product_id);
    ws_broadcast_event("catalog_updated", ev);
    cJSON_Delete(ev);

    handle_get_product(c, hm, product_id);
}
