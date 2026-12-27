#include "server.h"
#include "database.h"
#include "crypto_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

#ifdef _WIN32
#include <process.h>
#else
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static int is_valid_email_addr(const char *email) {
    if (!email) return 0;
    size_t len = strlen(email);
    if (len < 5 || len > 120) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)email[i];
        if (ch <= 32 || ch >= 127 || ch == '<' || ch == '>' || ch == ',') return 0;
    }
    const char *at = strchr(email, '@');
    if (!at || at == email) return 0;
    if (strchr(at + 1, '@') != NULL) return 0;
    const char *dot = strchr(at + 1, '.');
    return (dot && dot > at + 1 && dot[1] != '\0');
}

static int has_no_ctrl_chars(const char *s) {
    if (!s) return 1;
    for (; *s; s++) {
        if (*s == '\r' || *s == '\n') return 0;
    }
    return 1;
}

static int parse_hhmm(const char *s, int *minutes_out) {
    if (!s || strlen(s) != 5 || s[2] != ':') return -1;
    if (!isdigit((unsigned char)s[0]) || !isdigit((unsigned char)s[1]) ||
        !isdigit((unsigned char)s[3]) || !isdigit((unsigned char)s[4])) {
        return -1;
    }
    int hh = (s[0] - '0') * 10 + (s[1] - '0');
    int mm = (s[3] - '0') * 10 + (s[4] - '0');
    if (hh < 0 || hh > 23 || mm < 0 || mm > 59) return -1;
    *minutes_out = hh * 60 + mm;
    return 0;
}

static int get_effective_tz_offset(struct mg_http_message *hm, cJSON *body) {
    if (body) {
        cJSON *tz = cJSON_GetObjectItemCaseSensitive(body, "tz_offset_min");
        if (cJSON_IsNumber(tz)) {
            int off = (int)tz->valuedouble;
            if (off >= -720 && off <= 840) return off;
        }
    }
    if (hm) {
        char buf[24] = {0};
        if (get_query_param(hm, "tz_offset_min", buf, sizeof(buf)) == 0 && buf[0]) {
            int off = atoi(buf);
            if (off >= -720 && off <= 840) return off;
        }
    }
    return g_config.tz_offset_min;
}

static int get_local_minutes_of_day(int tz_offset_min) {
    time_t shifted = time(NULL) + (time_t)tz_offset_min * 60;
    struct tm *tm_ptr = gmtime(&shifted);
    if (!tm_ptr) return 0;
    return tm_ptr->tm_hour * 60 + tm_ptr->tm_min;
}

static int is_ngo_open_at_minutes(const char *open_hhmm, const char *close_hhmm, int now_min) {
    int open_min = 0, close_min = 0;
    if (parse_hhmm(open_hhmm, &open_min) != 0 || parse_hhmm(close_hhmm, &close_min) != 0) {
        return 1;
    }
    if (open_min == close_min || (open_min == 0 && close_min == 23 * 60 + 59)) {
        return 1; /* 24 hours */
    }
    if (open_min < close_min) {
        return (now_min >= open_min && now_min <= close_min);
    }
    /* Overnight hours (e.g., 19:00 - 02:00) */
    return (now_min >= open_min || now_min <= close_min);
}

static void format_local_datetime(long long unix_ts, int tz_offset_min, char *out, size_t out_size) {
    time_t shifted = (time_t)(unix_ts + (long long)tz_offset_min * 60);
    struct tm *tm_ptr = gmtime(&shifted);
    if (!tm_ptr) {
        snprintf(out, out_size, "%lld", unix_ts);
        return;
    }
    int h24 = tm_ptr->tm_hour;
    const char *ampm = h24 >= 12 ? "PM" : "AM";
    int h12 = h24 % 12;
    if (h12 == 0) h12 = 12;
    static const char *months[] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    const char *mon = (tm_ptr->tm_mon >= 0 && tm_ptr->tm_mon < 12) ? months[tm_ptr->tm_mon] : "";
    snprintf(out, out_size, "%02d %s %04d, %02d:%02d %s",
             tm_ptr->tm_mday, mon, tm_ptr->tm_year + 1900, h12, tm_ptr->tm_min, ampm);
}

static void html_escape_str(const char *src, char *dst, size_t dst_size) {
    if (!dst || dst_size == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 7 < dst_size; i++) {
        char ch = src[i];
        if (ch == '&') { memcpy(dst + j, "&amp;", 5); j += 5; }
        else if (ch == '<') { memcpy(dst + j, "&lt;", 4); j += 4; }
        else if (ch == '>') { memcpy(dst + j, "&gt;", 4); j += 4; }
        else if (ch == '"') { memcpy(dst + j, "&quot;", 6); j += 6; }
        else if (ch == '\'') { memcpy(dst + j, "&#39;", 5); j += 5; }
        else if (ch == '\n') { memcpy(dst + j, "<br>", 4); j += 4; }
        else { dst[j++] = ch; }
    }
    dst[j] = '\0';
}

static const char *detect_email_provider(void) {
    if (g_config.resend_api_key[0]) return "Resend";
    if (g_config.brevo_api_key[0]) return "Brevo";
    if (g_config.sendgrid_api_key[0]) return "SendGrid";
    if (g_config.smtp_url[0] && g_config.smtp_user[0] && g_config.smtp_pass[0]) return "SMTP";
    return "none";
}

static void resolve_base_url(struct mg_http_message *hm, char *out, size_t out_size) {
    if (g_config.public_base_url[0]) {
        safe_strcpy(out, g_config.public_base_url, out_size);
        size_t len = strlen(out);
        while (len > 0 && out[len - 1] == '/') out[--len] = '\0';
        return;
    }

    char proto[16] = "http";
    struct mg_str *xfp = mg_http_get_header(hm, "X-Forwarded-Proto");
    if (xfp && xfp->len > 0 && xfp->len < sizeof(proto)) {
        memcpy(proto, xfp->buf, xfp->len);
        proto[xfp->len] = '\0';
    }

    char host[192] = {0};
    struct mg_str *hh = mg_http_get_header(hm, "Host");
    if (hh && hh->len > 0 && hh->len < sizeof(host)) {
        memcpy(host, hh->buf, hh->len);
        host[hh->len] = '\0';
    } else {
        snprintf(host, sizeof(host), "localhost:%s", g_config.port);
    }
    snprintf(out, out_size, "%s://%s", proto, host);
}

static void write_curl_escaped(FILE *f, const char *s) {
    fputc('"', f);
    for (const char *p = s ? s : ""; *p; p++) {
        if (*p == '\\' || *p == '"') fputc('\\', f);
        else if (*p == '\r' || *p == '\n') continue;
        fputc(*p, f);
    }
    fputc('"', f);
}

static void get_temp_dir(char *out, size_t out_size) {
#ifdef _WIN32
    const char *t = getenv("TEMP");
    if (!t || !*t) t = getenv("TMP");
    if (!t || !*t) t = ".";
    safe_strcpy(out, t, out_size);
#else
    (void)out_size;
    safe_strcpy(out, "/tmp", out_size);
#endif
}

static int run_curl_with_config(const char *cfg_path, const char *resp_path, int *http_code_out) {
    *http_code_out = 0;
#ifdef _WIN32
    const char *argv[] = {
        "curl.exe", "-sS", "--max-time", "15",
        "-o", resp_path, "-w", "%{http_code}",
        "-K", cfg_path, NULL
    };
    intptr_t rc = _spawnvp(_P_WAIT, "curl.exe", argv);
    if (rc < 0) return -1;
#else
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        char *const argv[] = {
            "curl", "-sS", "--max-time", "15",
            "-o", (char *)resp_path, "-w", "%{http_code}",
            "-K", (char *)cfg_path, NULL
        };
        execvp("curl", argv);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        return -1;
    }
#endif
    FILE *rf = fopen(resp_path, "rb");
    if (rf) {
        char buf[64] = {0};
        size_t n = fread(buf, 1, sizeof(buf) - 1, rf);
        fclose(rf);
        if (n >= 3) {
            /* Last 3 digits from -w %{http_code} if -o wasn't separated, or response body only */
            (void)n;
        }
    }
    return 0;
}

