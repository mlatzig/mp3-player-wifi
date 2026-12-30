#include <stdio.h>
#include <string.h>

#include "mp3pw/api.h"
#include "mp3pw/web_assets.h"
#include "test_suites.h"
#include "unity.h"

static mp3pw_config_t cfg;
static net_conn_t net;
static char out[2048];

static api_view_t view(void)
{
    config_defaults(&cfg);
    strcpy(cfg.ssid, "TestNet");
    strcpy(cfg.pass, "secret123");
    net_conn_start(&net, true, 0);
    net_conn_update(&net, NET_LINK_UP, 10);
    api_view_t v = { &cfg, &net, "0123456789ABCDEF", 12, { 192, 168, 0, 77 }, -55 };
    return v;
}

static void test_status_json(void)
{
    api_view_t v = view();
    api_response_t r = api_handle("GET", "/api/status", "", &v, NULL, out, sizeof out);
    TEST_ASSERT_EQUAL(200, r.status);
    TEST_ASSERT_EQUAL_STRING("application/json", r.content_type);
    TEST_ASSERT_EQUAL_STRING("{\"device\":\"mp3pw\",\"version\":\"" MP3PW_VERSION "\",\"serial\":\"0123456789ABCDEF\",\"uptime_s\":12,"
                             "\"host\":\"mp3player\",\"wifi\":{\"state\":\"connected\",\"ssid\":\"TestNet\","
                             "\"mode\":\"dhcp\",\"ip\":\"192.168.0.77\",\"rssi\":-55,\"fail\":\"\",\"connects\":1}}",
                             out);
    TEST_ASSERT_EQUAL_size_t(strlen(out), r.len);
    TEST_ASSERT_NULL(strstr(out, "secret123"));
}

static void test_fail_empty_after_reconnect(void)
{
    api_view_t v = view();
    net_conn_start(&net, true, 0);
    net_conn_update(&net, NET_LINK_BADAUTH, 100);
    net_conn_update(&net, NET_LINK_DOWN, 6000);
    net_conn_update(&net, NET_LINK_UP, 7000);
    api_handle("GET", "/api/status", "", &v, NULL, out, sizeof out);
    TEST_ASSERT_NOT_NULL(strstr(out, "\"fail\":\"\""));
}

static void test_static_mode(void)
{
    api_view_t v = view();
    cfg.dhcp = false;
    api_handle("GET", "/api/status", "", &v, NULL, out, sizeof out);
    TEST_ASSERT_NOT_NULL(strstr(out, "\"mode\":\"static\""));
}

static void test_not_found_and_method(void)
{
    api_view_t v = view();
    api_response_t r = api_handle("GET", "/nope", "", &v, NULL, out, sizeof out);
    TEST_ASSERT_EQUAL(404, r.status);
    TEST_ASSERT_EQUAL_STRING("not found\n", out);
    r = api_handle("POST", "/api/status", "", &v, NULL, out, sizeof out);
    TEST_ASSERT_EQUAL(405, r.status);
    TEST_ASSERT_EQUAL_STRING("method not allowed\n", out);
}

static void test_status_does_not_fit(void)
{
    api_view_t v = view();
    char small[16];
    api_response_t r = api_handle("GET", "/api/status", "", &v, NULL, small, sizeof small);
    TEST_ASSERT_EQUAL(500, r.status);
    TEST_ASSERT_EQUAL_STRING("text/plain; charset=utf-8", r.content_type);
    TEST_ASSERT_TRUE(strlen(small) <= 15);
    TEST_ASSERT_EQUAL_size_t(strlen(small), r.len);
}

static void test_tiny_buffer(void)
{
    api_view_t v = view();
    char one[1] = { 'x' };
    api_handle("GET", "/api/status", "", &v, NULL, one, sizeof one);
    TEST_ASSERT_EQUAL_CHAR('\0', one[0]);
}

