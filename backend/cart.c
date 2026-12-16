#include "server.h"
#include "database.h"
#include "crypto_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static double round2(double val) {
    return floor(val * 100.0 + 0.5) / 100.0;
}

typedef struct {
    double tax_rate;
    double delivery_fee;
    double free_delivery_above;
    char offer_code[64];
    double offer_pct;
} rest_pricing_t;

static void load_rest_pricing(rest_pricing_t *p) {
    p->tax_rate = 5.0;
    p->delivery_fee = 40.0;
    p->free_delivery_above = 499.0;
    p->offer_code[0] = '\0';
    p->offer_pct = 0.0;

    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "SELECT tax_rate, delivery_fee, free_delivery_above, special_offer_code, special_offer_discount_pct "
        "FROM restaurants WHERE id = 1 LIMIT 1;";
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            p->tax_rate = sqlite3_column_double(stmt, 0);
            p->delivery_fee = sqlite3_column_double(stmt, 1);
            p->free_delivery_above = sqlite3_column_double(stmt, 2);
            const char *code = (const char *)sqlite3_column_text(stmt, 3);
            if (code) safe_strcpy(p->offer_code, code, sizeof(p->offer_code));
            p->offer_pct = sqlite3_column_double(stmt, 4);
        }
        sqlite3_finalize(stmt);
    }
}

static cJSON *build_cart_json(const char *cart_key, const char *order_type, const char *coupon_code) {
    rest_pricing_t pricing;
    load_rest_pricing(&pricing);

    const char *sql =
        "SELECT sc.product_id, p.name, p.price, p.is_veg, p.is_available, "
        "       COALESCE(i.stock_qty, 0), p.primary_image_url, sc.quantity, c.name "
        "FROM shopping_carts sc "
        "JOIN products p ON p.id = sc.product_id "
        "JOIN categories c ON c.id = p.category_id "
        "LEFT JOIN inventory i ON i.product_id = p.id "
        "WHERE sc.cart_key = ? "
        "ORDER BY sc.id ASC;";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) return NULL;
    sqlite3_bind_text(stmt, 1, cart_key, -1, SQLITE_STATIC);

    cJSON *items = cJSON_CreateArray();
    double subtotal = 0.0;
    int total_qty = 0;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        long long pid = sqlite3_column_int64(stmt, 0);
        const char *name = (const char *)sqlite3_column_text(stmt, 1);
        double price = sqlite3_column_double(stmt, 2);
        int is_veg = sqlite3_column_int(stmt, 3);
        int is_avail = sqlite3_column_int(stmt, 4);
        int stock = sqlite3_column_int(stmt, 5);
        const char *img = (const char *)sqlite3_column_text(stmt, 6);
        int qty = sqlite3_column_int(stmt, 7);
        const char *cat_name = (const char *)sqlite3_column_text(stmt, 8);

        double line_total = round2(price * qty);
        subtotal = round2(subtotal + line_total);
        total_qty += qty;

        cJSON *it = cJSON_CreateObject();
        cJSON_AddNumberToObject(it, "product_id", (double)pid);
        cJSON_AddStringToObject(it, "name", name ? name : "");
        cJSON_AddStringToObject(it, "category_name", cat_name ? cat_name : "");
        cJSON_AddNumberToObject(it, "price", price);
        cJSON_AddBoolToObject(it, "is_veg", is_veg != 0);
        cJSON_AddBoolToObject(it, "is_available", is_avail != 0 && stock > 0);
        cJSON_AddNumberToObject(it, "stock_qty", stock);
        cJSON_AddStringToObject(it, "image_url", (img && *img) ? img : "/images/food-snacks.svg");
        cJSON_AddNumberToObject(it, "quantity", qty);
        cJSON_AddNumberToObject(it, "line_total", line_total);
        cJSON_AddItemToArray(items, it);
    }
    sqlite3_finalize(stmt);

    double discount_amount = 0.0;
    int coupon_applied = 0;
    if (coupon_code && *coupon_code && pricing.offer_code[0] &&
        mg_casecmp(coupon_code, pricing.offer_code) == 0 && subtotal >= 299.0) {
        discount_amount = round2(subtotal * (pricing.offer_pct / 100.0));
        coupon_applied = 1;
    }

    double taxable = subtotal - discount_amount;
    if (taxable < 0.0) taxable = 0.0;
    double tax_amount = round2(taxable * (pricing.tax_rate / 100.0));

    double delivery_charge = 0.0;
    if (order_type && strcmp(order_type, "Delivery") == 0 && subtotal > 0.0 && subtotal < pricing.free_delivery_above) {
        delivery_charge = round2(pricing.delivery_fee);
    }

    double grand_total = round2(taxable + tax_amount + delivery_charge);

    cJSON *res = cJSON_CreateObject();
    cJSON_AddItemToObject(res, "items", items);
    cJSON_AddNumberToObject(res, "item_count", total_qty);
    cJSON_AddNumberToObject(res, "subtotal", subtotal);
    cJSON_AddNumberToObject(res, "discount_amount", discount_amount);
    cJSON_AddBoolToObject(res, "coupon_applied", coupon_applied);
    cJSON_AddStringToObject(res, "active_offer_code", pricing.offer_code);
    cJSON_AddNumberToObject(res, "tax_rate", pricing.tax_rate);
    cJSON_AddNumberToObject(res, "tax_amount", tax_amount);
    cJSON_AddNumberToObject(res, "delivery_charge", delivery_charge);
    cJSON_AddNumberToObject(res, "free_delivery_above", pricing.free_delivery_above);
    cJSON_AddNumberToObject(res, "grand_total", grand_total);
    return res;
}