static int run_curl_http_post(const char *url, const char *auth_header_name, const char *auth_header_val,
                              const char *json_body, char *detail_out, size_t detail_size) {
    char tmp_dir[256], tok[24];
    get_temp_dir(tmp_dir, sizeof(tmp_dir));
    if (generate_random_token(tok, 16) != 0) return -1;

    char cfg_path[384], body_path[384], resp_path[384], hdr_path[384];
    snprintf(cfg_path, sizeof(cfg_path), "%s/sz_curl_cfg_%s.txt", tmp_dir, tok);
    snprintf(body_path, sizeof(body_path), "%s/sz_curl_body_%s.json", tmp_dir, tok);
    snprintf(resp_path, sizeof(resp_path), "%s/sz_curl_resp_%s.txt", tmp_dir, tok);
    snprintf(hdr_path, sizeof(hdr_path), "%s/sz_curl_hdr_%s.txt", tmp_dir, tok);

    FILE *bf = fopen(body_path, "wb");
    if (!bf) return -1;
    fwrite(json_body, 1, strlen(json_body), bf);
    fclose(bf);

    FILE *cf = fopen(cfg_path, "wb");
    if (!cf) {
        remove(body_path);
        return -1;
    }
    fprintf(cf, "url = ");
    write_curl_escaped(cf, url);
    fputc('\n', cf);
    fprintf(cf, "request = \"POST\"\n");
    fprintf(cf, "header = \"Content-Type: application/json\"\n");
    if (auth_header_name && auth_header_val) {
        char hdr_line[512];
        snprintf(hdr_line, sizeof(hdr_line), "%s: %s", auth_header_name, auth_header_val);
        fprintf(cf, "header = ");
        write_curl_escaped(cf, hdr_line);
        fputc('\n', cf);
    }
    char data_arg[400];
    snprintf(data_arg, sizeof(data_arg), "@%s", body_path);
    fprintf(cf, "data-binary = ");
    write_curl_escaped(cf, data_arg);
    fputc('\n', cf);
    fprintf(cf, "dump-header = ");
    write_curl_escaped(cf, hdr_path);
    fputc('\n', cf);
    fclose(cf);

    int exec_ok = -1;
#ifdef _WIN32
    const char *argv[] = {
        "curl.exe", "-sS", "--max-time", "15",
        "-o", resp_path, "-K", cfg_path, NULL
    };
    exec_ok = (_spawnvp(_P_WAIT, "curl.exe", argv) == 0) ? 0 : -1;
#else
    pid_t pid = fork();
    if (pid == 0) {
        char *const argv[] = {
            "curl", "-sS", "--max-time", "15",
            "-o", resp_path, "-K", cfg_path, NULL
        };
        execvp("curl", argv);
        _exit(127);
    } else if (pid > 0) {
        int st = 0;
        if (waitpid(pid, &st, 0) >= 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) {
            exec_ok = 0;
        }
    }
#endif

    int http_status = 0;
    FILE *hf = fopen(hdr_path, "rb");
    if (hf) {
        char hbuf[1024] = {0};
        size_t hn = fread(hbuf, 1, sizeof(hbuf) - 1, hf);
        fclose(hf);
        if (hn > 0) {
            char *p = hbuf;
            while ((p = strstr(p, "HTTP/")) != NULL) {
                int code = 0;
                if (sscanf(p, "HTTP/%*s %d", &code) == 1) {
                    http_status = code;
                }
                p += 5;
            }
        }
    }

    char resp_snippet[220] = {0};
    FILE *rf = fopen(resp_path, "rb");
    if (rf) {
        size_t rn = fread(resp_snippet, 1, sizeof(resp_snippet) - 1, rf);
        resp_snippet[rn] = '\0';
        fclose(rf);
    }

    remove(cfg_path);
    remove(body_path);
    remove(resp_path);
    remove(hdr_path);

    if (exec_ok == 0 && http_status >= 200 && http_status < 300) {
        snprintf(detail_out, detail_size, "Delivered (HTTP %d)", http_status);
        return 0;
    }
    if (http_status > 0) {
        snprintf(detail_out, detail_size, "HTTP %d: %.160s", http_status, resp_snippet);
    } else {
        safe_strcpy(detail_out, "Failed to invoke curl for email delivery", detail_size);
    }
    return -1;
}

static void parse_sender_name_email(const char *from_str, char *name_out, size_t name_sz, char *email_out, size_t email_sz) {
    safe_strcpy(name_out, "Spice & Zest Bistro", name_sz);
    safe_strcpy(email_out, from_str ? from_str : "noreply@spicezest.in", email_sz);
    if (!from_str) return;
    const char *lt = strchr(from_str, '<');
    const char *gt = lt ? strchr(lt, '>') : NULL;
    if (lt && gt && gt > lt + 1) {
        size_t nlen = (size_t)(lt - from_str);
        while (nlen > 0 && isspace((unsigned char)from_str[nlen - 1])) nlen--;
        if (nlen > 0 && nlen < name_sz) {
            memcpy(name_out, from_str, nlen);
            name_out[nlen] = '\0';
        }
        size_t elen = (size_t)(gt - (lt + 1));
        if (elen > 0 && elen < email_sz) {
            memcpy(email_out, lt + 1, elen);
            email_out[elen] = '\0';
        }
    }
}

static int dispatch_donation_email(const char *to_name, const char *to_email,
                                   const char *subject, const char *html_body, const char *text_body,
                                   char *status_out, size_t status_sz,
                                   char *detail_out, size_t detail_sz) {
    const char *provider = detect_email_provider();
    if (strcmp(provider, "none") == 0) {
        safe_strcpy(status_out, "Simulated", status_sz);
        safe_strcpy(detail_out, "No server email key configured; saved alert link for preview/testing", detail_sz);
        return 0;
    }

    char sender_name[128], sender_email[128];
    parse_sender_name_email(g_config.email_from, sender_name, sizeof(sender_name), sender_email, sizeof(sender_email));

    if (strcmp(provider, "Resend") == 0) {
        cJSON *payload = cJSON_CreateObject();
        cJSON_AddStringToObject(payload, "from", g_config.email_from);
        cJSON *to_arr = cJSON_CreateArray();
        cJSON_AddItemToArray(to_arr, cJSON_CreateString(to_email));
        cJSON_AddItemToObject(payload, "to", to_arr);
        cJSON_AddStringToObject(payload, "subject", subject);
        cJSON_AddStringToObject(payload, "html", html_body);
        cJSON_AddStringToObject(payload, "text", text_body);
        char *json_str = cJSON_PrintUnformatted(payload);
        cJSON_Delete(payload);

        char auth_val[320];
        snprintf(auth_val, sizeof(auth_val), "Bearer %s", g_config.resend_api_key);
        int rc = run_curl_http_post("https://api.resend.com/emails", "Authorization", auth_val, json_str, detail_out, detail_sz);
        free(json_str);
        safe_strcpy(status_out, rc == 0 ? "Sent" : "Failed", status_sz);
        return rc;
    }

    if (strcmp(provider, "Brevo") == 0) {
        cJSON *payload = cJSON_CreateObject();
        cJSON *sender = cJSON_CreateObject();
        cJSON_AddStringToObject(sender, "name", sender_name);
        cJSON_AddStringToObject(sender, "email", sender_email);
        cJSON_AddItemToObject(payload, "sender", sender);
        cJSON *to_arr = cJSON_CreateArray();
        cJSON *rec = cJSON_CreateObject();
        cJSON_AddStringToObject(rec, "email", to_email);
        cJSON_AddStringToObject(rec, "name", to_name);
        cJSON_AddItemToArray(to_arr, rec);
        cJSON_AddItemToObject(payload, "to", to_arr);
        cJSON_AddStringToObject(payload, "subject", subject);
        cJSON_AddStringToObject(payload, "htmlContent", html_body);
        cJSON_AddStringToObject(payload, "textContent", text_body);
        char *json_str = cJSON_PrintUnformatted(payload);
        cJSON_Delete(payload);

        int rc = run_curl_http_post("https://api.brevo.com/v3/smtp/email", "api-key", g_config.brevo_api_key, json_str, detail_out, detail_sz);
        free(json_str);
        safe_strcpy(status_out, rc == 0 ? "Sent" : "Failed", status_sz);
        return rc;
    }

    if (strcmp(provider, "SendGrid") == 0) {
        cJSON *payload = cJSON_CreateObject();
        cJSON *pers = cJSON_CreateArray();
        cJSON *p0 = cJSON_CreateObject();
        cJSON *to_arr = cJSON_CreateArray();
        cJSON *rec = cJSON_CreateObject();
        cJSON_AddStringToObject(rec, "email", to_email);
        cJSON_AddStringToObject(rec, "name", to_name);
        cJSON_AddItemToArray(to_arr, rec);
        cJSON_AddItemToObject(p0, "to", to_arr);
        cJSON_AddItemToArray(pers, p0);
        cJSON_AddItemToObject(payload, "personalizations", pers);

        cJSON *from_obj = cJSON_CreateObject();
        cJSON_AddStringToObject(from_obj, "email", sender_email);
        cJSON_AddStringToObject(from_obj, "name", sender_name);
        cJSON_AddItemToObject(payload, "from", from_obj);
        cJSON_AddStringToObject(payload, "subject", subject);

        cJSON *content = cJSON_CreateArray();
        cJSON *c_txt = cJSON_CreateObject();
        cJSON_AddStringToObject(c_txt, "type", "text/plain");
        cJSON_AddStringToObject(c_txt, "value", text_body);
        cJSON_AddItemToArray(content, c_txt);
        cJSON *c_html = cJSON_CreateObject();
        cJSON_AddStringToObject(c_html, "type", "text/html");
        cJSON_AddStringToObject(c_html, "value", html_body);
        cJSON_AddItemToArray(content, c_html);
        cJSON_AddItemToObject(payload, "content", content);

        char *json_str = cJSON_PrintUnformatted(payload);
        cJSON_Delete(payload);

        char auth_val[320];
        snprintf(auth_val, sizeof(auth_val), "Bearer %s", g_config.sendgrid_api_key);
        int rc = run_curl_http_post("https://api.sendgrid.com/v3/mail/send", "Authorization", auth_val, json_str, detail_out, detail_sz);
        free(json_str);
        safe_strcpy(status_out, rc == 0 ? "Sent" : "Failed", status_sz);
        return rc;
    }

    /* SMTP via curl */
    char tmp_dir[256], tok[24];
    get_temp_dir(tmp_dir, sizeof(tmp_dir));
    if (generate_random_token(tok, 16) != 0) {
        safe_strcpy(status_out, "Failed", status_sz);
        safe_strcpy(detail_out, "Failed to create temp token", detail_sz);
        return -1;
    }
    char cfg_path[384], eml_path[384], resp_path[384];
    snprintf(cfg_path, sizeof(cfg_path), "%s/sz_smtp_cfg_%s.txt", tmp_dir, tok);
    snprintf(eml_path, sizeof(eml_path), "%s/sz_smtp_eml_%s.eml", tmp_dir, tok);
    snprintf(resp_path, sizeof(resp_path), "%s/sz_smtp_resp_%s.txt", tmp_dir, tok);

    FILE *ef = fopen(eml_path, "wb");
    if (!ef) {
        safe_strcpy(status_out, "Failed", status_sz);
        safe_strcpy(detail_out, "Failed to open temp email file", detail_sz);
        return -1;
    }
    fprintf(ef, "From: %s\r\nTo: %s <%s>\r\nSubject: %s\r\nMIME-Version: 1.0\r\nContent-Type: text/html; charset=UTF-8\r\n\r\n%s\r\n",
            g_config.email_from, to_name, to_email, subject, html_body);
    fclose(ef);

    FILE *cf = fopen(cfg_path, "wb");
    if (!cf) {
        remove(eml_path);
        safe_strcpy(status_out, "Failed", status_sz);
        return -1;
    }
    fprintf(cf, "url = ");
    write_curl_escaped(cf, g_config.smtp_url);
    fputc('\n', cf);
    fprintf(cf, "mail-from = ");
    write_curl_escaped(cf, sender_email);
    fputc('\n', cf);
    fprintf(cf, "mail-rcpt = ");
    write_curl_escaped(cf, to_email);
    fputc('\n', cf);
    char user_pass[400];
    snprintf(user_pass, sizeof(user_pass), "%s:%s", g_config.smtp_user, g_config.smtp_pass);
    fprintf(cf, "user = ");
    write_curl_escaped(cf, user_pass);
    fputc('\n', cf);
    fprintf(cf, "upload-file = ");
    write_curl_escaped(cf, eml_path);
    fputc('\n', cf);
    fclose(cf);

    int dummy = 0;
    int rc = run_curl_with_config(cfg_path, resp_path, &dummy);
    remove(cfg_path);
    remove(eml_path);
    remove(resp_path);

    if (rc == 0) {
        safe_strcpy(status_out, "Sent", status_sz);
        safe_strcpy(detail_out, "Delivered via SMTP", detail_sz);
        return 0;
    }
    safe_strcpy(status_out, "Failed", status_sz);
    safe_strcpy(detail_out, "SMTP delivery failed", detail_sz);
    return -1;
}

