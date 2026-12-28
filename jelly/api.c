/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/api.h"
#include <stdlib.h>
#include <strings.h>
#include "jelly/parse.h"
#include "jelly/playback.h"
#include "jelly/trickplay.h"
#include "io/http.h"
#include "base/json.h"
#include "base/log.h"
#include "port/port.h"

#define API_BODY_CAP (256 * 1024)
/* A 96-item list page with Overview fields needs ~330 KB of DOM; 256 KB made
 * the poster preload stop with a JSON parse error on large libraries. */
#define API_ARENA_CAP (512 * 1024)

static uint8_t  g_body[API_BODY_CAP];
static uint8_t  g_arena_mem[API_ARENA_CAP];
static PfArena  g_arena;
static int      g_arena_ready;

static void auth_header(const ApiCtx *ctx, int with_token, char *buf, size_t cap)
{
    char device[64];
    size_t i;
    pf_strlcpy(device, ctx->conn.device_name, sizeof(device));
    for (i = 0; device[i]; i++) {
        if (device[i] == '"' || device[i] == '\\' || device[i] == '\r' ||
            device[i] == '\n')
            device[i] = ' ';
    }
    if (with_token && ctx->session.token[0])
        snprintf(buf, cap,
                 "Authorization: MediaBrowser Token=\"%s\", Client=\"%s\", Device=\"%s\", DeviceId=\"%s\", Version=\"%s\"\r\n",
                 ctx->session.token, PF_CLIENT_NAME, device, ctx->session.device_id, PF_VERSION);
    else
        snprintf(buf, cap,
                 "Authorization: MediaBrowser Client=\"%s\", Device=\"%s\", DeviceId=\"%s\", Version=\"%s\"\r\n",
                 PF_CLIENT_NAME, device, ctx->session.device_id, PF_VERSION);
}

/* pf_url_add reports success even when snprintf truncated the query, so track
 * the builder ourselves and fail loudly instead of sending a cut request. */
static void query_begin(PfStr *q, char *buf, size_t cap)
{
    q->buf = buf;
    q->cap = cap;
    q->len = strlen(buf);
    q->overflow = 0;
}

static int query_add(PfStr *q, const char *key, const char *value)
{
    int rc;
    if (q->overflow) return PF_E_MEM;
    rc = pf_url_add(q->buf, q->cap, key, value);
    if (rc != PF_OK) {
        q->overflow = 1;
        return PF_E_MEM;
    }
    q->len = strlen(q->buf);
    if (q->len + 1 >= q->cap) {
        q->overflow = 1;
        return PF_E_MEM;
    }
    return PF_OK;
}

static int query_add_int(PfStr *q, const char *key, long long value)
{
    int rc;
    if (q->overflow) return PF_E_MEM;
    rc = pf_url_add_int(q->buf, q->cap, key, value);
    if (rc != PF_OK) {
        q->overflow = 1;
        return PF_E_MEM;
    }
    q->len = strlen(q->buf);
    if (q->len + 1 >= q->cap) {
        q->overflow = 1;
        return PF_E_MEM;
    }
    return PF_OK;
}

static PfResult query_done(PfStr *q, char *err, size_t errcap)
{
    if (!q->overflow) return PF_OK;
    if (err && errcap) snprintf(err, errcap, "Request is too large");
    return PF_E_MEM;
}

static PfResult api_request(ApiCtx *ctx, const char *method, const char *path,
                            const char *content_type, const void *body, size_t body_len,
                            int allow_reauth, int with_token,
                            uint8_t *out, size_t cap, size_t *out_len,
                            char *err, size_t errcap)
{
    char hdr[800];
    char hdr2[800];
    PfHttpResult hr;
    PfResult r;
    int reauth_done = 0, transient_tries = 0;

    if (!ctx || !path) return PF_E_ARG;
    if (!out) { out = g_body; cap = sizeof(g_body); }
    if (!err) return PF_E_ARG;

    for (;;) {
        auth_header(ctx, with_token, hdr, sizeof(hdr));
        if (content_type && *content_type) {
            snprintf(hdr2, sizeof(hdr2), "%sContent-Type: %s\r\nAccept: application/json\r\n",
                     hdr, content_type);
        } else {
            snprintf(hdr2, sizeof(hdr2), "%sAccept: application/json\r\n", hdr);
        }
        r = pf_http_request_timeout(&ctx->conn, ctx->io_timeout_ms, method,
                                    path, hdr2, body, body_len, out, cap, &hr,
                                    err, errcap);
        ctx->last_http = hr.status;
        if (out_len) *out_len = hr.body_len;
        if (r == PF_OK) return PF_OK;

        if (hr.status == 401 || hr.status == 403) {
            if (allow_reauth && with_token && !reauth_done && ctx->conn.user[0]) {
                char aerr[API_ERR_MAX];
                PfResult ar;
                pf_logf("api: got %d, re-authenticating once", hr.status);
                ar = api_authenticate(ctx, aerr, sizeof(aerr));
                if (ar == PF_OK) {
                    reauth_done = 1;
                    continue;
                }
                snprintf(err, errcap, "Session expired. Sign in again.");
                return PF_E_AUTH;
            }
            snprintf(err, errcap, hr.status == 401 ? "Not signed in or wrong password"
                                                   : "Sign-in is not allowed");
            return PF_E_AUTH;
        }
        if (r == PF_E_NOT_JELLYFIN) {
            snprintf(err, errcap, "Server is not a Jellyfin server");
            return r;
        }
        if (r == PF_E_HTTP) {
            if (hr.status == 404)
                snprintf(err, errcap, "Not found on the server");
            else if (hr.status >= 500)
                snprintf(err, errcap, "Jellyfin server error (%d)", hr.status);
            else
                snprintf(err, errcap, "Server rejected the request (%d)", hr.status);
            return r;
        }
        if (r == PF_E_MEM && hr.truncated) {
            snprintf(err, errcap, "Server response was too large");
            return r;
        }
        /* Bounded retries for a dropped connection or a 5xx: the UI should
         * not show an error for a hiccup that clears on its own.  Only
         * idempotent GETs without a body are retried, never POST/DELETE. */
        if (transient_tries < 2 && !body_len && !strcmp(method, "GET") &&
            (pf_result_is_transient(r) || hr.status == 408 ||
             hr.status == 429 || hr.status >= 500)) {
            int delay = transient_tries == 0 ? 200 : 600;
            transient_tries++;
            delay += (int)(port_random() % 151u);
            pf_logf("api: retrying %s after %s", path,
                    err[0] ? err : pf_result_str(r));
            err[0] = 0;
            port_sleep_ms(delay);
            continue;
        }
        if (!err[0]) snprintf(err, errcap, "%s", pf_result_str(r));
        return r;
    }
}

static void ensure_arena(void)
{
    if (!g_arena_ready) {
        pf_arena_init(&g_arena, g_arena_mem, sizeof(g_arena_mem));
        g_arena_ready = 1;
    }
}

static PfJson *api_get_json(ApiCtx *ctx, const char *path, int with_token,
                            char *err, size_t errcap)
{
    PfResult r;
    size_t len = 0;
    PfJson *root = NULL;
    ensure_arena();
    pf_arena_reset(&g_arena);
    r = api_request(ctx, "GET", path, NULL, NULL, 0, 1, with_token,
                    g_body, sizeof(g_body), &len, err, errcap);
    if (r != PF_OK) return NULL;
    if (len == 0) {
        snprintf(err, errcap, "Server returned an empty response");
        return NULL;
    }
    if (g_body[0] == '<' || g_body[0] == '\r' || g_body[0] == '\n') {
        snprintf(err, errcap, "Server is not a Jellyfin server");
        pf_logf("api: non-JSON response from %s", path);
        return NULL;
    }
    if (pf_json_parse((const char *)g_body, len, &g_arena, &root) != PF_OK) {
        snprintf(err, errcap, "Could not read the server response");
        pf_logf("api: JSON parse failed for %s (%u bytes)", path, (unsigned)len);
        return NULL;
    }
    return root;
}

void api_init(ApiCtx *ctx, const Settings *s)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->conn = s->conn;
    pf_strlcpy(ctx->session.token, s->token, sizeof(ctx->session.token));
    pf_strlcpy(ctx->session.user_id, s->user_id, sizeof(ctx->session.user_id));
    pf_strlcpy(ctx->session.server_name, s->conn.server_name,
               sizeof(ctx->session.server_name));
    pf_strlcpy(ctx->session.server_version, s->server_version,
               sizeof(ctx->session.server_version));
    pf_strlcpy(ctx->session.device_id, s->device_id, sizeof(ctx->session.device_id));
    if (!ctx->session.device_id[0])
        snprintf(ctx->session.device_id, sizeof(ctx->session.device_id),
                 "aglantha-%08x", (unsigned)port_random());
    if (!ctx->conn.device_name[0])
        pf_strlcpy(ctx->conn.device_name, "PSP", sizeof(ctx->conn.device_name));
}

