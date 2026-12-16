#include "server.h"
#include "database.h"
#include "crypto_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>

static long long resolve_bill_order_id(const char *id_or_code) {
    if (!id_or_code || !*id_or_code) return 0;
    sqlite3_stmt *stmt = NULL;
    long long oid = 0;

    int is_num = 1;
    for (const char *p = id_or_code; *p; p++) {
        if (*p < '0' || *p > '9') { is_num = 0; break; }
    }
    if (is_num) {
        oid = strtoll(id_or_code, NULL, 10);
        if (sqlite3_prepare_v2(g_db, "SELECT id FROM orders WHERE id = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, oid);
            oid = (sqlite3_step(stmt) == SQLITE_ROW) ? sqlite3_column_int64(stmt, 0) : 0;
            sqlite3_finalize(stmt);
        }
        return oid;
    }

    if (sqlite3_prepare_v2(g_db, "SELECT id FROM orders WHERE order_code = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, id_or_code, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) oid = sqlite3_column_int64(stmt, 0);
        sqlite3_finalize(stmt);
    }
    return oid;
}

typedef struct {
    char bill_number[64];
    char order_code[64];
    char generated_at[64];
    char rest_name[128];
    char rest_logo[256];
    char rest_phone[64];
    char rest_email[128];
    char rest_address[256];
    char cust_name[128];
    char cust_mobile[64];
    char order_type[32];
    char table_or_address[256];
    char payment_method[32];
    char payment_status[32];
    char order_status[32];
    double subtotal;
    double tax_amount;
    double delivery_charge;
    double discount_amount;
    double final_amount;
} bill_data_t;

typedef struct {
    char name[128];
    double unit_price;
    int quantity;
    double line_total;
} bill_item_t;

static int load_bill_from_db(long long oid, bill_data_t *b, bill_item_t *items, int max_items, int *item_count) {
    memset(b, 0, sizeof(*b));
    *item_count = 0;

    const char *sql =
        "SELECT COALESCE(b.bill_number, 'INV-' || o.order_code), o.order_code, "
        "       COALESCE(b.generated_at, o.created_at), "
        "       r.name, COALESCE(r.logo_url, '/images/logo.svg'), COALESCE(r.phone, ''), "
        "       COALESCE(r.email, ''), COALESCE(r.address, ''), "
        "       o.customer_name, o.customer_mobile, o.order_type, COALESCE(o.table_or_address, ''), "
        "       o.payment_method, o.payment_status, o.status, "
        "       o.subtotal, o.tax_amount, o.delivery_charge, o.discount_amount, o.total_amount "
        "FROM orders o "
        "LEFT JOIN bills b ON b.order_id = o.id "
        "LEFT JOIN restaurants r ON r.id = 1 "
        "WHERE o.id = ? LIMIT 1;";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_int64(stmt, 1, oid);
    if (sqlite3_step(stmt) != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return -1;
    }

    safe_strcpy(b->bill_number, (const char *)sqlite3_column_text(stmt, 0), sizeof(b->bill_number));
    safe_strcpy(b->order_code, (const char *)sqlite3_column_text(stmt, 1), sizeof(b->order_code));
    safe_strcpy(b->generated_at, (const char *)sqlite3_column_text(stmt, 2), sizeof(b->generated_at));
    safe_strcpy(b->rest_name, (const char *)sqlite3_column_text(stmt, 3), sizeof(b->rest_name));
    safe_strcpy(b->rest_logo, (const char *)sqlite3_column_text(stmt, 4), sizeof(b->rest_logo));
    safe_strcpy(b->rest_phone, (const char *)sqlite3_column_text(stmt, 5), sizeof(b->rest_phone));
    safe_strcpy(b->rest_email, (const char *)sqlite3_column_text(stmt, 6), sizeof(b->rest_email));
    safe_strcpy(b->rest_address, (const char *)sqlite3_column_text(stmt, 7), sizeof(b->rest_address));
    safe_strcpy(b->cust_name, (const char *)sqlite3_column_text(stmt, 8), sizeof(b->cust_name));
    safe_strcpy(b->cust_mobile, (const char *)sqlite3_column_text(stmt, 9), sizeof(b->cust_mobile));
    safe_strcpy(b->order_type, (const char *)sqlite3_column_text(stmt, 10), sizeof(b->order_type));
    safe_strcpy(b->table_or_address, (const char *)sqlite3_column_text(stmt, 11), sizeof(b->table_or_address));
    safe_strcpy(b->payment_method, (const char *)sqlite3_column_text(stmt, 12), sizeof(b->payment_method));
    safe_strcpy(b->payment_status, (const char *)sqlite3_column_text(stmt, 13), sizeof(b->payment_status));
    safe_strcpy(b->order_status, (const char *)sqlite3_column_text(stmt, 14), sizeof(b->order_status));
    b->subtotal = sqlite3_column_double(stmt, 15);
    b->tax_amount = sqlite3_column_double(stmt, 16);
    b->delivery_charge = sqlite3_column_double(stmt, 17);
    b->discount_amount = sqlite3_column_double(stmt, 18);
    b->final_amount = sqlite3_column_double(stmt, 19);
    sqlite3_finalize(stmt);

    sqlite3_stmt *istmt = NULL;
    const char *isql =
        "SELECT product_name, unit_price, quantity, line_total "
        "FROM order_items WHERE order_id = ? ORDER BY id ASC;";
    if (sqlite3_prepare_v2(g_db, isql, -1, &istmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(istmt, 1, oid);
        while (sqlite3_step(istmt) == SQLITE_ROW && *item_count < max_items) {
            bill_item_t *it = &items[*item_count];
            safe_strcpy(it->name, (const char *)sqlite3_column_text(istmt, 0), sizeof(it->name));
            it->unit_price = sqlite3_column_double(istmt, 1);
            it->quantity = sqlite3_column_int(istmt, 2);
            it->line_total = sqlite3_column_double(istmt, 3);
            (*item_count)++;
        }
        sqlite3_finalize(istmt);
    }
    return 0;
}

void handle_get_bill(struct mg_connection *c, struct mg_http_message *hm, const char *order_id_or_code) {
    (void)hm;
    long long oid = resolve_bill_order_id(order_id_or_code);
    if (oid <= 0) { send_error(c, 404, "Order not found"); return; }

    bill_data_t b;
    bill_item_t items[64];
    int count = 0;
    if (load_bill_from_db(oid, &b, items, 64, &count) != 0) {
        send_error(c, 404, "Bill not found"); return;
    }

    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "order_id", (double)oid);
    cJSON_AddStringToObject(obj, "bill_number", b.bill_number);
    cJSON_AddStringToObject(obj, "order_code", b.order_code);
    cJSON_AddStringToObject(obj, "generated_at", b.generated_at);
    cJSON_AddStringToObject(obj, "restaurant_name", b.rest_name);
    cJSON_AddStringToObject(obj, "restaurant_logo", b.rest_logo);
    cJSON_AddStringToObject(obj, "restaurant_phone", b.rest_phone);
    cJSON_AddStringToObject(obj, "restaurant_email", b.rest_email);
    cJSON_AddStringToObject(obj, "restaurant_address", b.rest_address);
    cJSON_AddStringToObject(obj, "customer_name", b.cust_name);
    cJSON_AddStringToObject(obj, "customer_mobile", b.cust_mobile);
    cJSON_AddStringToObject(obj, "order_type", b.order_type);
    cJSON_AddStringToObject(obj, "table_or_address", b.table_or_address);
    cJSON_AddStringToObject(obj, "payment_method", b.payment_method);
    cJSON_AddStringToObject(obj, "payment_status", b.payment_status);
    cJSON_AddStringToObject(obj, "order_status", b.order_status);
    cJSON_AddNumberToObject(obj, "subtotal", b.subtotal);
    cJSON_AddNumberToObject(obj, "tax_amount", b.tax_amount);
    cJSON_AddNumberToObject(obj, "delivery_charge", b.delivery_charge);
    cJSON_AddNumberToObject(obj, "discount_amount", b.discount_amount);
    cJSON_AddNumberToObject(obj, "final_amount", b.final_amount);

    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < count; i++) {
        cJSON *it = cJSON_CreateObject();
        cJSON_AddStringToObject(it, "product_name", items[i].name);
        cJSON_AddNumberToObject(it, "unit_price", items[i].unit_price);
        cJSON_AddNumberToObject(it, "quantity", items[i].quantity);
        cJSON_AddNumberToObject(it, "line_total", items[i].line_total);
        cJSON_AddItemToArray(arr, it);
    }
    cJSON_AddItemToObject(obj, "items", arr);
    send_json_ok(c, obj);
}

/* =========================================================================
 * Pure C PDF 1.4 Bill Generator
 * ========================================================================= */
static void pdf_escape_str(const char *src, char *dst, size_t dst_size) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 3 < dst_size; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '(' || c == ')' || c == '\\') {
            dst[j++] = '\\';
            dst[j++] = (char)c;
        } else if (c >= 32 && c <= 126) {
            dst[j++] = (char)c;
        } else {
            dst[j++] = ' ';
        }
    }
    dst[j] = '\0';
}

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} strbuf_t;

