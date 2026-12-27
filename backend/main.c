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

    const char *v = NULL;
    if ((v = getenv("RESEND_API_KEY")) && *v) safe_strcpy(g_config.resend_api_key, v, sizeof(g_config.resend_api_key));
    if ((v = getenv("BREVO_API_KEY")) && *v) safe_strcpy(g_config.brevo_api_key, v, sizeof(g_config.brevo_api_key));
    if ((v = getenv("SENDGRID_API_KEY")) && *v) safe_strcpy(g_config.sendgrid_api_key, v, sizeof(g_config.sendgrid_api_key));
    if ((v = getenv("SMTP_URL")) && *v) safe_strcpy(g_config.smtp_url, v, sizeof(g_config.smtp_url));
    if ((v = getenv("SMTP_USER")) && *v) safe_strcpy(g_config.smtp_user, v, sizeof(g_config.smtp_user));
    if ((v = getenv("SMTP_PASS")) && *v) safe_strcpy(g_config.smtp_pass, v, sizeof(g_config.smtp_pass));
    if ((v = getenv("EMAIL_FROM")) && *v) {
        safe_strcpy(g_config.email_from, v, sizeof(g_config.email_from));
    } else {
        safe_strcpy(g_config.email_from, "Spice & Zest Bistro <onboarding@resend.dev>", sizeof(g_config.email_from));
    }
    if ((v = getenv("PUBLIC_BASE_URL")) && *v) {
        safe_strcpy(g_config.public_base_url, v, sizeof(g_config.public_base_url));
    } else if ((v = getenv("RENDER_EXTERNAL_URL")) && *v) {
        safe_strcpy(g_config.public_base_url, v, sizeof(g_config.public_base_url));
    }
    const char *tz_off = getenv("TZ_OFFSET_MINUTES");
    g_config.tz_offset_min = (tz_off && *tz_off) ? atoi(tz_off) : 330; /* Default IST (+05:30) */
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