/* ---- fake backend recording calls ---- */
static struct {
    char last[64];
    char form[64];
    char name[64];
    uint16_t slot;
    uint32_t length;
    uint32_t data_bytes;
    int ret;          /* status returned by status-returning calls */
    int get_ret;
    int ends, aborts;
    int produced;     /* bytes left for the producer */
} fk;
static api_backend_t be;

static void fk_status(void *ctx, json_out_t *j)
{
    (void)ctx;
    json_obj_begin(j, "player");
    json_str(j, "state", "paused");
    json_obj_end(j);
}

static int32_t fk_more(void *ctx, char *dst, uint32_t n)
{
    (void)ctx;
    uint32_t k = (uint32_t)fk.produced < n ? (uint32_t)fk.produced : n;
    memset(dst, 'x', k);
    fk.produced -= (int)k;
    return (int32_t)k;
}

static api_body_t fk_list(void *ctx)
{
    (void)ctx;
    strcpy(fk.last, "list");
    api_body_t b = { fk_more, NULL };
    return b;
}

static int fk_get(void *ctx, uint16_t slot, uint32_t *size, api_body_t *body)
{
    (void)ctx;
    strcpy(fk.last, "get");
    fk.slot = slot;
    if (fk.get_ret != 0)
        return fk.get_ret;
    *size = 1000;
    body->more = fk_more;
    body->ctx = NULL;
    return 0;
}

static int fk_delete(void *ctx, uint16_t slot)
{
    (void)ctx;
    strcpy(fk.last, "delete");
    fk.slot = slot;
    return fk.ret;
}

static int fk_update(void *ctx, uint16_t slot, const char *form)
{
    (void)ctx;
    strcpy(fk.last, "update");
    fk.slot = slot;
    snprintf(fk.form, sizeof fk.form, "%s", form);
    return fk.ret;
}

static int fk_ubegin(void *ctx, const char *name, uint32_t length)
{
    (void)ctx;
    strcpy(fk.last, "ubegin");
    snprintf(fk.name, sizeof fk.name, "%s", name);
    fk.length = length;
    return fk.ret;
}

static int fk_player(void *ctx, const char *form)
{
    (void)ctx;
    strcpy(fk.last, "player");
    snprintf(fk.form, sizeof fk.form, "%s", form);
    return fk.ret;
}

static int fk_udata(void *ctx, const uint8_t *p, uint32_t n)
{
    (void)ctx;
    (void)p;
    fk.data_bytes += n;
    return 0;
}

static int fk_uend(void *ctx)
{
    (void)ctx;
    fk.ends++;
    return 201;
}

static void fk_uabort(void *ctx)
{
    (void)ctx;
    fk.aborts++;
}

static void fk_init(void)
{
    memset(&fk, 0, sizeof fk);
    memset(&be, 0, sizeof be);
    be.status_json = fk_status;
    be.files_list = fk_list;
    be.file_get = fk_get;
    be.file_delete = fk_delete;
    be.file_update = fk_update;
    be.upload_begin = fk_ubegin;
    be.upload_data = fk_udata;
    be.upload_end = fk_uend;
    be.upload_abort = fk_uabort;
    be.player_cmd = fk_player;
}

static api_response_t call(const char *method, const char *path, const char *form)
{
    api_view_t v = view();
    return api_handle(method, path, form, &v, &be, out, sizeof out);
}

static void test_status_includes_player_fields(void)
{
    fk_init();
    api_response_t r = call("GET", "/api/status", "");
    TEST_ASSERT_EQUAL(200, r.status);
    TEST_ASSERT_NOT_NULL(strstr(out, "\"connects\":1},\"player\":{\"state\":\"paused\"}}"));
    TEST_ASSERT_EQUAL_size_t(strlen(out), r.len);
}

