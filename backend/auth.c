#include "server.h"
#include "database.h"
#include "crypto_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int extract_bearer_token(struct mg_http_message *hm, char *out, size_t out_size) {
    struct mg_str *hdr = mg_http_get_header(hm, "Authorization");
    if (hdr && hdr->len > 7 && strncmp(hdr->buf, "Bearer ", 7) == 0) {
        size_t len = hdr->len - 7;
        if (len >= out_size) len = out_size - 1;
        memcpy(out, hdr->buf + 7, len);
        out[len] = '\0';
        return 0;
    }
    return -1;
}

int auth_authenticate_request(struct mg_http_message *hm, auth_user_t *user_out) {
    if (!user_out) return 0;
    memset(user_out, 0, sizeof(*user_out));

    char token[128];
    if (extract_bearer_token(hm, token, sizeof(token)) != 0) {
        return 0;
    }

    const char *sql =
        "SELECT user_id, role, user_name, user_email, expires_at "
        "FROM sessions WHERE token = ? LIMIT 1;";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) return 0;

    sqlite3_bind_text(stmt, 1, token, -1, SQLITE_STATIC);
    int valid = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        long long exp = sqlite3_column_int64(stmt, 4);
        if (exp > (long long)time(NULL)) {
            user_out->authenticated = 1;
            user_out->user_id = sqlite3_column_int64(stmt, 0);
            safe_strcpy(user_out->role, (const char *)sqlite3_column_text(stmt, 1), sizeof(user_out->role));
            safe_strcpy(user_out->name, (const char *)sqlite3_column_text(stmt, 2), sizeof(user_out->name));
            safe_strcpy(user_out->email, (const char *)sqlite3_column_text(stmt, 3), sizeof(user_out->email));
            safe_strcpy(user_out->token, token, sizeof(user_out->token));
            valid = 1;
        }
    }
    sqlite3_finalize(stmt);
    return valid;
}

static int create_session(long long user_id, const char *role, const char *name, const char *email, char *token_out, size_t token_size) {
    if (token_size < 65) return -1;
    if (generate_random_token(token_out, 64) != 0) return -1;

    long long expires_at = (long long)time(NULL) + 7LL * 24 * 3600;
    const char *sql =
        "INSERT INTO sessions (token, user_id, role, user_name, user_email, expires_at) "
        "VALUES (?, ?, ?, ?, ?, ?);";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) return -1;

    sqlite3_bind_text(stmt, 1, token_out, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 2, user_id);
    sqlite3_bind_text(stmt, 3, role, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 4, name, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 5, email, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 6, expires_at);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE ? 0 : -1;
}

static int is_valid_email(const char *email) {
    if (!email || strlen(email) < 5 || strlen(email) > 120) return 0;
    const char *at = strchr(email, '@');
    if (!at || at == email) return 0;
    const char *dot = strchr(at, '.');
    return (dot && dot > at + 1 && dot[1] != '\0');
}