void api_clear_auth(ApiCtx *ctx)
{
    if (!ctx) return;
    memset(ctx->session.token, 0, sizeof(ctx->session.token));
    memset(ctx->session.user_id, 0, sizeof(ctx->session.user_id));
}

void api_set_conn(ApiCtx *ctx, const PfConnConfig *conn)
{
    if (!ctx || !conn) return;
    ctx->conn = *conn;
}

PfResult api_public_info(ApiCtx *ctx, char *err, size_t errcap)
{
    PfJson *root;
    const char *product, *name, *version;
    if (!ctx) return PF_E_ARG;
    root = api_get_json(ctx, "/System/Info/Public", 0, err, errcap);
    if (!root) {
        if (err[0] && strstr(err, "Not found")) {
            snprintf(err, errcap, "No Jellyfin API at that address");
            return PF_E_NOT_JELLYFIN;
        }
        if (err[0] && strstr(err, "Jellyfin"))
            return PF_E_NOT_JELLYFIN;
        return PF_E_NET;
    }
    product = pf_json_str(pf_json_get(root, "ProductName"), "");
    name = pf_json_str(pf_json_get(root, "ServerName"), "");
    version = pf_json_str(pf_json_get(root, "Version"), "");
    if (product[0] && !pf_strcasestr(product, "jellyfin")) {
        snprintf(err, errcap, "That server is not Jellyfin (%s)", product);
        return PF_E_NOT_JELLYFIN;
    }
    if (!product[0] && (!name[0] || !version[0])) {
        snprintf(err, errcap, "That server does not look like Jellyfin");
        return PF_E_NOT_JELLYFIN;
    }
    pf_strlcpy(ctx->session.server_name, name, sizeof(ctx->session.server_name));
    pf_strlcpy(ctx->session.server_version, version, sizeof(ctx->session.server_version));
    if (ctx->session.server_name[0])
        pf_strlcpy(ctx->conn.server_name, ctx->session.server_name, sizeof(ctx->conn.server_name));
    pf_logf("api: Jellyfin %s at %s:%d", version, ctx->conn.host, ctx->conn.port);
    return PF_OK;
}

PfResult api_authenticate(ApiCtx *ctx, char *err, size_t errcap)
{
    char body[512];
    PfStr jb;
    char hdr[600];
    size_t len = 0;
    PfResult r;
    PfJson *root;
    const char *token, *uid, *uname;

    if (!ctx) return PF_E_ARG;
    if (!ctx->conn.host[0]) {
        snprintf(err, errcap, "No server address is set");
        return PF_E_ARG;
    }
    r = api_public_info(ctx, err, errcap);
    if (r != PF_OK) return r;

    if (!ctx->conn.user[0]) {
        /* A server with sign-in disabled still needs a user id for the API.
         * Ask for the public user list and use its single/first entry. */
        root = api_get_json(ctx, "/Users/Public", 0, err, errcap);
        if (root) {
            const PfJson *first = pf_json_at(root, 0);
            const char *name = pf_json_str(pf_json_get(first, "Name"), "");
            if (name[0]) {
                pf_strlcpy(ctx->conn.user, name, sizeof(ctx->conn.user));
                pf_logf("api: using public user '%s'", name);
            }
        }
    }

    pf_str_init(&jb, body, sizeof(body));
    pf_str_put(&jb, "{\"Username\":\"");
    pf_json_escape(&jb, ctx->conn.user);
    pf_str_put(&jb, "\",\"Pw\":\"");
    pf_json_escape(&jb, ctx->conn.password);
    pf_str_put(&jb, "\"}");
    if (jb.overflow) {
        snprintf(err, errcap, "Credentials are too long");
        return PF_E_MEM;
    }

    auth_header(ctx, 0, hdr, sizeof(hdr));
    {
        char hdr2[800];
        snprintf(hdr2, sizeof(hdr2), "%sContent-Type: application/json\r\nAccept: application/json\r\n",
                 hdr);
        ensure_arena();
        pf_arena_reset(&g_arena);
        {
            PfHttpResult hr;
            uint8_t *resp = g_body;
            r = pf_http_request(&ctx->conn, "POST", "/Users/AuthenticateByName",
                                hdr2, body, strlen(body), resp, sizeof(g_body),
                                &hr, err, errcap);
            ctx->last_http = hr.status;
            len = hr.body_len;
        }
    }
    if (r != PF_OK) {
        if (r == PF_E_HTTP) {
            if (ctx->last_http == 401)
                snprintf(err, errcap, "Wrong username or password");
            else if (ctx->last_http == 403)
                snprintf(err, errcap, "Sign-in is disabled on this server");
            else if (ctx->last_http == 400)
                snprintf(err, errcap, "Server refused the sign-in request");
            else
                snprintf(err, errcap, "Sign-in failed (HTTP %d)", ctx->last_http);
            return PF_E_AUTH;
        }
        if (!err[0]) snprintf(err, errcap, "%s", pf_result_str(r));
        return r;
    }
    root = NULL;
    if (pf_json_parse((const char *)g_body, len, &g_arena, &root) != PF_OK || !root) {
        snprintf(err, errcap, "Server response was not valid Jellyfin auth data");
        return PF_E_NOT_JELLYFIN;
    }
    token = pf_json_str(pf_json_get(root, "AccessToken"), "");
    uid = pf_json_str(pf_json_get(pf_json_get(root, "User"), "Id"), "");
    uname = pf_json_str(pf_json_get(pf_json_get(root, "User"), "Name"), "");
    if (!token[0] || !uid[0]) {
        snprintf(err, errcap, "Server did not return an access token");
        return PF_E_AUTH;
    }
    pf_strlcpy(ctx->session.token, token, sizeof(ctx->session.token));
    pf_strlcpy(ctx->session.user_id, uid, sizeof(ctx->session.user_id));
    if (!ctx->conn.user[0] && uname[0])
        pf_strlcpy(ctx->conn.user, uname, sizeof(ctx->conn.user));
    if (!ctx->conn.user[0]) pf_strlcpy(ctx->conn.user, uname, sizeof(ctx->conn.user));
    pf_logf("api: signed in as %s (server %s)", ctx->conn.user, ctx->session.server_name);
    if (ctx->on_auth) ctx->on_auth(ctx->on_auth_ud, ctx);
    return PF_OK;
}

static int library_supported(const Item *it)
{
    switch (it->collection) {
    case PF_COLL_MOVIES:
    case PF_COLL_TVSHOWS:
    case PF_COLL_BOXSETS:
    case PF_COLL_PLAYLISTS:
    case PF_COLL_MUSIC:
    case PF_COLL_BOOKS:
    case PF_COLL_PODCASTS:
        return 1;
    case PF_COLL_PHOTOS:
    case PF_COLL_LIVETV:
        return 0;
    default:
        if (pf_strcasestr(it->name, "live tv") || pf_strcasestr(it->name, "recordings"))
            return 0;
        return 1;
    }
}

static void filter_libraries(HomeData *h)
{
    int i, n = 0;
    for (i = 0; i < h->library_count; i++) {
        if (!library_supported(&h->libraries[i])) continue;
        if (n != i) h->libraries[n] = h->libraries[i];
        n++;
    }
    h->library_count = n;
}

static void q_user(ApiCtx *ctx, char *path, size_t cap, const char *suffix)
{
    char api_path[600];
    snprintf(api_path, sizeof(api_path), "/Users/%s/%s", ctx->session.user_id, suffix);
    pf_conn_path(&ctx->conn, api_path, path, cap);
}

/* Jellyfin applies Limit before grouping episodes into their parent series, so
 * one bulk season can fill the whole request and leave a single card.  The
 * official clients ask for latest per library (ParentId); Home keeps one
 * Recently added rail per library, capped fairly across the fixed buffer. */
