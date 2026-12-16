#include "server.h"
#include "database.h"
#include "crypto_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void handle_get_restaurant(struct mg_connection *c, struct mg_http_message *hm) {
    (void)hm;
    const char *sql =
        "SELECT id, name, COALESCE(tagline,''), COALESCE(logo_url,'/images/logo.svg'), "
        "       COALESCE(phone,''), COALESCE(email,''), COALESCE(address,''), "
        "       COALESCE(upi_id,''), is_open, COALESCE(opening_hours,''), "
        "       tax_rate, delivery_fee, free_delivery_above, "
        "       COALESCE(special_offer_title,''), COALESCE(special_offer_code,''), special_offer_discount_pct "
        "FROM restaurants WHERE id = 1 LIMIT 1;";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Failed to load restaurant settings"); return;
    }

    if (sqlite3_step(stmt) != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        send_error(c, 404, "Restaurant profile not configured"); return;
    }

    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "id", (double)sqlite3_column_int64(stmt, 0));
    cJSON_AddStringToObject(obj, "name", (const char *)sqlite3_column_text(stmt, 1));
    cJSON_AddStringToObject(obj, "tagline", (const char *)sqlite3_column_text(stmt, 2));
    cJSON_AddStringToObject(obj, "logo_url", (const char *)sqlite3_column_text(stmt, 3));
    cJSON_AddStringToObject(obj, "phone", (const char *)sqlite3_column_text(stmt, 4));
    cJSON_AddStringToObject(obj, "email", (const char *)sqlite3_column_text(stmt, 5));
    cJSON_AddStringToObject(obj, "address", (const char *)sqlite3_column_text(stmt, 6));
    cJSON_AddStringToObject(obj, "upi_id", (const char *)sqlite3_column_text(stmt, 7));
    cJSON_AddBoolToObject(obj, "is_open", sqlite3_column_int(stmt, 8) != 0);
    cJSON_AddStringToObject(obj, "opening_hours", (const char *)sqlite3_column_text(stmt, 9));
    cJSON_AddNumberToObject(obj, "tax_rate", sqlite3_column_double(stmt, 10));
    cJSON_AddNumberToObject(obj, "delivery_fee", sqlite3_column_double(stmt, 11));
    cJSON_AddNumberToObject(obj, "free_delivery_above", sqlite3_column_double(stmt, 12));
    cJSON_AddStringToObject(obj, "special_offer_title", (const char *)sqlite3_column_text(stmt, 13));
    cJSON_AddStringToObject(obj, "special_offer_code", (const char *)sqlite3_column_text(stmt, 14));
    cJSON_AddNumberToObject(obj, "special_offer_discount_pct", sqlite3_column_double(stmt, 15));
    sqlite3_finalize(stmt);

    send_json_ok(c, obj);
}

