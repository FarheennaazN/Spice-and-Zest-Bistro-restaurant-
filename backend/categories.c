#include "server.h"
#include "database.h"
#include "crypto_util.h"
#include <stdio.h>
#include <string.h>

void handle_get_categories(struct mg_connection *c, struct mg_http_message *hm) {
    (void)hm;
    const char *sql =
        "SELECT c.id, c.name, c.slug, c.icon, c.is_default, c.sort_order, "
        "       COUNT(p.id) AS product_count "
        "FROM categories c "
        "LEFT JOIN products p ON p.category_id = c.id "
        "GROUP BY c.id "
        "ORDER BY c.sort_order ASC, c.id ASC;";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Failed to query categories");
        return;
    }

    cJSON *arr = cJSON_CreateArray();
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        cJSON *obj = cJSON_CreateObject();
        cJSON_AddNumberToObject(obj, "id", (double)sqlite3_column_int64(stmt, 0));
        cJSON_AddStringToObject(obj, "name", (const char *)sqlite3_column_text(stmt, 1));
        cJSON_AddStringToObject(obj, "slug", (const char *)sqlite3_column_text(stmt, 2));
        const char *icon = (const char *)sqlite3_column_text(stmt, 3);
        cJSON_AddStringToObject(obj, "icon", icon ? icon : "bi-tag");
        cJSON_AddBoolToObject(obj, "is_default", sqlite3_column_int(stmt, 4) != 0);
        cJSON_AddNumberToObject(obj, "sort_order", sqlite3_column_int(stmt, 5));
        cJSON_AddNumberToObject(obj, "product_count", sqlite3_column_int(stmt, 6));
        cJSON_AddItemToArray(arr, obj);
    }
    sqlite3_finalize(stmt);
    send_json_ok(c, arr);
}

void handle_create_category(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "name"));
    const char *icon = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "icon"));

    if (!name || strlen(name) < 2 || strlen(name) > 60) {
        cJSON_Delete(body);
        send_error(c, 400, "Category name must be between 2 and 60 characters");
        return;
    }

    char slug[128];
    slugify(name, slug, sizeof(slug));
    if (slug[0] == '\0') {
        cJSON_Delete(body);
        send_error(c, 400, "Category name must contain alphanumeric characters");
        return;
    }

    const char *sql = "INSERT INTO categories (name, slug, icon, is_default, sort_order) VALUES (?, ?, ?, 0, 50);";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        cJSON_Delete(body);
        send_error(c, 500, "Database error");
        return;
    }

    sqlite3_bind_text(stmt, 1, name, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, slug, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, (icon && *icon) ? icon : "bi-tag", -1, SQLITE_STATIC);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        cJSON_Delete(body);
        send_error(c, 409, "Category already exists");
        return;
    }

    long long id = sqlite3_last_insert_rowid(g_db);
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "id", (double)id);
    cJSON_AddStringToObject(obj, "name", name);
    cJSON_AddStringToObject(obj, "slug", slug);
    cJSON_AddStringToObject(obj, "icon", (icon && *icon) ? icon : "bi-tag");
    cJSON_AddBoolToObject(obj, "is_default", 0);

    cJSON_Delete(body);
    ws_broadcast_event("catalog_updated", obj);
    send_json_ok(c, obj);
}