void handle_register(struct mg_connection *c, struct mg_http_message *hm) {
    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "name"));
    const char *email = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "email"));
    const char *password = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "password"));
    const char *mobile = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "mobile"));
    const char *role = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "role"));
    const char *restaurant_name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "restaurant_name"));

    if (!role || !*role) role = "customer";

    if (!name || strlen(name) < 2) {
        cJSON_Delete(body); send_error(c, 400, "Name must be at least 2 characters"); return;
    }
    if (!is_valid_email(email)) {
        cJSON_Delete(body); send_error(c, 400, "Please provide a valid email address"); return;
    }
    if (!password || strlen(password) < 6) {
        cJSON_Delete(body); send_error(c, 400, "Password must be at least 6 characters"); return;
    }
    if (strcmp(role, "customer") != 0 && strcmp(role, "admin") != 0) {
        cJSON_Delete(body); send_error(c, 400, "Role must be customer or admin"); return;
    }
    if (strcmp(role, "customer") == 0 && (!mobile || strlen(mobile) < 8)) {
        cJSON_Delete(body); send_error(c, 400, "Please provide a valid mobile number"); return;
    }

    char pw_hash[256];
    if (hash_password(password, pw_hash, sizeof(pw_hash)) != 0) {
        cJSON_Delete(body); send_error(c, 500, "Failed to hash password"); return;
    }

    long long new_id = 0;
    sqlite3_stmt *stmt = NULL;

    if (strcmp(role, "admin") == 0) {
        const char *sql = "INSERT INTO admin_users (name, email, password_hash) VALUES (?, ?, ?);";
        if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
            cJSON_Delete(body); send_error(c, 500, "Database error"); return;
        }
        sqlite3_bind_text(stmt, 1, name, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, email, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 3, pw_hash, -1, SQLITE_STATIC);
        int rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        if (rc != SQLITE_DONE) {
            cJSON_Delete(body);
            send_error(c, 409, "An admin account with this email already exists");
            return;
        }
        new_id = sqlite3_last_insert_rowid(g_db);

        if (restaurant_name && strlen(restaurant_name) >= 2) {
            sqlite3_stmt *rstmt = NULL;
            if (sqlite3_prepare_v2(g_db, "UPDATE restaurants SET name = ?, email = ? WHERE id = 1;", -1, &rstmt, NULL) == SQLITE_OK) {
                sqlite3_bind_text(rstmt, 1, restaurant_name, -1, SQLITE_STATIC);
                sqlite3_bind_text(rstmt, 2, email, -1, SQLITE_STATIC);
                sqlite3_step(rstmt);
                sqlite3_finalize(rstmt);
            }
        }
    } else {
        const char *sql = "INSERT INTO customers (name, email, mobile, password_hash) VALUES (?, ?, ?, ?);";
        if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
            cJSON_Delete(body); send_error(c, 500, "Database error"); return;
        }
        sqlite3_bind_text(stmt, 1, name, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, email, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 3, mobile, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 4, pw_hash, -1, SQLITE_STATIC);
        int rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        if (rc != SQLITE_DONE) {
            cJSON_Delete(body);
            send_error(c, 409, "A customer account with this email already exists");
            return;
        }
        new_id = sqlite3_last_insert_rowid(g_db);
    }

    char token[128];
    if (create_session(new_id, role, name, email, token, sizeof(token)) != 0) {
        cJSON_Delete(body); send_error(c, 500, "Session creation failed"); return;
    }

    cJSON *data = cJSON_CreateObject();
    cJSON_AddStringToObject(data, "token", token);
    cJSON *user = cJSON_CreateObject();
    cJSON_AddNumberToObject(user, "id", (double)new_id);
    cJSON_AddStringToObject(user, "name", name);
    cJSON_AddStringToObject(user, "email", email);
    cJSON_AddStringToObject(user, "role", role);
    if (mobile && *mobile) cJSON_AddStringToObject(user, "mobile", mobile);
    cJSON_AddItemToObject(data, "user", user);

    cJSON_Delete(body);
    send_json_ok(c, data);
}