void handle_update_restaurant(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    /* Load current values */
    char name[128] = {0}, tagline[256] = {0}, logo_url[256] = {0}, phone[64] = {0},
         email[128] = {0}, address[256] = {0}, upi_id[128] = {0}, hours[128] = {0},
         offer_title[256] = {0}, offer_code[64] = {0};
    int is_open = 1;
    double tax_rate = 5.0, delivery_fee = 40.0, free_above = 499.0, offer_pct = 10.0;

    sqlite3_stmt *qstmt = NULL;
    const char *qsql =
        "SELECT name, COALESCE(tagline,''), COALESCE(logo_url,''), COALESCE(phone,''), "
        "       COALESCE(email,''), COALESCE(address,''), COALESCE(upi_id,''), is_open, "
        "       COALESCE(opening_hours,''), tax_rate, delivery_fee, free_delivery_above, "
        "       COALESCE(special_offer_title,''), COALESCE(special_offer_code,''), special_offer_discount_pct "
        "FROM restaurants WHERE id = 1 LIMIT 1;";
    if (sqlite3_prepare_v2(g_db, qsql, -1, &qstmt, NULL) == SQLITE_OK) {
        if (sqlite3_step(qstmt) == SQLITE_ROW) {
            safe_strcpy(name, (const char *)sqlite3_column_text(qstmt, 0), sizeof(name));
            safe_strcpy(tagline, (const char *)sqlite3_column_text(qstmt, 1), sizeof(tagline));
            safe_strcpy(logo_url, (const char *)sqlite3_column_text(qstmt, 2), sizeof(logo_url));
            safe_strcpy(phone, (const char *)sqlite3_column_text(qstmt, 3), sizeof(phone));
            safe_strcpy(email, (const char *)sqlite3_column_text(qstmt, 4), sizeof(email));
            safe_strcpy(address, (const char *)sqlite3_column_text(qstmt, 5), sizeof(address));
            safe_strcpy(upi_id, (const char *)sqlite3_column_text(qstmt, 6), sizeof(upi_id));
            is_open = sqlite3_column_int(qstmt, 7);
            safe_strcpy(hours, (const char *)sqlite3_column_text(qstmt, 8), sizeof(hours));
            tax_rate = sqlite3_column_double(qstmt, 9);
            delivery_fee = sqlite3_column_double(qstmt, 10);
            free_above = sqlite3_column_double(qstmt, 11);
            safe_strcpy(offer_title, (const char *)sqlite3_column_text(qstmt, 12), sizeof(offer_title));
            safe_strcpy(offer_code, (const char *)sqlite3_column_text(qstmt, 13), sizeof(offer_code));
            offer_pct = sqlite3_column_double(qstmt, 14);
        }
        sqlite3_finalize(qstmt);
    }

    cJSON *v = NULL;
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "name")) && cJSON_IsString(v) && *v->valuestring) safe_strcpy(name, v->valuestring, sizeof(name));
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "tagline")) && cJSON_IsString(v)) safe_strcpy(tagline, v->valuestring, sizeof(tagline));
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "logo_url")) && cJSON_IsString(v) && *v->valuestring) safe_strcpy(logo_url, v->valuestring, sizeof(logo_url));
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "phone")) && cJSON_IsString(v)) safe_strcpy(phone, v->valuestring, sizeof(phone));
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "email")) && cJSON_IsString(v)) safe_strcpy(email, v->valuestring, sizeof(email));
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "address")) && cJSON_IsString(v)) safe_strcpy(address, v->valuestring, sizeof(address));
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "upi_id")) && cJSON_IsString(v)) safe_strcpy(upi_id, v->valuestring, sizeof(upi_id));
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "opening_hours")) && cJSON_IsString(v)) safe_strcpy(hours, v->valuestring, sizeof(hours));
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "special_offer_title")) && cJSON_IsString(v)) safe_strcpy(offer_title, v->valuestring, sizeof(offer_title));
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "special_offer_code")) && cJSON_IsString(v)) safe_strcpy(offer_code, v->valuestring, sizeof(offer_code));
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "is_open")) && cJSON_IsBool(v)) is_open = cJSON_IsTrue(v) ? 1 : 0;
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "tax_rate")) && cJSON_IsNumber(v) && v->valuedouble >= 0) tax_rate = v->valuedouble;
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "delivery_fee")) && cJSON_IsNumber(v) && v->valuedouble >= 0) delivery_fee = v->valuedouble;
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "free_delivery_above")) && cJSON_IsNumber(v) && v->valuedouble >= 0) free_above = v->valuedouble;
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "special_offer_discount_pct")) && cJSON_IsNumber(v) && v->valuedouble >= 0) offer_pct = v->valuedouble;

    cJSON_Delete(body);

    const char *usql =
        "UPDATE restaurants SET name=?, tagline=?, logo_url=?, phone=?, email=?, address=?, upi_id=?, "
        "is_open=?, opening_hours=?, tax_rate=?, delivery_fee=?, free_delivery_above=?, "
        "special_offer_title=?, special_offer_code=?, special_offer_discount_pct=?, updated_at=CURRENT_TIMESTAMP "
        "WHERE id = 1;";
    sqlite3_stmt *ustmt = NULL;
    if (sqlite3_prepare_v2(g_db, usql, -1, &ustmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Failed to update restaurant"); return;
    }
    sqlite3_bind_text(ustmt, 1, name, -1, SQLITE_STATIC);
    sqlite3_bind_text(ustmt, 2, tagline, -1, SQLITE_STATIC);
    sqlite3_bind_text(ustmt, 3, logo_url, -1, SQLITE_STATIC);
    sqlite3_bind_text(ustmt, 4, phone, -1, SQLITE_STATIC);
    sqlite3_bind_text(ustmt, 5, email, -1, SQLITE_STATIC);
    sqlite3_bind_text(ustmt, 6, address, -1, SQLITE_STATIC);
    sqlite3_bind_text(ustmt, 7, upi_id, -1, SQLITE_STATIC);
    sqlite3_bind_int(ustmt, 8, is_open);
    sqlite3_bind_text(ustmt, 9, hours, -1, SQLITE_STATIC);
    sqlite3_bind_double(ustmt, 10, tax_rate);
    sqlite3_bind_double(ustmt, 11, delivery_fee);
    sqlite3_bind_double(ustmt, 12, free_above);
    sqlite3_bind_text(ustmt, 13, offer_title, -1, SQLITE_STATIC);
    sqlite3_bind_text(ustmt, 14, offer_code, -1, SQLITE_STATIC);
    sqlite3_bind_double(ustmt, 15, offer_pct);
    sqlite3_step(ustmt);
    sqlite3_finalize(ustmt);

    cJSON *ev = cJSON_CreateObject();
    cJSON_AddBoolToObject(ev, "is_open", is_open != 0);
    ws_broadcast_event("restaurant_updated", ev);
    cJSON_Delete(ev);

    handle_get_restaurant(c, hm);
}