static void expire_overdue_donations(void) {
    long long now_ts = (long long)time(NULL);
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db,
            "UPDATE donations SET status = 'Expired', updated_at = CURRENT_TIMESTAMP "
            "WHERE status = 'Sent' AND deadline_ts < ?;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, now_ts);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
    db_exec(
        "UPDATE donation_notifications SET response_status = 'Expired' "
        "WHERE response_status = 'Pending' "
        "  AND donation_id IN (SELECT id FROM donations WHERE status = 'Expired');"
    );
}

static cJSON *ngo_row_to_json(sqlite3_stmt *stmt, int now_min) {
    cJSON *obj = cJSON_CreateObject();
    const char *open_t = (const char *)sqlite3_column_text(stmt, 7);
    const char *close_t = (const char *)sqlite3_column_text(stmt, 8);
    int verified = sqlite3_column_int(stmt, 10) != 0;
    int open_now = is_ngo_open_at_minutes(open_t, close_t, now_min);

    cJSON_AddNumberToObject(obj, "id", (double)sqlite3_column_int64(stmt, 0));
    cJSON_AddStringToObject(obj, "name", (const char *)sqlite3_column_text(stmt, 1));
    cJSON_AddStringToObject(obj, "contact_person", (const char *)sqlite3_column_text(stmt, 2));
    cJSON_AddStringToObject(obj, "phone", (const char *)sqlite3_column_text(stmt, 3));
    cJSON_AddStringToObject(obj, "email", (const char *)sqlite3_column_text(stmt, 4));
    cJSON_AddStringToObject(obj, "area", (const char *)sqlite3_column_text(stmt, 5));
    cJSON_AddNumberToObject(obj, "distance_km", sqlite3_column_double(stmt, 6));
    cJSON_AddStringToObject(obj, "pickup_open_time", open_t ? open_t : "08:00");
    cJSON_AddStringToObject(obj, "pickup_close_time", close_t ? close_t : "22:00");
    cJSON_AddStringToObject(obj, "pickup_hours", (const char *)sqlite3_column_text(stmt, 9));
    cJSON_AddBoolToObject(obj, "is_verified", verified);
    cJSON_AddBoolToObject(obj, "is_open_now", open_now);
    return obj;
}

/* =========================================================================
 * NGO CRUD (Admin Only)
 * ========================================================================= */

void handle_admin_get_ngos(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    int tz_off = get_effective_tz_offset(hm, NULL);
    int now_min = get_local_minutes_of_day(tz_off);

    const char *sql =
        "SELECT id, name, contact_person, phone, email, area, distance_km, "
        "       pickup_open_time, pickup_close_time, pickup_hours, is_verified "
        "FROM ngos ORDER BY distance_km ASC, name ASC;";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Failed to load NGOs"); return;
    }

    cJSON *arr = cJSON_CreateArray();
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        cJSON_AddItemToArray(arr, ngo_row_to_json(stmt, now_min));
    }
    sqlite3_finalize(stmt);
    send_json_ok(c, arr);
}

static int parse_and_validate_ngo_body(cJSON *body, char *name, size_t name_sz,
                                       char *contact, size_t contact_sz,
                                       char *phone, size_t phone_sz,
                                       char *email, size_t email_sz,
                                       char *area, size_t area_sz,
                                       double *dist_km,
                                       char *open_t, size_t open_sz,
                                       char *close_t, size_t close_sz,
                                       char *hours_disp, size_t hours_sz,
                                       int *is_verified,
                                       char *err_out, size_t err_sz) {
    const char *s_name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "name"));
    const char *s_contact = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "contact_person"));
    const char *s_phone = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "phone"));
    const char *s_email = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "email"));
    const char *s_area = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "area"));
    const char *s_open = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "pickup_open_time"));
    const char *s_close = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "pickup_close_time"));
    cJSON *j_dist = cJSON_GetObjectItemCaseSensitive(body, "distance_km");
    cJSON *j_ver = cJSON_GetObjectItemCaseSensitive(body, "is_verified");

    if (!s_name || strlen(s_name) < 2 || !has_no_ctrl_chars(s_name)) {
        safe_strcpy(err_out, "NGO / distributor name is required", err_sz); return -1;
    }
    if (!s_contact || strlen(s_contact) < 2 || !has_no_ctrl_chars(s_contact)) {
        safe_strcpy(err_out, "Contact person name is required", err_sz); return -1;
    }
    if (!s_phone || strlen(s_phone) < 7 || !has_no_ctrl_chars(s_phone)) {
        safe_strcpy(err_out, "Valid phone number is required", err_sz); return -1;
    }
    if (!is_valid_email_addr(s_email)) {
        safe_strcpy(err_out, "Valid email address is required", err_sz); return -1;
    }
    if (!s_area || strlen(s_area) < 2 || !has_no_ctrl_chars(s_area)) {
        safe_strcpy(err_out, "Area / locality is required", err_sz); return -1;
    }
    if (!cJSON_IsNumber(j_dist) || j_dist->valuedouble < 0 || j_dist->valuedouble > 500) {
        safe_strcpy(err_out, "Distance (km) must be 0 or greater", err_sz); return -1;
    }
    int m_open = 0, m_close = 0;
    if (parse_hhmm(s_open, &m_open) != 0 || parse_hhmm(s_close, &m_close) != 0) {
        safe_strcpy(err_out, "Pickup open and close hours must use HH:MM format", err_sz); return -1;
    }

    safe_strcpy(name, s_name, name_sz);
    safe_strcpy(contact, s_contact, contact_sz);
    safe_strcpy(phone, s_phone, phone_sz);
    safe_strcpy(email, s_email, email_sz);
    safe_strcpy(area, s_area, area_sz);
    *dist_km = j_dist->valuedouble;
    safe_strcpy(open_t, s_open, open_sz);
    safe_strcpy(close_t, s_close, close_sz);
    if (m_open == m_close || (m_open == 0 && m_close == 23 * 60 + 59)) {
        safe_strcpy(hours_disp, "24 Hours", hours_sz);
    } else {
        snprintf(hours_disp, hours_sz, "%s - %s", open_t, close_t);
    }
    *is_verified = (j_ver && cJSON_IsBool(j_ver)) ? (cJSON_IsTrue(j_ver) ? 1 : 0) : 1;
    return 0;
}