static void test_null_backend_other_paths_404(void)
{
    api_view_t v = view();
    api_response_t r = api_handle("GET", "/api/files", "", &v, NULL, out, sizeof out);
    TEST_ASSERT_EQUAL(404, r.status);
    r = api_handle("POST", "/api/player", "cmd=play", &v, NULL, out, sizeof out);
    TEST_ASSERT_EQUAL(404, r.status);
}

static void test_files_list(void)
{
    fk_init();
    fk.produced = 10;
    api_response_t r = call("GET", "/api/files", "");
    TEST_ASSERT_EQUAL(200, r.status);
    TEST_ASSERT_EQUAL_STRING("application/json", r.content_type);
    TEST_ASSERT_NOT_NULL(r.body.more);
    TEST_ASSERT_EQUAL_STRING("list", fk.last);
    r = call("DELETE", "/api/files", "");
    TEST_ASSERT_EQUAL(405, r.status);
}

static void test_file_get(void)
{
    fk_init();
    fk.produced = 5;
    api_response_t r = call("GET", "/api/files/42", "");
    TEST_ASSERT_EQUAL(200, r.status);
    TEST_ASSERT_EQUAL_STRING("audio/mpeg", r.content_type);
    TEST_ASSERT_NOT_NULL(r.body.more);
    TEST_ASSERT_EQUAL_size_t(1000, r.len);   /* Content-Length of the streamed body */
    TEST_ASSERT_EQUAL_UINT16(42, fk.slot);
    fk.get_ret = 404;
    r = call("GET", "/api/files/7", "");
    TEST_ASSERT_EQUAL(404, r.status);
    TEST_ASSERT_NULL(r.body.more);
}

static void test_slot_parsing(void)
{
    fk_init();
    TEST_ASSERT_EQUAL(404, call("GET", "/api/files/65536", "").status);
    TEST_ASSERT_EQUAL(404, call("GET", "/api/files/abc", "").status);
    TEST_ASSERT_EQUAL(404, call("GET", "/api/files/", "").status);
    TEST_ASSERT_EQUAL(404, call("GET", "/api/files/1/2", "").status);
    TEST_ASSERT_EQUAL(404, call("GET", "/api/files/-1", "").status);
    fk.get_ret = 404;
    TEST_ASSERT_EQUAL(404, call("GET", "/api/files/65535", "").status);
    TEST_ASSERT_EQUAL_UINT16(65535, fk.slot);
    call("GET", "/api/files/0", "");
    TEST_ASSERT_EQUAL_UINT16(0, fk.slot);
}

static void test_file_delete(void)
{
    fk_init();
    fk.ret = 204;
    api_response_t r = call("DELETE", "/api/files/3", "");
    TEST_ASSERT_EQUAL(204, r.status);
    TEST_ASSERT_EQUAL_size_t(0, r.len);
    TEST_ASSERT_EQUAL_UINT16(3, fk.slot);
    fk.ret = 404;
    TEST_ASSERT_EQUAL(404, call("DELETE", "/api/files/3", "").status);
    TEST_ASSERT_EQUAL(405, call("PATCH", "/api/files/3", "").status);
}

static void test_file_update(void)
{
    fk_init();
    fk.ret = 200;
    api_response_t r = call("POST", "/api/files/9", "group=2&name=A+B&pos=5");
    TEST_ASSERT_EQUAL(200, r.status);
    TEST_ASSERT_EQUAL_STRING("update", fk.last);
    TEST_ASSERT_EQUAL_UINT16(9, fk.slot);
    TEST_ASSERT_EQUAL_STRING("group=2&name=A+B&pos=5", fk.form);
    fk.ret = 409;
    TEST_ASSERT_EQUAL(409, call("POST", "/api/files/9", "name=x").status);
    fk.ret = 400;
    TEST_ASSERT_EQUAL(400, call("POST", "/api/files/9", "").status);
}