void handle_admin_stats(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    cJSON *res = cJSON_CreateObject();
    sqlite3_stmt *stmt = NULL;

    const char *sql =
        "SELECT "
        "  COUNT(*), "
        "  COALESCE(SUM(CASE WHEN status != 'Cancelled' THEN total_amount ELSE 0 END), 0), "
        "  COALESCE(SUM(CASE WHEN DATE(created_at) = DATE('now') AND status != 'Cancelled' THEN 1 ELSE 0 END), 0), "
        "  COALESCE(SUM(CASE WHEN DATE(created_at) = DATE('now') AND status != 'Cancelled' THEN total_amount ELSE 0 END), 0), "
        "  COALESCE(SUM(CASE WHEN status IN ('Pending','Accepted','Preparing','Ready') THEN 1 ELSE 0 END), 0), "
        "  COALESCE(SUM(CASE WHEN payment_status = 'Paid' THEN total_amount ELSE 0 END), 0), "
        "  COALESCE(SUM(CASE WHEN payment_status = 'Pending' AND status != 'Cancelled' THEN 1 ELSE 0 END), 0) "
        "FROM orders;";

    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            cJSON_AddNumberToObject(res, "total_orders", sqlite3_column_int(stmt, 0));
            cJSON_AddNumberToObject(res, "total_sales", sqlite3_column_double(stmt, 1));
            cJSON_AddNumberToObject(res, "today_orders", sqlite3_column_int(stmt, 2));
            cJSON_AddNumberToObject(res, "today_sales", sqlite3_column_double(stmt, 3));
            cJSON_AddNumberToObject(res, "active_orders", sqlite3_column_int(stmt, 4));
            cJSON_AddNumberToObject(res, "paid_revenue", sqlite3_column_double(stmt, 5));
            cJSON_AddNumberToObject(res, "pending_payments_count", sqlite3_column_int(stmt, 6));
        }
        sqlite3_finalize(stmt);
    }

    int total_products = 0, low_stock = 0;
    if (sqlite3_prepare_v2(g_db, "SELECT COUNT(*), COALESCE(SUM(CASE WHEN i.stock_qty <= i.low_stock_threshold THEN 1 ELSE 0 END),0) FROM products p LEFT JOIN inventory i ON i.product_id=p.id;", -1, &stmt, NULL) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            total_products = sqlite3_column_int(stmt, 0);
            low_stock = sqlite3_column_int(stmt, 1);
        }
        sqlite3_finalize(stmt);
    }
    cJSON_AddNumberToObject(res, "total_products", total_products);
    cJSON_AddNumberToObject(res, "low_stock_count", low_stock);

    send_json_ok(c, res);
}