void handle_admin_create_ngo(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    char name[128], contact[128], phone[64], email[128], area[128];
    char open_t[16], close_t[16], hours_disp[64], err[160];
    double dist_km = 0.0;
    int is_verified = 1;

    if (parse_and_validate_ngo_body(body, name, sizeof(name), contact, sizeof(contact),
                                    phone, sizeof(phone), email, sizeof(email),
                                    area, sizeof(area), &dist_km,
                                    open_t, sizeof(open_t), close_t, sizeof(close_t),
                                    hours_disp, sizeof(hours_disp), &is_verified,
                                    err, sizeof(err)) != 0) {
        cJSON_Delete(body);
        send_error(c, 400, err);
        return;
    }
    int tz_off = get_effective_tz_offset(hm, body);
    cJSON_Delete(body);

    const char *sql =
        "INSERT INTO ngos (name, contact_person, phone, email, area, distance_km, "
        "                  pickup_open_time, pickup_close_time, pickup_hours, is_verified) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Failed to save NGO"); return;
    }
    sqlite3_bind_text(stmt, 1, name, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, contact, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, phone, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 4, email, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 5, area, -1, SQLITE_STATIC);
    sqlite3_bind_double(stmt, 6, dist_km);
    sqlite3_bind_text(stmt, 7, open_t, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 8, close_t, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 9, hours_disp, -1, SQLITE_STATIC);
    sqlite3_bind_int(stmt, 10, is_verified);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        send_error(c, 500, "Failed to insert NGO"); return;
    }
    long long new_id = sqlite3_last_insert_rowid(g_db);

    sqlite3_stmt *q = NULL;
    cJSON *res = NULL;
    if (sqlite3_prepare_v2(g_db,
            "SELECT id, name, contact_person, phone, email, area, distance_km, "
            "       pickup_open_time, pickup_close_time, pickup_hours, is_verified "
            "FROM ngos WHERE id = ? LIMIT 1;", -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(q, 1, new_id);
        if (sqlite3_step(q) == SQLITE_ROW) {
            res = ngo_row_to_json(q, get_local_minutes_of_day(tz_off));
        }
        sqlite3_finalize(q);
    }
    send_json_ok(c, res ? res : cJSON_CreateObject());
}

void handle_admin_update_ngo(struct mg_connection *c, struct mg_http_message *hm, long long id) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    char name[128], contact[128], phone[64], email[128], area[128];
    char open_t[16], close_t[16], hours_disp[64], err[160];
    double dist_km = 0.0;
    int is_verified = 1;

    if (parse_and_validate_ngo_body(body, name, sizeof(name), contact, sizeof(contact),
                                    phone, sizeof(phone), email, sizeof(email),
                                    area, sizeof(area), &dist_km,
                                    open_t, sizeof(open_t), close_t, sizeof(close_t),
                                    hours_disp, sizeof(hours_disp), &is_verified,
                                    err, sizeof(err)) != 0) {
        cJSON_Delete(body);
        send_error(c, 400, err);
        return;
    }
    int tz_off = get_effective_tz_offset(hm, body);
    cJSON_Delete(body);

    const char *sql =
        "UPDATE ngos SET name=?, contact_person=?, phone=?, email=?, area=?, distance_km=?, "
        "                pickup_open_time=?, pickup_close_time=?, pickup_hours=?, is_verified=?, "
        "                updated_at=CURRENT_TIMESTAMP WHERE id = ?;";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Failed to update NGO"); return;
    }
    sqlite3_bind_text(stmt, 1, name, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, contact, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, phone, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 4, email, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 5, area, -1, SQLITE_STATIC);
    sqlite3_bind_double(stmt, 6, dist_km);
    sqlite3_bind_text(stmt, 7, open_t, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 8, close_t, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 9, hours_disp, -1, SQLITE_STATIC);
    sqlite3_bind_int(stmt, 10, is_verified);
    sqlite3_bind_int64(stmt, 11, id);
    sqlite3_step(stmt);
    int changed = sqlite3_changes(g_db);
    sqlite3_finalize(stmt);

    if (changed == 0) {
        send_error(c, 404, "NGO not found"); return;
    }

    sqlite3_stmt *q = NULL;
    cJSON *res = NULL;
    if (sqlite3_prepare_v2(g_db,
            "SELECT id, name, contact_person, phone, email, area, distance_km, "
            "       pickup_open_time, pickup_close_time, pickup_hours, is_verified "
            "FROM ngos WHERE id = ? LIMIT 1;", -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(q, 1, id);
        if (sqlite3_step(q) == SQLITE_ROW) {
            res = ngo_row_to_json(q, get_local_minutes_of_day(tz_off));
        }
        sqlite3_finalize(q);
    }
    send_json_ok(c, res ? res : cJSON_CreateObject());
}

void handle_admin_delete_ngo(struct mg_connection *c, struct mg_http_message *hm, long long id) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "DELETE FROM ngos WHERE id = ?;", -1, &stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Failed to delete NGO"); return;
    }
    sqlite3_bind_int64(stmt, 1, id);
    sqlite3_step(stmt);
    int changed = sqlite3_changes(g_db);
    sqlite3_finalize(stmt);

    if (changed == 0) {
        send_error(c, 404, "NGO not found"); return;
    }
    cJSON *res = cJSON_CreateObject();
    cJSON_AddNumberToObject(res, "deleted_id", (double)id);
    send_json_ok(c, res);
}

/* =========================================================================
 * Donations & Alerts (Admin Only)
 * ========================================================================= */