static void test_player(void)
{
    fk_init();
    fk.ret = 200;
    api_response_t r = call("POST", "/api/player", "cmd=skip&n=-1");
    TEST_ASSERT_EQUAL(200, r.status);
    TEST_ASSERT_EQUAL_STRING("cmd=skip&n=-1", fk.form);
    fk.ret = 400;
    TEST_ASSERT_EQUAL(400, call("POST", "/api/player", "cmd=bogus").status);
    TEST_ASSERT_EQUAL(405, call("GET", "/api/player", "").status);
}

static http_req_t req_for(const char *path, bool has_len, uint32_t len)
{
    http_req_t q;
    http_req_reset(&q);
    strcpy(q.method, "PUT");
    snprintf(q.path, sizeof q.path, "%s", path);
    q.has_length = has_len;
    q.content_length = len;
    return q;
}

static void test_upload_begin(void)
{
    fk_init();
    http_req_t q = req_for("/api/files/Kapitel%201%20%C3%A4.mp3", true, 4096);
    TEST_ASSERT_EQUAL(0, api_upload_begin(&be, q.path, &q));
    TEST_ASSERT_EQUAL_STRING("Kapitel 1 \xC3\xA4.mp3", fk.name);
    TEST_ASSERT_EQUAL_UINT32(4096, fk.length);
    fk.ret = 409;
    TEST_ASSERT_EQUAL(409, api_upload_begin(&be, q.path, &q));
    fk.ret = 0;
    /* errors */
    q = req_for("/api/files/a.mp3", false, 0);
    TEST_ASSERT_EQUAL(411, api_upload_begin(&be, q.path, &q));
    q = req_for("/api/files/", true, 10);
    TEST_ASSERT_EQUAL(400, api_upload_begin(&be, q.path, &q));
    q = req_for("/api/files/a%2Fb", true, 10);
    TEST_ASSERT_EQUAL(400, api_upload_begin(&be, q.path, &q));
    q = req_for("/api/files/a%0Ab", true, 10);
    TEST_ASSERT_EQUAL(400, api_upload_begin(&be, q.path, &q));
    q = req_for("/api/files/a%zz", true, 10);
    TEST_ASSERT_EQUAL(400, api_upload_begin(&be, q.path, &q));
    q = req_for("/api/files/123456789012345678901234567890123456789.mp3", true, 10);   /* 43 bytes */
    TEST_ASSERT_EQUAL(400, api_upload_begin(&be, q.path, &q));
    q = req_for("/api/files/123456789012345678901234567890123456789", true, 10);   /* 39 bytes */
    TEST_ASSERT_EQUAL(0, api_upload_begin(&be, q.path, &q));
    TEST_ASSERT_EQUAL(404, api_upload_begin(NULL, q.path, &q));
}

static void test_upload_name_plus_is_literal(void)
{
    fk_init();
    http_req_t q = req_for("/api/files/a+b.mp3", true, 10);
    TEST_ASSERT_EQUAL(0, api_upload_begin(&be, q.path, &q));
    TEST_ASSERT_EQUAL_STRING("a+b.mp3", fk.name);
    char d[8];
    TEST_ASSERT_TRUE(api_url_decode("a+b", d, sizeof d, false));
    TEST_ASSERT_EQUAL_STRING("a+b", d);
}

static void test_upload_via_handle_is_not_allowed(void)
{
    fk_init();
    TEST_ASSERT_EQUAL(405, call("PUT", "/api/files/a.mp3", "").status);
}

static void test_url_decode_utf8_and_plus(void)
{
    char d[16];
    TEST_ASSERT_TRUE(api_url_decode("a+b%20c%C3%A4", d, sizeof d, true));
    TEST_ASSERT_EQUAL_STRING("a b c\xC3\xA4", d);
    TEST_ASSERT_FALSE(api_url_decode("%4", d, sizeof d, true));
    TEST_ASSERT_FALSE(api_url_decode("%G1", d, sizeof d, true));
    TEST_ASSERT_FALSE(api_url_decode("%00", d, sizeof d, true));
    TEST_ASSERT_FALSE(api_url_decode("0123456789abcdef", d, sizeof d, true));   /* 16 chars + NUL do not fit */
    TEST_ASSERT_TRUE(api_url_decode("0123456789abcde", d, sizeof d, true));
    TEST_ASSERT_TRUE(api_url_decode("", d, sizeof d, true));
    TEST_ASSERT_EQUAL_STRING("", d);
}

