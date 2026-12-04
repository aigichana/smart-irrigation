#include "at_parser.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_classify_final_results(void)
{
    int code = 0;
    TEST_ASSERT_EQUAL(AT_LINE_EMPTY, at_classify("", NULL));
    TEST_ASSERT_EQUAL(AT_LINE_OK, at_classify("OK", NULL));
    TEST_ASSERT_EQUAL(AT_LINE_ERROR, at_classify("ERROR", NULL));
    TEST_ASSERT_EQUAL(AT_LINE_CME_ERROR, at_classify("+CME ERROR: 10", &code));
    TEST_ASSERT_EQUAL(10, code);
    TEST_ASSERT_EQUAL(AT_LINE_CMS_ERROR, at_classify("+CMS ERROR: 500", &code));
    TEST_ASSERT_EQUAL(500, code);
}

static void test_classify_prompt_urcs_and_text(void)
{
    TEST_ASSERT_EQUAL(AT_LINE_PROMPT, at_classify("> ", NULL));
    TEST_ASSERT_EQUAL(AT_LINE_URC_CMTI, at_classify("+CMTI: \"SM\",3", NULL));
    TEST_ASSERT_EQUAL(AT_LINE_URC, at_classify("RING", NULL));
    TEST_ASSERT_EQUAL(AT_LINE_URC, at_classify("UNDER-VOLTAGE WARNNING", NULL)); /* SIM800's spelling */
    TEST_ASSERT_EQUAL(AT_LINE_TEXT, at_classify("+CSQ: 18,0", NULL));
    TEST_ASSERT_EQUAL(AT_LINE_TEXT, at_classify("OKAY", NULL));
}

static void test_csq_converts_to_dbm(void)
{
    int dbm = 0;
    TEST_ASSERT_TRUE(at_parse_csq("+CSQ: 18,0", &dbm));
    TEST_ASSERT_EQUAL(-77, dbm);
    TEST_ASSERT_TRUE(at_parse_csq("+CSQ: 0,0", &dbm));
    TEST_ASSERT_EQUAL(-113, dbm);
    TEST_ASSERT_TRUE(at_parse_csq("+CSQ: 31,0", &dbm));
    TEST_ASSERT_EQUAL(-51, dbm);
    TEST_ASSERT_FALSE(at_parse_csq("+CSQ: 99,99", &dbm)); /* unknown */
    TEST_ASSERT_FALSE(at_parse_csq("+CREG: 0,1", &dbm));
}

static void test_creg_query_and_urc_forms(void)
{
    int stat = -1;
    TEST_ASSERT_TRUE(at_parse_creg("+CREG: 0,1", &stat));
    TEST_ASSERT_EQUAL(1, stat);
    TEST_ASSERT_TRUE(at_parse_creg("+CREG: 0,5", &stat));
    TEST_ASSERT_EQUAL(5, stat);
    TEST_ASSERT_TRUE(at_parse_creg("+CREG: 2", &stat));
    TEST_ASSERT_EQUAL(2, stat);
    TEST_ASSERT_FALSE(at_parse_creg("+CREG: x,y", &stat));
}

static void test_cmti(void)
{
    char mem[8];
    int index = -1;
    TEST_ASSERT_TRUE(at_parse_cmti("+CMTI: \"SM\",12", mem, sizeof(mem), &index));
    TEST_ASSERT_EQUAL_STRING("SM", mem);
    TEST_ASSERT_EQUAL(12, index);
    TEST_ASSERT_FALSE(at_parse_cmti("+CMTI: \"SM\"", mem, sizeof(mem), &index));
}

static void test_cmgr_keeps_quoted_comma_in_timestamp(void)
{
    char status[16], sender[24], ts[24];
    TEST_ASSERT_TRUE(at_parse_cmgr("+CMGR: \"REC UNREAD\",\"+254712345678\",\"\",\"24/12/04,10:15:30+12\"",
                                   status, sizeof(status), sender, sizeof(sender), ts, sizeof(ts)));
    TEST_ASSERT_EQUAL_STRING("REC UNREAD", status);
    TEST_ASSERT_EQUAL_STRING("+254712345678", sender);
    TEST_ASSERT_EQUAL_STRING("24/12/04,10:15:30+12", ts);
}

static void test_cmgl_and_cmgs(void)
{
    int index = -1, mr = -1;
    char sender[24];
    TEST_ASSERT_TRUE(at_parse_cmgl("+CMGL: 3,\"REC READ\",\"+254700000001\",\"\",\"24/12/04,10:15:30+12\"",
                                   &index, NULL, 0, sender, sizeof(sender)));
    TEST_ASSERT_EQUAL(3, index);
    TEST_ASSERT_EQUAL_STRING("+254700000001", sender);
    TEST_ASSERT_TRUE(at_parse_cmgs("+CMGS: 23", &mr));
    TEST_ASSERT_EQUAL(23, mr);
}

static void test_output_truncated_safely(void)
{
    char tiny[4];
    TEST_ASSERT_TRUE(at_parse_cmgr("+CMGR: \"REC UNREAD\",\"+254712345678\",\"\",\"x\"",
                                   tiny, sizeof(tiny), NULL, 0, NULL, 0));
    TEST_ASSERT_EQUAL_STRING("REC", tiny);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_classify_final_results);
    RUN_TEST(test_classify_prompt_urcs_and_text);
    RUN_TEST(test_csq_converts_to_dbm);
    RUN_TEST(test_creg_query_and_urc_forms);
    RUN_TEST(test_cmti);
    RUN_TEST(test_cmgr_keeps_quoted_comma_in_timestamp);
    RUN_TEST(test_cmgl_and_cmgs);
    RUN_TEST(test_output_truncated_safely);
    return UNITY_END();
}