static cJSON *build_donation_json(sqlite3_stmt *stmt, int include_tokens, const char *base_url) {
    cJSON *obj = cJSON_CreateObject();
    long long did = sqlite3_column_int64(stmt, 0);
    cJSON_AddNumberToObject(obj, "id", (double)did);
    cJSON_AddStringToObject(obj, "donation_code", (const char *)sqlite3_column_text(stmt, 1));
    cJSON_AddStringToObject(obj, "food_items", (const char *)sqlite3_column_text(stmt, 2));
    cJSON_AddNumberToObject(obj, "servings_count", sqlite3_column_int(stmt, 3));
    cJSON_AddStringToObject(obj, "diet_type", (const char *)sqlite3_column_text(stmt, 4));
    cJSON_AddStringToObject(obj, "cooked_at", (const char *)sqlite3_column_text(stmt, 5));
    cJSON_AddNumberToObject(obj, "cooked_ts", (double)sqlite3_column_int64(stmt, 6));
    cJSON_AddStringToObject(obj, "pickup_deadline", (const char *)sqlite3_column_text(stmt, 7));
    cJSON_AddNumberToObject(obj, "deadline_ts", (double)sqlite3_column_int64(stmt, 8));
    cJSON_AddNumberToObject(obj, "max_distance_km", sqlite3_column_double(stmt, 9));
    cJSON_AddStringToObject(obj, "status", (const char *)sqlite3_column_text(stmt, 10));

    const char *acc_name = (const char *)sqlite3_column_text(stmt, 11);
    const char *acc_contact = (const char *)sqlite3_column_text(stmt, 12);
    const char *acc_phone = (const char *)sqlite3_column_text(stmt, 13);
    const char *acc_email = (const char *)sqlite3_column_text(stmt, 14);
    cJSON_AddStringToObject(obj, "accepted_ngo_name", acc_name ? acc_name : "");
    cJSON_AddStringToObject(obj, "accepted_ngo_contact", acc_contact ? acc_contact : "");
    cJSON_AddStringToObject(obj, "accepted_ngo_phone", acc_phone ? acc_phone : "");
    cJSON_AddStringToObject(obj, "accepted_ngo_email", acc_email ? acc_email : "");
    cJSON_AddNumberToObject(obj, "notified_count", sqlite3_column_int(stmt, 15));
    cJSON_AddNumberToObject(obj, "emailed_count", sqlite3_column_int(stmt, 16));
    const char *acc_at = (const char *)sqlite3_column_text(stmt, 17);
    const char *pu_at = (const char *)sqlite3_column_text(stmt, 18);
    cJSON_AddStringToObject(obj, "accepted_at", acc_at ? acc_at : "");
    cJSON_AddStringToObject(obj, "picked_up_at", pu_at ? pu_at : "");
    cJSON_AddStringToObject(obj, "created_at", (const char *)sqlite3_column_text(stmt, 19));

    cJSON *notifs = cJSON_CreateArray();
    sqlite3_stmt *ns = NULL;
    if (sqlite3_prepare_v2(g_db,
            "SELECT ngo_name, ngo_email, distance_km, email_status, COALESCE(email_detail,''), "
            "       response_status, accept_token, sent_at, COALESCE(responded_at,'') "
            "FROM donation_notifications WHERE donation_id = ? ORDER BY distance_km ASC, id ASC;",
            -1, &ns, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(ns, 1, did);
        while (sqlite3_step(ns) == SQLITE_ROW) {
            cJSON *nrow = cJSON_CreateObject();
            cJSON_AddStringToObject(nrow, "ngo_name", (const char *)sqlite3_column_text(ns, 0));
            cJSON_AddStringToObject(nrow, "ngo_email", (const char *)sqlite3_column_text(ns, 1));
            cJSON_AddNumberToObject(nrow, "distance_km", sqlite3_column_double(ns, 2));
            const char *es = (const char *)sqlite3_column_text(ns, 3);
            cJSON_AddStringToObject(nrow, "email_status", es ? es : "");
            cJSON_AddStringToObject(nrow, "email_detail", (const char *)sqlite3_column_text(ns, 4));
            cJSON_AddStringToObject(nrow, "response_status", (const char *)sqlite3_column_text(ns, 5));
            cJSON_AddStringToObject(nrow, "sent_at", (const char *)sqlite3_column_text(ns, 7));
            cJSON_AddStringToObject(nrow, "responded_at", (const char *)sqlite3_column_text(ns, 8));
            if (include_tokens && base_url && *base_url) {
                const char *tok = (const char *)sqlite3_column_text(ns, 6);
                char url_buf[512];
                snprintf(url_buf, sizeof(url_buf), "%s/donation-claim.html?token=%s", base_url, tok ? tok : "");
                cJSON_AddStringToObject(nrow, "accept_url", url_buf);
            }
            cJSON_AddItemToArray(notifs, nrow);
        }
        sqlite3_finalize(ns);
    }
    cJSON_AddItemToObject(obj, "notifications", notifs);
    return obj;
}

void handle_admin_get_donations(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    expire_overdue_donations();

    char base_url[256];
    resolve_base_url(hm, base_url, sizeof(base_url));

    cJSON *summary = cJSON_CreateObject();
    sqlite3_stmt *sstmt = NULL;
    const char *ssql =
        "SELECT "
        "  COALESCE(SUM(CASE WHEN status = 'Picked Up' THEN servings_count ELSE 0 END), 0), "
        "  COALESCE(SUM(CASE WHEN status IN ('Sent','Accepted') THEN servings_count ELSE 0 END), 0), "
        "  COUNT(*), "
        "  COALESCE(SUM(CASE WHEN status = 'Sent' THEN 1 ELSE 0 END), 0), "
        "  COALESCE(SUM(CASE WHEN status = 'Accepted' THEN 1 ELSE 0 END), 0), "
        "  COALESCE(SUM(CASE WHEN status = 'Picked Up' THEN 1 ELSE 0 END), 0), "
        "  COALESCE(SUM(CASE WHEN status = 'Expired' THEN 1 ELSE 0 END), 0) "
        "FROM donations;";
    if (sqlite3_prepare_v2(g_db, ssql, -1, &sstmt, NULL) == SQLITE_OK) {
        if (sqlite3_step(sstmt) == SQLITE_ROW) {
            cJSON_AddNumberToObject(summary, "total_meals_donated", sqlite3_column_int(sstmt, 0));
            cJSON_AddNumberToObject(summary, "active_meals", sqlite3_column_int(sstmt, 1));
            cJSON_AddNumberToObject(summary, "total_donations", sqlite3_column_int(sstmt, 2));
            cJSON_AddNumberToObject(summary, "sent_count", sqlite3_column_int(sstmt, 3));
            cJSON_AddNumberToObject(summary, "accepted_count", sqlite3_column_int(sstmt, 4));
            cJSON_AddNumberToObject(summary, "picked_up_count", sqlite3_column_int(sstmt, 5));
            cJSON_AddNumberToObject(summary, "expired_count", sqlite3_column_int(sstmt, 6));
        }
        sqlite3_finalize(sstmt);
    }

    int verified_ngos = 0;
    if (sqlite3_prepare_v2(g_db, "SELECT COUNT(*) FROM ngos WHERE is_verified = 1;", -1, &sstmt, NULL) == SQLITE_OK) {
        if (sqlite3_step(sstmt) == SQLITE_ROW) verified_ngos = sqlite3_column_int(sstmt, 0);
        sqlite3_finalize(sstmt);
    }
    const char *provider = detect_email_provider();
    cJSON_AddNumberToObject(summary, "verified_ngos_count", verified_ngos);
    cJSON_AddBoolToObject(summary, "email_configured", strcmp(provider, "none") != 0);
    cJSON_AddStringToObject(summary, "email_provider", provider);

    char st_filter[32] = {0};
    get_query_param(hm, "status", st_filter, sizeof(st_filter));

    const char *dsql =
        "SELECT id, donation_code, food_items, servings_count, diet_type, "
        "       cooked_at, cooked_ts, pickup_deadline, deadline_ts, max_distance_km, status, "
        "       accepted_ngo_name, accepted_ngo_contact, accepted_ngo_phone, accepted_ngo_email, "
        "       notified_count, emailed_count, accepted_at, picked_up_at, created_at "
        "FROM donations "
        "WHERE (?1 = '' OR status = ?1) "
        "ORDER BY id DESC LIMIT 100;";
    sqlite3_stmt *dstmt = NULL;
    cJSON *list = cJSON_CreateArray();
    if (sqlite3_prepare_v2(g_db, dsql, -1, &dstmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(dstmt, 1, st_filter, -1, SQLITE_STATIC);
        while (sqlite3_step(dstmt) == SQLITE_ROW) {
            cJSON_AddItemToArray(list, build_donation_json(dstmt, 1, base_url));
        }
        sqlite3_finalize(dstmt);
    }

    cJSON *res = cJSON_CreateObject();
    cJSON_AddItemToObject(res, "summary", summary);
    cJSON_AddItemToObject(res, "donations", list);
    send_json_ok(c, res);
}

typedef struct {
    long long id;
    char name[128];
    char contact[128];
    char phone[64];
    char email[128];
    char area[128];
    double distance_km;
    char accept_token[64];
    char email_status[32];
    char email_detail[256];
} matched_ngo_t;

void handle_admin_create_donation(struct mg_connection *c, struct mg_http_message *hm) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }

    cJSON *j_safe = cJSON_GetObjectItemCaseSensitive(body, "safety_confirmed");
    if (!j_safe || !cJSON_IsTrue(j_safe)) {
        cJSON_Delete(body);
        send_error(c, 400, "Please confirm that \"Food is safe and stored properly\" before sending.");
        return;
    }

    const char *food_items = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "food_items"));
    cJSON *j_servings = cJSON_GetObjectItemCaseSensitive(body, "servings_count");
    const char *diet_type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "diet_type"));
    cJSON *j_cooked_ts = cJSON_GetObjectItemCaseSensitive(body, "cooked_ts");
    cJSON *j_deadline_ts = cJSON_GetObjectItemCaseSensitive(body, "deadline_ts");
    cJSON *j_max_dist = cJSON_GetObjectItemCaseSensitive(body, "max_distance_km");

    if (!food_items || strlen(food_items) < 3 || strlen(food_items) > 1000) {
        cJSON_Delete(body);
        send_error(c, 400, "Please describe the leftover food items.");
        return;
    }
    if (!cJSON_IsNumber(j_servings) || j_servings->valuedouble < 1 || j_servings->valuedouble > 10000) {
        cJSON_Delete(body);
        send_error(c, 400, "Quantity (number of people it can feed) must be at least 1.");
        return;
    }
    if (!diet_type || (strcmp(diet_type, "Veg") != 0 && strcmp(diet_type, "Non-Veg") != 0 && strcmp(diet_type, "Mixed") != 0)) {
        cJSON_Delete(body);
        send_error(c, 400, "Food type must be Veg, Non-Veg, or Mixed.");
        return;
    }
    if (!cJSON_IsNumber(j_cooked_ts) || !cJSON_IsNumber(j_deadline_ts)) {
        cJSON_Delete(body);
        send_error(c, 400, "Valid cooked time and pickup deadline are required.");
        return;
    }

    long long cooked_ts = (long long)j_cooked_ts->valuedouble;
    long long deadline_ts = (long long)j_deadline_ts->valuedouble;
    long long now_ts = (long long)time(NULL);
    if (deadline_ts <= cooked_ts) {
        cJSON_Delete(body);
        send_error(c, 400, "Pickup deadline must be after the time food was cooked.");
        return;
    }
    if (deadline_ts <= now_ts + 60) {
        cJSON_Delete(body);
        send_error(c, 400, "Pickup deadline must be in the future.");
        return;
    }

    double max_dist = (cJSON_IsNumber(j_max_dist) && j_max_dist->valuedouble > 0) ? j_max_dist->valuedouble : 15.0;
    int servings = (int)j_servings->valuedouble;
    int tz_off = get_effective_tz_offset(hm, body);

    char items_buf[1024], diet_buf[16];
    safe_strcpy(items_buf, food_items, sizeof(items_buf));
    safe_strcpy(diet_buf, diet_type, sizeof(diet_buf));
    cJSON_Delete(body);

    int now_min = get_local_minutes_of_day(tz_off);

    /* Query verified NGOs within radius, ordered nearest first */
    matched_ngo_t *matched = NULL;
    int matched_count = 0, matched_cap = 0;

    sqlite3_stmt *nstmt = NULL;
    const char *nsql =
        "SELECT id, name, contact_person, phone, email, area, distance_km, "
        "       pickup_open_time, pickup_close_time "
        "FROM ngos "
        "WHERE is_verified = 1 AND distance_km <= ? "
        "ORDER BY distance_km ASC, id ASC;";
    if (sqlite3_prepare_v2(g_db, nsql, -1, &nstmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Failed to look up NGOs"); return;
    }
    sqlite3_bind_double(nstmt, 1, max_dist);

    while (sqlite3_step(nstmt) == SQLITE_ROW) {
        const char *open_t = (const char *)sqlite3_column_text(nstmt, 7);
        const char *close_t = (const char *)sqlite3_column_text(nstmt, 8);
        if (!is_ngo_open_at_minutes(open_t, close_t, now_min)) {
            continue;
        }
        if (matched_count == matched_cap) {
            matched_cap = matched_cap == 0 ? 16 : matched_cap * 2;
            matched_ngo_t *tmp = (matched_ngo_t *)realloc(matched, (size_t)matched_cap * sizeof(matched_ngo_t));
            if (!tmp) break;
            matched = tmp;
        }
        matched_ngo_t *m = &matched[matched_count++];
        memset(m, 0, sizeof(*m));
        m->id = sqlite3_column_int64(nstmt, 0);
        safe_strcpy(m->name, (const char *)sqlite3_column_text(nstmt, 1), sizeof(m->name));
        safe_strcpy(m->contact, (const char *)sqlite3_column_text(nstmt, 2), sizeof(m->contact));
        safe_strcpy(m->phone, (const char *)sqlite3_column_text(nstmt, 3), sizeof(m->phone));
        safe_strcpy(m->email, (const char *)sqlite3_column_text(nstmt, 4), sizeof(m->email));
        safe_strcpy(m->area, (const char *)sqlite3_column_text(nstmt, 5), sizeof(m->area));
        m->distance_km = sqlite3_column_double(nstmt, 6);
        generate_random_token(m->accept_token, 48);
    }
    sqlite3_finalize(nstmt);

    if (matched_count == 0) {
        free(matched);
        char msg[220];
        snprintf(msg, sizeof(msg),
                 "No verified NGOs within %.1f km are currently open for pickup. Please add/verify an NGO or adjust pickup hours/radius.",
                 max_dist);
        send_error(c, 400, msg);
        return;
    }

    /* Load restaurant contact info for the email */
    char rest_name[128] = "Spice & Zest Bistro";
    char rest_phone[64] = "";
    char rest_addr[256] = "";
    {
        sqlite3_stmt *rstmt = NULL;
        if (sqlite3_prepare_v2(g_db,
                "SELECT name, COALESCE(phone,''), COALESCE(address,'') FROM restaurants WHERE id = 1 LIMIT 1;",
                -1, &rstmt, NULL) == SQLITE_OK) {
            if (sqlite3_step(rstmt) == SQLITE_ROW) {
                safe_strcpy(rest_name, (const char *)sqlite3_column_text(rstmt, 0), sizeof(rest_name));
                safe_strcpy(rest_phone, (const char *)sqlite3_column_text(rstmt, 1), sizeof(rest_phone));
                safe_strcpy(rest_addr, (const char *)sqlite3_column_text(rstmt, 2), sizeof(rest_addr));
            }
            sqlite3_finalize(rstmt);
        }
    }

    char cooked_str[64], deadline_str[64];
    format_local_datetime(cooked_ts, tz_off, cooked_str, sizeof(cooked_str));
    format_local_datetime(deadline_ts, tz_off, deadline_str, sizeof(deadline_str));

    char code_rand[10];
    generate_random_token(code_rand, 6);
    for (int i = 0; code_rand[i]; i++) code_rand[i] = (char)toupper((unsigned char)code_rand[i]);
    char donation_code[32];
    snprintf(donation_code, sizeof(donation_code), "DON-%s", code_rand);

    char base_url[256];
    resolve_base_url(hm, base_url, sizeof(base_url));

    /* Dispatch emails nearest-first */
    int emailed_ok_count = 0;
    char esc_rest[256], esc_addr[512], esc_phone[128], esc_items[2048], esc_diet[32];
    char esc_cooked[96], esc_deadline[96];
    html_escape_str(rest_name, esc_rest, sizeof(esc_rest));
    html_escape_str(rest_addr, esc_addr, sizeof(esc_addr));
    html_escape_str(rest_phone, esc_phone, sizeof(esc_phone));
    html_escape_str(items_buf, esc_items, sizeof(esc_items));
    html_escape_str(diet_buf, esc_diet, sizeof(esc_diet));
    html_escape_str(cooked_str, esc_cooked, sizeof(esc_cooked));
    html_escape_str(deadline_str, esc_deadline, sizeof(esc_deadline));

    for (int i = 0; i < matched_count; i++) {
        matched_ngo_t *m = &matched[i];
        char accept_url[512];
        snprintf(accept_url, sizeof(accept_url), "%s/donation-claim.html?token=%s", base_url, m->accept_token);

        char esc_ngo[256], esc_url[600];
        html_escape_str(m->name, esc_ngo, sizeof(esc_ngo));
        html_escape_str(accept_url, esc_url, sizeof(esc_url));

        char subject[256];
        snprintf(subject, sizeof(subject), "[Food Donation Alert %s] %s for ~%d people - %s",
                 donation_code, diet_buf, servings, rest_name);

        char html_body[8192];
        snprintf(html_body, sizeof(html_body),
            "<div style=\"font-family:Arial,sans-serif;max-width:600px;margin:0 auto;border:1px solid #e7e5e4;border-radius:12px;overflow:hidden;\">"
            "  <div style=\"background:#ea580c;color:#ffffff;padding:18px 24px;\">"
            "    <h2 style=\"margin:0;font-size:20px;\">Fresh Leftover Food Available for Pickup</h2>"
            "    <p style=\"margin:4px 0 0;font-size:13px;opacity:0.95;\">%s (%s)</p>"
            "  </div>"
            "  <div style=\"padding:20px 24px;color:#1c1917;\">"
            "    <p style=\"margin-top:0;\">Hello <strong>%s</strong> (%.1f km away),</p>"
            "    <p><strong>%s</strong> has safe, properly stored leftover food ready for immediate pickup:</p>"
            "    <table style=\"width:100%%;border-collapse:collapse;margin:14px 0;font-size:14px;\">"
            "      <tr><td style=\"padding:8px;border-bottom:1px solid #e7e5e4;color:#64748b;\">Food Items</td><td style=\"padding:8px;border-bottom:1px solid #e7e5e4;\"><strong>%s</strong></td></tr>"
            "      <tr><td style=\"padding:8px;border-bottom:1px solid #e7e5e4;color:#64748b;\">Feeds Approx.</td><td style=\"padding:8px;border-bottom:1px solid #e7e5e4;\"><strong>%d people</strong></td></tr>"
            "      <tr><td style=\"padding:8px;border-bottom:1px solid #e7e5e4;color:#64748b;\">Food Type</td><td style=\"padding:8px;border-bottom:1px solid #e7e5e4;\"><strong>%s</strong></td></tr>"
            "      <tr><td style=\"padding:8px;border-bottom:1px solid #e7e5e4;color:#64748b;\">Time Cooked</td><td style=\"padding:8px;border-bottom:1px solid #e7e5e4;\">%s</td></tr>"
            "      <tr><td style=\"padding:8px;border-bottom:1px solid #e7e5e4;color:#64748b;\">Pickup Deadline</td><td style=\"padding:8px;border-bottom:1px solid #e7e5e4;\"><strong style=\"color:#dc2626;\">%s</strong></td></tr>"
            "      <tr><td style=\"padding:8px;border-bottom:1px solid #e7e5e4;color:#64748b;\">Pickup Address</td><td style=\"padding:8px;border-bottom:1px solid #e7e5e4;\">%s</td></tr>"
            "      <tr><td style=\"padding:8px;color:#64748b;\">Restaurant Phone</td><td style=\"padding:8px;\"><strong>%s</strong></td></tr>"
            "    </table>"
            "    <p style=\"margin:22px 0;text-align:center;\">"
            "      <a href=\"%s\" style=\"display:inline-block;background:#16a34a;color:#ffffff;text-decoration:none;font-weight:bold;padding:13px 28px;border-radius:999px;\">Accept Pickup Now</a>"
            "    </p>"
            "    <p style=\"font-size:12px;color:#64748b;margin-bottom:0;\">Note: The first NGO to accept gets the pickup. If the button does not work, open: %s</p>"
            "  </div>"
            "</div>",
            esc_rest, donation_code, esc_ngo, m->distance_km, esc_rest,
            esc_items, servings, esc_diet, esc_cooked, esc_deadline,
            esc_addr, esc_phone, esc_url, esc_url);

        char text_body[3072];
        snprintf(text_body, sizeof(text_body),
            "Food Donation Alert (%s) from %s\n\n"
            "Hello %s (%.1f km away),\n"
            "Safe, properly stored leftover food is available for pickup:\n"
            "- Items: %s\n"
            "- Quantity: Feeds ~%d people\n"
            "- Type: %s\n"
            "- Time Cooked: %s\n"
            "- Pickup Deadline: %s\n"
            "- Restaurant Address: %s\n"
            "- Restaurant Phone: %s\n\n"
            "Accept Pickup (first NGO to accept gets it):\n%s\n",
            donation_code, rest_name, m->name, m->distance_km,
            items_buf, servings, diet_buf, cooked_str, deadline_str,
            rest_addr, rest_phone, accept_url);

        if (dispatch_donation_email(m->name, m->email, subject, html_body, text_body,
                                    m->email_status, sizeof(m->email_status),
                                    m->email_detail, sizeof(m->email_detail)) == 0) {
            if (strcmp(m->email_status, "Sent") == 0) emailed_ok_count++;
        }
    }

    if (db_begin_tx() != 0) {
        free(matched);
        send_error(c, 500, "Database transaction error");
        return;
    }

    const char *ins_don =
        "INSERT INTO donations (donation_code, food_items, servings_count, diet_type, "
        "                       cooked_at, cooked_ts, pickup_deadline, deadline_ts, max_distance_km, "
        "                       safety_confirmed, status, notified_count, emailed_count, created_by_admin_id) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 1, 'Sent', ?, ?, ?);";
    sqlite3_stmt *dstmt = NULL;
    if (sqlite3_prepare_v2(g_db, ins_don, -1, &dstmt, NULL) != SQLITE_OK) {
        db_rollback_tx();
        free(matched);
        send_error(c, 500, "Failed to record donation");
        return;
    }
    sqlite3_bind_text(dstmt, 1, donation_code, -1, SQLITE_STATIC);
    sqlite3_bind_text(dstmt, 2, items_buf, -1, SQLITE_STATIC);
    sqlite3_bind_int(dstmt, 3, servings);
    sqlite3_bind_text(dstmt, 4, diet_buf, -1, SQLITE_STATIC);
    sqlite3_bind_text(dstmt, 5, cooked_str, -1, SQLITE_STATIC);
    sqlite3_bind_int64(dstmt, 6, cooked_ts);
    sqlite3_bind_text(dstmt, 7, deadline_str, -1, SQLITE_STATIC);
    sqlite3_bind_int64(dstmt, 8, deadline_ts);
    sqlite3_bind_double(dstmt, 9, max_dist);
    sqlite3_bind_int(dstmt, 10, matched_count);
    sqlite3_bind_int(dstmt, 11, emailed_ok_count);
    sqlite3_bind_int64(dstmt, 12, admin.user_id);

    if (sqlite3_step(dstmt) != SQLITE_DONE) {
        sqlite3_finalize(dstmt);
        db_rollback_tx();
        free(matched);
        send_error(c, 500, "Failed to save donation");
        return;
    }
    sqlite3_finalize(dstmt);
    long long donation_id = sqlite3_last_insert_rowid(g_db);

    const char *ins_notif =
        "INSERT INTO donation_notifications "
        "(donation_id, ngo_id, ngo_name, ngo_email, distance_km, accept_token, email_status, email_detail, response_status) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, 'Pending');";
    sqlite3_stmt *nins = NULL;
    if (sqlite3_prepare_v2(g_db, ins_notif, -1, &nins, NULL) == SQLITE_OK) {
        for (int i = 0; i < matched_count; i++) {
            sqlite3_reset(nins);
            sqlite3_bind_int64(nins, 1, donation_id);
            sqlite3_bind_int64(nins, 2, matched[i].id);
            sqlite3_bind_text(nins, 3, matched[i].name, -1, SQLITE_STATIC);
            sqlite3_bind_text(nins, 4, matched[i].email, -1, SQLITE_STATIC);
            sqlite3_bind_double(nins, 5, matched[i].distance_km);
            sqlite3_bind_text(nins, 6, matched[i].accept_token, -1, SQLITE_STATIC);
            sqlite3_bind_text(nins, 7, matched[i].email_status, -1, SQLITE_STATIC);
            sqlite3_bind_text(nins, 8, matched[i].email_detail, -1, SQLITE_STATIC);
            sqlite3_step(nins);
        }
        sqlite3_finalize(nins);
    }

    db_commit_tx();
    free(matched);

    cJSON *created = NULL;
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(g_db,
            "SELECT id, donation_code, food_items, servings_count, diet_type, "
            "       cooked_at, cooked_ts, pickup_deadline, deadline_ts, max_distance_km, status, "
            "       accepted_ngo_name, accepted_ngo_contact, accepted_ngo_phone, accepted_ngo_email, "
            "       notified_count, emailed_count, accepted_at, picked_up_at, created_at "
            "FROM donations WHERE id = ? LIMIT 1;", -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(q, 1, donation_id);
        if (sqlite3_step(q) == SQLITE_ROW) {
            created = build_donation_json(q, 1, base_url);
        }
        sqlite3_finalize(q);
    }

    if (created) {
        const char *provider = detect_email_provider();
        cJSON_AddStringToObject(created, "email_mode", strcmp(provider, "none") == 0 ? "simulated" : "live");
        cJSON_AddStringToObject(created, "email_provider", provider);
        ws_broadcast_event("donation_updated", created);
    }
    send_json_ok(c, created ? created : cJSON_CreateObject());
}