static int home_latest_one(ApiCtx *ctx, const char *parent_id, Item *dst,
                           int cap, int *count, char *err, size_t errcap)
{
    char path[900];
    PfStr q;
    PfJson *root;
    *count = 0;
    pf_conn_path(&ctx->conn,
                 "/Items/Latest?Fields=PrimaryImageAspectRatio,Overview,"
                 "DateCreated,DateLastMediaAdded"
                 "&ImageTypeLimit=1&EnableImageTypes=Primary", path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    query_add(&q, "UserId", ctx->session.user_id);
    if (parent_id && parent_id[0]) query_add(&q, "ParentId", parent_id);
    query_add_int(&q, "Limit", PF_HOME_ITEMS);
    root = query_done(&q, err, errcap) == PF_OK
               ? api_get_json(ctx, path, 1, err, errcap) : NULL;
    if (!root) return 0;
    jelly_parse_items(root, dst, cap, count, NULL);
    return 1;
}

PfResult api_home(ApiCtx *ctx, HomeData *out, unsigned flags, char *err, size_t errcap)
{
    char path[900];
    int ok = 0, fail = 0;
    char first_err[API_ERR_MAX] = "";
    PfJson *root;
    if (!ctx || !out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));

    if (flags & API_HOME_LIBS) {
        q_user(ctx, path, sizeof(path), "Views?EnableTotalRecordCount=false");
        root = api_get_json(ctx, path, 1, err, errcap);
        if (root) {
            jelly_parse_items(root, out->libraries, PF_HOME_ITEMS, &out->library_count, NULL);
            filter_libraries(out);
            ok++;
        } else { fail++; if (!first_err[0]) pf_strlcpy(first_err, err, sizeof(first_err)); }
    }
    if (flags & API_HOME_RESUME) {
        PfStr q;
        pf_conn_path(&ctx->conn, "/UserItems/Resume", path, sizeof(path));
        query_begin(&q, path, sizeof(path));
        query_add(&q, "userId", ctx->session.user_id);
        query_add_int(&q, "Limit", PF_HOME_ITEMS);
        query_add(&q, "MediaTypes", "Video");
        query_add(&q, "Fields", "PrimaryImageAspectRatio,Overview");
        query_add(&q, "ImageTypeLimit", "1");
        query_add(&q, "EnableImageTypes", "Primary");
        query_add(&q, "EnableTotalRecordCount", "false");
        root = query_done(&q, err, errcap) == PF_OK
                   ? api_get_json(ctx, path, 1, err, errcap) : NULL;
        if (root) {
            jelly_parse_items(root, out->resume, PF_HOME_ITEMS, &out->resume_count, NULL);
            ok++;
        } else { fail++; if (!first_err[0]) pf_strlcpy(first_err, err, sizeof(first_err)); }
    }
    if (flags & API_HOME_NEXTUP) {
        PfStr q;
        pf_conn_path(&ctx->conn,
                     "/Shows/NextUp?Fields=PrimaryImageAspectRatio,Overview"
                     "&ImageTypeLimit=1&EnableImageTypes=Primary"
                     "&EnableTotalRecordCount=false", path, sizeof(path));
        query_begin(&q, path, sizeof(path));
        query_add(&q, "UserId", ctx->session.user_id);
        query_add_int(&q, "Limit", PF_HOME_ITEMS);
        root = query_done(&q, err, errcap) == PF_OK
                   ? api_get_json(ctx, path, 1, err, errcap) : NULL;
        if (root) {
            jelly_parse_items(root, out->nextup, PF_HOME_ITEMS, &out->nextup_count, NULL);
            ok++;
        } else { fail++; if (!first_err[0]) pf_strlcpy(first_err, err, sizeof(first_err)); }
    }
    if (flags & API_HOME_LATEST) {
        /* Only the API lane runs home jobs, so one scratch copy is safe. */
        static Item scratch[PF_HOME_ITEMS];
        int nlib = out->library_count;
        int i;
        out->latest_count = 0;
        if (nlib <= 0) {
            char latest_err[API_ERR_MAX] = "";
            int n = 0;
            if (!home_latest_one(ctx, NULL, out->latest, PF_HOME_ITEMS, &n,
                                 latest_err, sizeof(latest_err))) {
                fail++;
                if (!first_err[0])
                    pf_strlcpy(first_err, latest_err, sizeof(first_err));
            } else {
                out->latest_count = n;
                ok++;
            }
        } else {
            int base = PF_HOME_ITEMS / nlib;
            int extra = PF_HOME_ITEMS % nlib;
            int pos = 0;
            for (i = 0; i < nlib; i++) {
                char latest_err[API_ERR_MAX] = "";
                int n = 0;
                int lim = base + (i < extra ? 1 : 0);
                if (!home_latest_one(ctx, out->libraries[i].id, scratch,
                                     PF_HOME_ITEMS, &n, latest_err,
                                     sizeof(latest_err))) {
                    fail++;
                    if (!first_err[0])
                        pf_strlcpy(first_err, latest_err, sizeof(first_err));
                    continue;
                }
                ok++;
                if (n > lim) n = lim;
                out->latest_off[i] = (unsigned char)pos;
                out->latest_n[i] = (unsigned char)n;
                if (n > 0) {
                    memcpy(&out->latest[pos], scratch,
                           (size_t)n * sizeof(Item));
                    pos += n;
                }
                out->latest_count = pos;
            }
        }
    }
    if (ok == 0 && fail > 0) {
        pf_strlcpy(err, first_err, errcap);
        return PF_E_NET;
    }
    if (err && errcap) err[0] = 0;
    return PF_OK;
}

