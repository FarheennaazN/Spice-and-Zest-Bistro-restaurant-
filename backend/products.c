#include "server.h"
#include "database.h"
#include "crypto_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static cJSON *product_row_to_json(sqlite3_stmt *stmt) {
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "id", (double)sqlite3_column_int64(stmt, 0));
    cJSON_AddNumberToObject(obj, "category_id", (double)sqlite3_column_int64(stmt, 1));
    const char *cat_name = (const char *)sqlite3_column_text(stmt, 2);
    cJSON_AddStringToObject(obj, "category_name", cat_name ? cat_name : "");
    cJSON_AddStringToObject(obj, "name", (const char *)sqlite3_column_text(stmt, 3));
    const char *desc = (const char *)sqlite3_column_text(stmt, 4);
    cJSON_AddStringToObject(obj, "description", desc ? desc : "");
    cJSON_AddNumberToObject(obj, "price", sqlite3_column_double(stmt, 5));
    cJSON_AddBoolToObject(obj, "is_veg", sqlite3_column_int(stmt, 6) != 0);
    cJSON_AddBoolToObject(obj, "is_featured", sqlite3_column_int(stmt, 7) != 0);
    int is_avail_flag = sqlite3_column_int(stmt, 8);
    int stock_qty = sqlite3_column_int(stmt, 9);
    int effective_available = (is_avail_flag != 0 && stock_qty > 0);
    cJSON_AddBoolToObject(obj, "is_available", effective_available);
    cJSON_AddBoolToObject(obj, "admin_enabled", is_avail_flag != 0);
    cJSON_AddNumberToObject(obj, "stock_qty", stock_qty);
    cJSON_AddNumberToObject(obj, "low_stock_threshold", sqlite3_column_int(stmt, 10));
    const char *img = (const char *)sqlite3_column_text(stmt, 11);
    cJSON_AddStringToObject(obj, "image_url", (img && *img) ? img : "/images/food-snacks.svg");
    return obj;
}

void handle_get_products(struct mg_connection *c, struct mg_http_message *hm) {
    char cat_buf[32] = {0}, search_buf[128] = {0}, veg_buf[16] = {0}, feat_buf[16] = {0}, inc_buf[16] = {0};
    get_query_param(hm, "category_id", cat_buf, sizeof(cat_buf));
    get_query_param(hm, "search", search_buf, sizeof(search_buf));
    get_query_param(hm, "veg", veg_buf, sizeof(veg_buf));
    get_query_param(hm, "featured", feat_buf, sizeof(feat_buf));
    get_query_param(hm, "include_unavailable", inc_buf, sizeof(inc_buf));

    const char *sql =
        "SELECT p.id, p.category_id, c.name, p.name, p.description, p.price, "
        "       p.is_veg, p.is_featured, p.is_available, "
        "       COALESCE(i.stock_qty, 0), COALESCE(i.low_stock_threshold, 5), p.primary_image_url "
        "FROM products p "
        "JOIN categories c ON c.id = p.category_id "
        "LEFT JOIN inventory i ON i.product_id = p.id "
        "WHERE (?1 = 0 OR p.category_id = ?1) "
        "  AND (?2 = '' OR LOWER(p.name) LIKE LOWER('%' || ?2 || '%') OR LOWER(p.description) LIKE LOWER('%' || ?2 || '%') OR LOWER(c.name) LIKE LOWER('%' || ?2 || '%')) "
        "  AND (?3 = -1 OR p.is_veg = ?3) "
        "  AND (?4 = 0 OR p.is_featured = 1) "
        "  AND (?5 = 1 OR (p.is_available = 1 AND COALESCE(i.stock_qty, 0) > 0)) "
        "ORDER BY p.is_featured DESC, p.id DESC;";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Failed to query products");
        return;
    }

    long long cat_id = cat_buf[0] ? strtoll(cat_buf, NULL, 10) : 0;
    int veg_filter = -1;
    if (strcmp(veg_buf, "1") == 0 || strcmp(veg_buf, "true") == 0) veg_filter = 1;
    else if (strcmp(veg_buf, "0") == 0 || strcmp(veg_buf, "false") == 0) veg_filter = 0;
    int feat_filter = (strcmp(feat_buf, "1") == 0 || strcmp(feat_buf, "true") == 0) ? 1 : 0;
    int include_unavail = (strcmp(inc_buf, "1") == 0 || strcmp(inc_buf, "true") == 0) ? 1 : 0;

    sqlite3_bind_int64(stmt, 1, cat_id);
    sqlite3_bind_text(stmt, 2, search_buf, -1, SQLITE_STATIC);
    sqlite3_bind_int(stmt, 3, veg_filter);
    sqlite3_bind_int(stmt, 4, feat_filter);
    sqlite3_bind_int(stmt, 5, include_unavail);

    cJSON *arr = cJSON_CreateArray();
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        cJSON_AddItemToArray(arr, product_row_to_json(stmt));
    }
    sqlite3_finalize(stmt);
    send_json_ok(c, arr);
}