void handle_admin_sales_report(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    char fmt[16] = {0};
    get_query_param(hm, "format", fmt, sizeof(fmt));

    if (strcmp(fmt, "csv") == 0) {
        sqlite3_stmt *stmt = NULL;
        const char *csql =
            "SELECT order_code, created_at, customer_name, customer_mobile, order_type, "
            "       subtotal, tax_amount, delivery_charge, discount_amount, total_amount, "
            "       status, payment_method, payment_status "
            "FROM orders ORDER BY id DESC;";
        if (sqlite3_prepare_v2(g_db, csql, -1, &stmt, NULL) != SQLITE_OK) {
            send_error(c, 500, "Failed to generate CSV"); return;
        }
        size_t cap = 16384, len = 0;
        char *csv = (char *)malloc(cap);
        len += (size_t)snprintf(csv, cap,
            "Order ID,Date,Customer,Mobile,Type,Subtotal,Tax,Delivery,Discount,Total,Order Status,Payment Method,Payment Status\n");

        while (sqlite3_step(stmt) == SQLITE_ROW) {
            char row[1024];
            int rn = snprintf(row, sizeof(row),
                "\"%s\",\"%s\",\"%s\",\"%s\",\"%s\",%.2f,%.2f,%.2f,%.2f,%.2f,\"%s\",\"%s\",\"%s\"\n",
                sqlite3_column_text(stmt, 0),
                sqlite3_column_text(stmt, 1),
                sqlite3_column_text(stmt, 2),
                sqlite3_column_text(stmt, 3),
                sqlite3_column_text(stmt, 4),
                sqlite3_column_double(stmt, 5),
                sqlite3_column_double(stmt, 6),
                sqlite3_column_double(stmt, 7),
                sqlite3_column_double(stmt, 8),
                sqlite3_column_double(stmt, 9),
                sqlite3_column_text(stmt, 10),
                sqlite3_column_text(stmt, 11),
                sqlite3_column_text(stmt, 12));
            if (rn > 0) {
                if (len + (size_t)rn + 1 > cap) {
                    cap *= 2;
                    csv = (char *)realloc(csv, cap);
                }
                memcpy(csv + len, row, (size_t)rn);
                len += (size_t)rn;
                csv[len] = '\0';
            }
        }
        sqlite3_finalize(stmt);

        mg_printf(c,
                  "HTTP/1.1 200 OK\r\n"
                  "Content-Type: text/csv; charset=utf-8\r\n"
                  "Content-Disposition: attachment; filename=\"sales-report.csv\"\r\n"
                  "Content-Length: %lu\r\n"
                  "Access-Control-Allow-Origin: *\r\n\r\n",
                  (unsigned long)len);
        mg_send(c, csv, len);
        free(csv);
        return;
    }

    cJSON *res = cJSON_CreateObject();

    /* Daily breakdown */
    cJSON *daily = cJSON_CreateArray();
    sqlite3_stmt *stmt = NULL;
    const char *dsql =
        "SELECT DATE(created_at) AS day, COUNT(*), COALESCE(SUM(total_amount),0), "
        "       COALESCE(SUM(CASE WHEN payment_status='Paid' THEN total_amount ELSE 0 END),0) "
        "FROM orders WHERE status != 'Cancelled' "
        "GROUP BY DATE(created_at) ORDER BY day DESC LIMIT 30;";
    if (sqlite3_prepare_v2(g_db, dsql, -1, &stmt, NULL) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            cJSON *row = cJSON_CreateObject();
            cJSON_AddStringToObject(row, "date", (const char *)sqlite3_column_text(stmt, 0));
            cJSON_AddNumberToObject(row, "orders", sqlite3_column_int(stmt, 1));
            cJSON_AddNumberToObject(row, "revenue", sqlite3_column_double(stmt, 2));
            cJSON_AddNumberToObject(row, "paid_revenue", sqlite3_column_double(stmt, 3));
            cJSON_AddItemToArray(daily, row);
        }
        sqlite3_finalize(stmt);
    }
    cJSON_AddItemToObject(res, "daily_sales", daily);

    /* Top selling items */
    cJSON *top_items = cJSON_CreateArray();
    const char *tsql =
        "SELECT oi.product_name, SUM(oi.quantity) AS qty_sold, SUM(oi.line_total) AS rev "
        "FROM order_items oi JOIN orders o ON o.id = oi.order_id "
        "WHERE o.status != 'Cancelled' "
        "GROUP BY oi.product_name ORDER BY qty_sold DESC LIMIT 10;";
    if (sqlite3_prepare_v2(g_db, tsql, -1, &stmt, NULL) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            cJSON *row = cJSON_CreateObject();
            cJSON_AddStringToObject(row, "product_name", (const char *)sqlite3_column_text(stmt, 0));
            cJSON_AddNumberToObject(row, "quantity_sold", sqlite3_column_int(stmt, 1));
            cJSON_AddNumberToObject(row, "revenue", sqlite3_column_double(stmt, 2));
            cJSON_AddItemToArray(top_items, row);
        }
        sqlite3_finalize(stmt);
    }
    cJSON_AddItemToObject(res, "top_items", top_items);

    /* Payment method breakdown */
    cJSON *pay_breakdown = cJSON_CreateArray();
    const char *psql =
        "SELECT payment_method, payment_status, COUNT(*), COALESCE(SUM(total_amount),0) "
        "FROM orders WHERE status != 'Cancelled' "
        "GROUP BY payment_method, payment_status;";
    if (sqlite3_prepare_v2(g_db, psql, -1, &stmt, NULL) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            cJSON *row = cJSON_CreateObject();
            cJSON_AddStringToObject(row, "payment_method", (const char *)sqlite3_column_text(stmt, 0));
            cJSON_AddStringToObject(row, "payment_status", (const char *)sqlite3_column_text(stmt, 1));
            cJSON_AddNumberToObject(row, "count", sqlite3_column_int(stmt, 2));
            cJSON_AddNumberToObject(row, "amount", sqlite3_column_double(stmt, 3));
            cJSON_AddItemToArray(pay_breakdown, row);
        }
        sqlite3_finalize(stmt);
    }
    cJSON_AddItemToObject(res, "payment_breakdown", pay_breakdown);

    send_json_ok(c, res);
}