static int sb_ensure(strbuf_t *sb, size_t add) {
    if (sb->len + add + 1 <= sb->cap) return 0;
    size_t new_cap = (sb->cap == 0) ? 8192 : sb->cap * 2;
    while (new_cap < sb->len + add + 1) new_cap *= 2;
    char *nb = (char *)realloc(sb->buf, new_cap);
    if (!nb) return -1;
    sb->buf = nb;
    sb->cap = new_cap;
    return 0;
}

static void sb_append_bytes(strbuf_t *sb, const char *data, size_t len) {
    if (!data || len == 0) return;
    if (sb_ensure(sb, len) != 0) return;
    memcpy(sb->buf + sb->len, data, len);
    sb->len += len;
    sb->buf[sb->len] = '\0';
}

static void sb_append(strbuf_t *sb, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n <= 0) {
        va_end(ap2);
        return;
    }
    size_t add = (size_t)n;
    if (sb_ensure(sb, add) != 0) {
        va_end(ap2);
        return;
    }
    vsnprintf(sb->buf + sb->len, add + 1, fmt, ap2);
    va_end(ap2);
    sb->len += add;
    sb->buf[sb->len] = '\0';
}

static void pdf_draw_text(strbuf_t *stream, const char *font, int size, int x, int y, const char *text) {
    char esc[512];
    pdf_escape_str(text, esc, sizeof(esc));
    sb_append(stream, "BT /%s %d Tf %d %d Td (%s) Tj ET\n", font, size, x, y, esc);
}