void handle_get_product(struct mg_connection *c, struct mg_http_message *hm, long long id) {
    (void)hm;
    const char *sql =
        "SELECT p.id, p.category_id, c.name, p.name, p.description, p.price, "
        "       p.is_veg, p.is_featured, p.is_available, "
        "       COALESCE(i.stock_qty, 0), COALESCE(i.low_stock_threshold, 5), p.primary_image_url "
        "FROM products p "
        "JOIN categories c ON c.id = p.category_id "
        "LEFT JOIN inventory i ON i.product_id = p.id "
        "WHERE p.id = ? LIMIT 1;";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Database error");
        return;
    }
    sqlite3_bind_int64(stmt, 1, id);
    if (sqlite3_step(stmt) != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        send_error(c, 404, "Product not found");
        return;
    }
    cJSON *obj = product_row_to_json(stmt);
    sqlite3_finalize(stmt);
    send_json_ok(c, obj);
}

void handle_create_product(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "name"));
    const char *desc = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "description"));
    const char *img = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "image_url"));
    cJSON *j_cat = cJSON_GetObjectItemCaseSensitive(body, "category_id");
    cJSON *j_price = cJSON_GetObjectItemCaseSensitive(body, "price");
    cJSON *j_stock = cJSON_GetObjectItemCaseSensitive(body, "stock_qty");
    cJSON *j_veg = cJSON_GetObjectItemCaseSensitive(body, "is_veg");
    cJSON *j_feat = cJSON_GetObjectItemCaseSensitive(body, "is_featured");
    cJSON *j_avail = cJSON_GetObjectItemCaseSensitive(body, "is_available");

    if (!name || strlen(name) < 2) {
        cJSON_Delete(body); send_error(c, 400, "Product name is required"); return;
    }
    if (!cJSON_IsNumber(j_cat) || j_cat->valueint <= 0) {
        cJSON_Delete(body); send_error(c, 400, "Valid category_id is required"); return;
    }
    if (!cJSON_IsNumber(j_price) || j_price->valuedouble < 0) {
        cJSON_Delete(body); send_error(c, 400, "Valid non-negative price is required"); return;
    }

    int stock_qty = cJSON_IsNumber(j_stock) ? j_stock->valueint : 20;
    if (stock_qty < 0) stock_qty = 0;
    int is_veg = (j_veg && cJSON_IsFalse(j_veg)) ? 0 : 1;
    int is_featured = (j_feat && cJSON_IsTrue(j_feat)) ? 1 : 0;
    int is_available = (j_avail && cJSON_IsFalse(j_avail)) ? 0 : 1;
    const char *image_url = (img && *img) ? img : "/images/food-snacks.svg";

    if (db_begin_tx() != 0) {
        cJSON_Delete(body); send_error(c, 500, "Transaction start failed"); return;
    }

    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "INSERT INTO products (category_id, name, description, price, is_veg, is_featured, is_available, primary_image_url) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        db_rollback_tx(); cJSON_Delete(body); send_error(c, 500, "DB prepare failed"); return;
    }
    sqlite3_bind_int64(stmt, 1, (long long)j_cat->valuedouble);
    sqlite3_bind_text(stmt, 2, name, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, desc ? desc : "", -1, SQLITE_STATIC);
    sqlite3_bind_double(stmt, 4, j_price->valuedouble);
    sqlite3_bind_int(stmt, 5, is_veg);
    sqlite3_bind_int(stmt, 6, is_featured);
    sqlite3_bind_int(stmt, 7, is_available);
    sqlite3_bind_text(stmt, 8, image_url, -1, SQLITE_STATIC);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        db_rollback_tx(); cJSON_Delete(body); send_error(c, 400, "Invalid category or product data"); return;
    }

    long long pid = sqlite3_last_insert_rowid(g_db);

    sqlite3_stmt *istmt = NULL;
    if (sqlite3_prepare_v2(g_db, "INSERT INTO inventory (product_id, stock_qty, reserved_qty, low_stock_threshold) VALUES (?, ?, 0, 5);", -1, &istmt, NULL) != SQLITE_OK) {
        db_rollback_tx(); cJSON_Delete(body); send_error(c, 500, "Inventory insert failed"); return;
    }
    sqlite3_bind_int64(istmt, 1, pid);
    sqlite3_bind_int(istmt, 2, stock_qty);
    rc = sqlite3_step(istmt);
    sqlite3_finalize(istmt);
    if (rc != SQLITE_DONE) {
        db_rollback_tx(); cJSON_Delete(body); send_error(c, 500, "Inventory insert failed"); return;
    }

    sqlite3_stmt *mstmt = NULL;
    if (sqlite3_prepare_v2(g_db, "INSERT INTO product_images (product_id, image_url, is_primary) VALUES (?, ?, 1);", -1, &mstmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(mstmt, 1, pid);
        sqlite3_bind_text(mstmt, 2, image_url, -1, SQLITE_STATIC);
        sqlite3_step(mstmt);
        sqlite3_finalize(mstmt);
    }

    db_commit_tx();
    cJSON_Delete(body);

    cJSON *ev = cJSON_CreateObject();
    cJSON_AddNumberToObject(ev, "product_id", (double)pid);
    ws_broadcast_event("catalog_updated", ev);
    cJSON_Delete(ev);

    handle_get_product(c, hm, pid);
}

