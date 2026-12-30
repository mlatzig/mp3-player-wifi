#include <stdio.h>
#include <string.h>

#include "mp3pw/api.h"
#include "mp3pw/http_req.h"
#include "test_suites.h"
#include "unity.h"

static http_req_t r;

static void test_simple_get(void)
{
    const char *req = "GET /api/status HTTP/1.1\r\nHost: mp3player.local\r\n\r\n";
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_DONE, http_req_feed(&r, req, strlen(req)));
    TEST_ASSERT_EQUAL_STRING("GET", r.method);
    TEST_ASSERT_EQUAL_STRING("/api/status", r.path);
}

static void test_split_into_pieces_and_query_cut(void)
{
    const char *req = "GET /x?y=1 HTTP/1.0\r\nA: b\r\n\r\n";
    http_req_reset(&r);
    for (size_t i = 0; i + 1 < strlen(req); i++)
        TEST_ASSERT_EQUAL(HTTP_REQ_MORE, http_req_feed(&r, &req[i], 1));
    TEST_ASSERT_EQUAL(HTTP_REQ_DONE, http_req_feed(&r, &req[strlen(req) - 1], 1));
    TEST_ASSERT_EQUAL_STRING("/x", r.path);
}

static void test_bad_and_too_big(void)
{
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_BAD, http_req_feed(&r, "HELLO\r\n\r\n", 9));
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_BAD, http_req_feed(&r, "GET nopath HTTP/1.1\r\n\r\n", 23));
    http_req_reset(&r);
    char big[HTTP_REQ_MAX + 10];
    memset(big, 'a', sizeof big);
    memcpy(big, "GET / HTTP/1.1\r\nX: ", 19);
    TEST_ASSERT_EQUAL(HTTP_REQ_TOO_BIG, http_req_feed(&r, big, sizeof big));
    TEST_ASSERT_EQUAL(HTTP_REQ_TOO_BIG, http_req_feed(&r, "\r\n\r\n", 4));   /* sticky */
}

static void test_embedded_nul_is_bad(void)
{
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_BAD, http_req_feed(&r, "GET /\0x HTTP/1.1\r\n\r\n", 20));
}

static void test_limits(void)
{
    static char big[HTTP_REQ_MAX + 1];
    const char *head = "GET / HTTP/1.1\r\nX: ";
    size_t hl = strlen(head);
    memset(big, 'a', sizeof big);
    memcpy(big, head, hl);
    memcpy(big + HTTP_REQ_MAX - 4, "\r\n\r\n", 4);
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_DONE, http_req_feed(&r, big, HTTP_REQ_MAX));
    memcpy(big + HTTP_REQ_MAX - 4, "aaaa", 4);
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_MORE, http_req_feed(&r, big, HTTP_REQ_MAX));
    TEST_ASSERT_EQUAL(HTTP_REQ_TOO_BIG, http_req_feed(&r, "a", 1));
}

static void test_method_path_version_limits(void)
{
    char req[256];
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_BAD, http_req_feed(&r, "GETTTTTT / HTTP/1.1\r\n\r\n", 23));
    memset(req, 0, sizeof req);
    strcpy(req, "GET /");
    memset(req + 5, 'p', 134);
    strcpy(req + 139, " HTTP/1.1\r\n\r\n");
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_DONE, http_req_feed(&r, req, strlen(req)));
    TEST_ASSERT_EQUAL_size_t(135, strlen(r.path));
    memset(req, 0, sizeof req);
    strcpy(req, "GET /");
    memset(req + 5, 'p', 135);
    strcpy(req + 140, " HTTP/1.1\r\n\r\n");
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_BAD, http_req_feed(&r, req, strlen(req)));
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_BAD, http_req_feed(&r, "GET / HTTP/2\r\n\r\n", 16));
}

static void test_content_length_parsed(void)
{
    const char *req = "PUT /api/files/a.mp3 HTTP/1.1\r\nHost: x\r\ncontent-LENGTH:  1234 \r\n\r\n";
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_DONE, http_req_feed(&r, req, strlen(req)));
    TEST_ASSERT_TRUE(r.has_length);
    TEST_ASSERT_EQUAL_UINT32(1234, r.content_length);
    TEST_ASSERT_EQUAL_size_t(strlen(req), r.consumed);
}