static void test_form_get(void)
{
    char v[16];
    const char *f = "cmd=skip&n=-1&name=A%26B+C&empty=&Cmd=big";
    TEST_ASSERT_TRUE(api_form_get(f, "cmd", v, sizeof v));
    TEST_ASSERT_EQUAL_STRING("skip", v);
    TEST_ASSERT_TRUE(api_form_get(f, "n", v, sizeof v));
    TEST_ASSERT_EQUAL_STRING("-1", v);
    TEST_ASSERT_TRUE(api_form_get(f, "name", v, sizeof v));
    TEST_ASSERT_EQUAL_STRING("A&B C", v);
    TEST_ASSERT_TRUE(api_form_get(f, "empty", v, sizeof v));
    TEST_ASSERT_EQUAL_STRING("", v);
    TEST_ASSERT_TRUE(api_form_get(f, "Cmd", v, sizeof v));   /* case-sensitive */
    TEST_ASSERT_EQUAL_STRING("big", v);
    TEST_ASSERT_FALSE(api_form_get(f, "missing", v, sizeof v));
    TEST_ASSERT_FALSE(api_form_get(f, "cm", v, sizeof v));   /* no prefix match */
    TEST_ASSERT_FALSE(api_form_get("a=%zz", "a", v, sizeof v));
    TEST_ASSERT_FALSE(api_form_get("a=0123456789abcdefgh", "a", v, sizeof v));
    TEST_ASSERT_FALSE(api_form_get("", "a", v, sizeof v));
}

static void fk_groups_json(void *ctx, json_out_t *j)
{
    (void)ctx;
    json_obj_begin(j, NULL);
    json_int(j, "rewind_s", 5);
    json_obj_end(j);
}

static int fk_groups_update(void *ctx, const char *form)
{
    (void)ctx;
    strcpy(fk.last, "groups");
    snprintf(fk.form, sizeof fk.form, "%s", form);
    return fk.ret;
}

static void test_assets_served_with_types_and_cache(void)
{
    fk_init();
    const struct { const char *path, *type, *cache; } want[] = {
        { "/", "text/html; charset=utf-8", NULL },
        { "/admin", "text/html; charset=utf-8", NULL },
        { "/style.css", "text/css", "max-age=3600" },
        { "/app.js", "application/javascript", "max-age=3600" },
    };
    TEST_ASSERT_EQUAL_UINT32(4, web_assets_count);
    for (size_t i = 0; i < 4; i++) {
        api_response_t r = call("GET", want[i].path, "");
        TEST_ASSERT_EQUAL(200, r.status);
        TEST_ASSERT_EQUAL_STRING(want[i].type, r.content_type);
        TEST_ASSERT_NOT_NULL(r.static_body);
        TEST_ASSERT_TRUE(r.len > 0);
        TEST_ASSERT_NULL(r.body.more);
        if (want[i].cache == NULL)
            TEST_ASSERT_NULL(r.cache_control);
        else
            TEST_ASSERT_EQUAL_STRING(want[i].cache, r.cache_control);
    }
    /* also without a backend; other methods 405 */
    api_view_t v = view();
    api_response_t r = api_handle("GET", "/style.css", "", &v, NULL, out, sizeof out);
    TEST_ASSERT_EQUAL(200, r.status);
    r = call("POST", "/", "");
    TEST_ASSERT_EQUAL(405, r.status);
}