void handle_admin_update_donation_status(struct mg_connection *c, struct mg_http_message *hm, long long id) {
    auth_user_t admin;
    if (!require_admin(c, hm, &admin)) return;

    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }
    const char *next_status = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "status"));
    if (!next_status || (strcmp(next_status, "Picked Up") != 0 && strcmp(next_status, "Expired") != 0)) {
        cJSON_Delete(body);
        send_error(c, 400, "Status can only be updated to 'Picked Up' or 'Expired'");
        return;
    }
    char st_buf[24];
    safe_strcpy(st_buf, next_status, sizeof(st_buf));
    cJSON_Delete(body);

    const char *sql = (strcmp(st_buf, "Picked Up") == 0)
        ? "UPDATE donations SET status = 'Picked Up', picked_up_at = CURRENT_TIMESTAMP, updated_at = CURRENT_TIMESTAMP WHERE id = ? AND status = 'Accepted';"
        : "UPDATE donations SET status = 'Expired', updated_at = CURRENT_TIMESTAMP WHERE id = ? AND status IN ('Sent','Accepted');";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        send_error(c, 500, "Failed to update donation status"); return;
    }
    sqlite3_bind_int64(stmt, 1, id);
    sqlite3_step(stmt);
    int changed = sqlite3_changes(g_db);
    sqlite3_finalize(stmt);

    if (changed == 0) {
        send_error(c, 400, "Donation not found or cannot transition from its current status");
        return;
    }

    if (strcmp(st_buf, "Expired") == 0) {
        sqlite3_stmt *ns = NULL;
        if (sqlite3_prepare_v2(g_db,
                "UPDATE donation_notifications SET response_status = 'Expired' "
                "WHERE donation_id = ? AND response_status = 'Pending';", -1, &ns, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(ns, 1, id);
            sqlite3_step(ns);
            sqlite3_finalize(ns);
        }
    }

    cJSON *ev = cJSON_CreateObject();
    cJSON_AddNumberToObject(ev, "id", (double)id);
    cJSON_AddStringToObject(ev, "status", st_buf);
    ws_broadcast_event("donation_updated", ev);
    send_json_ok(c, ev);
}

