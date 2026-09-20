#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../src/mm_atcf_util.h"

int main(void)
{
	char buf[128];

	mm_atcf_uri_user("sip:+99ATCFSR@atcf.test", buf, sizeof(buf));
	assert(!strcmp(buf, "+99ATCFSR"));

	mm_atcf_uri_user("+99ATCFSR@atcf.test", buf, sizeof(buf));
	assert(!strcmp(buf, "+99ATCFSR"));

	mm_atcf_uri_user("sip:noat", buf, sizeof(buf));
	assert(!strcmp(buf, "noat"));

	mm_atcf_uri_user("tel:+99ATCFSR", buf, sizeof(buf));
	assert(!strcmp(buf, "+99ATCFSR"));

	mm_atcf_uri_user("sips:+99ATCFSR@atcf.test", buf, sizeof(buf));
	assert(!strcmp(buf, "+99ATCFSR"));

	assert(mm_atcf_stn_sr_match("tel:+99ATCFSR", "+99ATCFSR") == 1);
	assert(mm_atcf_stn_sr_match("sip:+99ATCFSR@atcf.test", "+99ATCFSR") == 1);
	assert(mm_atcf_stn_sr_match("sip:+99ATCFSR@atcf.test", "sip:+99ATCFSR@127.0.0.1:5180") == 1);
	assert(mm_atcf_stn_sr_match("sip:+99ATCFSR@atcf.test", "+911140445020") == 0);
	assert(mm_atcf_stn_sr_match("", "+99ATCFSR") == 0);
	assert(mm_atcf_stn_sr_match("sip:+99ATCFSR@atcf.test", "") == 0);

	mm_atcf_wrap_identity_uri("+911140445001", "atcf.test", buf, sizeof(buf));
	assert(!strcmp(buf, "sip:+911140445001@atcf.test"));

	mm_atcf_wrap_identity_uri("tel:+911140445001", "atcf.test", buf, sizeof(buf));
	assert(!strcmp(buf, "tel:+911140445001"));

	mm_atcf_wrap_identity_uri("sip:+911140445001@atcf.test", "atcf.test", buf, sizeof(buf));
	assert(!strcmp(buf, "sip:+911140445001@atcf.test"));

	printf("test_atcf_util: all assertions passed\n");
	return 0;
}