void handle_update_product(struct mg_connection *c, struct mg_http_message *hm, long long id) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    /* Verify product exists and read current values */
    sqlite3_stmt *qstmt = NULL;
    const char *qsql =
        "SELECT category_id, name, description, price, is_veg, is_featured, is_available, primary_image_url "
        "FROM products WHERE id = ? LIMIT 1;";
    if (sqlite3_prepare_v2(g_db, qsql, -1, &qstmt, NULL) != SQLITE_OK) {
        cJSON_Delete(body); send_error(c, 500, "DB error"); return;
    }
    sqlite3_bind_int64(qstmt, 1, id);
    if (sqlite3_step(qstmt) != SQLITE_ROW) {
        sqlite3_finalize(qstmt); cJSON_Delete(body); send_error(c, 404, "Product not found"); return;
    }

    long long cat_id = sqlite3_column_int64(qstmt, 0);
    char name[256], desc[1024], img[512];
    safe_strcpy(name, (const char *)sqlite3_column_text(qstmt, 1), sizeof(name));
    safe_strcpy(desc, (const char *)sqlite3_column_text(qstmt, 2), sizeof(desc));
    double price = sqlite3_column_double(qstmt, 3);
    int is_veg = sqlite3_column_int(qstmt, 4);
    int is_featured = sqlite3_column_int(qstmt, 5);
    int is_available = sqlite3_column_int(qstmt, 6);
    safe_strcpy(img, (const char *)sqlite3_column_text(qstmt, 7), sizeof(img));
    sqlite3_finalize(qstmt);

    cJSON *v = NULL;
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "category_id")) && cJSON_IsNumber(v)) cat_id = (long long)v->valuedouble;
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "name")) && cJSON_IsString(v) && strlen(v->valuestring) > 0) safe_strcpy(name, v->valuestring, sizeof(name));
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "description")) && cJSON_IsString(v)) safe_strcpy(desc, v->valuestring, sizeof(desc));
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "price")) && cJSON_IsNumber(v) && v->valuedouble >= 0) price = v->valuedouble;
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "is_veg")) && cJSON_IsBool(v)) is_veg = cJSON_IsTrue(v) ? 1 : 0;
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "is_featured")) && cJSON_IsBool(v)) is_featured = cJSON_IsTrue(v) ? 1 : 0;
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "is_available")) && cJSON_IsBool(v)) is_available = cJSON_IsTrue(v) ? 1 : 0;
    if ((v = cJSON_GetObjectItemCaseSensitive(body, "image_url")) && cJSON_IsString(v) && strlen(v->valuestring) > 0) safe_strcpy(img, v->valuestring, sizeof(img));

    const char *usql =
        "UPDATE products SET category_id = ?, name = ?, description = ?, price = ?, "
        "is_veg = ?, is_featured = ?, is_available = ?, primary_image_url = ?, updated_at = CURRENT_TIMESTAMP "
        "WHERE id = ?;";
    sqlite3_stmt *ustmt = NULL;
    if (sqlite3_prepare_v2(g_db, usql, -1, &ustmt, NULL) != SQLITE_OK) {
        cJSON_Delete(body); send_error(c, 500, "DB update prepare failed"); return;
    }
    sqlite3_bind_int64(ustmt, 1, cat_id);
    sqlite3_bind_text(ustmt, 2, name, -1, SQLITE_STATIC);
    sqlite3_bind_text(ustmt, 3, desc, -1, SQLITE_STATIC);
    sqlite3_bind_double(ustmt, 4, price);
    sqlite3_bind_int(ustmt, 5, is_veg);
    sqlite3_bind_int(ustmt, 6, is_featured);
    sqlite3_bind_int(ustmt, 7, is_available);
    sqlite3_bind_text(ustmt, 8, img, -1, SQLITE_STATIC);
    sqlite3_bind_int64(ustmt, 9, id);

    int rc = sqlite3_step(ustmt);
    sqlite3_finalize(ustmt);
    if (rc != SQLITE_DONE) {
        cJSON_Delete(body); send_error(c, 400, "Update failed (check category_id)"); return;
    }

    if ((v = cJSON_GetObjectItemCaseSensitive(body, "stock_qty")) && cJSON_IsNumber(v)) {
        int stock = v->valueint < 0 ? 0 : v->valueint;
        sqlite3_stmt *istmt = NULL;
        if (sqlite3_prepare_v2(g_db, "UPDATE inventory SET stock_qty = ?, updated_at = CURRENT_TIMESTAMP WHERE product_id = ?;", -1, &istmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int(istmt, 1, stock);
            sqlite3_bind_int64(istmt, 2, id);
            sqlite3_step(istmt);
            sqlite3_finalize(istmt);
        }
    }

    cJSON_Delete(body);

    cJSON *ev = cJSON_CreateObject();
    cJSON_AddNumberToObject(ev, "product_id", (double)id);
    ws_broadcast_event("catalog_updated", ev);
    cJSON_Delete(ev);

    handle_get_product(c, hm, id);
}