/* =========================================================================
 * Public NGO Claim Endpoints (Token-Authenticated)
 * ========================================================================= */

static cJSON *load_claim_view_by_token(const char *token) {
    const char *sql =
        "SELECT d.id, d.donation_code, d.food_items, d.servings_count, d.diet_type, "
        "       d.cooked_at, d.pickup_deadline, d.deadline_ts, d.status, "
        "       n.ngo_name, n.distance_km, n.response_status, "
        "       COALESCE(d.accepted_ngo_name,''), "
        "       r.name, COALESCE(r.address,''), COALESCE(r.phone,'') "
        "FROM donation_notifications n "
        "JOIN donations d ON d.id = n.donation_id "
        "LEFT JOIN restaurants r ON r.id = 1 "
        "WHERE n.accept_token = ? LIMIT 1;";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) return NULL;
    sqlite3_bind_text(stmt, 1, token, -1, SQLITE_STATIC);

    cJSON *res = NULL;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        res = cJSON_CreateObject();
        const char *don_status = (const char *)sqlite3_column_text(stmt, 8);
        const char *resp_status = (const char *)sqlite3_column_text(stmt, 11);

        const char *claim_state = "available";
        if (strcmp(don_status, "Expired") == 0) {
            claim_state = "expired";
        } else if (strcmp(don_status, "Picked Up") == 0) {
            claim_state = (strcmp(resp_status, "Accepted") == 0) ? "picked_up_by_you" : "taken";
        } else if (strcmp(don_status, "Accepted") == 0) {
            claim_state = (strcmp(resp_status, "Accepted") == 0) ? "accepted_by_you" : "taken";
        }

        cJSON_AddStringToObject(res, "claim_state", claim_state);
        cJSON_AddStringToObject(res, "donation_code", (const char *)sqlite3_column_text(stmt, 1));
        cJSON_AddStringToObject(res, "food_items", (const char *)sqlite3_column_text(stmt, 2));
        cJSON_AddNumberToObject(res, "servings_count", sqlite3_column_int(stmt, 3));
        cJSON_AddStringToObject(res, "diet_type", (const char *)sqlite3_column_text(stmt, 4));
        cJSON_AddStringToObject(res, "cooked_at", (const char *)sqlite3_column_text(stmt, 5));
        cJSON_AddStringToObject(res, "pickup_deadline", (const char *)sqlite3_column_text(stmt, 6));
        cJSON_AddNumberToObject(res, "deadline_ts", (double)sqlite3_column_int64(stmt, 7));
        cJSON_AddStringToObject(res, "status", don_status);
        cJSON_AddStringToObject(res, "ngo_name", (const char *)sqlite3_column_text(stmt, 9));
        cJSON_AddNumberToObject(res, "distance_km", sqlite3_column_double(stmt, 10));

        cJSON *rest = cJSON_CreateObject();
        const char *rn = (const char *)sqlite3_column_text(stmt, 13);
        cJSON_AddStringToObject(rest, "name", rn ? rn : "Spice & Zest Bistro");
        cJSON_AddStringToObject(rest, "address", (const char *)sqlite3_column_text(stmt, 14));
        cJSON_AddStringToObject(rest, "phone", (const char *)sqlite3_column_text(stmt, 15));
        cJSON_AddItemToObject(res, "restaurant", rest);
    }
    sqlite3_finalize(stmt);
    return res;
}