void handle_admin_network(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    char lan_ip[64] = {0};

#ifdef _WIN32
    SOCKET sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock != INVALID_SOCKET) {
        struct sockaddr_in remote;
        memset(&remote, 0, sizeof(remote));
        remote.sin_family = AF_INET;
        remote.sin_port = htons(53);
        remote.sin_addr.s_addr = htonl(0x08080808UL); /* 8.8.8.8 */
        if (connect(sock, (struct sockaddr *)&remote, sizeof(remote)) == 0) {
            struct sockaddr_in local;
            int len = sizeof(local);
            if (getsockname(sock, (struct sockaddr *)&local, &len) == 0) {
                unsigned long ip = (unsigned long)ntohl(local.sin_addr.s_addr);
                snprintf(lan_ip, sizeof(lan_ip), "%lu.%lu.%lu.%lu",
                         (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
            }
        }
        closesocket(sock);
    }
#else
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock >= 0) {
        struct sockaddr_in remote;
        memset(&remote, 0, sizeof(remote));
        remote.sin_family = AF_INET;
        remote.sin_port = htons(53);
        remote.sin_addr.s_addr = htonl(0x08080808UL); /* 8.8.8.8 */
        if (connect(sock, (struct sockaddr *)&remote, sizeof(remote)) == 0) {
            struct sockaddr_in local;
            socklen_t len = sizeof(local);
            if (getsockname(sock, (struct sockaddr *)&local, &len) == 0) {
                unsigned long ip = (unsigned long)ntohl(local.sin_addr.s_addr);
                snprintf(lan_ip, sizeof(lan_ip), "%lu.%lu.%lu.%lu",
                         (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
            }
        }
        close(sock);
    }
#endif

    if (!lan_ip[0] || strcmp(lan_ip, "0.0.0.0") == 0) {
        safe_strcpy(lan_ip, "127.0.0.1", sizeof(lan_ip));
    }

    char base_url[128];
    snprintf(base_url, sizeof(base_url), "http://%s:%s", lan_ip, g_config.port);

    cJSON *res = cJSON_CreateObject();
    cJSON_AddStringToObject(res, "lan_ip", lan_ip);
    cJSON_AddStringToObject(res, "port", g_config.port);
    cJSON_AddStringToObject(res, "base_url", base_url);
    send_json_ok(c, res);
}