void handle_get_cart(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t user;
    auth_authenticate_request(hm, &user);
    char cart_key[96];
    get_cart_key(hm, &user, cart_key, sizeof(cart_key));

    char otype[32] = {0}, coupon[64] = {0};
    get_query_param(hm, "order_type", otype, sizeof(otype));
    get_query_param(hm, "coupon", coupon, sizeof(coupon));

    cJSON *cart = build_cart_json(cart_key, otype[0] ? otype : "Dine-In", coupon);
    if (!cart) { send_error(c, 500, "Failed to load cart"); return; }
    send_json_ok(c, cart);
}

void handle_add_cart(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t user;
    auth_authenticate_request(hm, &user);
    char cart_key[96];
    get_cart_key(hm, &user, cart_key, sizeof(cart_key));

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    cJSON *j_pid = cJSON_GetObjectItemCaseSensitive(body, "product_id");
    cJSON *j_qty = cJSON_GetObjectItemCaseSensitive(body, "quantity");
    if (!cJSON_IsNumber(j_pid) || j_pid->valueint <= 0) {
        cJSON_Delete(body); send_error(c, 400, "Valid product_id is required"); return;
    }
    long long pid = (long long)j_pid->valuedouble;
    int add_qty = (cJSON_IsNumber(j_qty) && j_qty->valueint > 0) ? j_qty->valueint : 1;
    const char *otype = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "order_type"));
    const char *coupon = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "coupon"));
    char otype_copy[32] = "Dine-In", coupon_copy[64] = "";
    if (otype && *otype) safe_strcpy(otype_copy, otype, sizeof(otype_copy));
    if (coupon && *coupon) safe_strcpy(coupon_copy, coupon, sizeof(coupon_copy));
    cJSON_Delete(body);

    /* Check product availability and stock */
    sqlite3_stmt *p_stmt = NULL;
    const char *psql =
        "SELECT p.name, p.is_available, COALESCE(i.stock_qty, 0) "
        "FROM products p LEFT JOIN inventory i ON i.product_id = p.id "
        "WHERE p.id = ? LIMIT 1;";
    if (sqlite3_prepare_v2(g_db, psql, -1, &p_stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "DB error"); return;
    }
    sqlite3_bind_int64(p_stmt, 1, pid);
    if (sqlite3_step(p_stmt) != SQLITE_ROW) {
        sqlite3_finalize(p_stmt); send_error(c, 404, "Product not found"); return;
    }
    char pname[128];
    safe_strcpy(pname, (const char *)sqlite3_column_text(p_stmt, 0), sizeof(pname));
    int is_avail = sqlite3_column_int(p_stmt, 1);
    int stock = sqlite3_column_int(p_stmt, 2);
    sqlite3_finalize(p_stmt);

    if (!is_avail || stock <= 0) {
        send_error(c, 409, "This item is currently out of stock or unavailable");
        return;
    }

    int existing_qty = 0;
    sqlite3_stmt *c_stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "SELECT quantity FROM shopping_carts WHERE cart_key = ? AND product_id = ?;", -1, &c_stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(c_stmt, 1, cart_key, -1, SQLITE_STATIC);
        sqlite3_bind_int64(c_stmt, 2, pid);
        if (sqlite3_step(c_stmt) == SQLITE_ROW) {
            existing_qty = sqlite3_column_int(c_stmt, 0);
        }
        sqlite3_finalize(c_stmt);
    }

    int new_qty = existing_qty + add_qty;
    if (new_qty > stock) {
        char msg[200];
        snprintf(msg, sizeof(msg), "Only %d unit(s) of %s available in stock", stock, pname);
        send_error(c, 409, msg);
        return;
    }

    sqlite3_stmt *u_stmt = NULL;
    const char *usql =
        "INSERT INTO shopping_carts (cart_key, customer_id, product_id, quantity, updated_at) "
        "VALUES (?, ?, ?, ?, CURRENT_TIMESTAMP) "
        "ON CONFLICT(cart_key, product_id) DO UPDATE SET quantity = excluded.quantity, updated_at = CURRENT_TIMESTAMP;";
    if (sqlite3_prepare_v2(g_db, usql, -1, &u_stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Failed to update cart"); return;
    }
    sqlite3_bind_text(u_stmt, 1, cart_key, -1, SQLITE_STATIC);
    if (user.authenticated && strcmp(user.role, "customer") == 0) {
        sqlite3_bind_int64(u_stmt, 2, user.user_id);
    } else {
        sqlite3_bind_null(u_stmt, 2);
    }
    sqlite3_bind_int64(u_stmt, 3, pid);
    sqlite3_bind_int(u_stmt, 4, new_qty);
    sqlite3_step(u_stmt);
    sqlite3_finalize(u_stmt);

    cJSON *cart = build_cart_json(cart_key, otype_copy, coupon_copy);
    send_json_ok(c, cart);
}