static void test_body_bytes_after_head_kept(void)
{
    const char *req = "POST /api/player HTTP/1.1\r\nContent-Length: 8\r\n\r\ncmd=play";
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_DONE, http_req_feed(&r, req, strlen(req)));
    TEST_ASSERT_EQUAL_UINT32(8, r.content_length);
    TEST_ASSERT_EQUAL_size_t(strlen(req) - 8, r.consumed);
    TEST_ASSERT_EQUAL_size_t(strlen(req) - 8, r.len);   /* body is not stored */
    TEST_ASSERT_EQUAL_MEMORY("cmd=play", req + r.consumed, 8);
}

static void test_no_content_length(void)
{
    const char *req = "GET / HTTP/1.1\r\nHost: x\r\n\r\n";
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_DONE, http_req_feed(&r, req, strlen(req)));
    TEST_ASSERT_FALSE(r.has_length);
    TEST_ASSERT_EQUAL_UINT32(0, r.content_length);
    TEST_ASSERT_EQUAL_size_t(strlen(req), r.consumed);
    http_req_reset(&r);
    req = "GET / HTTP/1.1\r\nContent-Length: abc\r\n\r\n";
    TEST_ASSERT_EQUAL(HTTP_REQ_BAD, http_req_feed(&r, req, strlen(req)));
}

static void test_head_and_large_body_in_one_piece(void)
{
    static char piece[2048];
    const char *head = "PUT /api/files/a.mp3 HTTP/1.1\r\nHost: mp3player.local\r\nContent-Length: 1500\r\n\r\n";
    size_t hl = strlen(head);
    memcpy(piece, head, hl);
    memset(piece + hl, 'B', 1500);
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_DONE, http_req_feed(&r, piece, hl + 1500));
    TEST_ASSERT_EQUAL_size_t(hl, r.consumed);
    TEST_ASSERT_EQUAL_UINT32(1500, r.content_length);
    TEST_ASSERT_EQUAL_size_t(hl, r.len);
}

static void test_long_encoded_name_in_put_path(void)
{
    char req[512], name[40], dec[64];
    size_t n = 0;
    n += (size_t)sprintf(req, "PUT /api/files/");
    for (int i = 0; i < 39; i++) {
        n += (size_t)sprintf(req + n, "%%%02X", 0xC3 + (i & 1) * 0x0A);
        name[i] = (char)(0xC3 + (i & 1) * 0x0A);
    }
    name[39] = '\0';
    strcpy(req + n, " HTTP/1.1\r\nContent-Length: 1\r\n\r\n");
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_DONE, http_req_feed(&r, req, strlen(req)));
    TEST_ASSERT_EQUAL_size_t(11 + 117, strlen(r.path));
    TEST_ASSERT_TRUE(api_url_decode(r.path + 11, dec, sizeof dec, false));
    TEST_ASSERT_EQUAL_STRING(name, dec);
}

static void test_head_split_then_body(void)
{
    const char *p1 = "PUT /x HTTP/1.1\r\nContent-Len";
    const char *p2 = "gth: 4\r\n\r\nDATA";
    http_req_reset(&r);
    TEST_ASSERT_EQUAL(HTTP_REQ_MORE, http_req_feed(&r, p1, strlen(p1)));
    TEST_ASSERT_EQUAL_size_t(strlen(p1), r.consumed);
    TEST_ASSERT_EQUAL(HTTP_REQ_DONE, http_req_feed(&r, p2, strlen(p2)));
    TEST_ASSERT_EQUAL_size_t(strlen(p2) - 4, r.consumed);
    TEST_ASSERT_EQUAL_UINT32(4, r.content_length);
}

void run_http_req_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_head_and_large_body_in_one_piece);
    RUN_TEST(test_head_split_then_body);
    RUN_TEST(test_long_encoded_name_in_put_path);
    RUN_TEST(test_content_length_parsed);
    RUN_TEST(test_body_bytes_after_head_kept);
    RUN_TEST(test_no_content_length);
    RUN_TEST(test_simple_get);
    RUN_TEST(test_split_into_pieces_and_query_cut);
    RUN_TEST(test_bad_and_too_big);
    RUN_TEST(test_embedded_nul_is_bad);
    RUN_TEST(test_limits);
    RUN_TEST(test_method_path_version_limits);
}