static bool contains(const uint8_t *d, size_t n, const char *needle)
{
    size_t k = strlen(needle);
    for (size_t i = 0; i + k <= n; i++)
        if (memcmp(d + i, needle, k) == 0)
            return true;
    return false;
}

static void test_admin_page_served(void)
{
    fk_init();
    api_response_t r = call("GET", "/admin", "");
    TEST_ASSERT_EQUAL(200, r.status);
    TEST_ASSERT_TRUE(contains(r.static_body, r.len, "data-page=\"admin\""));
    r = call("GET", "/", "");
    TEST_ASSERT_TRUE(contains(r.static_body, r.len, "data-page=\"listener\""));
}

static void test_groups_get_and_post(void)
{
    fk_init();
    be.groups_json = fk_groups_json;
    be.groups_update = fk_groups_update;
    api_response_t r = call("GET", "/api/groups", "");
    TEST_ASSERT_EQUAL(200, r.status);
    TEST_ASSERT_EQUAL_STRING("application/json", r.content_type);
    TEST_ASSERT_EQUAL_STRING("{\"rewind_s\":5}", out);
    TEST_ASSERT_EQUAL_size_t(strlen(out), r.len);
    fk.ret = 200;
    r = call("POST", "/api/groups", "id=2&name=Kids&color=%23ff0000");
    TEST_ASSERT_EQUAL(200, r.status);
    TEST_ASSERT_EQUAL_STRING("groups", fk.last);
    TEST_ASSERT_EQUAL_STRING("id=2&name=Kids&color=%23ff0000", fk.form);
    r = call("DELETE", "/api/groups", "");
    TEST_ASSERT_EQUAL(405, r.status);
}

static void test_groups_bad_color_400(void)
{
    fk_init();
    be.groups_json = fk_groups_json;
    be.groups_update = fk_groups_update;
    fk.ret = 400;   /* the backend validates the colour */
    api_response_t r = call("POST", "/api/groups", "id=1&color=red");
    TEST_ASSERT_EQUAL(400, r.status);
    TEST_ASSERT_EQUAL_STRING("error\n", out);
}

static void test_groups_hooks_null_404(void)
{
    fk_init();
    TEST_ASSERT_EQUAL(404, call("GET", "/api/groups", "").status);
    TEST_ASSERT_EQUAL(404, call("POST", "/api/groups", "rewind=3").status);
}

static void test_unknown_path_still_404(void)
{
    fk_init();
    TEST_ASSERT_EQUAL(404, call("GET", "/index.html", "").status);
    TEST_ASSERT_EQUAL(404, call("GET", "/api/nothing", "").status);
}

void run_api_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_status_includes_player_fields);
    RUN_TEST(test_null_backend_other_paths_404);
    RUN_TEST(test_files_list);
    RUN_TEST(test_file_get);
    RUN_TEST(test_slot_parsing);
    RUN_TEST(test_file_delete);
    RUN_TEST(test_file_update);
    RUN_TEST(test_player);
    RUN_TEST(test_upload_begin);
    RUN_TEST(test_upload_name_plus_is_literal);
    RUN_TEST(test_upload_via_handle_is_not_allowed);
    RUN_TEST(test_url_decode_utf8_and_plus);
    RUN_TEST(test_form_get);
    RUN_TEST(test_status_json);
    RUN_TEST(test_fail_empty_after_reconnect);
    RUN_TEST(test_static_mode);
    RUN_TEST(test_assets_served_with_types_and_cache);
    RUN_TEST(test_admin_page_served);
    RUN_TEST(test_groups_get_and_post);
    RUN_TEST(test_groups_bad_color_400);
    RUN_TEST(test_groups_hooks_null_404);
    RUN_TEST(test_unknown_path_still_404);
    RUN_TEST(test_not_found_and_method);
    RUN_TEST(test_status_does_not_fit);
    RUN_TEST(test_tiny_buffer);
}