void handle_update_cart(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t user;
    auth_authenticate_request(hm, &user);
    char cart_key[96];
    get_cart_key(hm, &user, cart_key, sizeof(cart_key));

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    cJSON *j_pid = cJSON_GetObjectItemCaseSensitive(body, "product_id");
    cJSON *j_qty = cJSON_GetObjectItemCaseSensitive(body, "quantity");
    if (!cJSON_IsNumber(j_pid) || j_pid->valueint <= 0 || !cJSON_IsNumber(j_qty)) {
        cJSON_Delete(body); send_error(c, 400, "product_id and quantity are required"); return;
    }
    long long pid = (long long)j_pid->valuedouble;
    int qty = j_qty->valueint;
    const char *otype = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "order_type"));
    const char *coupon = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "coupon"));
    char otype_copy[32] = "Dine-In", coupon_copy[64] = "";
    if (otype && *otype) safe_strcpy(otype_copy, otype, sizeof(otype_copy));
    if (coupon && *coupon) safe_strcpy(coupon_copy, coupon, sizeof(coupon_copy));
    cJSON_Delete(body);

    if (qty <= 0) {
        sqlite3_stmt *d_stmt = NULL;
        if (sqlite3_prepare_v2(g_db, "DELETE FROM shopping_carts WHERE cart_key = ? AND product_id = ?;", -1, &d_stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_text(d_stmt, 1, cart_key, -1, SQLITE_STATIC);
            sqlite3_bind_int64(d_stmt, 2, pid);
            sqlite3_step(d_stmt);
            sqlite3_finalize(d_stmt);
        }
        cJSON *cart = build_cart_json(cart_key, otype_copy, coupon_copy);
        send_json_ok(c, cart);
        return;
    }

    /* Check stock */
    sqlite3_stmt *p_stmt = NULL;
    const char *psql =
        "SELECT p.name, p.is_available, COALESCE(i.stock_qty, 0) "
        "FROM products p LEFT JOIN inventory i ON i.product_id = p.id WHERE p.id = ?;";
    if (sqlite3_prepare_v2(g_db, psql, -1, &p_stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "DB error"); return;
    }
    sqlite3_bind_int64(p_stmt, 1, pid);
    if (sqlite3_step(p_stmt) != SQLITE_ROW) {
        sqlite3_finalize(p_stmt); send_error(c, 404, "Product not found"); return;
    }
    char pname[128];
    safe_strcpy(pname, (const char *)sqlite3_column_text(p_stmt, 0), sizeof(pname));
    int is_avail = sqlite3_column_int(p_stmt, 1);
    int stock = sqlite3_column_int(p_stmt, 2);
    sqlite3_finalize(p_stmt);

    if (!is_avail || stock <= 0) {
        send_error(c, 409, "Product is no longer available"); return;
    }
    if (qty > stock) {
        char msg[200];
        snprintf(msg, sizeof(msg), "Only %d unit(s) of %s available in stock", stock, pname);
        send_error(c, 409, msg);
        return;
    }

    sqlite3_stmt *u_stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "UPDATE shopping_carts SET quantity = ?, updated_at = CURRENT_TIMESTAMP WHERE cart_key = ? AND product_id = ?;", -1, &u_stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int(u_stmt, 1, qty);
        sqlite3_bind_text(u_stmt, 2, cart_key, -1, SQLITE_STATIC);
        sqlite3_bind_int64(u_stmt, 3, pid);
        sqlite3_step(u_stmt);
        sqlite3_finalize(u_stmt);
    }

    cJSON *cart = build_cart_json(cart_key, otype_copy, coupon_copy);
    send_json_ok(c, cart);
}