void handle_delete_product(struct mg_connection *c, struct mg_http_message *hm, long long id) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "DELETE FROM products WHERE id = ?;", -1, &stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Database error"); return;
    }
    sqlite3_bind_int64(stmt, 1, id);
    sqlite3_step(stmt);
    int changes = sqlite3_changes(g_db);
    sqlite3_finalize(stmt);

    if (changes == 0) {
        send_error(c, 404, "Product not found");
        return;
    }

    cJSON *ev = cJSON_CreateObject();
    cJSON_AddNumberToObject(ev, "product_id", (double)id);
    ws_broadcast_event("catalog_updated", ev);
    cJSON_Delete(ev);

    cJSON *data = cJSON_CreateObject();
    cJSON_AddStringToObject(data, "message", "Product deleted");
    cJSON_AddNumberToObject(data, "id", (double)id);
    send_json_ok(c, data);
}

static const char *detect_image_ext(const uint8_t *buf, size_t len) {
    if (len >= 8 && memcmp(buf, "\x89PNG\r\n\x1a\n", 8) == 0) return ".png";
    if (len >= 3 && buf[0] == 0xFF && buf[1] == 0xD8 && buf[2] == 0xFF) return ".jpg";
    if (len >= 6 && (memcmp(buf, "GIF87a", 6) == 0 || memcmp(buf, "GIF89a", 6) == 0)) return ".gif";
    if (len >= 12 && memcmp(buf, "RIFF", 4) == 0 && memcmp(buf + 8, "WEBP", 4) == 0) return ".webp";
    /* Allow clean SVG only if no <script */
    if (len >= 5 && (memcmp(buf, "<svg", 4) == 0 || memcmp(buf, "<?xml", 5) == 0)) {
        return ".svg";
    }
    return NULL;
}

