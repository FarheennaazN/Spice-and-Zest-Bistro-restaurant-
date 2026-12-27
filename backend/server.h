#ifndef SERVER_H
#define SERVER_H

#include "third_party/mongoose.h"
#include "third_party/cJSON.h"

typedef struct {
    int authenticated;
    long long user_id;
    char role[16];      /* "admin" or "customer" */
    char name[128];
    char email[128];
    char token[128];
} auth_user_t;

typedef struct {
    char port[16];
    char db_path[512];
    char frontend_dir[512];
    char uploads_dir[512];
    char gateway_secret[128];
    char razorpay_key_id[128];
    char razorpay_key_secret[128];
    char resend_api_key[256];
    char brevo_api_key[256];
    char sendgrid_api_key[256];
    char smtp_url[256];
    char smtp_user[128];
    char smtp_pass[256];
    char email_from[256];
    char public_base_url[256];
    int tz_offset_min;
} app_config_t;

extern app_config_t g_config;
extern struct mg_mgr g_mgr;

/* HTTP Response Helpers */
void send_json(struct mg_connection *c, int status, cJSON *json_obj);
void send_json_ok(struct mg_connection *c, cJSON *data);
void send_error(struct mg_connection *c, int status, const char *message);
cJSON *parse_json_body(struct mg_http_message *hm);

/* Auth & Request Helpers */
int auth_authenticate_request(struct mg_http_message *hm, auth_user_t *user_out);
int require_auth(struct mg_connection *c, struct mg_http_message *hm, auth_user_t *user_out);
int require_admin(struct mg_connection *c, struct mg_http_message *hm, auth_user_t *user_out);
void get_cart_key(struct mg_http_message *hm, const auth_user_t *user, char *out, size_t out_size);
int get_query_param(struct mg_http_message *hm, const char *name, char *out, size_t out_size);
int parse_positive_ll(const char *s, size_t len, long long *out);

/* WebSocket broadcast for live orders & updates */
void ws_broadcast_event(const char *event_type, cJSON *data);

/* Server lifecycle */
int server_start(void);

/* Module Route Handlers */
/* auth.c */
void handle_register(struct mg_connection *c, struct mg_http_message *hm);
void handle_login(struct mg_connection *c, struct mg_http_message *hm);
void handle_logout(struct mg_connection *c, struct mg_http_message *hm);
void handle_me(struct mg_connection *c, struct mg_http_message *hm);

/* categories.c */
void handle_get_categories(struct mg_connection *c, struct mg_http_message *hm);
void handle_create_category(struct mg_connection *c, struct mg_http_message *hm);

/* products.c */
void handle_get_products(struct mg_connection *c, struct mg_http_message *hm);
void handle_get_product(struct mg_connection *c, struct mg_http_message *hm, long long id);
void handle_create_product(struct mg_connection *c, struct mg_http_message *hm);
void handle_update_product(struct mg_connection *c, struct mg_http_message *hm, long long id);
void handle_delete_product(struct mg_connection *c, struct mg_http_message *hm, long long id);
void handle_upload_image(struct mg_connection *c, struct mg_http_message *hm);

/* inventory.c */
void handle_get_inventory(struct mg_connection *c, struct mg_http_message *hm);
void handle_update_inventory(struct mg_connection *c, struct mg_http_message *hm, long long product_id);

/* cart.c */
void handle_get_cart(struct mg_connection *c, struct mg_http_message *hm);
void handle_add_cart(struct mg_connection *c, struct mg_http_message *hm);
void handle_update_cart(struct mg_connection *c, struct mg_http_message *hm);
void handle_remove_cart(struct mg_connection *c, struct mg_http_message *hm);
void handle_clear_cart(struct mg_connection *c, struct mg_http_message *hm);

/* orders.c */
void handle_create_order(struct mg_connection *c, struct mg_http_message *hm);
void handle_get_orders(struct mg_connection *c, struct mg_http_message *hm);
void handle_get_order(struct mg_connection *c, struct mg_http_message *hm, const char *id_or_code);
void handle_update_order_status(struct mg_connection *c, struct mg_http_message *hm, const char *id_or_code);

/* billing.c */
void handle_get_bill(struct mg_connection *c, struct mg_http_message *hm, const char *order_id_or_code);
void handle_get_bill_pdf(struct mg_connection *c, struct mg_http_message *hm, const char *order_id_or_code);

/* payments.c */
void handle_payment_create(struct mg_connection *c, struct mg_http_message *hm);
void handle_payment_verify(struct mg_connection *c, struct mg_http_message *hm);
void handle_payment_sandbox_approve(struct mg_connection *c, struct mg_http_message *hm);
void handle_payment_confirm_offline(struct mg_connection *c, struct mg_http_message *hm);
void handle_payment_get(struct mg_connection *c, struct mg_http_message *hm, const char *order_id_or_code);
void handle_payment_qr_svg(struct mg_connection *c, struct mg_http_message *hm, const char *tx_ref);
void handle_qr_svg_text(struct mg_connection *c, struct mg_http_message *hm);

/* admin.c */
void handle_get_restaurant(struct mg_connection *c, struct mg_http_message *hm);
void handle_update_restaurant(struct mg_connection *c, struct mg_http_message *hm);
void handle_admin_stats(struct mg_connection *c, struct mg_http_message *hm);
void handle_admin_sales_report(struct mg_connection *c, struct mg_http_message *hm);
void handle_admin_network(struct mg_connection *c, struct mg_http_message *hm);

/* donations.c */
void handle_admin_get_ngos(struct mg_connection *c, struct mg_http_message *hm);
void handle_admin_create_ngo(struct mg_connection *c, struct mg_http_message *hm);
void handle_admin_update_ngo(struct mg_connection *c, struct mg_http_message *hm, long long id);
void handle_admin_delete_ngo(struct mg_connection *c, struct mg_http_message *hm, long long id);
void handle_admin_get_donations(struct mg_connection *c, struct mg_http_message *hm);
void handle_admin_create_donation(struct mg_connection *c, struct mg_http_message *hm);
void handle_admin_update_donation_status(struct mg_connection *c, struct mg_http_message *hm, long long id);
void handle_donation_claim_get(struct mg_connection *c, struct mg_http_message *hm);
void handle_donation_claim_post(struct mg_connection *c, struct mg_http_message *hm);

#endif /* SERVER_H */