void handle_remove_cart(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t user;
    auth_authenticate_request(hm, &user);
    char cart_key[96];
    get_cart_key(hm, &user, cart_key, sizeof(cart_key));

    long long pid = 0;
    char pid_buf[32] = {0};
    if (get_query_param(hm, "product_id", pid_buf, sizeof(pid_buf)) == 0) {
        pid = strtoll(pid_buf, NULL, 10);
    } else {
        cJSON *body = parse_json_body(hm);
        if (body) {
            cJSON *j_pid = cJSON_GetObjectItemCaseSensitive(body, "product_id");
            if (cJSON_IsNumber(j_pid)) pid = (long long)j_pid->valuedouble;
            cJSON_Delete(body);
        }
    }

    if (pid <= 0) {
        send_error(c, 400, "product_id is required");
        return;
    }

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "DELETE FROM shopping_carts WHERE cart_key = ? AND product_id = ?;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, cart_key, -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 2, pid);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }

    cJSON *cart = build_cart_json(cart_key, "Dine-In", "");
    send_json_ok(c, cart);
}

void handle_clear_cart(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t user;
    auth_authenticate_request(hm, &user);
    char cart_key[96];
    get_cart_key(hm, &user, cart_key, sizeof(cart_key));

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "DELETE FROM shopping_carts WHERE cart_key = ?;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, cart_key, -1, SQLITE_STATIC);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }

    cJSON *cart = build_cart_json(cart_key, "Dine-In", "");
    send_json_ok(c, cart);
}