void handle_login(struct mg_connection *c, struct mg_http_message *hm) {
    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    const char *email = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "email"));
    const char *password = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "password"));
    const char *role = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "role"));

    if (!email || !password) {
        cJSON_Delete(body); send_error(c, 400, "Email and password are required"); return;
    }

    long long uid = 0;
    char uname[128] = {0}, umobile[32] = {0}, uhash[256] = {0};
    char found_role[16] = {0};
    int found = 0;

    if (!role || !*role || strcmp(role, "admin") == 0) {
        sqlite3_stmt *stmt = NULL;
        if (sqlite3_prepare_v2(g_db, "SELECT id, name, password_hash FROM admin_users WHERE email = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, email, -1, SQLITE_STATIC);
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                uid = sqlite3_column_int64(stmt, 0);
                safe_strcpy(uname, (const char *)sqlite3_column_text(stmt, 1), sizeof(uname));
                safe_strcpy(uhash, (const char *)sqlite3_column_text(stmt, 2), sizeof(uhash));
                safe_strcpy(found_role, "admin", sizeof(found_role));
                found = 1;
            }
            sqlite3_finalize(stmt);
        }
    }

    if (!found && (!role || !*role || strcmp(role, "customer") == 0)) {
        sqlite3_stmt *stmt = NULL;
        if (sqlite3_prepare_v2(g_db, "SELECT id, name, mobile, password_hash FROM customers WHERE email = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, email, -1, SQLITE_STATIC);
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                uid = sqlite3_column_int64(stmt, 0);
                safe_strcpy(uname, (const char *)sqlite3_column_text(stmt, 1), sizeof(uname));
                safe_strcpy(umobile, (const char *)sqlite3_column_text(stmt, 2), sizeof(umobile));
                safe_strcpy(uhash, (const char *)sqlite3_column_text(stmt, 3), sizeof(uhash));
                safe_strcpy(found_role, "customer", sizeof(found_role));
                found = 1;
            }
            sqlite3_finalize(stmt);
        }
    }

    if (!found || !verify_password(password, uhash)) {
        cJSON_Delete(body);
        send_error(c, 401, "Invalid email or password");
        return;
    }

    char token[128];
    if (create_session(uid, found_role, uname, email, token, sizeof(token)) != 0) {
        cJSON_Delete(body); send_error(c, 500, "Failed to create session"); return;
    }

    /* Merge any guest cart items into customer cart on login */
    if (strcmp(found_role, "customer") == 0) {
        struct mg_str *hdr = mg_http_get_header(hm, "X-Cart-Key");
        if (hdr && hdr->len > 0 && hdr->len < 64) {
            char raw[65], guest_key[80], cust_key[40];
            memcpy(raw, hdr->buf, hdr->len);
            raw[hdr->len] = '\0';
            snprintf(guest_key, sizeof(guest_key), "sess_%s", raw);
            snprintf(cust_key, sizeof(cust_key), "cust_%lld", uid);
            sqlite3_stmt *mstmt = NULL;
            const char *msql =
                "INSERT INTO shopping_carts (cart_key, customer_id, product_id, quantity) "
                "SELECT ?, ?, product_id, quantity FROM shopping_carts WHERE cart_key = ? "
                "ON CONFLICT(cart_key, product_id) DO UPDATE SET quantity = quantity + excluded.quantity;";
            if (sqlite3_prepare_v2(g_db, msql, -1, &mstmt, NULL) == SQLITE_OK) {
                sqlite3_bind_text(mstmt, 1, cust_key, -1, SQLITE_STATIC);
                sqlite3_bind_int64(mstmt, 2, uid);
                sqlite3_bind_text(mstmt, 3, guest_key, -1, SQLITE_STATIC);
                sqlite3_step(mstmt);
                sqlite3_finalize(mstmt);
            }
            sqlite3_stmt *dstmt = NULL;
            if (sqlite3_prepare_v2(g_db, "DELETE FROM shopping_carts WHERE cart_key = ?;", -1, &dstmt, NULL) == SQLITE_OK) {
                sqlite3_bind_text(dstmt, 1, guest_key, -1, SQLITE_STATIC);
                sqlite3_step(dstmt);
                sqlite3_finalize(dstmt);
            }
        }
    }

    cJSON *data = cJSON_CreateObject();
    cJSON_AddStringToObject(data, "token", token);
    cJSON *user = cJSON_CreateObject();
    cJSON_AddNumberToObject(user, "id", (double)uid);
    cJSON_AddStringToObject(user, "name", uname);
    cJSON_AddStringToObject(user, "email", email);
    cJSON_AddStringToObject(user, "role", found_role);
    if (umobile[0]) cJSON_AddStringToObject(user, "mobile", umobile);
    cJSON_AddItemToObject(data, "user", user);

    cJSON_Delete(body);
    send_json_ok(c, data);
}

void handle_logout(struct mg_connection *c, struct mg_http_message *hm) {
    char token[128];
    if (extract_bearer_token(hm, token, sizeof(token)) == 0) {
        sqlite3_stmt *stmt = NULL;
        if (sqlite3_prepare_v2(g_db, "DELETE FROM sessions WHERE token = ?;", -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, token, -1, SQLITE_STATIC);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
    }
    cJSON *data = cJSON_CreateObject();
    cJSON_AddStringToObject(data, "message", "Logged out successfully");
    send_json_ok(c, data);
}

void handle_me(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t user;
    if (!require_auth(c, hm, &user)) return;

    cJSON *data = cJSON_CreateObject();
    cJSON_AddNumberToObject(data, "id", (double)user.user_id);
    cJSON_AddStringToObject(data, "name", user.name);
    cJSON_AddStringToObject(data, "email", user.email);
    cJSON_AddStringToObject(data, "role", user.role);

    if (strcmp(user.role, "customer") == 0) {
        sqlite3_stmt *stmt = NULL;
        if (sqlite3_prepare_v2(g_db, "SELECT mobile FROM customers WHERE id = ?;", -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, user.user_id);
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                const char *mob = (const char *)sqlite3_column_text(stmt, 0);
                if (mob) cJSON_AddStringToObject(data, "mobile", mob);
            }
            sqlite3_finalize(stmt);
        }
    }
    send_json_ok(c, data);
}
