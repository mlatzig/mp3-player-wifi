#include <string.h>

#include "mp3pw/json_out.h"
#include "test_suites.h"
#include "unity.h"

static void test_nested_object_and_types(void)
{
    char b[128];
    json_out_t j;
    json_init(&j, b, sizeof b);
    json_obj_begin(&j, NULL);
    json_str(&j, "a", "x");
    json_int(&j, "n", -5);
    json_uint(&j, "u", 4000000000u);
    json_obj_begin(&j, "o");
    json_bool(&j, "t", true);
    json_obj_end(&j);
    json_obj_end(&j);
    TEST_ASSERT_TRUE(json_ok(&j));
    TEST_ASSERT_EQUAL_STRING("{\"a\":\"x\",\"n\":-5,\"u\":4000000000,\"o\":{\"t\":true}}", b);
}

static void test_array_of_objects(void)
{
    char b[96];
    json_out_t j;
    json_init(&j, b, sizeof b);
    json_obj_begin(&j, NULL);
    json_uint(&j, "n", 2);
    json_arr_begin(&j, "a");
    json_obj_begin(&j, NULL);
    json_uint(&j, "id", 1);
    json_obj_end(&j);
    json_obj_begin(&j, NULL);
    json_uint(&j, "id", 2);
    json_obj_end(&j);
    json_arr_end(&j);
    json_bool(&j, "z", true);
    json_obj_end(&j);
    TEST_ASSERT_EQUAL_STRING("{\"n\":2,\"a\":[{\"id\":1},{\"id\":2}],\"z\":true}", b);
}

static void test_escaping(void)
{
    char b[64];
    json_out_t j;
    json_init(&j, b, sizeof b);
    json_obj_begin(&j, NULL);
    json_str(&j, "s", "q\"b\\c\x01");
    json_obj_end(&j);
    TEST_ASSERT_EQUAL_STRING("{\"s\":\"q\\\"b\\\\c\\u0001\"}", b);
}

static void test_overflow_is_reported_and_terminated(void)
{
    char b[8];
    json_out_t j;
    json_init(&j, b, sizeof b);
    json_obj_begin(&j, NULL);
    json_str(&j, "key", "a long value");
    json_obj_end(&j);
    TEST_ASSERT_FALSE(json_ok(&j));
    TEST_ASSERT_EQUAL_size_t(7, strlen(b));
}

void run_json_out_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_nested_object_and_types);
    RUN_TEST(test_array_of_objects);
    RUN_TEST(test_escaping);
    RUN_TEST(test_overflow_is_reported_and_terminated);
}