PfResult api_list(ApiCtx *ctx, const char *parent_id, int recursive,
                  const char *include_types, const char *search,
                  int start, int limit, int sort_mode, int filter_mode,
                  ListData *out, char *err, size_t errcap)
{
    char path[1600];
    char api_path[600];
    PfStr q;
    const char *sort = "SortName";
    const char *order = "Ascending";
    PfJson *root;
    if (!ctx || !out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    snprintf(api_path, sizeof(api_path), "/Users/%s/Items", ctx->session.user_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    if (parent_id && parent_id[0]) query_add(&q, "ParentId", parent_id);
    query_add(&q, "Recursive", recursive ? "true" : "false");
    if (include_types && *include_types)
        query_add(&q, "IncludeItemTypes", include_types);
    query_add(&q, "Fields", "Overview,DateCreated,PrimaryImageAspectRatio");
    query_add(&q, "ImageTypeLimit", "1");
    query_add(&q, "EnableImageTypes", "Primary");
    query_add(&q, "EnableUserData", "true");
    query_add(&q, "EnableTotalRecordCount", "true");
    query_add_int(&q, "StartIndex", start);
    query_add_int(&q, "Limit", limit);
    if (sort_mode == API_SORT_INDEX) {
        sort = "ParentIndexNumber,IndexNumber";
    } else if (sort_mode == API_SORT_TRACK) {
        sort = "ParentIndexNumber,IndexNumber,SortName";
    } else {
        switch (sort_mode) {
        case PF_SORT_DATE: sort = "DateCreated"; order = "Descending"; break;
        case PF_SORT_RATING: sort = "CommunityRating"; order = "Descending"; break;
        default: break;
        }
    }
    query_add(&q, "SortBy", sort);
    query_add(&q, "SortOrder", order);
    if (filter_mode == PF_FILTER_UNWATCHED)
        query_add(&q, "Filters", "IsUnplayed");
    else if (filter_mode == PF_FILTER_FAVORITES)
        query_add(&q, "Filters", "IsFavorite");
    if (search && search[0])
        query_add(&q, "SearchTerm", search);
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;

    root = api_get_json(ctx, path, 1, err, errcap);
    if (!root) return PF_E_NET;
    jelly_parse_items(root, out->items, PF_LIST_ITEMS, &out->count, &out->total);
    out->start = start;
    out->limit = limit;
    return PF_OK;
}

/* The search query deliberately asks the full item endpoint instead of
 * /Search/Hints: hints only carry ids and names, so the screen could not draw
 * posters, metadata or watched marks without one request per hit.  This is
 * the same query the Jellyfin web client uses for its search page. */
PfResult api_search(ApiCtx *ctx, const char *query, const char *parent_id,
                    int start, int limit, SearchData *out,
                    char *err, size_t errcap)
{
    char path[1600];
    char api_path[600];
    PfStr q;
    PfJson *root;
    if (!ctx || !out || !query || !query[0]) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    snprintf(api_path, sizeof(api_path), "/Users/%s/Items", ctx->session.user_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    if (parent_id && parent_id[0]) query_add(&q, "ParentId", parent_id);
    query_add(&q, "Recursive", "true");
    query_add(&q, "IncludeItemTypes", "Movie,Series,Season,Episode,BoxSet,Video");
    query_add(&q, "Fields", "Overview,DateCreated,PrimaryImageAspectRatio");
    query_add(&q, "ImageTypeLimit", "1");
    query_add(&q, "EnableImageTypes", "Primary");
    query_add(&q, "EnableUserData", "true");
    query_add(&q, "EnableTotalRecordCount", "true");
    query_add_int(&q, "StartIndex", start);
    query_add_int(&q, "Limit", limit > 0 ? limit : PF_SEARCH_ITEMS);
    query_add(&q, "SortBy", "SortName");
    query_add(&q, "SortOrder", "Ascending");
    query_add(&q, "SearchTerm", query);
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;

    root = api_get_json(ctx, path, 1, err, errcap);
    if (!root) return PF_E_NET;
    jelly_parse_items(root, out->items, PF_SEARCH_ITEMS, &out->count, &out->total);
    /* The server sorts across types; group the page for the headings. */
    out->count = item_search_group_items(out->items, out->count);
    out->start = start;
    return PF_OK;
}

PfResult api_detail(ApiCtx *ctx, const char *item_id, ItemDetail *out,
                    char *err, size_t errcap){
    char path[800];
    char api_path[400];
    PfStr q;
    PfJson *root;
    if (!ctx || !out || !item_id) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    snprintf(api_path, sizeof(api_path), "/Users/%s/Items/%s",
             ctx->session.user_id, item_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    query_add(&q, "Fields", "Overview,MediaSources,MediaStreams,Chapters");
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
    root = api_get_json(ctx, path, 1, err, errcap);
    if (!root) return PF_E_NET;
    if (jelly_parse_detail(root, out) != PF_OK) {
        snprintf(err, errcap, "Could not read the item details");
        return PF_E_PARSE;
    }
    return PF_OK;
}

PfResult api_play_next(ApiCtx *ctx, const char *item_id, int item_type, Item *out,
                       char *err, size_t errcap)
{
    char path[900];
    char api_path[600];
    PfStr q;
    PfJson *root;
    int count = 0;
    if (!ctx || !item_id || !item_id[0] || !out) return PF_E_ARG;
    item_clear(out);
    if (err && errcap) err[0] = 0;

    /* Jellyfin starts a series with its next-up episode. */
    if (item_type == PF_ITEM_SERIES) {
        pf_conn_path(&ctx->conn, "/Shows/NextUp", path, sizeof(path));
        query_begin(&q, path, sizeof(path));
        query_add(&q, "UserId", ctx->session.user_id);
        query_add(&q, "SeriesId", item_id);
        query_add(&q, "Limit", "1");
        query_add(&q, "Fields", "Overview");
        query_add(&q, "EnableImageTypes", "Primary");
        query_add(&q, "ImageTypeLimit", "1");
        if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
        root = api_get_json(ctx, path, 1, err, errcap);
        if (!root) {
            if (err && errcap && !err[0])
                snprintf(err, errcap, "Could not find the next episode");
            return PF_E_NET;
        }
        jelly_parse_items(root, out, 1, &count, NULL);
        if (count > 0) return PF_OK;
    }

    /* A season starts with its first unwatched episode. */
    if (item_type == PF_ITEM_SEASON) {
        snprintf(api_path, sizeof(api_path), "/Users/%s/Items", ctx->session.user_id);
        pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
        query_begin(&q, path, sizeof(path));
        query_add(&q, "ParentId", item_id);
        query_add(&q, "Recursive", "false");
        query_add(&q, "IncludeItemTypes", "Episode");
        query_add(&q, "Filters", "IsUnplayed");
        query_add(&q, "SortBy", "IndexNumber");
        query_add(&q, "SortOrder", "Ascending");
        query_add(&q, "Limit", "1");
        query_add(&q, "Fields", "Overview");
        query_add(&q, "EnableTotalRecordCount", "false");
        if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
        root = api_get_json(ctx, path, 1, err, errcap);
        if (root) {
            jelly_parse_items(root, out, 1, &count, NULL);
            if (count > 0) return PF_OK;
        }
    }

    /* Nothing in progress: start from the first episode, in the same
     * season/episode order Jellyfin uses. */
    snprintf(api_path, sizeof(api_path), "/Users/%s/Items", ctx->session.user_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    query_add(&q, "ParentId", item_id);
    query_add(&q, "Recursive", "true");
    query_add(&q, "IncludeItemTypes", "Episode");
    query_add(&q, "SortBy", "ParentIndexNumber,IndexNumber");
    query_add(&q, "SortOrder", "Ascending");
    query_add(&q, "Limit", "1");
    query_add(&q, "Fields", "Overview");
    query_add(&q, "EnableImageTypes", "Primary");
    query_add(&q, "ImageTypeLimit", "1");
    query_add(&q, "EnableTotalRecordCount", "false");
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
    root = api_get_json(ctx, path, 1, err, errcap);
    if (!root) return PF_E_NET;
    jelly_parse_items(root, out, 1, &count, NULL);
    if (count <= 0) {
        if (err && errcap) snprintf(err, errcap, "This show has no episodes");
        return PF_E_NOTFOUND;
    }
    return PF_OK;
}

/* The episode list is read straight from the JSON array so the worker does not
 * need a PF_EPISODE_ITEMS-sized copy of the whole series on its stack. */
PfResult api_next_episode(ApiCtx *ctx, const char *item_id,
                          const char *season_id, const char *series_id,
                          Item *out, char *err, size_t errcap)
{
    char path[1000];
    char api_path[500];
    PfStr q;
    PfJson *root;
    const PfJson *items;
    const char *parent;
    int n, i, current = -1;

    if (!ctx || !out || !item_id || !item_id[0]) return PF_E_ARG;
    item_clear(out);
    if (err && errcap) err[0] = 0;
    parent = (series_id && series_id[0]) ? series_id
             : (season_id ? season_id : "");
    if (!parent[0]) return PF_E_NOTFOUND;

    snprintf(api_path, sizeof(api_path), "/Users/%s/Items",
             ctx->session.user_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    query_add(&q, "ParentId", parent);
    query_add(&q, "Recursive", (series_id && series_id[0]) ? "true" : "false");
    query_add(&q, "IncludeItemTypes", "Episode");
    query_add(&q, "SortBy", "ParentIndexNumber,IndexNumber");
    query_add(&q, "SortOrder", "Ascending");
    query_add(&q, "Limit", "500");
    query_add(&q, "Fields", "Overview");
    query_add(&q, "ImageTypeLimit", "1");
    query_add(&q, "EnableImageTypes", "Primary");
    query_add(&q, "EnableTotalRecordCount", "false");
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
    root = api_get_json(ctx, path, 1, err, errcap);
    if (!root) return PF_E_NET;
    items = (root->type == PF_JSON_ARRAY) ? root : pf_json_get(root, "Items");
    n = pf_json_count(items);
    for (i = 0; i < n; i++) {
        const char *id = pf_json_str(pf_json_get(pf_json_at(items, i), "Id"), "");
        if (id[0] && !strcmp(id, item_id)) current = i;
    }
    if (current < 0 || current + 1 >= n) {
        if (err && errcap) snprintf(err, errcap, "No next episode");
        return PF_E_NOTFOUND;
    }
    jelly_parse_item(pf_json_at(items, current + 1), out);
    if (!out->id[0]) {
        if (err && errcap) snprintf(err, errcap, "No next episode");
        return PF_E_NOTFOUND;
    }
    return PF_OK;
}

PfResult api_chapters(ApiCtx *ctx, const char *item_id, Chapter *out, int cap,
                      int *count, char *err, size_t errcap)
{
    char path[800];
    char api_path[400];
    PfStr q;
    PfJson *root;
    if (count) *count = 0;
    if (!ctx || !item_id || !item_id[0] || !out) return PF_E_ARG;
    snprintf(api_path, sizeof(api_path), "/Users/%s/Items/%s",
             ctx->session.user_id, item_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    query_add(&q, "Fields", "Chapters");
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
    root = api_get_json(ctx, path, 1, err, errcap);
    if (!root) return PF_E_NET;
    if (count) *count = jelly_parse_chapters(root, out, cap);
    return PF_OK;
}

PfResult api_media_segments(ApiCtx *ctx, const char *item_id, PfSegment *out,
                            int cap, int *count, char *err, size_t errcap)
{
    char path[800];
    char api_path[400];
    PfJson *root;
    if (count) *count = 0;
    if (!ctx || !item_id || !item_id[0] || !out) return PF_E_ARG;
    /* The controller route is `MediaSegments/{itemId}` since 10.10; a 404 on
     * older servers simply means the feature does not exist. */
    snprintf(api_path, sizeof(api_path), "/MediaSegments/%s", item_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    root = api_get_json(ctx, path, 1, err, errcap);
    if (!root) {
        if (ctx->last_http == 404) {
            if (err && errcap) err[0] = 0;
            return PF_OK;
        }
        return PF_E_NET;
    }
    if (count) *count = jelly_parse_segments(root, out, cap);
    return PF_OK;
}

PfResult api_playback_info(ApiCtx *ctx, const Item *item, int bitrate_kbps,
                           long long start_ticks, int audio_stream,
                           int sub_stream, const char *play_session_id,
                           PfPlaybackSource *out, char *err, size_t errcap)
{
    PfDeviceProfile profile;
    char api_path[500], path[700], body[6000], session[64];
    PfJson *root;
    const PfJson *sources, *ms;
    const char *url, *sid;
    size_t len = 0;
    int body_len;
    PfResult r;

    if (!ctx || !item || !item->id[0] || !out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    if (play_session_id && play_session_id[0])
        pf_strlcpy(session, play_session_id, sizeof(session));
    else
        snprintf(session, sizeof(session), "aglantha-%08x", (unsigned)port_random());
    pf_device_profile_default(&profile, NULL);
    if (bitrate_kbps > 0) profile.max_bitrate = bitrate_kbps * 1000;

    pf_playback_info_path(ctx, item->id, api_path, sizeof(api_path));
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    body_len = pf_playback_info_body(&profile, ctx, item, NULL, session,
                                     start_ticks, audio_stream, sub_stream,
                                     body, sizeof(body));
    if (body_len <= 0) {
        if (err && errcap) snprintf(err, errcap, "Playback request is too large");
        return PF_E_MEM;
    }

    ensure_arena();
    pf_arena_reset(&g_arena);
    r = api_request(ctx, "POST", path, "application/json", body, (size_t)body_len,
                    1, 1, g_body, sizeof(g_body), &len, err, errcap);
    if (r != PF_OK) return r;
    if (pf_json_parse((const char *)g_body, len, &g_arena, &root) != PF_OK || !root) {
        if (err && errcap) snprintf(err, errcap, "Could not read the playback response");
        return PF_E_PARSE;
    }

    sid = pf_json_str(pf_json_get(root, "PlaySessionId"), session);
    sources = pf_json_get(root, "MediaSources");
    ms = pf_json_at(sources, 0);
    if (!ms) {
        if (err && errcap) snprintf(err, errcap, "No playable media source");
        return PF_E_NOTFOUND;
    }
    pf_strlcpy(out->play_session_id, sid, sizeof(out->play_session_id));
    pf_strlcpy(out->media_source_id,
               pf_json_str(pf_json_get(ms, "Id"), item->id),
               sizeof(out->media_source_id));
    pf_strlcpy(out->container,
               pf_json_str(pf_json_get(ms, "Container"), ""),
               sizeof(out->container));
    out->source_bitrate = (int)pf_json_int(pf_json_get(ms, "Bitrate"), 0);
    out->track_count = jelly_parse_tracks(pf_json_get(ms, "MediaStreams"),
                                          out->tracks, PF_TRACK_MAX);
    {
        const PfJson *streams = pf_json_get(ms, "MediaStreams");
        int i, have_video = 0, have_audio = 0;
        for (i = 0; i < pf_json_count(streams); i++) {
            const PfJson *st = pf_json_at(streams, i);
            const char *type = pf_json_str(pf_json_get(st, "Type"), "");
            if (!type) continue;
            if (!strcasecmp(type, "Video") && !have_video) {
                pf_strlcpy(out->video_codec,
                           pf_json_str(pf_json_get(st, "Codec"), ""),
                           sizeof(out->video_codec));
                pf_strlcpy(out->video_profile,
                           pf_json_str(pf_json_get(st, "Profile"), ""),
                           sizeof(out->video_profile));
                out->video_bitrate = (int)pf_json_int(
                    pf_json_get(st, "BitRate"), 0);
                have_video = 1;
            } else if (!strcasecmp(type, "Audio") && !have_audio) {
                pf_strlcpy(out->audio_codec,
                           pf_json_str(pf_json_get(st, "Codec"), ""),
                           sizeof(out->audio_codec));
                out->audio_channels = (int)pf_json_int(
                    pf_json_get(st, "Channels"), 0);
                out->audio_bitrate = (int)pf_json_int(
                    pf_json_get(st, "BitRate"), 0);
                out->audio_rate = (int)pf_json_int(
                    pf_json_get(st, "SampleRate"), 0);
                have_audio = 1;
            }
        }
    }
    {
        const PfJson *reasons = pf_json_get(ms, "TranscodingReasons");
        const char *reason = pf_json_str(pf_json_at(reasons, 0), "");
        pf_strlcpy(out->reason, reason, sizeof(out->reason));
    }
    {
        /* Trickplay is keyed by thumbnail width; use the smallest resolution
         * that is at least a preview wide, or the smallest one offered. */
        const PfJson *tp = pf_json_get(ms, "Trickplay");
        int n = pf_json_count(tp), i, best = -1, best_w = 0;
        for (i = 0; i < n; i++) {
            const PfJson *info = pf_json_at(tp, i);
            int w = (int)pf_json_int(pf_json_get(info, "Width"), 0);
            int h = (int)pf_json_int(pf_json_get(info, "Height"), 0);
            if (w <= 0 || h <= 0) continue;
            if (best < 0 ||
                (w >= PF_TRICK_PREVIEW_W && (best_w < PF_TRICK_PREVIEW_W ||
                                             w < best_w)) ||
                (best_w < PF_TRICK_PREVIEW_W && w < best_w)) {
                best = i;
                best_w = w;
            }
        }
        if (best >= 0) {
            const PfJson *info = pf_json_at(tp, best);
            out->tp_width = best_w;
            out->tp_height = (int)pf_json_int(pf_json_get(info, "Height"), 0);
            out->tp_tile_w = (int)pf_json_int(pf_json_get(info, "TileWidth"), 0);
            out->tp_tile_h = (int)pf_json_int(pf_json_get(info, "TileHeight"), 0);
            out->tp_thumb_count = (int)pf_json_int(
                pf_json_get(info, "ThumbnailCount"), 0);
            out->tp_interval_ms = (int)pf_json_int(
                pf_json_get(info, "Interval"), 0);
            pf_logf("playback: trickplay %dx%d tiles %dx%d every %d ms",
                    out->tp_width, out->tp_height, out->tp_tile_w,
                    out->tp_tile_h, out->tp_interval_ms);
        }
    }
    url = pf_json_str(pf_json_get(ms, "TranscodingUrl"), "");
    if (url && url[0]) {
        pf_strlcpy(out->url, url, sizeof(out->url));
        out->direct = 0;
    } else if (pf_direct_play_supported(out->container, out->video_codec,
                                        out->audio_codec)) {
        snprintf(out->url, sizeof(out->url),
                 "/Videos/%s/stream?static=true&MediaSourceId=%s",
                 item->id, out->media_source_id);
        out->direct = 1;
    } else {
        /* The server offered no transcode URL but the file is not something
         * the PSP can play directly (HEVC, DTS, MKV, ...).  Ask for the same
         * stream the transcoding profile would have produced. */
        pf_transcode_stream_url(ctx, item->id, out->media_source_id,
                                out->start_ticks, audio_stream, sub_stream,
                                bitrate_kbps, out->url, sizeof(out->url));
        out->direct = 0;
        pf_logf("playback: no transcode URL for %s/%s; using the profile URL",
                out->container, out->video_codec);
    }
    out->start_ticks = start_ticks;
    out->audio_stream = audio_stream;
    out->sub_stream = sub_stream;
    if (!out->direct) {
        /* Every HLS segment has to fit the 1 MB download/feed buffer.  Ask
         * Jellyfin for roughly 512 KB of video per segment so the audio and
         * muxing overhead still fit even at the highest bitrate setting. */
        int kbps = profile.max_bitrate / 1000;
        int seg_len = kbps > 0 ? 4096 / kbps : 6;
        seg_len = PF_CLAMP(seg_len, 1, 6);
        if (!pf_strcasestr(out->url, "SegmentLength=") &&
            pf_url_add_int(out->url, sizeof(out->url), "SegmentLength",
                           seg_len) != PF_OK) {
            if (err && errcap) snprintf(err, errcap, "Playback URL is too long");
            return PF_E_MEM;
        }
    }
    {
        out->audio_stream = pf_url_get_int(out->url, "AudioStreamIndex",
                                           out->audio_stream);
        out->sub_stream = pf_url_get_int(out->url, "SubtitleStreamIndex",
                                         out->sub_stream);
        pf_logf("playback: audio %d, subs %d, start %lld ticks",
                out->audio_stream, out->sub_stream, out->start_ticks);
    }
    out->width = profile.max_width;
    out->height = profile.max_height;
    out->bitrate = profile.max_bitrate;
    {
        const char *prof = strstr(out->url, "h264-profile=");
        pf_logf("playback: h264-profile %.32s",
                prof ? prof + 13 : "(not requested)");
    }
    pf_logf("playback: %s %dx%d %dkbps session %s",
            out->direct ? "direct" : "transcode", out->width, out->height,
            out->bitrate / 1000, out->play_session_id);
    return PF_OK;
}

PfResult api_audio_playback_info(ApiCtx *ctx, const Item *item,
                                 long long start_ticks, PfPlaybackSource *out,
                                 char *err, size_t errcap)
{
    PfDeviceProfile profile;
    char api_path[500], path[700], body[7000], session[64];
    char url[1200] = "";
    PfJson *root;
    const PfJson *sources, *ms;
    const char *sid, *turl, *container;
    size_t len = 0;
    int body_len, direct = 0;
    PfResult r;

    if (!ctx || !item || !item->id[0] || !out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    snprintf(session, sizeof(session), "aglantha-a-%08x", (unsigned)port_random());
    pf_device_profile_default(&profile, NULL);

    pf_playback_info_path(ctx, item->id, api_path, sizeof(api_path));
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    body_len = pf_audio_playback_info_body(&profile, ctx, item, session,
                                           start_ticks, body, sizeof(body));
    if (body_len <= 0) {
        if (err && errcap) snprintf(err, errcap, "Audio request is too large");
        return PF_E_MEM;
    }

    ensure_arena();
    pf_arena_reset(&g_arena);
    r = api_request(ctx, "POST", path, "application/json", body, (size_t)body_len,
                    1, 1, g_body, sizeof(g_body), &len, err, errcap);
    if (r != PF_OK) return r;
    if (pf_json_parse((const char *)g_body, len, &g_arena, &root) != PF_OK || !root) {
        if (err && errcap) snprintf(err, errcap, "Could not read the audio response");
        return PF_E_PARSE;
    }
    sid = pf_json_str(pf_json_get(root, "PlaySessionId"), session);
    sources = pf_json_get(root, "MediaSources");
    ms = pf_json_at(sources, 0);
    if (!ms) {
        if (err && errcap) snprintf(err, errcap, "No playable audio source");
        return PF_E_NOTFOUND;
    }
    turl = pf_json_str(pf_json_get(ms, "TranscodingUrl"), "");
    container = pf_json_str(pf_json_get(ms, "Container"), "");
    if (turl && turl[0]) {
        pf_strlcpy(url, turl, sizeof(url));
    } else if (pf_streq_ci(container, "mp3")) {
        snprintf(url, sizeof(url),
                 "/Audio/%s/stream.mp3?static=true&MediaSourceId=%s",
                 item->id, item->id);
        direct = 1;
    } else {
        snprintf(url, sizeof(url),
                 "/Audio/%s/stream.mp3?AudioCodec=mp3&MaxStreamingBitrate=%d"
                 "&MediaSourceId=%s&DeviceId=%s&PlaySessionId=%s",
                 item->id, profile.max_bitrate, item->id,
                 ctx->session.device_id, sid);
    }
    pf_strlcpy(out->url, url, sizeof(out->url));
    pf_strlcpy(out->play_session_id, sid, sizeof(out->play_session_id));
    pf_strlcpy(out->media_source_id,
               pf_json_str(pf_json_get(ms, "Id"), item->id),
               sizeof(out->media_source_id));
    out->direct = direct;
    out->audio_only = 1;
    out->start_ticks = start_ticks;
    out->audio_stream = -1;
    out->sub_stream = -1;
    out->track_count = jelly_parse_tracks(pf_json_get(ms, "MediaStreams"),
                                          out->tracks, PF_TRACK_MAX);
    out->bitrate = profile.max_bitrate;
    pf_logf("audio: %s session %s start %lld ticks", direct ? "direct" : "transcode",
            out->play_session_id, start_ticks);
    return PF_OK;
}

static PfResult music_query(ApiCtx *ctx, const char *artist_id, int start,
                            int limit, const char *include, const char *sort,
                            int descending, ListData *out, char *err,
                            size_t errcap)
{
    char api_path[600], path[1400];
    PfStr q;
    PfJson *root;
    if (!ctx || !artist_id || !artist_id[0] || !out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    snprintf(api_path, sizeof(api_path), "/Users/%s/Items", ctx->session.user_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    query_add(&q, "ArtistIds", artist_id);
    query_add(&q, "Recursive", "true");
    query_add(&q, "IncludeItemTypes", include);
    query_add(&q, "Fields", "Overview,PrimaryImageAspectRatio");
    query_add(&q, "ImageTypeLimit", "1");
    query_add(&q, "EnableImageTypes", "Primary");
    query_add(&q, "EnableUserData", "true");
    query_add(&q, "EnableTotalRecordCount", "true");
    query_add_int(&q, "StartIndex", start);
    query_add_int(&q, "Limit", limit);
    query_add(&q, "SortBy", sort);
    query_add(&q, "SortOrder", descending ? "Descending" : "Ascending");
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
    root = api_get_json(ctx, path, 1, err, errcap);
    if (!root) return PF_E_NET;
    jelly_parse_items(root, out->items, PF_LIST_ITEMS, &out->count, &out->total);
    out->start = start;
    out->limit = limit;
    return PF_OK;
}

PfResult api_artist_albums(ApiCtx *ctx, const char *artist_id, int start,
                           int limit, ListData *out, char *err, size_t errcap)
{
    return music_query(ctx, artist_id, start, limit, "MusicAlbum",
                       "ProductionYear,SortName", 1, out, err, errcap);
}

PfResult api_artist_tracks(ApiCtx *ctx, const char *artist_id, int limit,
                           ListData *out, char *err, size_t errcap)
{
    return music_query(ctx, artist_id, 0, limit, "Audio", "PlayCount,SortName",
                       1, out, err, errcap);
}

PfResult api_instant_mix(ApiCtx *ctx, const char *item_id, int limit,
                         ListData *out, char *err, size_t errcap)
{
    char api_path[500], path[700];
    PfStr q;
    PfJson *root;
    if (!ctx || !item_id || !item_id[0] || !out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    snprintf(api_path, sizeof(api_path), "/Items/%s/InstantMix", item_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    query_add(&q, "UserId", ctx->session.user_id);
    query_add_int(&q, "Limit", limit > 0 ? limit : PF_MUSIC_TRACKS);
    query_add(&q, "Fields", "Overview,PrimaryImageAspectRatio");
    query_add(&q, "EnableImageTypes", "Primary");
    query_add(&q, "ImageTypeLimit", "1");
    query_add(&q, "EnableUserData", "true");
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
    root = api_get_json(ctx, path, 1, err, errcap);
    if (!root) return PF_E_NET;
    jelly_parse_items(root, out->items, PF_LIST_ITEMS, &out->count, &out->total);
    out->limit = limit > 0 ? limit : PF_MUSIC_TRACKS;
    return out->count > 0 ? PF_OK : PF_E_NOTFOUND;
}

PfResult api_lyrics(ApiCtx *ctx, const char *item_id, PfLyrics *out,
                    char *err, size_t errcap)
{
    char api_path[500], path[700];
    PfStr q;
    PfJson *root;
    const char *plain;
    if (!ctx || !item_id || !item_id[0] || !out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    snprintf(api_path, sizeof(api_path), "/Audio/%s/Lyrics", item_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    query_add(&q, "UserId", ctx->session.user_id);
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
    root = api_get_json(ctx, path, 1, err, errcap);
    if (!root) return PF_E_NET;
    plain = pf_json_str(pf_json_get(root, "PlainText"), "");
    if (plain && plain[0]) {
        const char *p = plain;
        while (*p && out->count < PF_LYRIC_MAX) {
            const char *eol = strchr(p, '\n');
            size_t n = eol ? (size_t)(eol - p) : strlen(p);
            if (n && p[n - 1] == '\r') n--;
            if (n >= sizeof(out->lines[0].text)) n = sizeof(out->lines[0].text) - 1;
            memcpy(out->lines[out->count].text, p, n);
            out->lines[out->count].text[n] = 0;
            pf_sanitize(out->lines[out->count].text);
            out->count++;
            if (!eol) break;
            p = eol + 1;
        }
        return out->count > 0 ? PF_OK : PF_E_NOTFOUND;
    }
    {
        const PfJson *lines = pf_json_get(root, "Lyrics");
        int i, n = pf_json_count(lines);
        for (i = 0; i < n && out->count < PF_LYRIC_MAX; i++) {
            const PfJson *line = pf_json_at(lines, i);
            const char *text = pf_json_str(pf_json_get(line, "Text"), "");
            long long start = pf_json_int(pf_json_get(line, "Start"), -1);
            if (start >= 0) out->timed = 1;
            pf_strlcpy(out->lines[out->count].text, text,
                       sizeof(out->lines[out->count].text));
            pf_sanitize(out->lines[out->count].text);
            out->lines[out->count].start_ticks = start >= 0 ? start : 0;
            out->count++;
        }
    }
    return out->count > 0 ? PF_OK : PF_E_NOTFOUND;
}

PfResult api_theme_song(ApiCtx *ctx, const char *item_id, Item *out,
                        char *err, size_t errcap)
{
    char api_path[500], path[700];
    PfStr q;
    PfJson *root;
    const PfJson *songs, *first;
    int count = 0;
    if (!ctx || !item_id || !item_id[0] || !out) return PF_E_ARG;
    item_clear(out);
    if (err && errcap) err[0] = 0;
    snprintf(api_path, sizeof(api_path), "/Items/%s/ThemeMedia", item_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    query_add(&q, "UserId", ctx->session.user_id);
    query_add(&q, "InheritFromParent", "true");
    query_add(&q, "EnableUserData", "true");
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
    root = api_get_json(ctx, path, 1, err, errcap);
    if (!root) return PF_E_NET;
    songs = pf_json_get(root, "ThemeSongs");
    first = pf_json_at(songs, 0);
    if (!first) return PF_E_NOTFOUND;
    jelly_parse_items(songs, out, 1, &count, NULL);
    return count > 0 ? PF_OK : PF_E_NOTFOUND;
}

static PfResult playlist_items_from_json(PfJson *root, ListData *out,
                                         char *err, size_t errcap)
{
    if (!root) {
        if (err && errcap && !err[0]) snprintf(err, errcap, "Could not read the playlist");
        return PF_E_NET;
    }
    jelly_parse_items(root, out->items, PF_LIST_ITEMS, &out->count, &out->total);
    return PF_OK;
}

PfResult api_playlist_list(ApiCtx *ctx, ListData *out, char *err, size_t errcap)
{
    char api_path[600], path[900];
    PfStr q;
    PfJson *root;
    if (!ctx || !out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    snprintf(api_path, sizeof(api_path), "/Users/%s/Items", ctx->session.user_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    query_add(&q, "Recursive", "true");
    query_add(&q, "IncludeItemTypes", "Playlist");
    query_add(&q, "Fields", "PrimaryImageAspectRatio");
    query_add(&q, "EnableImageTypes", "Primary");
    query_add(&q, "ImageTypeLimit", "1");
    query_add_int(&q, "Limit", PF_MUSIC_TRACKS);
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
    root = api_get_json(ctx, path, 1, err, errcap);
    return playlist_items_from_json(root, out, err, errcap);
}

PfResult api_playlist_items(ApiCtx *ctx, const char *playlist_id, ListData *out,
                            char *err, size_t errcap)
{
    char api_path[600], path[900];
    PfStr q;
    PfJson *root;
    if (!ctx || !playlist_id || !playlist_id[0] || !out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    snprintf(api_path, sizeof(api_path), "/Playlists/%s/Items", playlist_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    query_add(&q, "UserId", ctx->session.user_id);
    query_add(&q, "Fields", "PrimaryImageAspectRatio,Overview");
    query_add(&q, "EnableImageTypes", "Primary");
    query_add(&q, "ImageTypeLimit", "1");
    query_add(&q, "EnableUserData", "true");
    query_add_int(&q, "Limit", PF_MUSIC_TRACKS);
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
    root = api_get_json(ctx, path, 1, err, errcap);
    return playlist_items_from_json(root, out, err, errcap);
}

PfResult api_playlist_create(ApiCtx *ctx, const char *name, const char *item_id,
                             char *out_id, size_t idcap, char *err,
                             size_t errcap)
{
    char path[700], body[700], api_path[200], new_id[PF_ID_MAX] = "";
    PfStr jb;
    PfJson *root;
    size_t len = 0;
    PfResult r;
    if (!ctx || !name || !name[0]) return PF_E_ARG;
    pf_conn_path(&ctx->conn, "/Playlists", path, sizeof(path));
    pf_str_init(&jb, body, sizeof(body));
    pf_str_put(&jb, "{\"Name\":\"");
    pf_json_escape(&jb, name);
    pf_str_put(&jb, "\",\"UserId\":\"");
    pf_json_escape(&jb, ctx->session.user_id);
    pf_str_put(&jb, "\",\"MediaType\":\"Audio\",\"Ids\":[");
    if (item_id && item_id[0]) {
        pf_str_put(&jb, "\"");
        pf_json_escape(&jb, item_id);
        pf_str_put(&jb, "\"");
    }
    pf_str_put(&jb, "]}");
    if (jb.overflow) {
        if (err && errcap) snprintf(err, errcap, "Playlist name is too long");
        return PF_E_MEM;
    }
    ensure_arena();
    pf_arena_reset(&g_arena);
    r = api_request(ctx, "POST", path, "application/json", body, jb.len,
                    1, 1, g_body, sizeof(g_body), &len, err, errcap);
    if (r != PF_OK) return r;
    if (len > 0 && pf_json_parse((const char *)g_body, len, &g_arena, &root) == PF_OK) {
        pf_strlcpy(new_id, pf_json_str(pf_json_get(root, "Id"), ""),
                   sizeof(new_id));
    }
    if (!new_id[0] && len > 0 && g_body[0] == '"') {
        size_t i, n = 0;
        for (i = 1; i < len && g_body[i] != '"' && n + 1 < sizeof(new_id); i++)
            new_id[n++] = (char)g_body[i];
        new_id[n] = 0;
    }
    if (out_id && idcap) pf_strlcpy(out_id, new_id, idcap);
    (void)api_path;
    return PF_OK;
}

PfResult api_playlist_rename(ApiCtx *ctx, const char *playlist_id,
                             const char *name, char *err, size_t errcap)
{
    char api_path[300], path[700], body[700];
    PfStr jb;
    if (!ctx || !playlist_id || !playlist_id[0] || !name) return PF_E_ARG;
    snprintf(api_path, sizeof(api_path), "/Playlists/%s", playlist_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    pf_str_init(&jb, body, sizeof(body));
    pf_str_put(&jb, "{\"Name\":\"");
    pf_json_escape(&jb, name);
    pf_str_put(&jb, "\"}");
    if (jb.overflow) {
        if (err && errcap) snprintf(err, errcap, "Playlist name is too long");
        return PF_E_MEM;
    }
    return api_request(ctx, "POST", path, "application/json", body, jb.len,
                       1, 1, NULL, 0, NULL, err, errcap);
}

PfResult api_playlist_delete(ApiCtx *ctx, const char *playlist_id, char *err,
                             size_t errcap)
{
    char api_path[300], path[700];
    if (!ctx || !playlist_id || !playlist_id[0]) return PF_E_ARG;
    snprintf(api_path, sizeof(api_path), "/Playlists/%s", playlist_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    return api_request(ctx, "DELETE", path, NULL, NULL, 0, 1, 1, NULL, 0, NULL,
                       err, errcap);
}

PfResult api_playlist_add(ApiCtx *ctx, const char *playlist_id,
                          const char *item_id, char *err, size_t errcap)
{
    char api_path[300], path[900];
    PfStr q;
    if (!ctx || !playlist_id || !playlist_id[0] || !item_id || !item_id[0])
        return PF_E_ARG;
    snprintf(api_path, sizeof(api_path), "/Playlists/%s/Items", playlist_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    query_add(&q, "Ids", item_id);
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
    return api_request(ctx, "POST", path, NULL, NULL, 0, 1, 1, NULL, 0, NULL,
                       err, errcap);
}

PfResult api_playlist_remove(ApiCtx *ctx, const char *playlist_id,
                             const char *entry_id, char *err, size_t errcap)
{
    char api_path[300], path[900];
    PfStr q;
    if (!ctx || !playlist_id || !playlist_id[0] || !entry_id || !entry_id[0])
        return PF_E_ARG;
    snprintf(api_path, sizeof(api_path), "/Playlists/%s/Items", playlist_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    query_begin(&q, path, sizeof(path));
    query_add(&q, "EntryIds", entry_id);
    if (query_done(&q, err, errcap) != PF_OK) return PF_E_MEM;
    return api_request(ctx, "DELETE", path, NULL, NULL, 0, 1, 1, NULL, 0, NULL,
                       err, errcap);
}

PfResult api_report_playback(ApiCtx *ctx, const PfPlaybackReport *report,
                             char *err, size_t errcap)
{
    char path[700], body[1600], response[512];
    int n;
    if (!ctx || !report) return PF_E_ARG;
    pf_playback_report_path(ctx, report->kind, path, sizeof(path));
    n = pf_playback_report_body(report, body, sizeof(body));
    if (n <= 0 || (size_t)n >= sizeof(body)) {
        if (err && errcap) snprintf(err, errcap, "Playback report is too large");
        return PF_E_MEM;
    }
    /* Reports get a private response buffer: the control lane must not touch
     * the API lane's JSON scratch. */
    return api_request(ctx, "POST", path, "application/json", body, (size_t)n,
                       0, 1, (uint8_t *)response, sizeof(response) - 1, NULL,
                       err, errcap);
}

static PfResult api_mark(ApiCtx *ctx, const char *item_id, int favorite, int on,
                         MarkResult *out, char *err, size_t errcap)
{
    char api_path[500], path[700];
    const char *method = on ? "POST" : "DELETE";
    PfJson *root;
    const PfJson *ud;
    size_t len = 0;
    PfResult r;
    if (!ctx || !item_id) return PF_E_ARG;
    snprintf(api_path, sizeof(api_path), "/Users/%s/%sItems/%s",
             ctx->session.user_id, favorite ? "Favorite" : "Played", item_id);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    ensure_arena();
    pf_arena_reset(&g_arena);
    r = api_request(ctx, method, path, NULL, NULL, 0, 1, 1, g_body, sizeof(g_body),
                    &len, err, errcap);
    if (r != PF_OK) return r;
    if (out) {
        memset(out, 0, sizeof(*out));
        pf_strlcpy(out->id, item_id, sizeof(out->id));
        if (len > 0 && pf_json_parse((const char *)g_body, len, &g_arena, &root) == PF_OK) {
            ud = pf_json_get(root, "UserData");
            if (!ud) ud = root;
            out->played = pf_json_bool(pf_json_get(ud, "Played"), on && !favorite);
            out->favorite = pf_json_bool(pf_json_get(ud, "IsFavorite"), on && favorite);
            out->position_ticks = pf_json_int(pf_json_get(ud, "PlaybackPositionTicks"), 0);
        } else {
            out->played = on && !favorite;
            out->favorite = on && favorite;
        }
    }
    return PF_OK;
}

PfResult api_set_played(ApiCtx *ctx, const char *item_id, int played,
                        MarkResult *out, char *err, size_t errcap)
{
    return api_mark(ctx, item_id, 0, played, out, err, errcap);
}

PfResult api_set_favorite(ApiCtx *ctx, const char *item_id, int favorite,
                          MarkResult *out, char *err, size_t errcap)
{
    return api_mark(ctx, item_id, 1, favorite, out, err, errcap);
}

void api_image_path(const ApiCtx *ctx, const char *item_id, int backdrop,
                    const char *tag, char *buf, size_t cap)
{
    char api_path[700];
    if (!ctx || !item_id || !buf) return;
    if (backdrop)
        snprintf(api_path, sizeof(api_path),
                 "/Items/%s/Images/Backdrop/0?maxWidth=480&maxHeight=256&quality=80&format=jpg",
                 item_id);
    else
        snprintf(api_path, sizeof(api_path),
                 "/Items/%s/Images/Primary?maxWidth=128&maxHeight=192&quality=85&format=jpg",
                 item_id);
    pf_conn_path(&ctx->conn, api_path, buf, cap);
    if (tag && tag[0]) pf_url_add(buf, cap, "tag", tag);
}

static PfResult fetch_path(ApiCtx *ctx, const char *path, uint8_t *out,
                           size_t cap, size_t *out_len, int prefix,
                           int *truncated, char *err, size_t errcap)
{
    char hdr[800];
    PfHttpResult hr;
    PfResult r;
    if (!ctx || !path || !out) return PF_E_ARG;
    auth_header(ctx, 1, hdr, sizeof(hdr));
    {
        char hdr2[900];
        snprintf(hdr2, sizeof(hdr2), "%sAccept: */*\r\n", hdr);
        r = pf_http_request_prefix_timeout(&ctx->conn, ctx->io_timeout_ms,
                                           "GET", path, hdr2, NULL, 0, out,
                                           cap, prefix, &hr, err, errcap);
    }
    ctx->last_http = hr.status;
    if (out_len) *out_len = hr.body_len;
    if (truncated) *truncated = hr.truncated;
    if (r == PF_E_HTTP && hr.status == 404) return PF_E_NOTFOUND;
    return r;
}

PfResult api_fetch_path(ApiCtx *ctx, const char *path, uint8_t *out, size_t cap,
                        size_t *out_len, char *err, size_t errcap)
{
    return fetch_path(ctx, path, out, cap, out_len, 0, NULL, err, errcap);
}

typedef struct {
    uint32_t bytes;
    uint32_t limit;
} BwSink;

/* The test never keeps the body: count bytes as they arrive so a sample
 * cannot run the PSP out of memory, then stop once `limit` is reached so a
 * fallback item download stays finite. */
static int bw_sink_count(void *ctx, const uint8_t *data, size_t len)
{
    BwSink *s = (BwSink *)ctx;
    (void)data;
    if (len > s->limit - s->bytes) len = s->limit - s->bytes;
    s->bytes += (uint32_t)len;
    return s->bytes < s->limit;
}

static PfResult bw_stream(ApiCtx *ctx, const char *path, uint32_t limit,
                          uint32_t *got, char *err, size_t errcap)
{
    char hdr[800];
    char hdr2[900];
    PfHttpResult hr;
    BwSink sink;
    PfResult r;

    auth_header(ctx, 1, hdr, sizeof(hdr));
    snprintf(hdr2, sizeof(hdr2), "%sAccept: */*\r\n", hdr);
    memset(&sink, 0, sizeof(sink));
    sink.limit = limit;
    memset(&hr, 0, sizeof(hr));
    r = pf_http_get_stream_timeout(&ctx->conn, ctx->io_timeout_ms, path, hdr2,
                                   bw_sink_count, &sink, &hr, err, errcap);
    ctx->last_http = hr.status;
    *got = sink.bytes;
    return r;
}

PfResult api_bandwidth_test(ApiCtx *ctx, const char *fallback_item_id,
                            int size, size_t *out_len, int *fallback_used,
                            char *err, size_t errcap)
{
    char api_path[300], path[600];
    char aerr[API_ERR_MAX];
    uint32_t len = 0;
    PfResult r;
    int status, reauth_done = 0;

    if (fallback_used) *fallback_used = 0;
    if (!ctx || size <= 0 || !err) return PF_E_ARG;
    if (out_len) *out_len = 0;
    if (errcap) err[0] = 0;

    /* Jellyfin's MediaInfoController: GET Playback/BitrateTest?size=N returns
     * N random bytes.  The documented default is 102400 and the server caps a
     * request at 100,000,000 bytes. */
    snprintf(api_path, sizeof(api_path), "/Playback/BitrateTest?Size=%d", size);
    pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
    r = bw_stream(ctx, path, (uint32_t)size, &len, err, errcap);
    status = ctx->last_http;
    if (r == PF_OK) {
        if (out_len) *out_len = len;
        return PF_OK;
    }
    if ((status == 401 || status == 403) && !reauth_done &&
        ctx->conn.user[0]) {
        /* Match the JSON requests: one transparent re-auth when the token
         * expired while the test was queued. */
        reauth_done = 1;
        aerr[0] = 0;
        if (api_authenticate(ctx, aerr, sizeof(aerr)) == PF_OK) {
            r = bw_stream(ctx, path, (uint32_t)size, &len, err, errcap);
            status = ctx->last_http;
            if (r == PF_OK) {
                if (out_len) *out_len = len;
                return PF_OK;
            }
        }
    }

    if (status == 404 || status == 405) {
        /* Servers without the endpoint still expose a bounded item download.
         * Only `size` bytes are read, so even a remux is a finite sample
         * rather than a full download. */
        if (!fallback_item_id || !fallback_item_id[0]) {
            snprintf(err, errcap,
                     "Server has no bandwidth test endpoint (HTTP %d)", status);
            return PF_E_UNSUPPORTED;
        }
        snprintf(api_path, sizeof(api_path), "/Items/%s/Download",
                 fallback_item_id);
        pf_conn_path(&ctx->conn, api_path, path, sizeof(path));
        r = bw_stream(ctx, path, (uint32_t)size, &len, err, errcap);
        status = ctx->last_http;
        if (r == PF_OK) {
            if (fallback_used) *fallback_used = 1;
            if (out_len) *out_len = len;
            return PF_OK;
        }
        if (r == PF_E_NOTFOUND || status == 404) {
            snprintf(err, errcap,
                     "Server has no bandwidth test endpoint or downloadable item");
            return PF_E_UNSUPPORTED;
        }
    }

    if (status == 401 || status == 403) {
        snprintf(err, errcap, "Session expired. Sign in again.");
        return PF_E_AUTH;
    }
    if (status >= 500) {
        snprintf(err, errcap, "Jellyfin server error (%d)", status);
    } else if (r == PF_E_TIMEOUT) {
        snprintf(err, errcap,
                 "Bandwidth test timed out. The link may be too slow or the server is busy.");
    } else if (r == PF_E_NET) {
        snprintf(err, errcap,
                 "Network error during the bandwidth test. Check Wi-Fi or the VPN.");
    } else if (!err[0]) {
        snprintf(err, errcap, "%s", pf_result_str(r));
    }
    return r;
}

PfResult api_fetch_path_prefix(ApiCtx *ctx, const char *path, uint8_t *out,
                               size_t cap, size_t *out_len, int *truncated,
                               char *err, size_t errcap)
{
    return fetch_path(ctx, path, out, cap, out_len, 1, truncated, err, errcap);
}

static int playlist_line_cb(void *ctx, const char *line, size_t len)
{
    (void)len;
    return pf_hls_window_line((PfHlsWindow *)ctx, line);
}

PfResult api_fetch_playlist_window(ApiCtx *ctx, const char *path,
                                   PfHlsWindow *win, char *err, size_t errcap)
{
    char hdr[800];
    PfHttpResult hr;
    PfResult r;
    if (!ctx || !path || !win) return PF_E_ARG;
    auth_header(ctx, 1, hdr, sizeof(hdr));
    {
        char hdr2[900];
        snprintf(hdr2, sizeof(hdr2), "%sAccept: */*\r\n", hdr);
        r = pf_http_get_lines_timeout(&ctx->conn, ctx->io_timeout_ms, path,
                                      hdr2, playlist_line_cb, win, &hr, err,
                                      errcap);
    }
    ctx->last_http = hr.status;
    if (r == PF_E_HTTP && hr.status == 404) return PF_E_NOTFOUND;
    return r;
}

PfResult api_fetch_image(ApiCtx *ctx, const char *item_id, int backdrop,
                         const char *tag, uint8_t *out, size_t cap,
                         size_t *out_len, char *err, size_t errcap)
{
    char path[900];
    char hdr[800];
    PfHttpResult hr;
    PfResult r;
    if (!ctx || !item_id || !out) return PF_E_ARG;
    api_image_path(ctx, item_id, backdrop, tag, path, sizeof(path));
    auth_header(ctx, 1, hdr, sizeof(hdr));
    {
        char hdr2[900];
        snprintf(hdr2, sizeof(hdr2), "%sAccept: image/jpeg,image/png,*/*\r\n", hdr);
        r = pf_http_request_timeout(&ctx->conn, ctx->io_timeout_ms, "GET",
                                    path, hdr2, NULL, 0, out, cap, &hr, err,
                                    errcap);
    }
    ctx->last_http = hr.status;
    if (out_len) *out_len = hr.body_len;
    if (r == PF_E_HTTP && hr.status == 404) return PF_E_NOTFOUND;
    return r;
}