void handle_upload_image(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    struct mg_http_part part;
    size_t ofs = 0;
    int uploaded = 0;
    char saved_url[256] = {0};

    while ((ofs = mg_http_next_multipart(hm->body, ofs, &part)) > 0) {
        if (part.filename.len > 0 && part.body.len > 0) {
            if (part.body.len > 5 * 1024 * 1024) {
                send_error(c, 400, "Image exceeds 5 MB limit");
                return;
            }
            const char *ext = detect_image_ext((const uint8_t *)part.body.buf, part.body.len);
            if (!ext) {
                send_error(c, 400, "Unsupported or invalid image file. Allowed: PNG, JPG, WEBP, GIF, SVG.");
                return;
            }
            if (strcmp(ext, ".svg") == 0) {
                /* Reject SVG containing script tags */
                char *tmp = (char *)malloc(part.body.len + 1);
                if (tmp) {
                    memcpy(tmp, part.body.buf, part.body.len);
                    tmp[part.body.len] = '\0';
                    int bad = (strstr(tmp, "<script") != NULL || strstr(tmp, "onload=") != NULL);
                    free(tmp);
                    if (bad) {
                        send_error(c, 400, "Unsafe SVG content rejected");
                        return;
                    }
                }
            }

            char rand_name[33];
            if (generate_random_token(rand_name, 32) != 0) {
                send_error(c, 500, "Token generation failed");
                return;
            }

            char disk_path[640];
            snprintf(disk_path, sizeof(disk_path), "%s/food/img_%s%s", g_config.uploads_dir, rand_name, ext);
            FILE *fp = fopen(disk_path, "wb");
            if (!fp) {
                send_error(c, 500, "Failed to save uploaded image");
                return;
            }
            size_t written = fwrite(part.body.buf, 1, part.body.len, fp);
            fclose(fp);
            if (written != part.body.len) {
                send_error(c, 500, "Incomplete file write");
                return;
            }

            snprintf(saved_url, sizeof(saved_url), "/uploads/food/img_%s%s", rand_name, ext);
            uploaded = 1;
            break;
        }
    }

    if (!uploaded) {
        send_error(c, 400, "No image file part found in multipart upload");
        return;
    }

    cJSON *data = cJSON_CreateObject();
    cJSON_AddStringToObject(data, "image_url", saved_url);
    send_json_ok(c, data);
}
