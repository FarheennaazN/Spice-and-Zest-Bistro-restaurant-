#include "server.h"
#include "database.h"
#include "crypto_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <io.h>
#define F_OK 0
#define access _access
#else
#include <unistd.h>
#endif

app_config_t g_config;

static void init_config(void) {
    memset(&g_config, 0, sizeof(g_config));

    const char *env_port = getenv("PORT");
    safe_strcpy(g_config.port, (env_port && *env_port) ? env_port : "8080", sizeof(g_config.port));

    /* Auto-detect whether running from project root or backend/ subdirectory */
    int from_backend = (access("../frontend/index.html", F_OK) == 0);

    const char *env_db = getenv("DB_PATH");
    if (env_db && *env_db) {
        safe_strcpy(g_config.db_path, env_db, sizeof(g_config.db_path));
    } else {
        safe_strcpy(g_config.db_path, from_backend ? "../database/restaurant.db" : "database/restaurant.db", sizeof(g_config.db_path));
    }

    const char *env_fe = getenv("FRONTEND_DIR");
    if (env_fe && *env_fe) {
        safe_strcpy(g_config.frontend_dir, env_fe, sizeof(g_config.frontend_dir));
    } else {
        safe_strcpy(g_config.frontend_dir, from_backend ? "../frontend" : "frontend", sizeof(g_config.frontend_dir));
    }

    const char *env_up = getenv("UPLOADS_DIR");
    if (env_up && *env_up) {
        safe_strcpy(g_config.uploads_dir, env_up, sizeof(g_config.uploads_dir));
    } else {
        safe_strcpy(g_config.uploads_dir, from_backend ? "../uploads" : "uploads", sizeof(g_config.uploads_dir));
    }

    /* Ensure uploads/food and database directories exist */
    char food_dir[600];
    snprintf(food_dir, sizeof(food_dir), "%s/food", g_config.uploads_dir);
    ensure_dir_exists(food_dir);
    ensure_dir_exists(from_backend ? "../database" : "database");

    const char *env_secret = getenv("GATEWAY_SECRET");
    if (env_secret && *env_secret) {
        safe_strcpy(g_config.gateway_secret, env_secret, sizeof(g_config.gateway_secret));
    } else {
        /* Ephemeral random fallback if not provided in env */
        generate_random_token(g_config.gateway_secret, 64);
    }

    const char *rzp_id = getenv("RAZORPAY_KEY_ID");
    const char *rzp_sec = getenv("RAZORPAY_KEY_SECRET");
    if (rzp_id) safe_strcpy(g_config.razorpay_key_id, rzp_id, sizeof(g_config.razorpay_key_id));
    if (rzp_sec) safe_strcpy(g_config.razorpay_key_secret, rzp_sec, sizeof(g_config.razorpay_key_secret));
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    init_config();

    if (db_init(g_config.db_path) != 0) {
        fprintf(stderr, "Database initialization failed.\n");
        return 1;
    }

    int rc = server_start();
    db_close();
    return rc == 0 ? 0 : 1;
}