void handle_donation_claim_get(struct mg_connection *c, struct mg_http_message *hm) {
    char token[128] = {0};
    if (get_query_param(hm, "token", token, sizeof(token)) != 0 || strlen(token) < 16) {
        send_error(c, 400, "Invalid or missing donation claim token"); return;
    }

    expire_overdue_donations();

    cJSON *view = load_claim_view_by_token(token);
    if (!view) {
        send_error(c, 404, "Donation alert link not found"); return;
    }
    send_json_ok(c, view);
}

void handle_donation_claim_post(struct mg_connection *c, struct mg_http_message *hm) {
    cJSON *body = parse_json_body(hm);
    if (!body) { send_error(c, 400, "Invalid JSON body"); return; }
    const char *raw_tok = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "token"));
    if (!raw_tok || strlen(raw_tok) < 16) {
        cJSON_Delete(body);
        send_error(c, 400, "Invalid or missing donation claim token");
        return;
    }
    char token[128];
    safe_strcpy(token, raw_tok, sizeof(token));
    cJSON_Delete(body);

    if (db_begin_tx() != 0) {
        send_error(c, 500, "Database transaction error"); return;
    }

    expire_overdue_donations();

    long long notif_id = 0, donation_id = 0, ngo_id = 0;
    char ngo_name[128] = {0}, ngo_email[128] = {0}, ngo_contact[128] = {0}, ngo_phone[64] = {0};
    char don_status[32] = {0};

    const char *qsql =
        "SELECT n.id, n.donation_id, COALESCE(n.ngo_id, 0), n.ngo_name, n.ngo_email, "
        "       COALESCE(g.contact_person,''), COALESCE(g.phone,''), d.status "
        "FROM donation_notifications n "
        "JOIN donations d ON d.id = n.donation_id "
        "LEFT JOIN ngos g ON g.id = n.ngo_id "
        "WHERE n.accept_token = ? LIMIT 1;";
    sqlite3_stmt *qstmt = NULL;
    if (sqlite3_prepare_v2(g_db, qsql, -1, &qstmt, NULL) != SQLITE_OK) {
        db_rollback_tx();
        send_error(c, 500, "Failed to verify claim token");
        return;
    }
    sqlite3_bind_text(qstmt, 1, token, -1, SQLITE_STATIC);
    int found = 0;
    if (sqlite3_step(qstmt) == SQLITE_ROW) {
        found = 1;
        notif_id = sqlite3_column_int64(qstmt, 0);
        donation_id = sqlite3_column_int64(qstmt, 1);
        ngo_id = sqlite3_column_int64(qstmt, 2);
        safe_strcpy(ngo_name, (const char *)sqlite3_column_text(qstmt, 3), sizeof(ngo_name));
        safe_strcpy(ngo_email, (const char *)sqlite3_column_text(qstmt, 4), sizeof(ngo_email));
        safe_strcpy(ngo_contact, (const char *)sqlite3_column_text(qstmt, 5), sizeof(ngo_contact));
        safe_strcpy(ngo_phone, (const char *)sqlite3_column_text(qstmt, 6), sizeof(ngo_phone));
        safe_strcpy(don_status, (const char *)sqlite3_column_text(qstmt, 7), sizeof(don_status));
    }
    sqlite3_finalize(qstmt);

    if (!found) {
        db_rollback_tx();
        send_error(c, 404, "Donation alert link not found");
        return;
    }

    int claimed_now = 0;
    if (strcmp(don_status, "Sent") == 0) {
        sqlite3_stmt *ustmt = NULL;
        const char *usql =
            "UPDATE donations SET status = 'Accepted', "
            "  accepted_ngo_id = NULLIF(?, 0), accepted_ngo_name = ?, accepted_ngo_contact = ?, "
            "  accepted_ngo_phone = ?, accepted_ngo_email = ?, "
            "  accepted_at = CURRENT_TIMESTAMP, updated_at = CURRENT_TIMESTAMP "
            "WHERE id = ? AND status = 'Sent';";
        if (sqlite3_prepare_v2(g_db, usql, -1, &ustmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(ustmt, 1, ngo_id);
            sqlite3_bind_text(ustmt, 2, ngo_name, -1, SQLITE_STATIC);
            sqlite3_bind_text(ustmt, 3, ngo_contact, -1, SQLITE_STATIC);
            sqlite3_bind_text(ustmt, 4, ngo_phone, -1, SQLITE_STATIC);
            sqlite3_bind_text(ustmt, 5, ngo_email, -1, SQLITE_STATIC);
            sqlite3_bind_int64(ustmt, 6, donation_id);
            sqlite3_step(ustmt);
            claimed_now = (sqlite3_changes(g_db) == 1);
            sqlite3_finalize(ustmt);
        }

        if (claimed_now) {
            sqlite3_stmt *n1 = NULL;
            if (sqlite3_prepare_v2(g_db,
                    "UPDATE donation_notifications SET response_status = 'Accepted', responded_at = CURRENT_TIMESTAMP WHERE id = ?;",
                    -1, &n1, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(n1, 1, notif_id);
                sqlite3_step(n1);
                sqlite3_finalize(n1);
            }
            sqlite3_stmt *n2 = NULL;
            if (sqlite3_prepare_v2(g_db,
                    "UPDATE donation_notifications SET response_status = 'Taken' WHERE donation_id = ? AND id != ?;",
                    -1, &n2, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(n2, 1, donation_id);
                sqlite3_bind_int64(n2, 2, notif_id);
                sqlite3_step(n2);
                sqlite3_finalize(n2);
            }
        }
    }

    db_commit_tx();

    cJSON *view = load_claim_view_by_token(token);
    if (!view) {
        send_error(c, 500, "Failed to load updated donation view");
        return;
    }
    cJSON_AddBoolToObject(view, "claimed_now", claimed_now);

    if (claimed_now) {
        cJSON *ev = cJSON_CreateObject();
        cJSON_AddNumberToObject(ev, "id", (double)donation_id);
        cJSON_AddStringToObject(ev, "status", "Accepted");
        cJSON_AddStringToObject(ev, "accepted_ngo_name", ngo_name);
        ws_broadcast_event("donation_updated", ev);
        cJSON_Delete(ev);
    }

    send_json_ok(c, view);
}