static void pdf_draw_line(strbuf_t *stream, int x1, int y1, int x2, int y2) {
    sb_append(stream, "0.8 w 0.75 0.75 0.75 RG %d %d m %d %d l S\n", x1, y1, x2, y2);
}

void handle_get_bill_pdf(struct mg_connection *c, struct mg_http_message *hm, const char *order_id_or_code) {
    (void)hm;
    long long oid = resolve_bill_order_id(order_id_or_code);
    if (oid <= 0) { send_error(c, 404, "Order not found"); return; }

    bill_data_t b;
    bill_item_t items[64];
    int count = 0;
    if (load_bill_from_db(oid, &b, items, 64, &count) != 0) {
        send_error(c, 404, "Bill not found"); return;
    }

    strbuf_t content = {0};
    int y = 780;

    /* Header banner */
    sb_append(&content, "0.91 0.34 0.16 rg 40 745 515 55 re f\n");
    sb_append(&content, "1 1 1 rg\n");
    pdf_draw_text(&content, "F2", 18, 55, 775, b.rest_name);
    pdf_draw_text(&content, "F1", 10, 55, 757, b.rest_address);

    sb_append(&content, "0.1 0.1 0.1 rg\n");
    y = 720;
    pdf_draw_text(&content, "F2", 14, 40, y, "TAX INVOICE / RESTAURANT BILL");
    char buf[256];
    snprintf(buf, sizeof(buf), "Bill No: %s", b.bill_number);
    pdf_draw_text(&content, "F2", 10, 380, y + 2, buf);

    y -= 20;
    snprintf(buf, sizeof(buf), "Phone: %s   |   Email: %s", b.rest_phone, b.rest_email);
    pdf_draw_text(&content, "F1", 9, 40, y, buf);

    y -= 14;
    pdf_draw_line(&content, 40, y, 555, y);

    y -= 20;
    snprintf(buf, sizeof(buf), "Order ID: %s", b.order_code);
    pdf_draw_text(&content, "F2", 10, 40, y, buf);
    snprintf(buf, sizeof(buf), "Date: %s", b.generated_at);
    pdf_draw_text(&content, "F1", 10, 320, y, buf);

    y -= 16;
    snprintf(buf, sizeof(buf), "Customer: %s (%s)", b.cust_name, b.cust_mobile);
    pdf_draw_text(&content, "F1", 10, 40, y, buf);
    snprintf(buf, sizeof(buf), "Type: %s", b.order_type);
    pdf_draw_text(&content, "F1", 10, 320, y, buf);

    if (b.table_or_address[0]) {
        y -= 15;
        snprintf(buf, sizeof(buf), "Table / Address: %s", b.table_or_address);
        pdf_draw_text(&content, "F1", 9, 40, y, buf);
    }

    y -= 16;
    snprintf(buf, sizeof(buf), "Order Status: %s   |   Payment: %s (%s)", b.order_status, b.payment_method, b.payment_status);
    pdf_draw_text(&content, "F2", 9, 40, y, buf);

    /* Table Header */
    y -= 20;
    sb_append(&content, "0.95 0.95 0.96 rg 40 %d 515 22 re f\n", y - 6);
    sb_append(&content, "0.1 0.1 0.1 rg\n");
    pdf_draw_text(&content, "F2", 10, 48, y, "Item Name");
    pdf_draw_text(&content, "F2", 10, 310, y, "Price");
    pdf_draw_text(&content, "F2", 10, 395, y, "Qty");
    pdf_draw_text(&content, "F2", 10, 470, y, "Total");

    y -= 22;
    for (int i = 0; i < count && y > 130; i++) {
        char nm[64];
        safe_strcpy(nm, items[i].name, sizeof(nm));
        if (strlen(items[i].name) > 42) {
            nm[39] = '.'; nm[40] = '.'; nm[41] = '.'; nm[42] = '\0';
        }
        pdf_draw_text(&content, "F1", 10, 48, y, nm);
        snprintf(buf, sizeof(buf), "Rs. %.2f", items[i].unit_price);
        pdf_draw_text(&content, "F1", 10, 305, y, buf);
        snprintf(buf, sizeof(buf), "%d", items[i].quantity);
        pdf_draw_text(&content, "F1", 10, 400, y, buf);
        snprintf(buf, sizeof(buf), "Rs. %.2f", items[i].line_total);
        pdf_draw_text(&content, "F1", 10, 465, y, buf);
        y -= 18;
    }

    y -= 6;
    pdf_draw_line(&content, 40, y, 555, y);

    /* Summary Totals */
    y -= 22;
    pdf_draw_text(&content, "F1", 10, 340, y, "Subtotal:");
    snprintf(buf, sizeof(buf), "Rs. %.2f", b.subtotal);
    pdf_draw_text(&content, "F1", 10, 465, y, buf);

    if (b.discount_amount > 0.0) {
        y -= 16;
        pdf_draw_text(&content, "F1", 10, 340, y, "Discount:");
        snprintf(buf, sizeof(buf), "- Rs. %.2f", b.discount_amount);
        pdf_draw_text(&content, "F1", 10, 465, y, buf);
    }

    y -= 16;
    pdf_draw_text(&content, "F1", 10, 340, y, "GST / Taxes:");
    snprintf(buf, sizeof(buf), "Rs. %.2f", b.tax_amount);
    pdf_draw_text(&content, "F1", 10, 465, y, buf);

    if (b.delivery_charge > 0.0) {
        y -= 16;
        pdf_draw_text(&content, "F1", 10, 340, y, "Delivery Fee:");
        snprintf(buf, sizeof(buf), "Rs. %.2f", b.delivery_charge);
        pdf_draw_text(&content, "F1", 10, 465, y, buf);
    }

    y -= 14;
    pdf_draw_line(&content, 330, y, 555, y);
    y -= 20;
    pdf_draw_text(&content, "F2", 12, 340, y, "GRAND TOTAL:");
    snprintf(buf, sizeof(buf), "Rs. %.2f", b.final_amount);
    pdf_draw_text(&content, "F2", 12, 460, y, buf);

    /* Footer */
    pdf_draw_line(&content, 40, 75, 555, 75);
    pdf_draw_text(&content, "F1", 9, 175, 58, "Thank you for dining with us! Visit again soon.");

    /* Assemble PDF 1.4 objects & exact xref table */
    strbuf_t pdf = {0};
    size_t offsets[7] = {0};

    sb_append(&pdf, "%%PDF-1.4\n");

    offsets[1] = pdf.len;
    sb_append(&pdf, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");

    offsets[2] = pdf.len;
    sb_append(&pdf, "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n");

    offsets[3] = pdf.len;
    sb_append(&pdf, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] "
                    "/Resources << /Font << /F1 4 0 R /F2 5 0 R >> >> /Contents 6 0 R >>\nendobj\n");

    offsets[4] = pdf.len;
    sb_append(&pdf, "4 0 obj\n<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>\nendobj\n");

    offsets[5] = pdf.len;
    sb_append(&pdf, "5 0 obj\n<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >>\nendobj\n");

    offsets[6] = pdf.len;
    sb_append(&pdf, "6 0 obj\n<< /Length %lu >>\nstream\n", (unsigned long)content.len);
    sb_append_bytes(&pdf, content.buf, content.len);
    sb_append(&pdf, "endstream\nendobj\n");

    size_t xref_pos = pdf.len;
    sb_append(&pdf, "xref\n0 7\n0000000000 65535 f \n");
    for (int i = 1; i <= 6; i++) {
        sb_append(&pdf, "%010lu 00000 n \n", (unsigned long)offsets[i]);
    }
    sb_append(&pdf, "trailer\n<< /Size 7 /Root 1 0 R >>\nstartxref\n%lu\n%%%%EOF\n", (unsigned long)xref_pos);

    mg_printf(c,
              "HTTP/1.1 200 OK\r\n"
              "Content-Type: application/pdf\r\n"
              "Content-Disposition: attachment; filename=\"bill-%s.pdf\"\r\n"
              "Content-Length: %lu\r\n"
              "Access-Control-Allow-Origin: *\r\n"
              "Cache-Control: no-store\r\n\r\n",
              b.order_code, (unsigned long)pdf.len);
    mg_send(c, pdf.buf, pdf.len);

    free(content.buf);
    free(pdf.buf);
}
